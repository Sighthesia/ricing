#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace sidebar {

enum class Edge { Left, Right };

inline constexpr float kContentW = 400.f;
inline constexpr float kRailExpandedW = 170.f;
inline constexpr float kRailCollapsedW = 70.f;
inline constexpr float kFlingReserveW = 360.f;
inline constexpr float kTitleBandH = 52.f;
inline constexpr float kScopeBandH = 30.f;
inline constexpr float kRailContentTop = 62.f;
inline constexpr float kRailNavH = 46.f;
inline constexpr float kRailNavPitch = 50.f;
inline constexpr float kRailSubRowH = 28.f;
inline constexpr float kCoexistMinOutputW = 2.f * (kContentW + kRailExpandedW); // 1140px

struct RevealLayout {
    float railX = 0.f;
    float contentX = 0.f;
};

// Exact mirrored TwoLayerPopup horizontal slide formula:
// rail leads from the anchored screen edge; content trails behind rail by railW
// and overtakes underneath rail (z=1 behind rail z=2).
inline RevealLayout computeRevealLayout(Edge edge, float surfaceW, float railW, float contentW, float progress) {
    const float p = std::clamp(progress, 0.f, 1.f);
    const float panelW = contentW + railW;
    const float travel = 2.f * panelW - contentW; // 2 * railW + contentW
    if (edge == Edge::Right) {
        return {
            .railX = surfaceW - railW * p,
            .contentX = (surfaceW - panelW) + travel * (1.f - p),
        };
    }
    return {
        .railX = -railW * (1.f - p),
        .contentX = railW - travel * (1.f - p),
    };
}

struct InputBounds {
    int x = 0, y = 0, w = 0, h = 0;
    bool empty() const { return w <= 0 || h <= 0; }
    bool operator==(const InputBounds &) const = default;
};

inline InputBounds computeInputBounds(Edge edge, int surfaceW, int surfaceH, float railW, float contentW,
                                      bool closing) {
    if (closing || surfaceW <= 0 || surfaceH <= 0)
        return {};
    const float panelW = contentW + railW;
    if (edge == Edge::Right) {
        const int leftX = std::max(0, int(std::floor(float(surfaceW) - panelW)));
        return {leftX, 0, std::max(1, surfaceW - leftX), surfaceH};
    }
    const int rightW = std::min(surfaceW, std::max(1, int(std::ceil(panelW))));
    return {0, 0, rightW, surfaceH};
}

inline bool canSidebarsCoexist(float outputWidth, float leftMaxW = kContentW + kRailExpandedW,
                               float rightMaxW = kContentW + kRailExpandedW) {
    if (outputWidth <= 0.f)
        return true;
    return outputWidth >= leftMaxW + rightMaxW;
}

struct SearchScope {
    bool all = true;
    int pageIdx = 0;
    bool operator==(const SearchScope &) const = default;
};

inline SearchScope defaultSearchScope(int pageCount, int activePage) {
    const int clamped = pageCount > 0 ? std::clamp(activePage, 0, pageCount - 1) : 0;
    if (pageCount < 2)
        return {false, clamped};
    return {true, clamped};
}

inline bool shouldShowScopeBand(int pageCount, bool searchFocused, bool hasQuery, const SearchScope &scope) {
    if (pageCount < 2)
        return false;
    return searchFocused || hasQuery || !scope.all;
}

inline bool isCrossPageSearch(int pageCount, bool hasQuery, const SearchScope &scope) {
    return pageCount >= 2 && hasQuery && scope.all;
}

inline bool isSinglePageFilter(int pageCount, bool hasQuery, const SearchScope &scope) {
    return hasQuery && (pageCount < 2 || !scope.all);
}

enum class EscapeAction {
    IgnoreIme,
    ExitInlineField,
    DismissDropdown,
    CloseSubDrawer,
    ClearSearchQuery,
    BlurSearch,
    CloseSidebar,
};

