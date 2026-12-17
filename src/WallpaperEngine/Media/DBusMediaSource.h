#pragma once

#include "MediaSource.h"
#include <dbus/dbus.h>

namespace WallpaperEngine::Media {
class DBusMediaSource : public MediaSource {
public:
    explicit DBusMediaSource (std::chrono::milliseconds updateInterval);
    ~DBusMediaSource () override;

    void parseMetadata (DBusMessageIter& variant);
    void parsePlaybackStatus (DBusMessageIter& variant, const char* sender);
    void parsePosition (DBusMessageIter& variant);
    void handlePropertiesChanged (DBusMessage* message);
    void handleNameOwnerChanged (DBusMessage* message);

    void update () override;

protected:
    void performUpdate () override;
    void initialStatusFetch ();
    void detectPlayer ();
    void clearMediaState ();
    void disconnect ();
    std::optional<std::string> resolveNameOwner (const std::string& busName);
    std::optional<std::string> queryPlaybackStatus (const std::string& player);
    bool matchesCurrentPlayer (const char* sender) const;

    DBusMessage* dbusMessage (
	const char* bus_name, const char* path, const char* interface, const char* method, const char* iface = nullptr,
	const char* prop = nullptr, bool quiet = false, std::string* errorNameOut = nullptr
    );

    std::optional<std::string> m_currentPlayer = std::nullopt;
    std::optional<std::string> m_currentPlayerOwner = std::nullopt;
    bool m_pendingPlayerRefresh = false;
    bool m_pendingMetadataFetch = false;

    DBusConnection* m_connection;
};
}