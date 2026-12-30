#include "screenshot_annotate.h"

#include <algorithm>
#include <cairo.h>
#include <cmath>
#include <cstring>
#include <numbers>

namespace capture {
namespace {

AnnotPoint snapAngle45(AnnotPoint start, AnnotPoint end) {
    const double dx = end.x - start.x;
    const double dy = end.y - start.y;
    const double dist = std::hypot(dx, dy);
    if (dist < 1e-3)
        return end;
    const double step = std::numbers::pi / 4.0;
    const double snapped = std::round(std::atan2(dy, dx) / step) * step;
    return {start.x + std::cos(snapped) * dist, start.y + std::sin(snapped) * dist};
}

AnnotPoint snapSquare(AnnotPoint start, AnnotPoint end) {
    const double dx = end.x - start.x;
    const double dy = end.y - start.y;
    const double side = std::max(std::abs(dx), std::abs(dy));
    return {start.x + (dx < 0 ? -side : side), start.y + (dy < 0 ? -side : side)};
}

// Apply block mosaic onto dst (RGBA8) sampling from src (RGBA8) along a stroke or box.
void applyMosaicBlock(PixelImage &dst, const PixelImage &src, int rx0, int ry0, int rx1, int ry1, int block) {
    if (dst.empty() || src.empty() || dst.width != src.width || dst.height != src.height)
        return;
    block = std::max(6, block);
    rx0 = std::clamp(rx0, 0, dst.width);
    ry0 = std::clamp(ry0, 0, dst.height);
    rx1 = std::clamp(rx1, rx0, dst.width);
    ry1 = std::clamp(ry1, ry0, dst.height);
    if (rx1 <= rx0 || ry1 <= ry0)
        return;

    const int bxStart = (rx0 / block) * block;
    const int byStart = (ry0 / block) * block;
    for (int by = byStart; by < ry1; by += block) {
        const int yEnd = std::min(dst.height, by + block);
        for (int bx = bxStart; bx < rx1; bx += block) {
            const int xEnd = std::min(dst.width, bx + block);
            std::uint64_t sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int y = by; y < yEnd; ++y) {
                const auto *row = src.rgba.data() + static_cast<std::size_t>(y) * src.width * 4U;
                for (int x = bx; x < xEnd; ++x) {
                    sr += row[x * 4U + 0];
                    sg += row[x * 4U + 1];
                    sb += row[x * 4U + 2];
                    ++cnt;
                }
            }
            if (cnt == 0)
                continue;
            const auto r = static_cast<std::uint8_t>(sr / cnt);
            const auto g = static_cast<std::uint8_t>(sg / cnt);
            const auto b = static_cast<std::uint8_t>(sb / cnt);
            const int wy0 = std::max(by, ry0), wy1 = std::min(yEnd, ry1);
            const int wx0 = std::max(bx, rx0), wx1 = std::min(xEnd, rx1);
            for (int y = wy0; y < wy1; ++y) {
                auto *row = dst.rgba.data() + static_cast<std::size_t>(y) * dst.width * 4U;
                for (int x = wx0; x < wx1; ++x) {
                    row[x * 4U + 0] = r;
                    row[x * 4U + 1] = g;
                    row[x * 4U + 2] = b;
                    row[x * 4U + 3] = 255;
                }
            }
        }
    }
}

void drawMosaicItem(PixelImage &dst, const PixelImage &src, const AnnotItem &item, double sx, double sy) {
    if (item.points.empty())
        return;
    const double avgScale = 0.5 * (sx + sy);
    const int block = std::max(8, static_cast<int>(std::lround((item.width * 2.2 + 4.0) * avgScale)));
    if (item.points.size() == 2) {
        const int x0 = static_cast<int>(std::floor(std::min(item.points[0].x, item.points[1].x) * sx));
        const int y0 = static_cast<int>(std::floor(std::min(item.points[0].y, item.points[1].y) * sy));
        const int x1 = static_cast<int>(std::ceil(std::max(item.points[0].x, item.points[1].x) * sx));
        const int y1 = static_cast<int>(std::ceil(std::max(item.points[0].y, item.points[1].y) * sy));
        applyMosaicBlock(dst, src, x0, y0, x1, y1, block);
    }
}

void drawCairoItem(cairo_t *cr, const AnnotItem &item, double sx, double sy) {
    if (item.points.empty() || item.tool == AnnotTool::Mosaic || item.tool == AnnotTool::Select)
        return;
    const double avgScale = 0.5 * (sx + sy);
    const double strokeW = std::max(1.0, item.width * avgScale);
    cairo_save(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

    if (item.tool == AnnotTool::Highlighter) {
        cairo_set_source_rgba(cr, item.color.r, item.color.g, item.color.b, 0.34);
        cairo_set_line_width(cr, strokeW * 3.2);
    } else {
        cairo_set_source_rgba(cr, item.color.r, item.color.g, item.color.b, item.color.a);
        cairo_set_line_width(cr, strokeW);
    }

    switch (item.tool) {
    case AnnotTool::Brush:
    case AnnotTool::Highlighter: {
        cairo_move_to(cr, item.points.front().x * sx, item.points.front().y * sy);
        if (item.points.size() == 1) {
            cairo_line_to(cr, item.points.front().x * sx + 0.1, item.points.front().y * sy);
        } else {
            for (std::size_t i = 1; i < item.points.size(); ++i)
                cairo_line_to(cr, item.points[i].x * sx, item.points[i].y * sy);
        }
        cairo_stroke(cr);
        break;
    }
    case AnnotTool::Line: {
        if (item.points.size() >= 2) {
            cairo_move_to(cr, item.points.front().x * sx, item.points.front().y * sy);
            cairo_line_to(cr, item.points.back().x * sx, item.points.back().y * sy);
            cairo_stroke(cr);
        }
        break;
    }
    case AnnotTool::Rectangle: {
        if (item.points.size() >= 2) {
            const double x0 = std::min(item.points.front().x, item.points.back().x) * sx;
            const double y0 = std::min(item.points.front().y, item.points.back().y) * sy;
            const double w = std::abs(item.points.back().x - item.points.front().x) * sx;
            const double h = std::abs(item.points.back().y - item.points.front().y) * sy;
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
            cairo_rectangle(cr, x0, y0, w, h);
            cairo_stroke(cr);
        }
        break;
    }
    case AnnotTool::Arrow: {
        if (item.points.size() >= 2) {
            const double x0 = item.points.front().x * sx;
            const double y0 = item.points.front().y * sy;
            const double x1 = item.points.back().x * sx;
            const double y1 = item.points.back().y * sy;
            const double dx = x1 - x0;
            const double dy = y1 - y0;
            const double len = std::hypot(dx, dy);
            if (len < 1.0)
                break;
            const double angle = std::atan2(dy, dx);
            const double headLen = std::clamp(strokeW * 4.2, 12.0 * avgScale, len * 0.65);
            const double headHalf = headLen * 0.42;
            const double shaftEndX = x1 - std::cos(angle) * headLen * 0.72;
            const double shaftEndY = y1 - std::sin(angle) * headLen * 0.72;

            cairo_move_to(cr, x0, y0);
            cairo_line_to(cr, shaftEndX, shaftEndY);
            cairo_stroke(cr);

            const double baseX = x1 - std::cos(angle) * headLen;
            const double baseY = y1 - std::sin(angle) * headLen;
            const double perpX = -std::sin(angle) * headHalf;
            const double perpY = std::cos(angle) * headHalf;
            cairo_move_to(cr, x1, y1);
            cairo_line_to(cr, baseX + perpX, baseY + perpY);
            cairo_line_to(cr, baseX - perpX, baseY - perpY);
            cairo_close_path(cr);
            cairo_fill(cr);
        }
        break;
    }
    default:
        break;
    }

    cairo_restore(cr);
}

// Convert Cairo premultiplied ARGB32 (BGRA in little-endian memory) onto straight RGBA8 target.
void blendCairoSurfaceOntoRgba(PixelImage &dst, const std::uint8_t *cairoData, int stride) {
    for (int y = 0; y < dst.height; ++y) {
        const auto *srcRow = cairoData + static_cast<std::size_t>(y) * stride;
        auto *dstRow = dst.rgba.data() + static_cast<std::size_t>(y) * dst.width * 4U;
        for (int x = 0; x < dst.width; ++x) {
            const unsigned sa = srcRow[x * 4U + 3];
            if (sa == 0)
                continue;
            // Cairo ARGB32 little-endian: B=0, G=1, R=2, A=3 (premultiplied)
            const unsigned sr = srcRow[x * 4U + 2];
            const unsigned sg = srcRow[x * 4U + 1];
            const unsigned sb = srcRow[x * 4U + 0];
            auto *d = dstRow + x * 4U;
            if (sa == 255) {
                d[0] = static_cast<std::uint8_t>(sr);
                d[1] = static_cast<std::uint8_t>(sg);
                d[2] = static_cast<std::uint8_t>(sb);
                d[3] = 255;
            } else {
                const unsigned invA = 255U - sa;
                const unsigned da = d[3];
                const unsigned outA = sa + ((da * invA + 127U) / 255U);
                if (outA == 0) {
                    d[0] = d[1] = d[2] = d[3] = 0;
                } else {
                    const unsigned pr = sr * 255U + (d[0] * da * invA + 127U) / 255U;
                    const unsigned pg = sg * 255U + (d[1] * da * invA + 127U) / 255U;
                    const unsigned pb = sb * 255U + (d[2] * da * invA + 127U) / 255U;
                    d[0] = static_cast<std::uint8_t>(std::min(255U, (pr + outA / 2U) / outA));
                    d[1] = static_cast<std::uint8_t>(std::min(255U, (pg + outA / 2U) / outA));
                    d[2] = static_cast<std::uint8_t>(std::min(255U, (pb + outA / 2U) / outA));
                    d[3] = static_cast<std::uint8_t>(std::min(255U, outA));
                }
            }
        }
    }
}

} // namespace

void AnnotationDoc::clear() {
    items_.clear();
    redo_.clear();
    active_ = false;
    activeItem_ = {};
}

void AnnotationDoc::beginStroke(AnnotTool tool, Color color, double width, AnnotPoint start) {
    if (tool == AnnotTool::Select)
        return;
    active_ = true;
    activeItem_ = AnnotItem{.tool = tool, .color = color, .width = width, .points = {start}};
    if (tool != AnnotTool::Brush && tool != AnnotTool::Highlighter)
        activeItem_.points.push_back(start);
}

void AnnotationDoc::updateStroke(AnnotPoint pt, bool constrainShift) {
    if (!active_ || activeItem_.points.empty())
        return;
    if (activeItem_.tool == AnnotTool::Brush || activeItem_.tool == AnnotTool::Highlighter) {
        const auto &last = activeItem_.points.back();
        if (std::hypot(pt.x - last.x, pt.y - last.y) >= 2.0)
            activeItem_.points.push_back(pt);
        return;
    }
    if (constrainShift) {
        if (activeItem_.tool == AnnotTool::Line || activeItem_.tool == AnnotTool::Arrow)
            pt = snapAngle45(activeItem_.points.front(), pt);
        else if (activeItem_.tool == AnnotTool::Rectangle || activeItem_.tool == AnnotTool::Mosaic)
            pt = snapSquare(activeItem_.points.front(), pt);
    }
    if (activeItem_.points.size() < 2)
        activeItem_.points.push_back(pt);
    else
        activeItem_.points[1] = pt;
}

void AnnotationDoc::endStroke() {
    if (!active_)
        return;
    active_ = false;
    bool keep = false;
    if (activeItem_.tool == AnnotTool::Brush || activeItem_.tool == AnnotTool::Highlighter) {
        keep = !activeItem_.points.empty();
    } else if (activeItem_.points.size() >= 2) {
        keep = std::hypot(activeItem_.points[1].x - activeItem_.points[0].x,
                          activeItem_.points[1].y - activeItem_.points[0].y) >= 3.0;
    }
    if (keep) {
        items_.push_back(std::move(activeItem_));
        redo_.clear();
    }
    activeItem_ = {};
}

void AnnotationDoc::cancelStroke() {
    active_ = false;
    activeItem_ = {};
}

bool AnnotationDoc::undo() {
    if (items_.empty())
        return false;
    redo_.push_back(std::move(items_.back()));
    items_.pop_back();
    return true;
}

bool AnnotationDoc::redo() {
    if (redo_.empty())
        return false;
    items_.push_back(std::move(redo_.back()));
    redo_.pop_back();
    return true;
}

PixelImage rasterizeAnnotationOverlay(const AnnotationDoc &doc, const PixelImage *baseCrop, int logicalW, int logicalH,
                                      int targetW, int targetH) {
    PixelImage out;
    if (logicalW <= 0 || logicalH <= 0 || targetW <= 0 || targetH <= 0)
        return out;
    out.width = targetW;
    out.height = targetH;
    out.rgba.assign(static_cast<std::size_t>(targetW) * targetH * 4U, 0);

    const double sx = static_cast<double>(targetW) / static_cast<double>(logicalW);
    const double sy = static_cast<double>(targetH) / static_cast<double>(logicalH);

    // 1. Mosaic strokes (sampled from baseCrop when dimensions match).
    if (baseCrop && !baseCrop->empty() && baseCrop->width == targetW && baseCrop->height == targetH) {
        for (const auto &item : doc.items())
            if (item.tool == AnnotTool::Mosaic)
                drawMosaicItem(out, *baseCrop, item, sx, sy);
        if (const auto *act = doc.activeItem(); act && act->tool == AnnotTool::Mosaic)
            drawMosaicItem(out, *baseCrop, *act, sx, sy);
    }

    // 2. Vector annotations via Cairo.
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, targetW, targetH);
    if (!surface || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        if (surface)
            cairo_surface_destroy(surface);
        return out;
    }
    cairo_t *cr = cairo_create(surface);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    for (const auto &item : doc.items())
        drawCairoItem(cr, item, sx, sy);
    if (const auto *act = doc.activeItem())
        drawCairoItem(cr, *act, sx, sy);
    cairo_surface_flush(surface);

