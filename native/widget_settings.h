#pragma once
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace lazer {

struct CatalogWidget {
    std::string_view id;
    std::string_view label;
    std::string_view defaultSection;
    std::string_view icon; // "lazer:<name>.svg" or "bar:<name>.svg"
    std::string_view source;
};

struct WidgetOption {
    std::string_view value;
    std::string_view label;
};

struct WidgetControlSpec {
    enum class Kind { Toggle, Choice, Slider, Swatch };
    Kind kind = Kind::Toggle;
    std::string_view settingKey;
    std::string_view label;
    bool defaultBool = false;
    std::string_view defaultStr;
    int defaultInt = 0;
    int from = 0;
    int to = 100;
    int step = 1;
    std::string_view suffix;
    std::vector<WidgetOption> options;
};

struct WidgetDefinition {
    std::string_view id;
    std::string_view title;
    std::string_view settingsKey; // non-empty for singleton widgetSettings.<key>
    bool instanceScoped = false;
    nlohmann::ordered_json defaults;
    std::vector<WidgetControlSpec> controls;
};

// Shipped widget catalog matching ShippedWidgets.js + BarLayoutLayoutModel.js
// (excludes system-monitor which Native does not render).
const std::vector<CatalogWidget> &catalogWidgets();

// All 10 WidgetSettingsRegistry.js definitions (nullptr if widget has no settings).
const WidgetDefinition *widgetDefinition(std::string_view id);

bool isShippedWidget(std::string_view id);
bool hasWidgetSettings(std::string_view id);
bool hasInlineWidgetControls(std::string_view id);
bool isInstanceScopedWidget(std::string_view id);
std::string_view widgetDisplayTitle(std::string_view id);
std::string_view widgetSettingsTitle(std::string_view id);
std::string_view widgetIconSpec(std::string_view id);
std::string_view defaultWidgetSource(std::string_view id);
std::string_view defaultWidgetSection(std::string_view id);
nlohmann::ordered_json widgetDefaults(std::string_view id);

// Normalize swatch name against WidgetSettingsRegistry.swatchPalette.
// Returns "builtin" (hollow), "textPrimary", "textMuted", "osuPink", or "osuGreen".
std::string_view dividerSwatchSource(std::string_view name);

} // namespace lazer
