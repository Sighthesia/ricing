#pragma once
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace lazer {
// Upgrades missing/legacy {left,center,right} layouts to v1 layoutModel.widgets
// (matching BarLayoutLayoutModel.DEFAULT_LAYOUT_MODEL when missing/empty).
// Leaves valid v1 models untouched; returns false on unsupported version/schema.
bool ensureWidgetsModel(nlohmann::ordered_json &document);

// True when the layout can perform the requested action ("move-left",
// "move-right", "move-section", "remove"). When instanceKey is non-empty,
// matches by instanceKey directly (immune to ignored/unsupported index shifts).
// Reads layout.json read-only; never writes.
bool layoutActionPossible(int section, int index, std::string_view action, std::string_view instanceKey = {});

// Applies move-left / move-right / move-section / remove to layoutModel.widgets,
// matching Quick's visible ordering (order, instanceKey). Only affected fields
// change; unknown fields, disabled entries, array order and duplicates stay.
// Throws ConfigStore::MutationRejected when target is gone or unsupported.
void applyLayoutAction(nlohmann::ordered_json &document, int section, int index, std::string_view action,
                       std::string_view instanceKey = {});

// Drag-reorder / explicit placement mirroring BarLayoutLayoutModel.moveWidgetToSection.
void applyMoveWidget(nlohmann::ordered_json &document, std::string_view instanceKey, int targetSection,
                     int targetIndex);

// Appends a shipped widget into targetSection with the next unused <id>:<idx>.
// Returns the created instanceKey. Throws ConfigStore::MutationRejected on bad id/schema.
std::string applyAddWidget(nlohmann::ordered_json &document, std::string_view widgetId, int targetSection);

// Removes the entry matching instanceKey and renumbers its section's visible entries.
// Throws ConfigStore::MutationRejected when instanceKey is missing.
void applyRemoveWidget(nlohmann::ordered_json &document, std::string_view instanceKey);

// Settings helpers for settings.json -> widgetInstanceSettings.<instanceKey>.
void seedWidgetInstanceDefaults(nlohmann::ordered_json &settingsDoc, std::string_view widgetId,
                                std::string_view instanceKey);
void applyWidgetInstanceSetting(nlohmann::ordered_json &settingsDoc, std::string_view widgetId,
                                std::string_view instanceKey, std::string_view settingKey,
                                const nlohmann::ordered_json &value);
void removeWidgetInstanceSettings(nlohmann::ordered_json &settingsDoc, std::string_view instanceKey);
} // namespace lazer
