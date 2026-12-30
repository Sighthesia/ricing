#include "config_snapshot.h"
#include "bar_state.h"
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <fcntl.h>

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
// Use the registered entry path, not the resolved symlink or working directory.
fs::path ConfigSnapshot::directory() {
    if (const char *dir = g_getenv("AFLOAT_STATE_DIR"); dir && *dir)
        return dir;
    auto file = fs::path(g_get_user_config_dir()) / "quickshell/afloat/shell.qml";
    g_autofree auto id = g_compute_checksum_for_string(G_CHECKSUM_MD5, file.c_str(), -1);
    return fs::path(g_get_user_state_dir()) / "quickshell/by-shell" / id;
}

namespace {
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
    const auto dir = ConfigSnapshot::directory();
    return {readDocument(dir / "settings.json"), readDocument(dir / "layout.json"), readDocument(dir / "launcher.json")};
}

// Offline transfer only. Copy the original bytes, not the lossy bar
// projection or even a re-encoded JSON number. Publish only a complete set.
int ConfigSnapshot::stage(const char *destination) {
    const auto source = ConfigSnapshot::directory();
    const auto target = fs::absolute(destination);
    if (fs::exists(target) || fs::is_symlink(target))
        throw std::runtime_error("configuration destination already exists");
    auto pattern = (target.parent_path() / ".afloat-config-XXXXXX").string();
    if (!mkdtemp(pattern.data()))
        throw std::runtime_error("cannot create private configuration stage");
    const fs::path temp(pattern);
    try {
        unsigned copied = 0;
        for (const char *name : {"settings.json", "layout.json", "launcher.json"}) {
            const auto file = source / name;
            if (!fs::exists(file))
                continue;
            if (!fs::is_regular_file(file))
                throw std::runtime_error("expected regular configuration files");
            fs::copy_file(file, temp / name);
            fs::permissions(temp / name, fs::perms::owner_read | fs::perms::owner_write);
            if (readDocument(temp / name).state != Document::Loaded)
                throw std::runtime_error("invalid configuration; no snapshot published");
            ++copied;
        }
        if (!copied)
            throw std::runtime_error("no configuration files to stage");
        if (renameat2(AT_FDCWD, temp.c_str(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE) != 0)
            throw std::runtime_error("cannot publish configuration without replacement");
        printf("staged %u configuration files\n", copied);
    } catch (...) {
        std::error_code ignored;
        fs::remove_all(temp, ignored);
        throw;
    }
    return 0;
}

bool ConfigSnapshot::readRail() {
    ConfigSnapshot snapshot;
    snapshot.launcher = readDocument(ConfigSnapshot::directory() / "launcher.json");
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
                            "screenshot", "widgetSettings", "widgetInstanceSettings"})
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
