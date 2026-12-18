#include "standalone_prefs.h"
#include "apps.h"
#include "config_snapshot.h"
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using namespace std;
using Json = nlohmann::ordered_json;

namespace {
const Json *findPath(const Json &root, const string &path) {
    const Json *current = &root;
    size_t start = 0;
    while (start <= path.size()) {
        const auto dot = path.find('.', start);
        const auto key = path.substr(start, dot == string::npos ? path.size() - start : dot - start);
        if (!current->is_object())
            return nullptr;
        auto it = current->find(key);
        if (it == current->end())
            return nullptr;
        current = &*it;
        if (dot == string::npos)
            return current;
        start = dot + 1;
    }
    return nullptr;
}

bool sameValue(const Json &a, const Json &b) {
    if (a.is_number() && b.is_number())
        return fabs(a.get<double>() - b.get<double>()) < 1e-9;
    return a == b;
}

array<float, 4> role(float r, float g, float b, float a = 1.f) { return {r / 255.f, g / 255.f, b / 255.f, a}; }

array<float, 4> colorRole(const Color &c) { return {c.r, c.g, c.b, c.a}; }

array<float, 4> lighten(const Color &c, float amount) {
    return {lerp(c.r, 1.f, amount), lerp(c.g, 1.f, amount), lerp(c.b, 1.f, amount), c.a};
}
} // namespace

