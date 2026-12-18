#include "layout_edit.h"
#include "config_snapshot.h"
#include "config_store.h"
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

// Mirrors BarLayoutModel.normalizeLayoutModel for a widgets model. Returns false
// for legacy section arrays, a wrong version, or malformed entries so the
// caller falls back to Quick's intent path.
bool collectEntries(const Json &document, std::array<std::vector<Entry>, 3> &out) {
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
            if (std::find(sections.begin(), sections.end(), entry.section) == sections.end())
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
        for (size_t s = 0; s < sections.size(); ++s)
            if (entry.section == sections[s])
                out[s].push_back(entry);
    }
    return true;
}

int sectionIndex(int section) {
    if (section < 0 || section >= int(sections.size()))
        throw ConfigStore::MutationRejected{"layout target"};
    return section;
}

bool action(const std::string_view action, int section, int index, std::array<std::vector<Entry>, 3> &visible) {
    const int s = sectionIndex(section);
    const auto &list = visible[s];
    if (index < 0 || size_t(index) >= list.size())
        return false;
    if (action == "move-left")
        return index > 0;
    if (action == "move-right")
        return size_t(index + 1) < list.size();
    if (action == "move-section")
        return true;
    return false;
}

void assignOrder(Json &document, const Entry &entry, int order) {
    auto &item = document["layoutModel"]["widgets"][entry.raw];
    item["order"] = order;
}
} // namespace

bool layoutActionPossible(int section, int index, std::string_view requested) {
    if (requested != "move-left" && requested != "move-right" && requested != "move-section")
        return false;
    const auto snapshot = ConfigSnapshot::read();
    if (snapshot.layout.state != ConfigSnapshot::Document::Loaded)
        return false;
    std::array<std::vector<Entry>, 3> visible;
    if (!collectEntries(snapshot.layout.data, visible))
        return false;
    if (section < 0 || section >= int(sections.size()))
        return false;
    if (size_t(index) >= visible[size_t(section)].size())
        return false;
    return action(requested, section, index, visible);
}

void applyLayoutAction(Json &document, int section, int index, std::string_view requested) {
    if (requested != "move-left" && requested != "move-right" && requested != "move-section")
        throw ConfigStore::MutationRejected{"layout action"};
    std::array<std::vector<Entry>, 3> visible;
    if (!collectEntries(document, visible))
        throw ConfigStore::MutationRejected{"layout format"};
    if (!action(requested, section, index, visible))
        throw ConfigStore::MutationRejected{"layout target"};
    auto &widgets = document["layoutModel"]["widgets"];
    (void)widgets;
    auto &list = visible[size_t(section)];
    if (requested == "move-left" || requested == "move-right") {
        const int other = requested == "move-left" ? index - 1 : index + 1;
        std::swap(list[size_t(index)], list[size_t(other)]);
        for (size_t i = 0; i < list.size(); ++i)
            assignOrder(document, list[i], int(i));
        return;
    }
    const Entry moving = list[size_t(index)];
    const size_t next = (size_t(section) + 1) % sections.size();
    for (size_t i = 0, n = 0; i < list.size(); ++i) {
        if (i == size_t(index))
            continue;
        assignOrder(document, list[i], int(n++));
    }
    auto &target = visible[next];
    for (size_t i = 0; i < target.size(); ++i)
        assignOrder(document, target[i], int(i));
    auto &item = document["layoutModel"]["widgets"][moving.raw];
    item["section"] = sections[next];
    item["order"] = int(target.size());
}
} // namespace lazer
