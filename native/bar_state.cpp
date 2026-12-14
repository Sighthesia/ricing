#include "bar_state.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <nlohmann/json.hpp>
using namespace std;
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {
fs::path stateDir() {
    if (auto override = g_getenv("AFLOAT_STATE_DIR"))
        return override;
    auto file = fs::path(g_get_user_config_dir()) / "quickshell/afloat/shell.qml";
    g_autofree auto id = g_compute_checksum_for_string(G_CHECKSUM_MD5, file.c_str(), -1);
    return fs::path(g_get_user_state_dir()) / "quickshell/by-shell" / id;
}

Json loadFile(const fs::path &path) {
    ifstream f(path);
    if (!f)
        return Json::object();
    auto obj = Json::parse(f, nullptr, false);
    if (obj.is_object())
        return obj;
    fprintf(stderr, "bar: invalid %s, using defaults\n", path.filename().c_str());
    return Json::object();
}

template <class T> T value(const Json &obj, const char *key, T fallback) {
    try {
        return obj.value(key, fallback);
    } catch (const Json::exception &) {
        return fallback;
    }
}

template <class T = string> T field(const fs::path &path, T fallback = {}) {
    T result;
    ifstream f(path);
    return f >> result ? result : fallback;
}

vector<fs::path> devices(const char *category) {
    vector<fs::path> result;
    error_code ec;
    for (fs::directory_iterator it(fs::path("/sys/class") / category, ec), end; !ec && it != end; it.increment(ec))
        result.push_back(it->path());
    ranges::sort(result);
    return result;
}

struct Load {
    long long total = 0, idle = 0;
    void sample(Status &s) {
        string key;
        long long user, nice, system, wait, irq, softirq, steal, rest;
        if (ifstream("/proc/stat") >> key >> user >> nice >> system >> rest >> wait >> irq >> softirq >> steal) {
            auto sum = user + nice + system + rest + wait + irq + softirq + steal;
            if (total && sum > total)
                s.cpu = clamp<int>(100 - 100 * (rest + wait - idle) / (sum - total), 0, 100);
            total = sum;
            idle = rest + wait;
        }
        long long mem = 0, n;
        ifstream file("/proc/meminfo");
        string unit;
        while (file >> key >> n >> unit) {
            if (key == "MemTotal:")
                mem = n;
            if (key == "MemAvailable:" && mem > 0) {
                s.memory = 100 - 100 * n / mem;
                break;
            }
        }
    }
};
} // namespace

bool BarSettings::isLight(int minute) const {
    if (!automatic)
        return light;
    return sunrise < sunset ? minute >= sunrise && minute < sunset : minute >= sunrise || minute < sunset;
}