    const auto *data = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    if (data)
        blendCairoSurfaceOntoRgba(out, data, stride);

    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    return out;
}

void compositeAnnotationsOntoImage(PixelImage &image, const AnnotationDoc &doc, int logicalW, int logicalH) {
    if (image.empty() || doc.empty() || logicalW <= 0 || logicalH <= 0)
        return;
    const double sx = static_cast<double>(image.width) / static_cast<double>(logicalW);
    const double sy = static_cast<double>(image.height) / static_cast<double>(logicalH);

    // Snapshot original pixels so overlapping mosaic blocks sample cleanly.
    const bool hasMosaic =
        std::ranges::any_of(doc.items(), [](const AnnotItem &it) { return it.tool == AnnotTool::Mosaic; }) ||
        (doc.activeItem() && doc.activeItem()->tool == AnnotTool::Mosaic);
    if (hasMosaic) {
        const PixelImage sourceCopy = image;
        for (const auto &item : doc.items())
            if (item.tool == AnnotTool::Mosaic)
                drawMosaicItem(image, sourceCopy, item, sx, sy);
        if (const auto *act = doc.activeItem(); act && act->tool == AnnotTool::Mosaic)
            drawMosaicItem(image, sourceCopy, *act, sx, sy);
    }

    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, image.width, image.height);
    if (!surface || cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        if (surface)
            cairo_surface_destroy(surface);
        return;
    }
    cairo_t *cr = cairo_create(surface);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    for (const auto &item : doc.items())
        drawCairoItem(cr, item, sx, sy);
    if (const auto *act = doc.activeItem())
        drawCairoItem(cr, *act, sx, sy);
    cairo_surface_flush(surface);

    const auto *data = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    if (data)
        blendCairoSurfaceOntoRgba(image, data, stride);

    cairo_destroy(cr);
    cairo_surface_destroy(surface);
}

} // namespace capture
