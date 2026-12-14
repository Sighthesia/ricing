#include "config_snapshot.h"
#include "bar_state.h"
#include <filesystem>
#include <fstream>
#include <glib.h>

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
namespace {
// Use the registered entry path, not the resolved symlink or working directory.
fs::path stateDir() {
    if (const char *dir = g_getenv("AFLOAT_STATE_DIR"); dir && *dir)
        return dir;
    auto file = fs::path(g_get_user_config_dir()) / "quickshell/afloat/shell.qml";
    g_autofree auto id = g_compute_checksum_for_string(G_CHECKSUM_MD5, file.c_str(), -1);
    return fs::path(g_get_user_state_dir()) / "quickshell/by-shell" / id;
}

ConfigSnapshot::Document readDocument(const fs::path &file) {
    using Doc = ConfigSnapshot::Document;
    std::error_code error;
    if (!fs::exists(file, error) && !error)
        return {};
    if (fs::is_regular_file(file, error)) {
        std::ifstream stream(file);
        if (stream) {
            auto value = Json::parse(stream, nullptr, false);
            if (value.is_object() && !stream.bad())
                return {std::move(value), Doc::Loaded};
        }
    }
    fprintf(stderr, "config: cannot read %s as a JSON object\n", file.filename().c_str());
    return {Json::object(), Doc::Invalid};
}
} // namespace

const char *ConfigSnapshot::Document::status() const {
    return state == Missing ? "missing" : state == Loaded ? "loaded" : "invalid";
}

ConfigSnapshot ConfigSnapshot::read() {
    const auto dir = stateDir();
    return {readDocument(dir / "settings.json"), readDocument(dir / "layout.json"), readDocument(dir / "launcher.json")};
}

bool ConfigSnapshot::readRail() {
    ConfigSnapshot snapshot;
    snapshot.launcher = readDocument(stateDir() / "launcher.json");
    return snapshot.railExpanded();
}

bool ConfigSnapshot::railExpanded() const {
    auto rail = launcher.data.find("railExpanded");
    return rail == launcher.data.end() || !rail->is_boolean() || rail->get<bool>();
}

bool ConfigSnapshot::valid() const {
    return settings.state != Document::Invalid && layout.state != Document::Invalid && launcher.state != Document::Invalid;
}

// No raw settings, user-defined keys, paths or application identifiers in logs.
int ConfigSnapshot::inspect() const {
    const auto bar = BarSettings::project(*this);
    Json domains = Json::array();
    for (const char *key : {"bar", "appearance", "notifications", "controls", "power", "media", "tray", "ui",
                            "widgetSettings", "widgetInstanceSettings"})
        if (settings.data.contains(key))
            domains.push_back(key);
    Json result = {{"schema", 1}, {"settings", settings.status()}, {"layout", layout.status()},
                   {"launcher", launcher.status()}, {"domains", domains},
                   {"extraSettingsKeys", settings.data.size() - domains.size()},
                   {"railExpanded", railExpanded()}, {"height", bar.height},
                   {"edge", bar.bottom ? "bottom" : "top"}, {"margin", bar.margin},
                   {"sections", bar.sections}, {"unsupported", bar.unsupported}, {"layoutValid", bar.layoutValid}};
    puts(result.dump().c_str());
    return valid() && bar.layoutValid && !bar.unsupported ? 0 : 1;
}
