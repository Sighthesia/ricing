#include "layout_edit.h"
#include "config_snapshot.h"
#include "config_store.h"
#include "widget_settings.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace lazer {
namespace {
using Json = nlohmann::ordered_json;
constexpr std::array<const char *, 3> sections = {"left", "center", "right"};

struct Entry {
    size_t raw = 0;
    std::string id, key, section;
    double order = 0;
    bool visible = false;
};

std::string fieldString(const Json &item, const char *name) {
    auto it = item.find(name);
    return it != item.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

std::string normalizeId(const Json &item) {
    std::string id = fieldString(item, "id");
    std::string source = fieldString(item, "source");
    if (id == "dynamic-island-dock-zone" || id == "DynamicIslandDockZone" || id == "placeholder" ||
        id == "widget-picker-button" || source.find("DynamicIslandDockZone") != std::string::npos)
        return "clock";
    return id.empty() ? "clock" : id;
}

std::string normalizeKey(const Json &item, const std::string &id, size_t orderIndex) {
    std::string existing = fieldString(item, "instanceKey");
    if (existing.empty())
        return id + ":" + std::to_string(orderIndex);
    const size_t colon = existing.rfind(':');
    const std::string prefix = colon == std::string::npos ? existing : existing.substr(0, colon);
    const std::string suffix = colon == std::string::npos ? std::string{} : existing.substr(colon + 1);
    size_t parsed = orderIndex;
    if (!suffix.empty()) {
        try {
            const long value = std::stol(suffix);
            if (value >= 0)
                parsed = size_t(value);
        } catch (...) {
        }
    }
    if (existing.find("DynamicIslandDockZone") == std::string::npos && prefix == id)
        return existing;
    return id + ":" + std::to_string(parsed);
}

int parseSectionName(std::string_view name) {
    for (size_t i = 0; i < sections.size(); ++i)
        if (name == sections[i])
            return int(i);
    return -1;
}

Json defaultWidgetsArray() {
    static const struct {
        const char *id;
        const char *section;
        int order;
    } defaults[] = {
        {"launcher", "left", 0},       {"active-window", "left", 1}, {"media", "left", 2},
        {"workspaces", "center", 0},   {"tray", "right", 0},         {"volume", "right", 1},
        {"brightness", "right", 2},    {"notifications", "right", 3}, {"settings", "right", 4},
        {"clock", "right", 5},
    };
    Json arr = Json::array();
    for (const auto &d : defaults) {
        Json item = Json::object();
        item["id"] = d.id;
        item["instanceKey"] = std::string(d.id) + ":0";
        item["section"] = d.section;
        item["order"] = d.order;
        item["enabled"] = true;
        item["source"] = std::string(defaultWidgetSource(d.id));
        arr.push_back(std::move(item));
    }
    return arr;
}

int nextInstanceIndex(const Json &widgets, std::string_view widgetId) {
    int maxUsed = -1;
    const std::string prefix = std::string(widgetId) + ":";
    for (const auto &item : widgets) {
        if (!item.is_object())
            continue;
        std::string key = fieldString(item, "instanceKey");
        if (key.rfind(prefix, 0) != 0)
            continue;
        std::string suffix = key.substr(prefix.size());
        if (suffix.empty())
            continue;
        char *end = nullptr;
        const long val = std::strtol(suffix.c_str(), &end, 10);
        if (end && *end == '\0' && val >= 0 && val > maxUsed)
            maxUsed = int(val);
    }
    return maxUsed + 1;
}

// Collects all entries and visible entries grouped by section (sorted by order, key).
bool collectEntries(const Json &document, std::array<std::vector<Entry>, 3> &visibleOut,
                    std::vector<Entry> *allOut = nullptr) {
    if (!document.is_object())
        return false;
    auto modelIt = document.find("layoutModel");
    if (modelIt == document.end() || !modelIt->is_object())
        return false;
    const Json &model = *modelIt;
    if (auto v = model.find("version"); v != model.end()) {
        if (!v->is_number_integer() || v->get<long long>() != 1)
            return false;
    }
    auto widgetsIt = model.find("widgets");
    if (widgetsIt == model.end() || !widgetsIt->is_array())
        return false;
    const Json &widgets = *widgetsIt;
    std::vector<Entry> entries;
    entries.reserve(widgets.size());
    for (size_t i = 0; i < widgets.size(); ++i) {
        const auto &item = widgets[i];
        if (!item.is_object())
            return false;
        Entry entry;
        entry.raw = i;
        entry.id = normalizeId(item);
        entry.key = normalizeKey(item, entry.id, i);
        if (auto s = item.find("section"); s != item.end() && s->is_string()) {
            entry.section = s->get<std::string>();
            if (parseSectionName(entry.section) < 0)
                entry.section = "center";
        } else {
            entry.section = "center";
        }
        double order = double(i);
        if (auto o = item.find("order"); o != item.end() && o->is_number()) {
            const double candidate = o->get<double>();
            if (std::isfinite(candidate))
                order = candidate;
        }
        entry.order = order;
        entry.visible = !(item.contains("enabled") && item.at("enabled").is_boolean() && !item.at("enabled").get<bool>());
        entries.push_back(std::move(entry));
    }
    std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        if (a.order != b.order)
            return a.order < b.order;
        return a.key < b.key;
    });
    for (const auto &entry : entries) {
        if (!entry.visible)
            continue;
        const int s = parseSectionName(entry.section);
        if (s >= 0 && s < 3)
            visibleOut[size_t(s)].push_back(entry);
    }
    if (allOut)
        *allOut = std::move(entries);
    return true;
}