struct EscapeContext {
    bool imeComposing = false;
    bool inlineFieldFocused = false;
    bool dropdownOpen = false;
    bool subDrawerOrConfirmOpen = false;
    bool hasQuery = false;
    bool searchFocused = false;
};

// 7-level Escape cascade:
// IME preedit -> inline field -> dropdown -> sub-drawer/confirm -> clear query -> blur search -> close sidebar.
inline EscapeAction resolveEscape(const EscapeContext &ctx) {
    if (ctx.imeComposing)
        return EscapeAction::IgnoreIme;
    if (ctx.inlineFieldFocused)
        return EscapeAction::ExitInlineField;
    if (ctx.dropdownOpen)
        return EscapeAction::DismissDropdown;
    if (ctx.subDrawerOrConfirmOpen)
        return EscapeAction::CloseSubDrawer;
    if (ctx.hasQuery)
        return EscapeAction::ClearSearchQuery;
    if (ctx.searchFocused)
        return EscapeAction::BlurSearch;
    return EscapeAction::CloseSidebar;
}

struct CollapseStore {
    std::set<std::string, std::less<>> userCollapsed;
    std::set<std::string, std::less<>> searchTempExpanded;

    bool isUserCollapsed(std::string_view key) const { return userCollapsed.contains(key); }

    bool isEffectivelyExpanded(std::string_view key, bool searchActive) const {
        if (!userCollapsed.contains(key))
            return true;
        return searchActive && searchTempExpanded.contains(key);
    }

    void setUserExpanded(std::string_view key, bool expanded) {
        if (expanded)
            userCollapsed.erase(std::string(key));
        else
            userCollapsed.insert(std::string(key));
        searchTempExpanded.erase(std::string(key));
    }

    void setSearchMatched(std::string_view key, bool matched) {
        if (matched && userCollapsed.contains(key))
            searchTempExpanded.insert(std::string(key));
        else
            searchTempExpanded.erase(std::string(key));
    }

    void clearSearchOverrides() { searchTempExpanded.clear(); }
};

inline std::vector<std::string> mergeSectionOrder(const std::vector<std::string> &defaults,
                                                  const nlohmann::json &storedArray) {
    if (!storedArray.is_array())
        return defaults;
    std::vector<std::string> merged;
    merged.reserve(defaults.size());
    for (const auto &item : storedArray) {
        if (!item.is_string())
            continue;
        std::string k = item.get<std::string>();
        if (std::ranges::find(defaults, k) != defaults.end() && std::ranges::find(merged, k) == merged.end())
            merged.push_back(std::move(k));
    }
    for (const auto &k : defaults)
        if (std::ranges::find(merged, k) == merged.end())
            merged.push_back(k);
    return merged;
}

inline std::set<std::string, std::less<>> parseCollapsedKeys(const std::vector<std::string> &validKeys,
                                                             const nlohmann::json &storedArray) {
    std::set<std::string, std::less<>> out;
    if (!storedArray.is_array())
        return out;
    for (const auto &item : storedArray) {
        if (!item.is_string())
            continue;
        std::string k = item.get<std::string>();
        if (std::ranges::find(validKeys, k) != validKeys.end())
            out.insert(std::move(k));
    }
    return out;
}

inline nlohmann::ordered_json serializeCollapsedMap(
    const std::map<std::string, std::set<std::string, std::less<>>> &byPage) {
    nlohmann::ordered_json obj = nlohmann::ordered_json::object();
    for (const auto &[pageKey, keys] : byPage) {
        if (keys.empty())
            continue;
        nlohmann::ordered_json arr = nlohmann::ordered_json::array();
        for (const auto &k : keys)
            arr.push_back(k);
        obj[pageKey] = std::move(arr);
    }
    return obj;
}

struct SearchHit {
    int pageIdx = 0;
    std::string sectionKey;
    std::string itemKey;
    int rowIndex = -1;
    std::string title;
    std::string subtitle;
    std::string stateText;
    std::string iconRel;
    std::string targetDate; // optional: Calendar event YYYY-MM-DD
    bool accentState = false;
};

} // namespace sidebar
