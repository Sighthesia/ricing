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

// One connected client socket per request. Unknown methods (including methods
// with arguments) are rejected rather than silently losing their arguments.
inline constexpr std::array<std::string_view, 8> routes = {
    "launcher toggle", "launcher openClipboard", "launcher openShortcuts",
    "island toggle", "island open", "island close", "island openClipboard", "island openShortcuts"
};

inline std::string dispatch(std::string_view method, bool managed, bool bar, auto &&launch) {
    if (method == "native status")
        return bar ? "ok desktop" : "ok launcher";
    if (method == "native capabilities") {
        std::string result = "ok v1 native.status native.capabilities";
        if (!managed)
            for (auto route : routes) {
                result += ' ';
                result += route.substr(0, route.find(' '));
                result += '.';
                result += route.substr(route.find(' ') + 1);
            }
        return result;
    }
    if (std::ranges::find(routes, method) == routes.end())
        return "error unsupported";
    // The parent still arbitrates classic mode, overlays and lock state.
    if (managed)
        return "error managed-by-quick";
    launch(method.substr(method.find(' ') + 1));
    return "ok";
}

// v1 <request-id> <target> <method>. Echo the id, never arbitrary payload.
inline std::string reply(std::string_view packet, bool managed, bool bar, auto &&launch) {
    const auto version = packet.find(' ');
    if (version == std::string_view::npos)
        return {};
    const bool compatible = packet.substr(0, version) == "v1";
    packet.remove_prefix(version + 1);
    const auto end = packet.find(' ');
    if (!end || end == std::string_view::npos || end > 20 || packet.find_first_not_of("0123456789") != end)
        return {};
    std::string prefix = "v1 " + std::string(packet.substr(0, end + 1));
    if (!compatible)
        return prefix + "error version";
    return prefix + dispatch(packet.substr(end + 1), managed, bar, launch);
}
} // namespace ipc
