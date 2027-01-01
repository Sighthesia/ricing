#pragma once

#include "apps.h"
#include "niri.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <string_view>

struct BarShoulderOcclusion {
    bool left = false;
    bool right = false;
    bool operator==(const BarShoulderOcclusion &) const = default;
};

namespace bar_shoulder {

inline std::string asciiLower(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char c : input) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        out.push_back(char(std::tolower(c)));
    }
    return out;
}

inline std::string stripDesktopSuffix(std::string s) {
    if (s.ends_with(".desktop"))
        s.resize(s.size() - 8);
    return s;
}

inline bool isKnownTerminalToken(std::string_view token) {
    static constexpr std::array<std::string_view, 43> kTokens = {
        "kitty",          "alacritty",    "foot",           "footclient",     "ghostty",
        "wezterm",        "rio",          "konsole",        "yakuake",        "contour",
        "blackbox",       "ptyxis",       "kgx",            "terminator",     "tilix",
        "xfce4-terminal", "gnome-terminal", "gnome-terminal-server", "lxterminal", "mate-terminal",
        "sakura",         "zutty",        "havoc",          "st",             "st-256color",
        "urxvt",          "rxvt",         "rxvt-unicode",   "cool-retro-term", "tilda",
        "guake",          "tabby",        "hyper",          "warp",           "warp-terminal",
        "xterm",          "uxterm",       "mlterm",         "qterminal",      "deepin-terminal",
        "terminology",    "extraterm",    "waveterm",
    };
    return std::ranges::find(kTokens, token) != kTokens.end();
}

// Identifies terminal emulators (such as kitty, foot, alacritty, ghostty, wezterm, etc.)
// whose translucent glass / edge-to-edge text surfaces should retract the bar's concave
// shoulders when maximized to edges, unlike ordinary apps that the shoulders frame over.
inline bool isTranslucentTerminalApp(std::string_view appId, const AppIndex *index = nullptr) {
    const std::string lower = asciiLower(appId);
    if (lower.empty())
        return false;
    if (isKnownTerminalToken(lower))
        return true;

    static constexpr std::array<std::string_view, 14> kFullIds = {
        "org.kovidgoyal.kitty",   "org.alacritty.alacritty",   "org.codeberg.dnkl.foot",
        "com.mitchellh.ghostty",  "org.wezfurlong.wezterm",    "com.raphamorim.rio",
        "org.kde.konsole",        "org.kde.yakuake",           "org.contourterminal.contour",
        "com.raggesilver.blackbox", "org.gnome.console",       "org.gnome.terminal",
        "org.gnome.ptyxis",       "dev.warp.warp",
    };
    if (std::ranges::find(kFullIds, lower) != kFullIds.end())
        return true;

    static constexpr std::array<std::string_view, 8> kPrefixes = {
        "kitty-", "kitty.", "alacritty-", "alacritty.", "foot-", "foot.", "ghostty-", "wezterm-",
    };
    for (std::string_view prefix : kPrefixes) {
        if (lower.starts_with(prefix))
            return true;
    }

    if (const auto dot = lower.rfind('.'); dot != std::string::npos && dot + 1 < lower.size()) {
        if (isKnownTerminalToken(std::string_view(lower).substr(dot + 1)))
            return true;
    }

    if (index) {
        for (const auto &app : index->apps) {
            if (!app.isTerminal)
                continue;
            const std::string id = stripDesktopSuffix(asciiLower(app.id));
            if (!id.empty() && id == lower)
                return true;
            if (!app.wmClass.empty() && asciiLower(app.wmClass) == lower)
                return true;
            if (const auto dot = id.rfind('.'); dot != std::string::npos && dot + 1 < id.size()) {
                if (std::string_view(id).substr(dot + 1) == lower)
                    return true;
            }
        }
    }
    return false;
}