void assignOrder(Json &document, const Entry &entry, int order) {
    document["layoutModel"]["widgets"][entry.raw]["order"] = order;
}

bool locateTarget(const std::array<std::vector<Entry>, 3> &visible, int section, int index,
                  std::string_view instanceKey, int &outSection, int &outIndex) {
    if (!instanceKey.empty()) {
        for (size_t s = 0; s < visible.size(); ++s) {
            for (size_t i = 0; i < visible[s].size(); ++i) {
                if (visible[s][i].key == instanceKey) {
                    outSection = int(s);
                    outIndex = int(i);
                    return true;
                }
            }
        }
        return false;
    }
    if (section < 0 || section >= int(sections.size()))
        return false;
    if (index < 0 || size_t(index) >= visible[size_t(section)].size())
        return false;
    outSection = section;
    outIndex = index;
    return true;
}

bool actionAllowed(std::string_view requested, int s, int i, const std::array<std::vector<Entry>, 3> &visible) {
    const auto &list = visible[size_t(s)];
    if (i < 0 || size_t(i) >= list.size())
        return false;
    if (requested == "move-left")
        return i > 0;
    if (requested == "move-right")
        return size_t(i + 1) < list.size();
    if (requested == "move-section" || requested == "remove")
        return true;
    return false;
}

void renumberSection(Json &document, std::vector<Entry> &list) {
    for (size_t i = 0; i < list.size(); ++i)
        assignOrder(document, list[i], int(i));
}

} // namespace

bool ensureWidgetsModel(Json &document) {
    if (!document.is_object())
        return false;
    auto modelIt = document.find("layoutModel");
    if (modelIt == document.end()) {
        Json model = Json::object();
        model["version"] = 1;
        model["widgets"] = defaultWidgetsArray();
        document["layoutModel"] = std::move(model);
        return true;
    }
    if (!modelIt->is_object())
        return false;
    Json &model = *modelIt;
    if (auto v = model.find("version"); v != model.end()) {
        if (!v->is_number_integer() || v->get<long long>() != 1)
            return false;
    }
    if (auto w = model.find("widgets"); w != model.end())
        return w->is_array();
    // Migrate legacy { left: [], center: [], right: [] } arrays.
    Json migrated = Json::array();
    bool any = false;
    for (size_t s = 0; s < sections.size(); ++s) {
        auto zoneIt = model.find(sections[s]);
        if (zoneIt == model.end())
            continue;
        if (!zoneIt->is_array())
            return false;
        int order = 0;
        for (const auto &rawItem : *zoneIt) {
            if (!rawItem.is_object())
                return false;
            any = true;
            Json item = rawItem;
            const std::string id = normalizeId(item);
            item["id"] = id;
            if (!item.contains("instanceKey") || !item["instanceKey"].is_string() ||
                item["instanceKey"].get<std::string>().empty()) {
                item["instanceKey"] = id + ":" + std::to_string(nextInstanceIndex(migrated, id));
            }
            item["section"] = sections[s];
            item["order"] = order++;
            if (!item.contains("enabled"))
                item["enabled"] = true;
            if (!item.contains("source") || !item["source"].is_string())
                item["source"] = std::string(defaultWidgetSource(id));
            migrated.push_back(std::move(item));
        }
    }
    if (!any)
        migrated = defaultWidgetsArray();
    model["version"] = 1;
    model["widgets"] = std::move(migrated);
    for (const char *name : sections)
        model.erase(name);
    return true;
}