bool refreshStandalonePreferences(AppIndex &index, const lazer::Look &look) {
    const auto snapshot = ConfigSnapshot::read();
    const Json &settings = snapshot.settings.data;
    auto value = [&](const string &path, Json fallback) -> Json {
        const auto *found = findPath(settings, path);
        if (!found || found->is_null())
            return fallback;
        if (found->is_number() && fallback.is_number())
            return *found;
        if (found->type() != fallback.type())
            return fallback;
        return *found;
    };
    auto boolean = [&](const string &path, bool fallback) {
        const auto *found = findPath(settings, path);
        return found && found->is_boolean() ? found->get<bool>() : fallback;
    };

    Json rows = Json::array();
    auto addRow = [&](int group, const string &key, const string &title, const string &kind,
                      const vector<Json> &values, const vector<string> &labels, const Json &original,
                      const Json &current, const string &path, bool enabled = true, const string &note = "") {
        int selected = -1, reset = -1;
        for (size_t i = 0; i < values.size(); ++i) {
            if (sameValue(values[i], current))
                selected = int(i);
            if (sameValue(values[i], original))
                reset = int(i);
        }
        if (selected < 0 && kind == "slider" && current.is_number()) {
            double best = 1e300;
            const double target = current.get<double>();
            for (size_t i = 0; i < values.size(); ++i) {
                const double distance = fabs(values[i].get<double>() - target);
                if (distance < best) {
                    best = distance;
                    selected = int(i);
                }
            }
        }
        if (selected < 0)
            selected = 0;
        if (reset < 0)
            reset = 0;
        Json jsonValues = Json::array();
        for (const auto &v : values)
            jsonValues.push_back(v.dump());
        rows.push_back({{"group", group},
                        {"key", key},
                        {"title", title},
                        {"kind", kind},
                        {"note", note},
                        {"labels", labels},
                        {"value", selected},
                        {"reset", reset},
                        {"enabled", enabled},
                        {"changed", !sameValue(original, current)},
                        {"path", path},
                        {"json", std::move(jsonValues)}});
    };
    auto toggle = [&](int group, const string &key, const string &title, const string &path, bool original,
                      bool enabled = true, const string &note = "") {
        addRow(group, key, title, "toggle", {false, true}, {"", ""}, original, boolean(path, original), path,
               enabled, note);
    };
    auto slider = [&](int group, const string &key, const string &title, const string &path, int low, int high,
                      int step, double factor, const string &suffix, Json original, bool enabled = true,
                      const string &note = "") {
        vector<Json> values;
        vector<string> labels;
        for (int n = low; n <= high; n += step) {
            if (factor == 1.0)
                values.push_back(Json(n));
            else if (factor == 0.001)
                values.push_back(Json(int(lround(double(n) / factor))));
            else
                values.push_back(Json(double(n) / factor));
            labels.push_back(to_string(n) + suffix);
        }
        const Json current = value(path, original);
        addRow(group, key, title, "slider", values, labels, original, current, path, enabled, note);
    };
    auto choice = [&](int group, const string &key, const string &title, const string &path,
                      const vector<string> &values, const vector<string> &labels, const string &original,
                      bool enabled = true, const string &note = "") {
        vector<Json> raw;
        for (const auto &v : values)
            raw.push_back(Json(v));
        addRow(group, key, title, "choice", raw, labels, Json(original), value(path, Json(original)), path, enabled,
               note);
    };

    // 0 · 外观
    choice(0, "colorScheme", "颜色方案", "appearance.colorScheme", {"auto", "dark", "light"}, {"自动", "深色", "浅色"},
           "auto");
    slider(0, "panelOpacity", "面板不透明度", "appearance.panelOpacity", 35, 100, 5, 100.0, "%", 0.9);
    toggle(0, "themeAdaptation", "跟随壁纸取色", "appearance.themeAdaptation", true);
    toggle(0, "flashGlowEnabled", "点击闪光与辉光", "appearance.flashGlowEnabled", true);
    toggle(0, "screenRoundedCorners", "屏幕圆角", "appearance.screenRoundedCorners", true);
    slider(0, "screenCornerRadius", "屏幕圆角半径", "appearance.screenCornerRadius", 0, 32, 1, 1.0, "", 16);
    choice(0, "wallpaperMode", "壁纸填充", "appearance.wallpaperMode", {"crop", "fit", "stretch", "tile", "center"},
           {"填充", "适应", "拉伸", "平铺", "居中"}, "crop");

    // 1 · 顶部栏
    slider(1, "height", "顶部栏高度", "bar.height", 40, 64, 1, 1.0, " px", 48, true, "范围 40 到 64 像素");
    choice(1, "position", "栏位置", "bar.position", {"top", "bottom"}, {"顶部", "底部"}, "top");
    const bool floating = boolean("bar.floating", false);
    toggle(1, "floating", "浮动模式", "bar.floating", false);
    slider(1, "floatingMargin", "浮动边距", "bar.floatingMargin", 0, 24, 1, 1.0, " px", 4, floating,
           floating ? "" : "开启「浮动模式」后可用");
    slider(1, "cornerRadius", "圆角半径", "bar.cornerRadius", 0, 24, 1, 1.0, " px", 12, true, "范围 0 到 24 像素");
    toggle(1, "autoHideFullscreen", "全屏时自动隐藏", "bar.autoHideFullscreen", true);

    // 2 · 通知
    toggle(2, "dnd", "勿扰模式", "notifications.dnd", false);
    slider(2, "maxVisible", "最多显示数量", "notifications.maxVisible", 1, 8, 1, 1.0, "", 3);
    choice(2, "noticePosition", "通知位置", "notifications.position", {"top-left", "top-right", "bottom-left", "bottom-right"},
           {"左上", "右上", "左下", "右下"}, "top-right");
    slider(2, "timeoutLow", "低优先级超时", "notifications.timeoutLow", 2, 15, 1, 0.001, "s", 3000);
    slider(2, "timeout", "普通超时", "notifications.timeout", 2, 15, 1, 0.001, "s", 5000);
    slider(2, "timeoutCritical", "紧急超时", "notifications.timeoutCritical", 0, 15, 1, 0.001, "s", 0, true,
           "0 秒表示不自动消失");

    // 3 · 操控
    slider(3, "volumeStep", "音量步长", "controls.volumeStep", 1, 20, 1, 100.0, "%", 0.05);
    slider(3, "brightnessStep", "亮度步长", "controls.brightnessStep", 1, 20, 1, 100.0, "%", 0.05);

    // 4 · 电源
    toggle(4, "lidScreenOff", "合盖熄屏", "power.lidScreenOff", true);
    vector<Json> chargeValues{0};
    vector<string> chargeLabels{"关闭"};
    for (int n = 60; n <= 100; n += 5) {
        chargeValues.push_back(n);
        chargeLabels.push_back(to_string(n) + "%");
    }
    addRow(4, "chargeLimitPercent", "充电上限", "slider", chargeValues, chargeLabels, 0,
           value("power.chargeLimitPercent", 0), "power.chargeLimitPercent");

    // 5 · 组件
    toggle(5, "clock.showDate", "时钟显示日期", "widgetSettings.clock.showDate", true);
    const bool showDate = boolean("widgetSettings.clock.showDate", true);
    toggle(5, "clock.showDateWhenSimplified", "简化时仍显示日期", "widgetSettings.clock.showDateWhenSimplified", false,
           showDate, showDate ? "" : "开启「时钟显示日期」后可用");
    toggle(5, "activeWindow.showIcon", "当前窗口显示图标", "widgetSettings.activeWindow.showIcon", true);
    slider(5, "activeWindow.maxWidth", "当前窗口最大宽度", "widgetSettings.activeWindow.maxWidth", 120, 480, 20, 1.0,
           " px", 240);
    choice(5, "brightness.levelReadout", "亮度读数", "widgetInstanceSettings.brightness:0.levelReadout",
           {"transient", "always", "off"}, {"短暂显示", "始终显示", "关闭"}, "transient");
    choice(5, "volume.deviceReadout", "音量设备读数", "widgetInstanceSettings.volume:0.deviceReadout",
           {"transient", "always", "off"}, {"短暂显示", "始终显示", "关闭"}, "transient");
    toggle(5, "battery.showStateLabel", "电池显示状态文字", "widgetInstanceSettings.battery:0.showStateLabel", true);
    vector<Json> mediaWidths;
    vector<string> mediaLabels;
    for (int n = 120; n <= 360; n += 20) {
        mediaWidths.push_back(n);
        mediaLabels.push_back(to_string(n) + " px");
    }
    addRow(5, "media.minWidth", "媒体组件最小宽度", "slider", mediaWidths, mediaLabels, 180,
           value("widgetInstanceSettings.media:0.minWidth", 180), "widgetInstanceSettings.media:0.minWidth");

    Json colors = Json::array();
    const auto section = look.light ? role(242, 240, 247) : role(40, 37, 50);
    const auto nav = colorRole(look.muted);
    const auto warning = look.light ? role(165, 111, 19) : role(232, 169, 28);
    const auto toggleOff = look.light ? role(218, 215, 224) : colorRole(look.hoverFill);
    const auto track = look.light ? role(226, 223, 233) : role(46, 42, 58);
    const auto thumb = colorRole(look.accent);
    const auto control = look.light ? role(247, 245, 250) : role(37, 34, 46);
    const auto reset = look.light ? lighten(look.accent, .72f) : colorRole(look.selectedFill);
    const auto resetHover = look.light ? lighten(look.accent, .64f) : lighten(look.selectedFill, .12f);
    for (const auto &entry : {section, nav, warning, toggleOff, track, thumb, control, reset, resetHover})
        colors.push_back(Json::array({entry[0], entry[1], entry[2], entry[3]}));

    Json view = {{"sections", {"外观", "顶部栏", "通知", "操控", "电源", "组件"}},
                 {"icons", {"settings.svg", "podium.svg", "bell.svg", "control-center.svg", "power.svg",
                            "widget-add.svg"}},
                 {"title", "壳层设置"},
                 {"empty", "无匹配项"},
                 {"placeholder", "搜索设置"},
                 {"colors", colors},
                 {"rows", std::move(rows)}};
    const string snapshotText = to_string(index.preferences.revision + 1) + ":" + view.dump();
    return index.setPreferences(snapshotText, true);
}
