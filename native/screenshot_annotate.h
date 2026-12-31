#pragma once

#include "render/core/color.h"
#include "screencopy.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace capture {

enum class AnnotTool : std::uint8_t {
    Select = 0,
    Rectangle,
    Arrow,
    Line,
    Brush,
    Highlighter,
    Mosaic,
};

struct AnnotPoint {
    double x = 0.0; // Logical pixels relative to selected region origin.
    double y = 0.0;
};

struct AnnotItem {
    AnnotTool tool = AnnotTool::Brush;
    Color color{0.96f, 0.22f, 0.33f, 1.0f};
    double width = 4.0; // Logical px (or mosaic block size)
    std::vector<AnnotPoint> points;
};

inline constexpr std::array<Color, 6> kAnnotSwatches = {{
    Color{0.96f, 0.22f, 0.33f, 1.0f}, // Crimson Red
    Color{1.00f, 0.72f, 0.14f, 1.0f}, // Amber Gold
    Color{0.21f, 0.83f, 0.42f, 1.0f}, // Emerald Green
    Color{0.20f, 0.68f, 1.00f, 1.0f}, // Sky Cyan
    Color{0.463f, 0.357f, 1.00f, 1.0f}, // Lazer Accent (#765BFF)
    Color{1.00f, 1.00f, 1.00f, 1.0f}, // Pure White
}};

inline constexpr std::array<double, 3> kAnnotSizePresets = {{2.5, 4.5, 8.0}};

class AnnotationDoc {
  public:
    void clear();
    bool empty() const noexcept { return items_.empty() && !active_; }
    bool canUndo() const noexcept { return !items_.empty(); }
    bool canRedo() const noexcept { return !redo_.empty(); }
    const std::vector<AnnotItem> &items() const noexcept { return items_; }

    void beginStroke(AnnotTool tool, Color color, double width, AnnotPoint start);
    void updateStroke(AnnotPoint pt, bool constrainShift);
    void endStroke();
    void cancelStroke();

    bool undo();
    bool redo();

    bool hasActive() const noexcept { return active_; }
    const AnnotItem *activeItem() const noexcept { return active_ ? &activeItem_ : nullptr; }

  private:
    std::vector<AnnotItem> items_;
    std::vector<AnnotItem> redo_;
    bool active_ = false;
    AnnotItem activeItem_;
};

// Renders all committed + active annotations into a region-sized RGBA overlay buffer
// (for live GPU preview on top of the frozen cutout). Mosaic strokes sample `baseCrop`
// so live pixelation matches the final export pixel-for-pixel.
PixelImage rasterizeAnnotationOverlay(const AnnotationDoc &doc, const PixelImage *baseCrop, int logicalW, int logicalH,
                                      int targetW, int targetH);

// Composites all annotations directly onto a native-resolution cropped screenshot in-place.
void compositeAnnotationsOntoImage(PixelImage &image, const AnnotationDoc &doc, int logicalW, int logicalH);

} // namespace capture
