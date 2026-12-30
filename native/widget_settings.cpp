#include "widget_settings.h"
#include <algorithm>

namespace lazer {
namespace {
using Json = nlohmann::ordered_json;

const std::vector<CatalogWidget> &allCatalogEntries() {
    static const std::vector<CatalogWidget> entries = {
        {"clock", "时钟", "right", "lazer:clock.svg", "../../modules/bar/widgets/Clock.qml"},
        {"tray", "系统托盘", "right", "lazer:apps.svg", "../../modules/bar/widgets/Tray.qml"},
        {"active-window", "当前窗口", "left", "lazer:window.svg", "../../modules/bar/widgets/ActiveWindow.qml"},
        {"workspaces", "工作区", "center", "lazer:workspaces.svg", "../../modules/bar/widgets/Workspaces.qml"},
        {"brightness", "屏幕亮度", "right", "bar:brightness.svg", "../../modules/bar/widgets/Brightness.qml"},
        {"battery", "电池", "right", "bar:battery.svg", "../../modules/bar/widgets/Battery.qml"},
        {"volume", "音量", "right", "bar:volume.svg", "../../modules/bar/widgets/Volume.qml"},
        {"bluetooth", "蓝牙", "right", "bar:bluetooth.svg", "../../modules/bar/widgets/Bluetooth.qml"},
        {"network", "网络", "right", "bar:wifi.svg", "../../modules/bar/widgets/Network.qml"},
        {"media", "媒体", "left", "lazer:music.svg", "../../modules/bar/widgets/Media.qml"},
        {"notifications", "通知", "right", "lazer:bell.svg", "../../modules/bar/widgets/Notifications.qml"},
        {"screenshot", "截图", "right", "lazer:screenshot.svg", ""},
        {"settings", "设置", "right", "lazer:settings.svg", "../../modules/bar/widgets/SettingsButton.qml"},
        {"launcher", "启动器", "left", "lazer:launcher.svg", "../../modules/bar/widgets/LauncherButton.qml"},
        {"divider", "分隔线", "right", "lazer:widget-divider.svg", "../../modules/bar/widgets/Divider.qml"},
    };
    return entries;
}

const std::vector<WidgetDefinition> &allDefinitions() {
    static const std::vector<WidgetDefinition> defs = [] {
        std::vector<WidgetDefinition> out;
        out.push_back({
            "active-window",
            "当前窗口设置",
            "activeWindow",
            false,
            Json{{"showIcon", true}, {"maxTitleWidth", 200}, {"maxWidth", 240}, {"desktopLabel", "Desktop"}},
            {},
        });
        out.push_back({
            "clock",
            "时钟设置",
            "clock",
            false,
            Json{{"showDate", true}, {"timeFormat", "yyyy.MM.dd|HH:mm"}, {"showDateWhenSimplified", false}},
            {},
        });
        out.push_back({
            "battery",
            "电池设置",
            "",
            true,
            Json{{"showPercentage", true}, {"showStateLabel", true}},
            {},
        });
        out.push_back({
            "system-monitor",
            "系统监视器设置",
            "",
            true,
            Json{{"showCpu", true}, {"showMemory", true}, {"showNetwork", false}, {"showLoad", false}},
            {},
        });
        out.push_back({
            "media",
            "媒体设置",
            "",
            true,
            Json{{"lyricsDisplayMode", "Translated"},
                 {"minWidth", 180},
                 {"maxWidth", 240},
                 {"spectrumHeight", 100},
                 {"spectrumMaxHeight", 100},
                 {"spectrumGain", 100},
                 {"spectrumExpandWithHeight", false},
                 {"spectrumBarWidth", 42},
                 {"spectrumSpacing", 0}},
            {},
        });
        out.push_back({
            "bluetooth",
            "蓝牙设置",
            "",
            true,
            Json::object(),
            {},
        });
        {
            WidgetControlSpec traffic;
            traffic.kind = WidgetControlSpec::Kind::Toggle;
            traffic.settingKey = "showTraffic";
            traffic.label = "显示流量速度";
            traffic.defaultBool = false;
            out.push_back({
                "network",
                "网络设置",
                "",
                true,
                Json{{"showTraffic", false}},
                {std::move(traffic)},
            });
        }
        {
            WidgetControlSpec readout;
            readout.kind = WidgetControlSpec::Kind::Choice;
            readout.settingKey = "deviceReadout";
            readout.label = "设备与音量显示";
            readout.defaultStr = "transient";
            readout.options = {
                {"transient", "变化时短暂显示"},
                {"always", "始终显示"},
                {"off", "不显示"},
            };
            out.push_back({
                "volume",
                "音量设置",
                "",
                true,
                Json{{"deviceReadout", "transient"}},
                {std::move(readout)},
            });
        }
        {
            WidgetControlSpec readout;
            readout.kind = WidgetControlSpec::Kind::Choice;
            readout.settingKey = "levelReadout";
            readout.label = "亮度显示";
            readout.defaultStr = "transient";
            readout.options = {
                {"transient", "变化时短暂显示"},
                {"always", "始终显示"},
                {"off", "不显示"},
            };
            out.push_back({
                "brightness",
                "亮度设置",
                "",
                true,
                Json{{"levelReadout", "transient"}},
                {std::move(readout)},
            });
        }
        {
            WidgetControlSpec color;
            color.kind = WidgetControlSpec::Kind::Swatch;
            color.settingKey = "color";
            color.label = "颜色";
            color.defaultStr = "default";
            color.options = {
                {"default", "默认"},
                {"white", "白色"},
                {"muted", "次要"},
                {"pink", "粉色"},
                {"green", "绿色"},
            };
            WidgetControlSpec opacity;
            opacity.kind = WidgetControlSpec::Kind::Slider;
            opacity.settingKey = "opacity";
            opacity.label = "不透明度";
            opacity.defaultInt = 14;
            opacity.from = 5;
            opacity.to = 100;
            opacity.step = 1;
            opacity.suffix = "%";
            out.push_back({
                "divider",
                "分隔线设置",
                "",
                true,
                Json{{"color", "default"}, {"opacity", 14}},
                {std::move(color), std::move(opacity)},
            });
        }
        return out;
    }();
    return defs;
}
} // namespace

const std::vector<CatalogWidget> &catalogWidgets() { return allCatalogEntries(); }

const WidgetDefinition *widgetDefinition(std::string_view id) {
    const auto &defs = allDefinitions();
    auto it = std::find_if(defs.begin(), defs.end(), [&](const WidgetDefinition &d) { return d.id == id; });
    return it == defs.end() ? nullptr : &*it;
}

bool isShippedWidget(std::string_view id) {
    const auto &entries = allCatalogEntries();
    return std::any_of(entries.begin(), entries.end(), [&](const CatalogWidget &w) { return w.id == id; });
}

bool hasWidgetSettings(std::string_view id) { return widgetDefinition(id) != nullptr; }

bool hasInlineWidgetControls(std::string_view id) {
    const auto *def = widgetDefinition(id);
    return def != nullptr && !def->controls.empty();
}

bool isInstanceScopedWidget(std::string_view id) {
    const auto *def = widgetDefinition(id);
    return def != nullptr && def->instanceScoped;
}

std::string_view widgetDisplayTitle(std::string_view id) {
    for (const auto &w : allCatalogEntries())
        if (w.id == id)
            return w.label;
    if (id == "system-monitor")
        return "系统监视器";
    return id;
}

std::string_view widgetSettingsTitle(std::string_view id) {
    if (const auto *def = widgetDefinition(id))
        return def->title;
    return "小组件设置";
}

std::string_view widgetIconSpec(std::string_view id) {
    for (const auto &w : allCatalogEntries())
        if (w.id == id)
            return w.icon;
    if (id == "system-monitor")
        return "lazer:system-monitor.svg";
    return "lazer:settings.svg";
}

std::string_view defaultWidgetSource(std::string_view id) {
    for (const auto &w : allCatalogEntries())
        if (w.id == id)
            return w.source;
    if (id == "system-monitor")
        return "../../modules/bar/widgets/SystemMonitor.qml";
    return "";
}

std::string_view defaultWidgetSection(std::string_view id) {
    for (const auto &w : allCatalogEntries())
        if (w.id == id)
            return w.defaultSection;
    return "right";
}

nlohmann::ordered_json widgetDefaults(std::string_view id) {
    if (const auto *def = widgetDefinition(id); def && def->defaults.is_object())
        return def->defaults;
    return nlohmann::ordered_json::object();
}

std::string_view dividerSwatchSource(std::string_view name) {
    if (name == "white")
        return "textPrimary";
    if (name == "muted")
        return "textMuted";
    if (name == "pink")
        return "osuPink";
    if (name == "green")
        return "osuGreen";
    return "builtin";
}

} // namespace lazer
