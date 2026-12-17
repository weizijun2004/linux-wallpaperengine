#include "DBusMediaSource.h"

#include <cmath>
#include <vector>

#include "WallpaperEngine/Data/Utils/ScopeGuard.h"
#include "WallpaperEngine/Logging/Log.h"

using namespace WallpaperEngine::Media;

namespace {
double extractMicrosecondsAsSeconds (DBusMessageIter& value) {
    switch (dbus_message_iter_get_arg_type (&value)) {
	case DBUS_TYPE_INT64: {
	    dbus_int64_t v = 0;
	    dbus_message_iter_get_basic (&value, &v);
	    return static_cast<double> (v) / 1000000.0;
	}
	case DBUS_TYPE_UINT64: {
	    dbus_uint64_t v = 0;
	    dbus_message_iter_get_basic (&value, &v);
	    return static_cast<double> (v) / 1000000.0;
	}
	case DBUS_TYPE_INT32: {
	    dbus_int32_t v = 0;
	    dbus_message_iter_get_basic (&value, &v);
	    return static_cast<double> (v) / 1000000.0;
	}
	case DBUS_TYPE_UINT32: {
	    dbus_uint32_t v = 0;
	    dbus_message_iter_get_basic (&value, &v);
	    return static_cast<double> (v) / 1000000.0;
	}
	case DBUS_TYPE_DOUBLE: {
	    double v = 0.0;
	    dbus_message_iter_get_basic (&value, &v);
	    return v / 1000000.0;
	}
	default:
	    return 0.0;
    }
}
} // namespace