BarSettings BarSettings::load(bool managed) {
    BarSettings out;
    out.managed = managed;
    out.notifications.claimBus = !managed;
    auto dir = stateDir();
    auto settings = loadFile(dir / "settings.json");
    auto &bar = settings["bar"], &appearance = settings["appearance"];
    out.height = clamp(value(bar, "height", 48), 40, 64);
    out.bottom = value(bar, "position", "top"s) == "bottom";
    if (value(bar, "floating", false))
        out.margin = clamp(value(bar, "floatingMargin", 4), 0, 24);
    auto scheme = value(appearance, "colorScheme", "dark"s);
    out.light = scheme == "light";
    out.automatic = scheme == "auto";
    auto minutes = [&](const char *field, int fallback) {
        auto time = value(appearance, field, ""s);
        int h, m;
        if (sscanf(time.c_str(), "%2d:%2d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60)
            return h * 60 + m;
        return fallback;
    };
    out.sunrise = minutes("autoSunrise", out.sunrise);
    out.sunset = minutes("autoSunset", out.sunset);
    out.opacity = clamp(value(appearance, "panelOpacity", 1.f), .35f, 1.f);
    out.volumeStep =
        clamp(int(value(value(settings, "controls", Json::object()), "volumeStep", .05f) * 100 + .5f), 1, 50);
    auto widgets = value(settings, "widgetSettings", Json::object());
    auto n = value(settings, "notifications", Json::object());
    out.noticePosition = value(n, "position", "top-right"s);
    auto &cfg = out.notifications;
    cfg.dnd = value(n, "dnd", cfg.dnd);
    cfg.maxVisible = clamp(value(n, "maxVisible", cfg.maxVisible), 1, 12);
    cfg.timeoutLow = max(0, value(n, "timeoutLow", cfg.timeoutLow));
    cfg.timeout = max(0, value(n, "timeout", cfg.timeout));
    cfg.timeoutCritical = max(0, value(n, "timeoutCritical", cfg.timeoutCritical));
    out.seconds = value(value(widgets, "clock", Json::object()), "timeFormat", ""s).contains("ss");

    auto layout = loadFile(dir / "layout.json");
    auto model = value(layout, "layoutModel", Json::object());
    auto items = value(model, "widgets", Json());
    if (!items.is_array()) {
        out.sections = {{{"launcher", "active-window", "media"},
                         {"workspaces"},
                         {"tray", "volume", "notifications", "brightness", "battery", "network", "settings", "divider",
                          "clock", "system-monitor"}}};
        return out;
    }
    ranges::stable_sort(items.get_ref<Json::array_t &>(), {}, [](const Json &w) { return value(w, "order", 0); });
    for (auto &item : items) {
        if (!value(item, "enabled", true))
            continue;
        auto section = value(item, "section", ""s), id = value(item, "id", ""s);
        if (section != "left" && section != "center" && section != "right")
            continue;
        static const vector<string> supported{"launcher",       "active-window", "workspaces", "clock",      "divider",
                                              "tray",           "volume",        "network",    "brightness", "battery",
                                              "system-monitor", "notifications", "media",      "settings"};
        if (ranges::find(supported, id) == supported.end()) {
            fprintf(stderr, "bar: unsupported widget skipped: %.64s\n", id.c_str());
            continue;
        }
        out.sections[section == "left" ? 0 : section == "center" ? 1 : 2].push_back(id);
    }
    return out;
}

StatusSource::StatusSource(const BarSettings &settings) {
    auto enabled = [&](string_view key) {
        return ranges::any_of(settings.sections, [&](const auto &s) { return ranges::find(s, key) != s.end(); });
    };
    bool monitor = enabled("system-monitor"), battery = enabled("battery"), net = enabled("network"),
         brightness = enabled("brightness");
    if (!monitor && !battery && !net && !brightness)
        return;
    worker = jthread([=, this](stop_token stop) {
        Load load;
        while (!stop.stop_requested()) {
            Status s;
            if (monitor)
                load.sample(s);
            if (brightness)
                for (auto &p : devices("backlight")) {
                    int max = field(p / "max_brightness", 0), v = field(p / "brightness", -1);
                    if (max > 0 && v >= 0) {
                        s.brightness = int(100. * v / max + .5);
                        break;
                    }
                }
            if (battery)
                for (auto &p : devices("power_supply")) {
                    if (field(p / "type") == "Battery") {
                        s.battery = field(p / "capacity", -1);
                        s.charging = field(p / "status") == "Charging";
                        break;
                    }
                }
            if (net)
                for (auto &p : devices("net")) {
                    error_code ec;
                    if (!fs::exists(p / "device", ec))
                        continue;
                    if (field(p / "operstate") == "up") {
                        s.network = fs::exists(p / "wireless", ec) ? "wifi" : "ethernet";
                        break;
                    }
                    s.network = "wifi-off";
                }
            unique_lock lock(mutex);
            latest = std::move(s);
            wake.wait_for(lock, stop, 2s, [] { return false; });
        }
    });
}

Status StatusSource::read() {
    lock_guard lock(mutex);
    return latest;
}
