#pragma once
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/un.h>
#include <sys/socket.h>

namespace ipc {
inline constexpr size_t maxPacket = 1024;
inline constexpr size_t maxArgument = 64;
inline constexpr size_t maxLegacyPacket = 256;

inline sockaddr_un endpoint() {
    const char *dir = std::getenv("XDG_RUNTIME_DIR");
    if (!dir || *dir != '/')
        throw std::runtime_error("Need an absolute runtime directory");
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    auto path = std::string(dir) + "/afloat-native.sock";
    if (path.size() >= sizeof(address.sun_path))
        throw std::runtime_error("IPC path too long");
    std::strcpy(address.sun_path, path.c_str());
    return address;
}

struct Route {
    std::string_view target;
    std::string_view method;
    bool takesArgument = false;
    bool launch = false;
    bool optionalArgument = false;
};

// The original eight launcher/island routes come first so the capabilities
// tokens stay stable. Newer standalone control routes are appended.
inline constexpr std::array<Route, 51> routes = {{
    {"launcher", "toggle", false, true},
    {"launcher", "openClipboard", false, true},
    {"launcher", "openShortcuts", false, true},
    {"island", "toggle", false, true},
    {"island", "open", false, true},
    {"island", "close", false, true},
    {"island", "openClipboard", false, true},
    {"island", "openShortcuts", false, true},
    {"MediaService", "playPause", false, false},
    {"MediaService", "previous", false, false},
    {"MediaService", "next", false, false},
    {"MediaService", "debugState", false, false},
    {"VolumeService", "setSinkVolume", true, false},
    {"VolumeService", "stepVolumeUp", false, false},
    {"VolumeService", "stepVolumeDown", false, false},
    {"VolumeService", "toggleSinkMute", false, false},
    {"VolumeService", "toggleSourceMute", false, false},
    {"BrightnessService", "setBrightness", true, false},
    {"BrightnessService", "stepBrightnessUp", false, false},
    {"BrightnessService", "stepBrightnessDown", false, false},
    {"debugFullscreenBar", "state", false, false},
    {"settings", "toggle", false, false},
    {"settings", "setReducedMotion", true, false},
    {"settings", "reducedMotion", false, false},
    {"native", "preferences", false, false},
    {"lock", "lock", false, false},
    {"lock", "unlock", false, false},
    {"lock", "isLocked", false, false},
    {"wallpaper", "toggle", false, false},
    {"wallpaper", "open", false, false},
    {"wallpaper", "next", false, false},
    {"wallpaper", "prev", false, false},
    {"wallpaper", "random", false, false},
    {"wallpaper", "current", false, false},
    {"system", "toggle", false, false},
    {"system", "open", false, false},
    {"screenshot", "region", false, false},
    {"screenshot", "fullscreen", false, false},
    {"screenshot", "all", false, false},
    {"screenshot", "window", false, false},
    {"screenshot", "ocr", false, false},
    {"screenshot", "ocrFullscreen", false, false},
    {"screenshot", "color", false, false},
    {"screenshot", "cancel", false, false},
    {"screenshot", "status", false, false},
    {"osd", "show", true, false},
    {"osd", "hide", false, false},
    {"switcher", "next", false, false, true},
    {"switcher", "prev", false, false, true},
    {"switcher", "toggle", false, false, true},
    {"clock", "rollover", true, false},
}};

struct Request {
    std::string_view version;
    std::string_view target;
    std::string_view method;
    std::string_view argument;
    const Route *route = nullptr;
};

inline const Route *findRoute(std::string_view target, std::string_view method) {
    for (const auto &route : routes)
        if (route.target == target && route.method == method)
            return &route;
    return nullptr;
}

inline bool validToken(std::string_view token, size_t limit) {
    if (token.empty() || token.size() > limit)
        return false;
    return std::all_of(token.begin(), token.end(), [](unsigned char c) { return c > 0x20 && c != 0x7f; });
}

// v1 <request-id> <target> <method>
// v2 <request-id> <target> <method> [argument]
// Echo the version and numeric id only; invoke() returns "ok", "ok <text>"
// or "error <code>".
template <class Invoke>
inline std::string reply(std::string_view packet, bool managed, bool bar, Invoke &&invoke) {
    if (packet.size() > maxPacket)
        return {};
    const auto versionEnd = packet.find(' ');
    if (versionEnd == std::string_view::npos)
        return {};
    const auto version = packet.substr(0, versionEnd);
    packet.remove_prefix(versionEnd + 1);
    const auto idEnd = packet.find(' ');
    if (idEnd == std::string_view::npos || idEnd == 0 || idEnd > 20 ||
        packet.find_first_not_of("0123456789") != idEnd)
        return {};
    const bool compatible = version == "v1" || version == "v2";
    const std::string prefix =
        (compatible ? std::string(version) : std::string("v1")) + " " + std::string(packet.substr(0, idEnd)) + " ";
    if (!compatible)
        return prefix + "error version";
    packet.remove_prefix(idEnd + 1);

    std::array<std::string_view, 3> tokens{};
    size_t count = 0;
    size_t start = 0;
    while (start <= packet.size()) {
        const auto space = packet.find(' ', start);
        const auto token =
            packet.substr(start, space == std::string_view::npos ? packet.size() - start : space - start);
        if (token.empty() || count == tokens.size())
            return prefix + "error unsupported";
        tokens[count++] = token;
        if (space == std::string_view::npos)
            break;
        start = space + 1;
    }
    if (count < 2)
        return prefix + "error unsupported";

    Request request{version, tokens[0], tokens[1], count > 2 ? tokens[2] : std::string_view{}, nullptr};
    const bool hasArgument = count > 2;
    if (request.target == "native" && (request.method == "status" || request.method == "capabilities")) {
        if (hasArgument)
            return prefix + "error unsupported";
        if (request.method == "status")
            return prefix + (bar ? "ok desktop" : "ok launcher");
        std::string result = "ok v1 native.status native.capabilities";
        if (!managed)
            for (const auto &route : routes) {
                result += ' ';
                result += route.target;
                result += '.';
                result += route.method;
            }
        return prefix + result;
    }

    request.route = findRoute(request.target, request.method);
    if (!request.route)
        return prefix + "error unsupported";
    // The parent still arbitrates classic mode, overlays, devices and lock state.
    if (managed)
        return prefix + "error managed-by-quick";
    if (version == "v1" && hasArgument)
        return prefix + "error unsupported";
    if (request.route->takesArgument) {
        if (version == "v1" || !hasArgument)
            return prefix + "error invalid-argument";
    } else if (request.route->optionalArgument) {
        if (version == "v2" && !hasArgument)
            return prefix + "error invalid-argument";
    } else {
        if (hasArgument)
            return prefix + "error invalid-argument";
    }
    if (hasArgument && !validToken(request.argument, maxArgument))
        return prefix + "error invalid-argument";

    const auto payload = invoke(request);
    return prefix + (payload.empty() ? std::string("error unavailable") : payload);
}
} // namespace ipc
