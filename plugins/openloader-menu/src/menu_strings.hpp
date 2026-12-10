/* SPDX-License-Identifier: LGPL-3.0-or-later */
// The menu's localization keys and their English text, registered for every locale at load.
#pragma once

namespace openloader::menu {

inline constexpr const char* kStrOfflinePlay = "openloader-menu.offline_play";
inline constexpr const char* kStrDirectJoin = "openloader-menu.direct_join";
inline constexpr const char* kStrSettings = "openloader-menu.settings";
inline constexpr const char* kStrExit = "openloader-menu.exit";
inline constexpr const char* kStrJoin = "openloader-menu.join";
inline constexpr const char* kStrCancel = "openloader-menu.cancel";
inline constexpr const char* kStrAddressHint = "openloader-menu.address_hint";
inline constexpr const char* kStrSettingsTitle = "openloader-menu.settings_title";
inline constexpr const char* kStrStatusIdle = "openloader-menu.status.idle";
inline constexpr const char* kStrStatusConnecting = "openloader-menu.status.connecting";
inline constexpr const char* kStrStatusHandshake = "openloader-menu.status.handshake";
inline constexpr const char* kStrStatusEntering = "openloader-menu.status.entering";
inline constexpr const char* kStrStatusRefused = "openloader-menu.status.refused";
inline constexpr const char* kStrStatusFailed = "openloader-menu.status.failed";
inline constexpr const char* kStrStatusClosed = "openloader-menu.status.closed";
inline constexpr const char* kStrStatusBusy = "openloader-menu.status.busy";
inline constexpr const char* kStrStatusUnsupported = "openloader-menu.status.unsupported";
inline constexpr const char* kStrErrEmpty = "openloader-menu.error.empty";
inline constexpr const char* kStrErrTooLong = "openloader-menu.error.too_long";
inline constexpr const char* kStrErrNotAddress = "openloader-menu.error.not_address";
inline constexpr const char* kStrErrBadHost = "openloader-menu.error.bad_host";
inline constexpr const char* kStrErrMissingPort = "openloader-menu.error.missing_port";
inline constexpr const char* kStrErrBadPort = "openloader-menu.error.bad_port";
inline constexpr const char* kStrErrIpv6Brackets = "openloader-menu.error.ipv6_brackets";

struct MenuString {
    const char* key;
    const char* english;
};

inline constexpr MenuString kMenuStrings[] = {
    {kStrOfflinePlay, "Offline Play"},
    {kStrDirectJoin, "Direct TCP/IP"},
    {kStrSettings, "Settings & Plugins"},
    {kStrExit, "Exit"},
    {kStrJoin, "Join"},
    {kStrCancel, "Cancel"},
    {kStrAddressHint, "host:port"},
    {kStrSettingsTitle, "OpenLoader Menu"},
    {kStrStatusIdle, ""},
    {kStrStatusConnecting, "Connecting..."},
    {kStrStatusHandshake, "Checking the server's environment..."},
    {kStrStatusEntering, "Entering the game..."},
    {kStrStatusRefused, "The server refused this client's environment."},
    {kStrStatusFailed, "Could not join the server."},
    {kStrStatusClosed, "Left the game."},
    {kStrStatusBusy, "A join is already in progress."},
    {kStrStatusUnsupported, "Direct TCP/IP is not available in this session."},
    {kStrErrEmpty, "Enter the server as host:port."},
    {kStrErrTooLong, "The address is too long."},
    {kStrErrNotAddress, "Enter only host:port, without a scheme or path."},
    {kStrErrBadHost, "The host is not a valid name or IP address."},
    {kStrErrMissingPort, "Add the port, as host:port."},
    {kStrErrBadPort, "The port must be a number from 1 to 65535."},
    {kStrErrIpv6Brackets, "Write an IPv6 address in brackets: [address]:port."},
};

[[nodiscard]] constexpr const char* EnglishText(const char* key) noexcept {
    for (const MenuString& s : kMenuStrings) {
        const char* a = s.key;
        const char* b = key;
        while (*a != '\0' && *a == *b) {
            ++a;
            ++b;
        }
        if (*a == *b) return s.english;
    }
    return key;
}

} // namespace openloader::menu
