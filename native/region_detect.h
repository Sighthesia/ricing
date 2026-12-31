#pragma once

#include "niri.h"
#include "screencopy.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace capture {

enum class DetectedKind : std::uint8_t {
    Element = 0,
    Window = 1,
    WorkArea = 2,
    Monitor = 3,
};

struct DetectedRegion {
    LogicalRect rect{}; // Global logical coordinates.
    DetectedKind kind = DetectedKind::Element;
    std::string label;
    float score = 0.f;
    std::uint64_t niriWindowId = 0;
};

struct OutputInsets {
    std::string connectorName;
    int top = 0;
    int bottom = 0;
};

struct DetectedScene {
    std::vector<DetectedRegion> regions;
    std::vector<int> snapLinesX;
    std::vector<int> snapLinesY;

    // Returns deduplicated hierarchy of regions containing (globalX, globalY),
    // ordered from tightest (innermost element/panel) to broadest (monitor).
    std::vector<const DetectedRegion *> hierarchyAt(double globalX, double globalY) const;

    // Snaps a single coordinate to the nearest prominent guide line within thresholdPx.
    int snapX(double x, double thresholdPx = 6.0) const;
    int snapY(double y, double thresholdPx = 6.0) const;
};

// Detects smart selectable regions across all frozen outputs by fusing:
//  1) Monitor & work-area bounds (excluding top/bottom bar insets)
//  2) Niri active-workspace window geometry (exact floating coords + tiled size matching)
//  3) Fast visual axis-aligned window/pane/card/element boundary detection
DetectedScene detectSmartRegions(const std::vector<FrozenOutput> &frozen, const Niri *niri,
                                 const std::vector<OutputInsets> &insets, bool sensitive = false);

// Best-effort focused window rect in global logical coordinates on Niri,
// fusing exact floating coordinates and visual size-matched tiled windows.
std::optional<LogicalRect> resolveFocusedWindowRect(const std::vector<FrozenOutput> &frozen, const Niri &niri,
                                                    const std::vector<OutputInsets> &insets);

} // namespace capture