DBusHandlerResult dbus_message_filter (DBusConnection* connection, DBusMessage* message, void* user_data) {
    const auto mediaSource = static_cast<DBusMediaSource*> (user_data);

    if (dbus_message_is_signal (message, "org.freedesktop.DBus", "NameOwnerChanged")) {
	mediaSource->handleNameOwnerChanged (message);
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    if (dbus_message_is_signal (message, "org.freedesktop.DBus.Properties", "PropertiesChanged")) {
	mediaSource->handlePropertiesChanged (message);
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

namespace {
constexpr const char* kPropertiesChangedMatch
    = "type='signal',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',path='/org/mpris/MediaPlayer2'";
constexpr const char* kNameOwnerChangedMatch
    = "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged'";
} // namespace

DBusMediaSource::DBusMediaSource (std::chrono::milliseconds updateInterval) :
    MediaSource (updateInterval), m_connection (nullptr) {
    DBusError err;
    dbus_error_init (&err);

    this->m_connection = dbus_bus_get (DBUS_BUS_SESSION, &err);

    if (!this->m_connection) {
	sLog.error ("Could not connect to DBus (media integration disabled): ", err.message ? err.message : "unknown");
	dbus_error_free (&err);
	return;
    }

    dbus_error_free (&err);

    // Prevent a session bus restart/disconnect from terminating the entire wallpaper process with _exit(1).
    dbus_connection_set_exit_on_disconnect (this->m_connection, FALSE);

    dbus_connection_add_filter (this->m_connection, dbus_message_filter, this, nullptr);

    dbus_bus_add_match (this->m_connection, kPropertiesChangedMatch, nullptr);
    dbus_bus_add_match (this->m_connection, kNameOwnerChangedMatch, nullptr);

    dbus_connection_flush (this->m_connection);

    this->detectPlayer ();
    this->initialStatusFetch ();
}

void DBusMediaSource::disconnect () {
    if (this->m_connection == nullptr) {
	return;
    }

    if (dbus_connection_get_is_connected (this->m_connection)) {
	dbus_bus_remove_match (this->m_connection, kPropertiesChangedMatch, nullptr);
	dbus_bus_remove_match (this->m_connection, kNameOwnerChangedMatch, nullptr);
	dbus_connection_flush (this->m_connection);
    }

    dbus_connection_remove_filter (this->m_connection, dbus_message_filter, this);
    dbus_connection_unref (this->m_connection);
    this->m_connection = nullptr;
    this->m_pendingPlayerRefresh = false;
    this->m_pendingMetadataFetch = false;
}

DBusMediaSource::~DBusMediaSource () { this->disconnect (); }

bool DBusMediaSource::matchesCurrentPlayer (const char* sender) const {
    if (sender == nullptr || sender[0] == '\0') {
	return false;
    }
    const std::string s (sender);
    if (this->m_currentPlayer.has_value () && *this->m_currentPlayer == s) {
	return true;
    }
    if (this->m_currentPlayerOwner.has_value () && *this->m_currentPlayerOwner == s) {
	return true;
    }
    return false;
}

std::optional<std::string> DBusMediaSource::resolveNameOwner (const std::string& busName) {
    if (this->m_connection == nullptr || busName.empty ()) {
	return std::nullopt;
    }
    if (busName[0] == ':') {
	return busName;
    }

    DBusError err;
    dbus_error_init (&err);
    Data::Utils::ScopeGuard errGuard ([&err] { dbus_error_free (&err); });

    DBusMessage* msg = dbus_message_new_method_call (
	"org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner"
    );
    if (msg == nullptr) {
	return std::nullopt;
    }
    Data::Utils::ScopeGuard msgGuard ([msg] { dbus_message_unref (msg); });

    const char* namePtr = busName.c_str ();
    dbus_message_append_args (msg, DBUS_TYPE_STRING, &namePtr, DBUS_TYPE_INVALID);

    DBusMessage* reply = dbus_connection_send_with_reply_and_block (this->m_connection, msg, 100, &err);
    if (reply == nullptr) {
	return std::nullopt;
    }
    Data::Utils::ScopeGuard replyGuard ([reply] { dbus_message_unref (reply); });

    DBusMessageIter iter;
    if (dbus_message_iter_init (reply, &iter) && dbus_message_iter_get_arg_type (&iter) == DBUS_TYPE_STRING) {
	const char* owner = nullptr;
	dbus_message_iter_get_basic (&iter, &owner);
	if (owner != nullptr && owner[0] != '\0') {
	    return std::string (owner);
	}
    }

    return std::nullopt;
}

std::optional<std::string> DBusMediaSource::queryPlaybackStatus (const std::string& player) {
    DBusMessage* statusReply = this->dbusMessage (
	player.c_str (), "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get",
	"org.mpris.MediaPlayer2.Player", "PlaybackStatus", true
    );
    if (statusReply == nullptr) {
	return std::nullopt;
    }
    Data::Utils::ScopeGuard guard ([statusReply] { dbus_message_unref (statusReply); });

    DBusMessageIter outer;
    if (!dbus_message_iter_init (statusReply, &outer)
	|| dbus_message_iter_get_arg_type (&outer) != DBUS_TYPE_VARIANT) {
	return std::nullopt;
    }
    DBusMessageIter variant;
    dbus_message_iter_recurse (&outer, &variant);
    if (dbus_message_iter_get_arg_type (&variant) != DBUS_TYPE_STRING) {
	return std::nullopt;
    }

    const char* status = nullptr;
    dbus_message_iter_get_basic (&variant, &status);
    return status ? std::optional<std::string> (status) : std::nullopt;
}

void DBusMediaSource::clearMediaState () {
    const bool hadMetadata = !this->m_mediaInfo.title.empty () || !this->m_mediaInfo.artist.empty ()
	|| !this->m_mediaInfo.album.empty () || this->m_mediaInfo.playbackState != PlaybackState::Stopped
	|| this->m_mediaInfo.duration > 0.0 || this->m_mediaInfo.position > 0.0 || this->m_mediaInfo.available;
    const bool hadUrl = this->m_mediaInfo.url.has_value ();

    this->m_currentPlayer.reset ();
    this->m_currentPlayerOwner.reset ();
    this->m_mediaInfo.playbackState = PlaybackState::Stopped;
    this->m_mediaInfo.title.clear ();
    this->m_mediaInfo.artist.clear ();
    this->m_mediaInfo.album.clear ();
    this->m_mediaInfo.url.reset ();
    this->m_mediaInfo.duration = 0.0;
    this->m_mediaInfo.position = 0.0;
    this->m_mediaInfo.available = false;

    if (hadUrl) {
	this->fireAlbumArtListeners ();
    }
    if (hadMetadata) {
	this->fireMetadataListeners ();
    }
}

void DBusMediaSource::handleNameOwnerChanged (DBusMessage* message) {
    DBusMessageIter iter;
    if (!dbus_message_iter_init (message, &iter) || dbus_message_iter_get_arg_type (&iter) != DBUS_TYPE_STRING) {
	return;
    }
    const char* namePtr = nullptr;
    dbus_message_iter_get_basic (&iter, &namePtr);
    const std::string name = namePtr ? namePtr : "";
    if (!name.starts_with ("org.mpris.MediaPlayer2.")) {
	return;
    }

    if (!dbus_message_iter_next (&iter) || dbus_message_iter_get_arg_type (&iter) != DBUS_TYPE_STRING) {
	return;
    }
    const char* oldPtr = nullptr;
    dbus_message_iter_get_basic (&iter, &oldPtr);
    const std::string oldOwner = oldPtr ? oldPtr : "";

    if (!dbus_message_iter_next (&iter) || dbus_message_iter_get_arg_type (&iter) != DBUS_TYPE_STRING) {
	return;
    }
    const char* newPtr = nullptr;
    dbus_message_iter_get_basic (&iter, &newPtr);
    const std::string newOwner = newPtr ? newPtr : "";

    if (newOwner.empty ()) {
	const bool wasCurrent = (this->m_currentPlayer.has_value () && *this->m_currentPlayer == name)
	    || (!oldOwner.empty () && this->m_currentPlayerOwner.has_value ()
		&& *this->m_currentPlayerOwner == oldOwner);
	if (wasCurrent) {
	    this->m_currentPlayer.reset ();
	    this->m_currentPlayerOwner.reset ();
	    // Defer blocking D-Bus queries until after dbus_connection_dispatch() exits the filter callback.
	    this->m_pendingPlayerRefresh = true;
	}
    } else if (!this->m_currentPlayer.has_value ()) {
	this->m_pendingPlayerRefresh = true;
    }
}

void DBusMediaSource::handlePropertiesChanged (DBusMessage* message) {
    DBusMessageIter iter;
    if (!dbus_message_iter_init (message, &iter) || dbus_message_iter_get_arg_type (&iter) != DBUS_TYPE_STRING) {
	return;
    }

    const char* interface = nullptr;
    dbus_message_iter_get_basic (&iter, &interface);
    if (interface == nullptr || std::string (interface) != "org.mpris.MediaPlayer2.Player") {
	return;
    }

    if (!dbus_message_iter_next (&iter) || dbus_message_iter_get_arg_type (&iter) != DBUS_TYPE_ARRAY) {
	return;
    }

    const char* sender = dbus_message_get_sender (message);

    // First scan whether this signal announces Playing status or contains Metadata
    bool announcesPlaying = false;
    bool announcesPaused = false;
    bool hasMetadataEntry = false;
    {
	DBusMessageIter scan;
	dbus_message_iter_recurse (&iter, &scan);
	while (dbus_message_iter_get_arg_type (&scan) == DBUS_TYPE_DICT_ENTRY) {
	    DBusMessageIter entry;
	    dbus_message_iter_recurse (&scan, &entry);
	    if (dbus_message_iter_get_arg_type (&entry) == DBUS_TYPE_STRING) {
		const char* key = nullptr;
		dbus_message_iter_get_basic (&entry, &key);
		const std::string keyStr = key ? key : "";
		if (dbus_message_iter_next (&entry) && dbus_message_iter_get_arg_type (&entry) == DBUS_TYPE_VARIANT) {
		    DBusMessageIter value;
		    dbus_message_iter_recurse (&entry, &value);
		    if (keyStr == "Metadata") {
			hasMetadataEntry = true;
		    } else if (keyStr == "PlaybackStatus"
			       && dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_STRING) {
			const char* st = nullptr;
			dbus_message_iter_get_basic (&value, &st);
			if (st != nullptr) {
			    if (std::string (st) == "Playing") {
				announcesPlaying = true;
			    } else if (std::string (st) == "Paused") {
				announcesPaused = true;
			    }
			}
		    }
		}
	    }
	    dbus_message_iter_next (&scan);
	}
    }

    bool switchedPlayer = false;
    const bool isCurrent = this->matchesCurrentPlayer (sender);
    if (!isCurrent) {
	if (sender != nullptr
	    && (announcesPlaying || !this->m_currentPlayer.has_value ()
		|| (this->m_mediaInfo.playbackState != PlaybackState::Playing && (announcesPaused || hasMetadataEntry)))) {
	    this->m_currentPlayer = sender;
	    this->m_currentPlayerOwner = sender;
	    switchedPlayer = true;
	} else {
	    // Ignore signals from background players while another player is actively playing
	    return;
	}
    }

    DBusMessageIter changed;
    dbus_message_iter_recurse (&iter, &changed);

    while (dbus_message_iter_get_arg_type (&changed) == DBUS_TYPE_DICT_ENTRY) {
	DBusMessageIter entry;
	dbus_message_iter_recurse (&changed, &entry);

	if (dbus_message_iter_get_arg_type (&entry) != DBUS_TYPE_STRING) {
	    dbus_message_iter_next (&changed);
	    continue;
	}

	const char* key = nullptr;
	dbus_message_iter_get_basic (&entry, &key);
	const std::string keyStr = key ? key : "";

	if (!dbus_message_iter_next (&entry) || dbus_message_iter_get_arg_type (&entry) != DBUS_TYPE_VARIANT) {
	    dbus_message_iter_next (&changed);
	    continue;
	}

	DBusMessageIter value;
	dbus_message_iter_recurse (&entry, &value);

	if (keyStr == "Metadata") {
	    this->parseMetadata (value);
	} else if (keyStr == "PlaybackStatus") {
	    this->parsePlaybackStatus (value, sender);
	} else if (keyStr == "Position") {
	    this->parsePosition (value);
	}

	dbus_message_iter_next (&changed);
    }

    if (switchedPlayer && !hasMetadataEntry && this->m_currentPlayer.has_value ()) {
	this->m_pendingMetadataFetch = true;
    }
}

void DBusMediaSource::parseMetadata (DBusMessageIter& variant) {
    if (dbus_message_iter_get_arg_type (&variant) != DBUS_TYPE_ARRAY) {
	return;
    }

    DBusMessageIter dict;
    dbus_message_iter_recurse (&variant, &dict);

    std::string newTitle;
    std::string newArtist;
    std::string newAlbum;
    std::optional<std::string> newUrl;
    double newDuration = 0.0;

    while (dbus_message_iter_get_arg_type (&dict) == DBUS_TYPE_DICT_ENTRY) {
	DBusMessageIter entry;
	dbus_message_iter_recurse (&dict, &entry);

	if (dbus_message_iter_get_arg_type (&entry) != DBUS_TYPE_STRING) {
	    dbus_message_iter_next (&dict);
	    continue;
	}

	const char* key = nullptr;
	dbus_message_iter_get_basic (&entry, &key);
	const std::string keyStr = key ? key : "";

	if (!dbus_message_iter_next (&entry) || dbus_message_iter_get_arg_type (&entry) != DBUS_TYPE_VARIANT) {
	    dbus_message_iter_next (&dict);
	    continue;
	}

	DBusMessageIter value;
	dbus_message_iter_recurse (&entry, &value);

	if (keyStr == "xesam:title" && dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_STRING) {
	    const char* title = nullptr;
	    dbus_message_iter_get_basic (&value, &title);
	    newTitle = title ? title : "";
	} else if (keyStr == "xesam:artist") {
	    if (dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_ARRAY) {
		DBusMessageIter arr;
		dbus_message_iter_recurse (&value, &arr);
		while (dbus_message_iter_get_arg_type (&arr) == DBUS_TYPE_STRING) {
		    const char* artist = nullptr;
		    dbus_message_iter_get_basic (&arr, &artist);
		    if (artist != nullptr && artist[0] != '\0') {
			if (!newArtist.empty ()) {
			    newArtist += ", ";
			}
			newArtist += artist;
		    }
		    dbus_message_iter_next (&arr);
		}
	    } else if (dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_STRING) {
		const char* artist = nullptr;
		dbus_message_iter_get_basic (&value, &artist);
		newArtist = artist ? artist : "";
	    }
	} else if (keyStr == "xesam:album" && dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_STRING) {
	    const char* album = nullptr;
	    dbus_message_iter_get_basic (&value, &album);
	    newAlbum = album ? album : "";
	} else if (keyStr == "mpris:artUrl" && dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_STRING) {
	    const char* artUrl = nullptr;
	    dbus_message_iter_get_basic (&value, &artUrl);
	    if (artUrl != nullptr && artUrl[0] != '\0') {
		newUrl = artUrl;
	    }
	} else if (keyStr == "mpris:length") {
	    newDuration = extractMicrosecondsAsSeconds (value);
	}

	dbus_message_iter_next (&dict);
    }

    bool metadataUpdate = false;
    bool albumUpdate = false;

    if (this->m_mediaInfo.title != newTitle) {
	this->m_mediaInfo.title = std::move (newTitle);
	metadataUpdate = true;
    }
    if (this->m_mediaInfo.artist != newArtist) {
	this->m_mediaInfo.artist = std::move (newArtist);
	metadataUpdate = true;
    }
    if (this->m_mediaInfo.album != newAlbum) {
	this->m_mediaInfo.album = std::move (newAlbum);
	metadataUpdate = true;
    }
    if (std::abs (this->m_mediaInfo.duration - newDuration) > 1e-6) {
	this->m_mediaInfo.duration = newDuration;
	metadataUpdate = true;
    }
    if (this->m_mediaInfo.url != newUrl) {
	this->m_mediaInfo.url = std::move (newUrl);
	albumUpdate = true;
    }

    this->m_mediaInfo.available = !this->m_mediaInfo.title.empty () || !this->m_mediaInfo.artist.empty ()
	|| !this->m_mediaInfo.album.empty () || this->m_mediaInfo.url.has_value ()
	|| this->m_mediaInfo.playbackState != PlaybackState::Stopped;

    sLog.debug (
	"Player metadata received: title=", this->m_mediaInfo.title, ",artist=", this->m_mediaInfo.artist,
	",album=", this->m_mediaInfo.album, ",url=", this->m_mediaInfo.url.has_value () ? *this->m_mediaInfo.url : ""
    );

    // Fire album art listeners BEFORE metadata listeners so TextureCache loads
    // $mediaThumbnail before scripts observe the updated media state.
    if (albumUpdate) {
	this->fireAlbumArtListeners ();
    }

    if (metadataUpdate) {
	this->fireMetadataListeners ();
    }
}

void DBusMediaSource::parsePlaybackStatus (DBusMessageIter& variant, const char* sender) {
    if (dbus_message_iter_get_arg_type (&variant) != DBUS_TYPE_STRING) {
	return;
    }

    const char* status = nullptr;
    dbus_message_iter_get_basic (&variant, &status);
    const std::string statusStr = status ? status : "";
    PlaybackState newState = this->m_mediaInfo.playbackState;

    if (statusStr == "Playing") {
	if (sender != nullptr && sender[0] != '\0') {
	    this->m_currentPlayer = sender;
	    this->m_currentPlayerOwner = this->resolveNameOwner (sender);
	}

	newState = PlaybackState::Playing;
	this->m_mediaInfo.available = true;
    } else if (statusStr == "Paused") {
	if (!this->m_currentPlayer.has_value () && sender != nullptr && sender[0] != '\0') {
	    this->m_currentPlayer = sender;
	    this->m_currentPlayerOwner = this->resolveNameOwner (sender);
	}

	newState = PlaybackState::Paused;
	this->m_mediaInfo.available = true;
    } else {
	newState = PlaybackState::Stopped;
    }

    if (newState != this->m_mediaInfo.playbackState) {
	this->m_mediaInfo.playbackState = newState;
	this->fireMetadataListeners ();
    }
}

void DBusMediaSource::parsePosition (DBusMessageIter& variant) {
    const double positionSeconds = extractMicrosecondsAsSeconds (variant);

    if (std::abs (this->m_mediaInfo.position - positionSeconds) > 1e-6) {
	this->m_mediaInfo.position = positionSeconds;
	this->fireMetadataListeners ();
    }
}

void DBusMediaSource::update () {
    if (this->m_connection == nullptr) {
	return;
    }

    // Drain any dbus events; FALSE indicates the session bus disconnected.
    if (!dbus_connection_read_write (this->m_connection, 0)) {
	sLog.error ("DBus session connection closed; disabling media integration");
	this->disconnect ();
	this->m_currentPlayer.reset ();
	this->m_currentPlayerOwner.reset ();
	this->clearMediaState ();
	return;
    }

    while (dbus_connection_dispatch (this->m_connection) == DBUS_DISPATCH_DATA_REMAINS)
	;

    if (this->m_pendingPlayerRefresh) {
	this->m_pendingPlayerRefresh = false;
	this->detectPlayer ();
	if (this->m_currentPlayer.has_value ()) {
	    this->m_pendingMetadataFetch = true;
	} else {
	    this->clearMediaState ();
	}
    }

    if (this->m_pendingMetadataFetch) {
	this->m_pendingMetadataFetch = false;
	this->initialStatusFetch ();
    }

    this->MediaSource::update ();
}

DBusMessage* DBusMediaSource::dbusMessage (
    const char* bus_name, const char* path, const char* interface, const char* method, const char* iface,
    const char* prop, bool quiet, std::string* errorNameOut
) {
    if (this->m_connection == nullptr) {
	return nullptr;
    }

    DBusError err;
    dbus_error_init (&err);
    Data::Utils::ScopeGuard errGuard ([&err] { dbus_error_free (&err); });

    DBusMessage* msg = dbus_message_new_method_call (bus_name, path, interface, method);
    if (msg == nullptr) {
	return nullptr;
    }
    Data::Utils::ScopeGuard guard ([msg] { dbus_message_unref (msg); });

    if (iface != nullptr && prop != nullptr) {
	dbus_message_append_args (msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    }

    DBusMessage* reply = dbus_connection_send_with_reply_and_block (m_connection, msg, 100, &err);

    if (reply == nullptr) {
	if (errorNameOut != nullptr && err.name != nullptr) {
	    *errorNameOut = err.name;
	}
	if (!quiet) {
	    sLog.error ("DBus error: ", err.message ? err.message : "", " (", err.name ? err.name : "", ")");
	}
	return nullptr;
    }

    return reply;
}

void DBusMediaSource::detectPlayer () {
    if (this->m_connection == nullptr) {
	return;
    }

    DBusMessage* reply
	= this->dbusMessage ("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames", nullptr, nullptr, true);

    if (reply == nullptr) {
	return;
    }

    Data::Utils::ScopeGuard guard ([reply] { dbus_message_unref (reply); });
    std::vector<std::string> players;
    DBusMessageIter iter;
    dbus_message_iter_init (reply, &iter);

    if (dbus_message_iter_get_arg_type (&iter) != DBUS_TYPE_ARRAY) {
	return;
    }

    DBusMessageIter array;
    dbus_message_iter_recurse (&iter, &array);

    while (dbus_message_iter_get_arg_type (&array) != DBUS_TYPE_INVALID) {
	if (dbus_message_iter_get_arg_type (&array) == DBUS_TYPE_STRING) {
	    char* name = nullptr;
	    dbus_message_iter_get_basic (&array, &name);

	    if (name != nullptr) {
		std::string service = name;
		if (service.starts_with ("org.mpris.MediaPlayer2.")) {
		    players.push_back (service);
		}
	    }
	}

	dbus_message_iter_next (&array);
    }

    if (players.empty ()) {
	return;
    }

    // Prefer an actively Playing player, then fall back to Paused, then Stopped.
    std::optional<std::string> playingPlayer;
    std::optional<std::string> pausedPlayer;
    std::optional<std::string> stoppedPlayer;

    for (const auto& player : players) {
	const auto status = this->queryPlaybackStatus (player);
	if (!status.has_value ()) {
	    continue;
	}
	if (*status == "Playing") {
	    playingPlayer = player;
	    break;
	}
	if (*status == "Paused" && !pausedPlayer.has_value ()) {
	    pausedPlayer = player;
	} else if (!stoppedPlayer.has_value ()) {
	    stoppedPlayer = player;
	}
    }

    PlaybackState chosenState = PlaybackState::Stopped;
    std::optional<std::string> chosenPlayer;
    if (playingPlayer.has_value ()) {
	chosenPlayer = *playingPlayer;
	chosenState = PlaybackState::Playing;
    } else if (pausedPlayer.has_value ()) {
	chosenPlayer = *pausedPlayer;
	chosenState = PlaybackState::Paused;
    } else if (stoppedPlayer.has_value ()) {
	chosenPlayer = *stoppedPlayer;
	chosenState = PlaybackState::Stopped;
    }

    if (!chosenPlayer.has_value ()) {
	return;
    }

    this->m_currentPlayer = *chosenPlayer;
    this->m_currentPlayerOwner = this->resolveNameOwner (*chosenPlayer);
    const bool stateChanged = (this->m_mediaInfo.playbackState != chosenState);
    this->m_mediaInfo.playbackState = chosenState;
    if (chosenState != PlaybackState::Stopped) {
	this->m_mediaInfo.available = true;
    }
    if (stateChanged) {
	this->fireMetadataListeners ();
    }
}

void DBusMediaSource::initialStatusFetch () {
    if (this->m_connection == nullptr || !this->m_currentPlayer.has_value ()) {
	return;
    }

    DBusMessage* reply = this->dbusMessage (
	this->m_currentPlayer.value ().c_str (), "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get",
	"org.mpris.MediaPlayer2.Player", "Metadata", true
    );

    if (reply == nullptr) {
	return;
    }

    Data::Utils::ScopeGuard guard ([reply] { dbus_message_unref (reply); });
    DBusMessageIter outer;
    if (!dbus_message_iter_init (reply, &outer) || dbus_message_iter_get_arg_type (&outer) != DBUS_TYPE_VARIANT) {
	return;
    }

    DBusMessageIter variant;
    dbus_message_iter_recurse (&outer, &variant);

    this->parseMetadata (variant);
}

void DBusMediaSource::performUpdate () {
    if (this->m_connection == nullptr) {
	return;
    }

    // Only poll Position while actively playing (avoid unnecessary D-Bus roundtrips when paused/stopped).
    if (!this->m_currentPlayer.has_value () || this->m_mediaInfo.playbackState != PlaybackState::Playing) {
	return;
    }

    std::string errName;
    DBusMessage* reply = this->dbusMessage (
	this->m_currentPlayer.value ().c_str (), "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get",
	"org.mpris.MediaPlayer2.Player", "Position", true, &errName
    );

    if (reply == nullptr) {
	if (errName == "org.freedesktop.DBus.Error.ServiceUnknown"
	    || errName == "org.freedesktop.DBus.Error.NameHasNoOwner"
	    || errName == "org.freedesktop.DBus.Error.UnknownObject"
	    || errName == "org.freedesktop.DBus.Error.NoReply") {
	    this->m_currentPlayer.reset ();
	    this->m_currentPlayerOwner.reset ();
	    this->detectPlayer ();
	    if (this->m_currentPlayer.has_value ()) {
		this->initialStatusFetch ();
	    } else {
		this->clearMediaState ();
	    }
	}
	return;
    }

    Data::Utils::ScopeGuard guard ([reply] { dbus_message_unref (reply); });
    DBusMessageIter outer;
    if (!dbus_message_iter_init (reply, &outer) || dbus_message_iter_get_arg_type (&outer) != DBUS_TYPE_VARIANT) {
	return;
    }

    DBusMessageIter variant;
    dbus_message_iter_recurse (&outer, &variant);

    this->parsePosition (variant);
}
