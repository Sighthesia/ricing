#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>

namespace resources {
namespace fs = std::filesystem;

// Resolve the running image once. A release selector may move while this
// process is alive, but its icons and shortcuts must stay on this revision.
inline const fs::path &root() {
    static const auto dir = fs::read_symlink("/proc/self/exe").parent_path();
    return dir;
}

inline const std::string &icons() {
    static const auto path = (root() / "modules/lazerbar/icons").string();
    return path;
}

inline const std::string &barIcons() {
    static const auto path = (root() / "modules/bar/icons").string();
    return path;
}

inline const std::string &assets() {
    static const auto path = (root() / "noctalia-assets").string();
    return path;
}

inline const std::string &shortcutsHelper() {
    static const auto path = (root() / "scripts/niri_config_dump.py").string();
    return path;
}

inline const std::string &themingScript() {
    static const auto path = (root() / "scripts/theming/template-processor.py").string();
    return path;
}

inline const std::string &lyricsBridge() {
    static const auto path = (root() / "scripts/netease_web_lyrics_bridge.py").string();
    return path;
}

inline void requireBundle() {
    for (const auto &file : {icons() + "/apps.svg", icons() + "/launcher.svg",
                             assets() + "/fonts/noctalia-tabler.ttf", assets() + "/fonts/tabler.json",
                             shortcutsHelper(), themingScript(),
                             (root() / "scripts/theming/apply_app_themes.py").string(),
                             (root() / "scripts/theming/lib/__init__.py").string()}) {
        if (!fs::is_regular_file(file))
            throw std::runtime_error("incomplete native release: missing " + file);
    }
}
} // namespace resources