bool layoutActionPossible(int section, int index, std::string_view requested, std::string_view instanceKey) {
    if (requested != "move-left" && requested != "move-right" && requested != "move-section" && requested != "remove")
        return false;
    const auto snapshot = ConfigSnapshot::read();
    if (snapshot.layout.state == ConfigSnapshot::Document::Invalid)
        return false;
    Json doc = snapshot.layout.state == ConfigSnapshot::Document::Loaded ? snapshot.layout.data : Json::object();
    if (!ensureWidgetsModel(doc))
        return false;
    std::array<std::vector<Entry>, 3> visible;
    if (!collectEntries(doc, visible))
        return false;
    int s = -1, i = -1;
    if (!locateTarget(visible, section, index, instanceKey, s, i))
        return false;
    return actionAllowed(requested, s, i, visible);
}

void applyLayoutAction(Json &document, int section, int index, std::string_view requested,
                       std::string_view instanceKey) {
    if (requested != "move-left" && requested != "move-right" && requested != "move-section" && requested != "remove")
        throw ConfigStore::MutationRejected{"layout action"};
    if (!ensureWidgetsModel(document))
        throw ConfigStore::MutationRejected{"layout format"};
    std::array<std::vector<Entry>, 3> visible;
    if (!collectEntries(document, visible))
        throw ConfigStore::MutationRejected{"layout format"};
    int s = -1, i = -1;
    if (!locateTarget(visible, section, index, instanceKey, s, i))
        throw ConfigStore::MutationRejected{"layout target"};
    if (!actionAllowed(requested, s, i, visible))
        throw ConfigStore::MutationRejected{"layout target"};
    if (requested == "remove") {
        applyRemoveWidget(document, visible[size_t(s)][size_t(i)].key);
        return;
    }
    auto &list = visible[size_t(s)];
    if (requested == "move-left" || requested == "move-right") {
        const int other = requested == "move-left" ? i - 1 : i + 1;
        std::swap(list[size_t(i)], list[size_t(other)]);
        renumberSection(document, list);
        return;
    }
    const Entry moving = list[size_t(i)];
    const size_t next = (size_t(s) + 1) % sections.size();
    for (size_t k = 0, n = 0; k < list.size(); ++k) {
        if (k == size_t(i))
            continue;
        assignOrder(document, list[k], int(n++));
    }
    auto &target = visible[next];
    renumberSection(document, target);
    auto &item = document["layoutModel"]["widgets"][moving.raw];
    item["section"] = sections[next];
    item["order"] = int(target.size());
}

void applyMoveWidget(Json &document, std::string_view instanceKey, int targetSection, int targetIndex) {
    if (instanceKey.empty() || targetSection < 0 || targetSection >= int(sections.size()))
        throw ConfigStore::MutationRejected{"layout move target"};
    if (!ensureWidgetsModel(document))
        throw ConfigStore::MutationRejected{"layout format"};
    std::array<std::vector<Entry>, 3> visible;
    if (!collectEntries(document, visible))
        throw ConfigStore::MutationRejected{"layout format"};
    int srcSec = -1, srcIdx = -1;
    if (!locateTarget(visible, -1, -1, instanceKey, srcSec, srcIdx))
        throw ConfigStore::MutationRejected{"layout move missing"};
    Entry moving = visible[size_t(srcSec)][size_t(srcIdx)];
    if (srcSec == targetSection) {
        auto &list = visible[size_t(srcSec)];
        list.erase(list.begin() + srcIdx);
        const int clamped = std::clamp(targetIndex, 0, int(list.size()));
        list.insert(list.begin() + clamped, moving);
        renumberSection(document, list);
        return;
    }
    auto &srcList = visible[size_t(srcSec)];
    srcList.erase(srcList.begin() + srcIdx);
    renumberSection(document, srcList);

    auto &dstList = visible[size_t(targetSection)];
    const int clamped = std::clamp(targetIndex, 0, int(dstList.size()));
    dstList.insert(dstList.begin() + clamped, moving);
    document["layoutModel"]["widgets"][moving.raw]["section"] = sections[size_t(targetSection)];
    renumberSection(document, dstList);
}

