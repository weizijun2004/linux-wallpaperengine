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

    if (!dbus_message_is_signal (message, "org.freedesktop.DBus.Properties", "PropertiesChanged")) {
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DBusMessageIter iter;
    if (!dbus_message_iter_init (message, &iter) || dbus_message_iter_get_arg_type (&iter) != DBUS_TYPE_STRING) {
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    const char* interface = nullptr;
    dbus_message_iter_get_basic (&iter, &interface);

    std::string iface = interface ?: "";

    if (iface != "org.mpris.MediaPlayer2.Player") {
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    if (!dbus_message_iter_next (&iter) || dbus_message_iter_get_arg_type (&iter) != DBUS_TYPE_ARRAY) {
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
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

	std::string keyStr = key ?: "";

	if (!dbus_message_iter_next (&entry) || dbus_message_iter_get_arg_type (&entry) != DBUS_TYPE_VARIANT) {
	    dbus_message_iter_next (&changed);
	    continue;
	}

	DBusMessageIter value;
	dbus_message_iter_recurse (&entry, &value);

	if (keyStr == "Metadata") {
	    mediaSource->parseMetadata (value);
	} else if (keyStr == "PlaybackStatus") {
	    mediaSource->parsePlaybackStatus (value, dbus_message_get_sender (message));
	} else if (keyStr == "Position") {
	    mediaSource->parsePosition (value);
	}

	dbus_message_iter_next (&changed);
    }

    return DBUS_HANDLER_RESULT_HANDLED;
}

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

    dbus_connection_add_filter (this->m_connection, dbus_message_filter, this, nullptr);

    dbus_bus_add_match (
	this->m_connection, "type='signal',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'",
	nullptr
    );

    dbus_connection_flush (this->m_connection);

    this->detectPlayer ();
    this->initialStatusFetch ();
}

DBusMediaSource::~DBusMediaSource () {
    if (this->m_connection != nullptr) {
	dbus_connection_remove_filter (this->m_connection, dbus_message_filter, this);
	dbus_connection_unref (this->m_connection);
	this->m_connection = nullptr;
    }
}

void DBusMediaSource::parseMetadata (DBusMessageIter& variant) {
    if (dbus_message_iter_get_arg_type (&variant) != DBUS_TYPE_ARRAY) {
	return;
    }

    DBusMessageIter dict;
    dbus_message_iter_recurse (&variant, &dict);

    bool metadataUpdate = false;
    bool albumUpdate = false;

    while (dbus_message_iter_get_arg_type (&dict) == DBUS_TYPE_DICT_ENTRY) {
	DBusMessageIter entry;
	dbus_message_iter_recurse (&dict, &entry);

	if (dbus_message_iter_get_arg_type (&entry) != DBUS_TYPE_STRING) {
	    dbus_message_iter_next (&dict);
	    continue;
	}

	const char* key = nullptr;
	dbus_message_iter_get_basic (&entry, &key);

	std::string keyStr = key ?: "";

	if (!dbus_message_iter_next (&entry) || dbus_message_iter_get_arg_type (&entry) != DBUS_TYPE_VARIANT) {
	    dbus_message_iter_next (&dict);
	    continue;
	}

	DBusMessageIter value;
	dbus_message_iter_recurse (&entry, &value);

	if (keyStr == "xesam:title" && dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_STRING) {
	    const char* title = nullptr;
	    dbus_message_iter_get_basic (&value, &title);

	    std::string titleStr = title ?: "";

	    if (this->m_mediaInfo.title != titleStr) {
		this->m_mediaInfo.title = titleStr;
		metadataUpdate = true;
	    }
	} else if (keyStr == "xesam:artist" && dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_ARRAY) {
	    DBusMessageIter arr;
	    dbus_message_iter_recurse (&value, &arr);

	    if (dbus_message_iter_get_arg_type (&arr) == DBUS_TYPE_STRING) {
		const char* artist = nullptr;
		dbus_message_iter_get_basic (&arr, &artist);

		std::string artistStr = artist ?: "";

		if (this->m_mediaInfo.artist != artistStr) {
		    this->m_mediaInfo.artist = artistStr;
		    metadataUpdate = true;
		}
	    }
	} else if (keyStr == "xesam:album" && dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_STRING) {
	    const char* album = nullptr;
	    dbus_message_iter_get_basic (&value, &album);

	    std::string albumStr = album ?: "";

	    if (this->m_mediaInfo.album != albumStr) {
		this->m_mediaInfo.album = albumStr;
		metadataUpdate = true;
		albumUpdate = true;
	    }
	} else if (keyStr == "mpris:artUrl" && dbus_message_iter_get_arg_type (&value) == DBUS_TYPE_STRING) {
	    const char* artUrl = nullptr;
	    dbus_message_iter_get_basic (&value, &artUrl);

	    std::string artUrlStr = artUrl ?: "";

	    if (artUrlStr.empty () && this->m_mediaInfo.url.has_value ()) {
		this->m_mediaInfo.url.reset ();
		albumUpdate = true;
	    } else if (!artUrlStr.empty () && (!this->m_mediaInfo.url.has_value () || artUrlStr != *this->m_mediaInfo.url)) {
		this->m_mediaInfo.url = artUrlStr;
		albumUpdate = true;
	    }
	} else if (keyStr == "mpris:length") {
	    const double lengthSeconds = extractMicrosecondsAsSeconds (value);

	    if (std::abs (this->m_mediaInfo.duration - lengthSeconds) > 1e-6) {
		this->m_mediaInfo.duration = lengthSeconds;
		metadataUpdate = true;
	    }
	}

	dbus_message_iter_next (&dict);
    }

    this->m_mediaInfo.available = true;

    sLog.debug (
	"Player metadata received: title=", this->m_mediaInfo.title, ",artist=", this->m_mediaInfo.artist,
	",album=", this->m_mediaInfo.album, ",url=", this->m_mediaInfo.url.has_value () ? *this->m_mediaInfo.url : ""
    );

    if (metadataUpdate) {
	this->fireMetadataListeners ();
    }

    if (albumUpdate) {
	this->fireAlbumArtListeners ();
    }
}

void DBusMediaSource::parsePlaybackStatus (DBusMessageIter& variant, const char* sender) {
    if (dbus_message_iter_get_arg_type (&variant) != DBUS_TYPE_STRING) {
	return;
    }

    const char* status = nullptr;
    dbus_message_iter_get_basic (&variant, &status);
    std::string statusStr = status ?: "";
    PlaybackState newState = this->m_mediaInfo.playbackState;

    if (statusStr == "Playing") {
	if (sender != nullptr) {
	    this->m_currentPlayer = sender;
	}

	newState = PlaybackState::Playing;
	this->m_mediaInfo.available = true;
    } else if (statusStr == "Paused") {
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

    this->MediaSource::update ();

    // drain any dbus events
    dbus_connection_read_write (this->m_connection, 0);

    while (dbus_connection_dispatch (this->m_connection) == DBUS_DISPATCH_DATA_REMAINS)
	;
}

DBusMessage* DBusMediaSource::dbusMessage (
    const char* bus_name, const char* path, const char* interface, const char* method, const char* iface,
    const char* prop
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
	sLog.error ("DBus error: ", err.message ? err.message : "", " (", err.name ? err.name : "", ")");
	return nullptr;
    }

    return reply;
}

void DBusMediaSource::detectPlayer () {
    if (this->m_connection == nullptr) {
	return;
    }

    DBusMessage* reply
	= this->dbusMessage ("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames");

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

    for (const auto& player : players) {
	// also get playback status
	DBusMessage* statusReply = this->dbusMessage (
	    player.c_str (), "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get",
	    "org.mpris.MediaPlayer2.Player", "PlaybackStatus"
	);

	if (statusReply == nullptr) {
	    continue;
	}

	Data::Utils::ScopeGuard guard2 ([statusReply] { dbus_message_unref (statusReply); });

	DBusMessageIter outer;
	if (!dbus_message_iter_init (statusReply, &outer)
	    || dbus_message_iter_get_arg_type (&outer) != DBUS_TYPE_VARIANT) {
	    continue;
	}
	DBusMessageIter variant;
	dbus_message_iter_recurse (&outer, &variant);

	this->parsePlaybackStatus (variant, player.c_str ());

	if (this->m_currentPlayer.has_value ()) {
	    break;
	}
    }
}

void DBusMediaSource::initialStatusFetch () {
    if (this->m_connection == nullptr || !this->m_currentPlayer.has_value ()) {
	return;
    }

    DBusMessage* reply = this->dbusMessage (
	this->m_currentPlayer.value ().c_str (), "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get",
	"org.mpris.MediaPlayer2.Player", "Metadata"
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

    // nothing to do if no player is detected
    if (!this->m_currentPlayer.has_value ()) {
	return;
    }

    DBusMessage* reply = this->dbusMessage (
	this->m_currentPlayer.value ().c_str (), "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get",
	"org.mpris.MediaPlayer2.Player", "Position"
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

    this->parsePosition (variant);
}