// Determines which bar shoulders (left / right) are intersected by a translucent terminal
// window on the output's active workspace. Uses exact concave-wedge intersection against
// Niri's workspace-view geometry when available, with a focused-column full-working-area
// fallback when tile_pos_in_workspace_view is null.
inline BarShoulderOcclusion computeOcclusion(const Niri &niri, const AppIndex *index, std::string_view outputName,
                                             float screenW, float screenH, float barH, float radius, bool bottom) {
    BarShoulderOcclusion out{};
    if (!niri.connected || radius <= 0.f || screenW <= 0.f || screenH <= 0.f || barH <= 0.f)
        return out;

    const bool matchOutput =
        !outputName.empty() &&
        std::ranges::any_of(niri.workspaces, [&](const Niri::Workspace &ws) { return ws.output == outputName; });
    const Niri::Workspace *activeWs = nullptr;
    if (matchOutput) {
        for (const auto &ws : niri.workspaces) {
            if (ws.output == outputName && ws.active) {
                activeWs = &ws;
                break;
            }
        }
    } else {
        for (const auto &ws : niri.workspaces) {
            if (ws.focused) {
                activeWs = &ws;
                break;
            }
        }
        if (!activeWs) {
            for (const auto &ws : niri.workspaces) {
                if (ws.active) {
                    activeWs = &ws;
                    break;
                }
            }
        }
    }
    if (!activeWs)
        return out;

    // Identify the focused/active tiled column so off-screen columns without view positions
    // never falsely retract shoulders on the visible column.
    unsigned activeCol = ~0u;
    for (const auto &w : niri.windows) {
        if (w.workspace == activeWs->id && w.focused && !w.floating && w.position.first != ~0u) {
            activeCol = w.position.first;
            break;
        }
    }
    if (activeCol == ~0u && activeWs->activeWindow != 0) {
        for (const auto &w : niri.windows) {
            if (w.workspace == activeWs->id && w.id == activeWs->activeWindow && !w.floating &&
                w.position.first != ~0u) {
                activeCol = w.position.first;
                break;
            }
        }
    }

    const float r = std::clamp(radius, 0.f, std::min(barH, screenW * 0.5f));
    const float bandTop = bottom ? (screenH - barH - r) : barH;
    const float bandBottom = bottom ? (screenH - barH) : (barH + r);
    const float arcCenterY = bottom ? bandTop : bandBottom;
    const float workingHeight = std::max(1.f, screenH - barH);
    const float workingWidth = screenW;
    constexpr float tol = 1.5f;

    for (const auto &w : niri.windows) {
        if (w.workspace != activeWs->id)
            continue;
        if (w.tileWidth <= 0.0 || w.tileHeight <= 0.0)
            continue;
        if (!isTranslucentTerminalApp(w.appId, index))
            continue;

        if (w.hasViewPos) {
            const float wx0 = float(w.viewX);
            const float wy0 = float(w.viewY);
            const float wx1 = wx0 + float(w.tileWidth);
            const float wy1 = wy0 + float(w.tileHeight);

            if (!out.left && wx0 < r - tol && wx1 > tol && wy0 < bandBottom - tol && wy1 > bandTop + tol) {
                const float px = std::max(0.f, wx0);
                const float py = bottom ? std::min(bandBottom, wy1) : std::max(bandTop, wy0);
                if (std::hypotf(px - r, py - arcCenterY) > r - tol)
                    out.left = true;
            }
            if (!out.right && wx0 < screenW - tol && wx1 > screenW - r + tol && wy0 < bandBottom - tol &&
                wy1 > bandTop + tol) {
                const float px = std::min(screenW, wx1);
                const float py = bottom ? std::min(bandBottom, wy1) : std::max(bandTop, wy0);
                if (std::hypotf(px - (screenW - r), py - arcCenterY) > r - tol)
                    out.right = true;
            }
        } else if (!w.floating) {
            if (activeCol != ~0u && w.position.first != activeCol)
                continue;
            const double gap = std::max(0.0, (double(workingHeight) - w.tileHeight) * 0.5);
            const bool reachesBand = gap < double(r) - double(tol);
            const bool fullWidth = w.tileWidth >= double(workingWidth) - 3.0;
            if (reachesBand && fullWidth) {
                out.left = true;
                out.right = true;
            }
        }

        if (out.left && out.right)
            break;
    }
    return out;
}

} // namespace bar_shoulder