std::string applyAddWidget(Json &document, std::string_view widgetId, int targetSection) {
    if (!isShippedWidget(widgetId))
        throw ConfigStore::MutationRejected{"unsupported widget"};
    if (!ensureWidgetsModel(document))
        throw ConfigStore::MutationRejected{"layout format"};
    if (targetSection < 0 || targetSection >= int(sections.size())) {
        targetSection = parseSectionName(defaultWidgetSection(widgetId));
        if (targetSection < 0)
            targetSection = 2;
    }
    std::array<std::vector<Entry>, 3> visible;
    if (!collectEntries(document, visible))
        throw ConfigStore::MutationRejected{"layout format"};
    auto &widgets = document["layoutModel"]["widgets"];
    const int idx = nextInstanceIndex(widgets, widgetId);
    const std::string instanceKey = std::string(widgetId) + ":" + std::to_string(idx);
    auto &dst = visible[size_t(targetSection)];
    renumberSection(document, dst);

    Json entry = Json::object();
    entry["id"] = std::string(widgetId);
    entry["instanceKey"] = instanceKey;
    entry["section"] = sections[size_t(targetSection)];
    entry["order"] = int(dst.size());
    entry["enabled"] = true;
    entry["source"] = std::string(defaultWidgetSource(widgetId));
    widgets.push_back(std::move(entry));
    return instanceKey;
}

void applyRemoveWidget(Json &document, std::string_view instanceKey) {
    if (instanceKey.empty())
        throw ConfigStore::MutationRejected{"layout remove key"};
    if (!ensureWidgetsModel(document))
        throw ConfigStore::MutationRejected{"layout format"};
    std::array<std::vector<Entry>, 3> visible;
    std::vector<Entry> all;
    if (!collectEntries(document, visible, &all))
        throw ConfigStore::MutationRejected{"layout format"};
    size_t rawToErase = size_t(-1);
    int srcSec = -1;
    for (const auto &entry : all) {
        if (entry.key == instanceKey) {
            rawToErase = entry.raw;
            srcSec = parseSectionName(entry.section);
            break;
        }
    }
    if (rawToErase == size_t(-1))
        throw ConfigStore::MutationRejected{"layout remove missing"};
    auto &widgets = document["layoutModel"]["widgets"];
    widgets.erase(widgets.begin() + static_cast<std::ptrdiff_t>(rawToErase));
    // Re-collect so raw indices match the erased array before renumbering.
    if (srcSec >= 0 && srcSec < 3) {
        std::array<std::vector<Entry>, 3> refreshed;
        if (collectEntries(document, refreshed))
            renumberSection(document, refreshed[size_t(srcSec)]);
    }
}

void seedWidgetInstanceDefaults(Json &settingsDoc, std::string_view widgetId, std::string_view instanceKey) {
    if (instanceKey.empty() || !isInstanceScopedWidget(widgetId))
        return;
    Json defaults = widgetDefaults(widgetId);
    if (!defaults.is_object() || defaults.empty())
        return;
    if (!settingsDoc.is_object())
        settingsDoc = Json::object();
    if (!settingsDoc.contains("widgetInstanceSettings") || !settingsDoc["widgetInstanceSettings"].is_object())
        settingsDoc["widgetInstanceSettings"] = Json::object();
    auto &inst = settingsDoc["widgetInstanceSettings"];
    const std::string key(instanceKey);
    if (!inst.contains(key) || !inst[key].is_object())
        inst[key] = Json::object();
    for (const auto &[k, v] : defaults.items()) {
        if (!inst[key].contains(k))
            inst[key][k] = v;
    }
}

void applyWidgetInstanceSetting(Json &settingsDoc, std::string_view widgetId, std::string_view instanceKey,
                                std::string_view settingKey, const Json &value) {
    if (instanceKey.empty() || settingKey.empty() || !isInstanceScopedWidget(widgetId))
        throw ConfigStore::MutationRejected{"widget setting target"};
    seedWidgetInstanceDefaults(settingsDoc, widgetId, instanceKey);
    if (!settingsDoc.contains("widgetInstanceSettings") || !settingsDoc["widgetInstanceSettings"].is_object())
        settingsDoc["widgetInstanceSettings"] = Json::object();
    const std::string key(instanceKey);
    auto &inst = settingsDoc["widgetInstanceSettings"];
    if (!inst.contains(key) || !inst[key].is_object())
        inst[key] = Json::object();
    inst[key][std::string(settingKey)] = value;
}

void removeWidgetInstanceSettings(Json &settingsDoc, std::string_view instanceKey) {
    if (instanceKey.empty() || !settingsDoc.is_object())
        return;
    auto it = settingsDoc.find("widgetInstanceSettings");
    if (it == settingsDoc.end() || !it->is_object())
        return;
    it->erase(std::string(instanceKey));
}

} // namespace lazer
