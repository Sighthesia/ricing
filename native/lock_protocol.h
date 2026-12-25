#pragma once

#include "palette.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>

namespace lockproto {

inline std::string socketPath() {
    const char *dir = std::getenv("XDG_RUNTIME_DIR");
    if (!dir || *dir != '/')
        throw std::runtime_error("Need an absolute XDG_RUNTIME_DIR");
    return std::string(dir) + "/afloat-native-lock.sock";
}

inline sockaddr_un endpoint() {
    const auto path = socketPath();
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path))
        throw std::runtime_error("Lock socket path too long");
    std::strcpy(addr.sun_path, path.c_str());
    return addr;
}

inline std::string encodePalette(const NativePalette &p) {
    if (!p.valid)
        return {};
    std::string out;
    out.reserve(2 + 18 * 8);
    out.push_back(p.light ? '1' : '0');
    out.push_back(p.adapt ? '1' : '0');
    auto putColor = [&](const Color &c) {
        auto byte = [](float v) -> unsigned {
            return unsigned(std::clamp(int(std::lround(v * 255.f)), 0, 255));
        };
        char buf[9];
        std::snprintf(buf, sizeof(buf), "%02x%02x%02x%02x", byte(c.r), byte(c.g), byte(c.b), byte(c.a));
        out.append(buf, 8);
    };
    const std::array<const Color *, 18> fields = {
        &p.primary,
        &p.onPrimary,
        &p.secondary,
        &p.onSecondary,
        &p.tertiary,
        &p.onTertiary,
        &p.error,
        &p.onError,
        &p.surface,
        &p.onSurface,
        &p.surfaceVariant,
        &p.onSurfaceVariant,
        &p.primaryContainer,
        &p.surfaceContainerLow,
        &p.surfaceContainerHigh,
        &p.surfaceContainerHighest,
        &p.outline,
        &p.shadow,
    };
    for (const Color *c : fields)
        putColor(*c);
    return out;
}

} // namespace lockproto
