#pragma once
#include "device_state.h"
#include "style.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sidebar_chart {

struct RgbaBitmap {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

inline void blendPixel(std::vector<uint8_t> &buf, int w, int h, int x, int y, Color c, float alpha) {
    if (x < 0 || y < 0 || x >= w || y >= h || alpha <= 0.001f)
        return;
    const float sa = std::clamp(alpha * c.a, 0.f, 1.f);
    if (sa <= 0.001f)
        return;
    const size_t idx = (size_t(y) * size_t(w) + size_t(x)) * 4;
    const float dr = buf[idx] / 255.f;
    const float dg = buf[idx + 1] / 255.f;
    const float db = buf[idx + 2] / 255.f;
    const float da = buf[idx + 3] / 255.f;
    const float outA = sa + da * (1.f - sa);
    if (outA <= 0.0001f)
        return;
    const float outR = (c.r * sa + dr * da * (1.f - sa)) / outA;
    const float outG = (c.g * sa + dg * da * (1.f - sa)) / outA;
    const float outB = (c.b * sa + db * da * (1.f - sa)) / outA;
    buf[idx] = uint8_t(std::clamp<long>(std::lround(outR * 255.f), 0, 255));
    buf[idx + 1] = uint8_t(std::clamp<long>(std::lround(outG * 255.f), 0, 255));
    buf[idx + 2] = uint8_t(std::clamp<long>(std::lround(outB * 255.f), 0, 255));
    buf[idx + 3] = uint8_t(std::clamp<long>(std::lround(outA * 255.f), 0, 255));
}

inline void drawLineAA(std::vector<uint8_t> &buf, int w, int h, float x0, float y0, float x1, float y1,
                       float halfWidth, Color c, float alpha = 1.f) {
    const float minX = std::floor(std::min(x0, x1) - halfWidth - 1.5f);
    const float maxX = std::ceil(std::max(x0, x1) + halfWidth + 1.5f);
    const float minY = std::floor(std::min(y0, y1) - halfWidth - 1.5f);
    const float maxY = std::ceil(std::max(y0, y1) + halfWidth + 1.5f);
    const float dx = x1 - x0, dy = y1 - y0;
    const float len2 = dx * dx + dy * dy;
    for (int py = std::max(0, int(minY)); py <= std::min(h - 1, int(maxY)); ++py) {
        const float cy = float(py) + 0.5f;
        for (int px = std::max(0, int(minX)); px <= std::min(w - 1, int(maxX)); ++px) {
            const float cx = float(px) + 0.5f;
            float t = len2 > 1e-6f ? std::clamp(((cx - x0) * dx + (cy - y0) * dy) / len2, 0.f, 1.f) : 0.f;
            const float sx = x0 + t * dx;
            const float sy = y0 + t * dy;
            const float d = std::hypotf(cx - sx, cy - sy);
            const float cov = std::clamp(halfWidth + 0.65f - d, 0.f, 1.f);
            if (cov > 0.f)
                blendPixel(buf, w, h, px, py, c, alpha * cov);
        }
    }
}

inline void drawCircleAA(std::vector<uint8_t> &buf, int w, int h, float cx, float cy, float radius, Color c,
                         float alpha = 1.f) {
    const int x0 = std::max(0, int(std::floor(cx - radius - 1.5f)));
    const int x1 = std::min(w - 1, int(std::ceil(cx + radius + 1.5f)));
    const int y0 = std::max(0, int(std::floor(cy - radius - 1.5f)));
    const int y1 = std::min(h - 1, int(std::ceil(cy + radius + 1.5f)));
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const float d = std::hypotf(float(px) + 0.5f - cx, float(py) + 0.5f - cy);
            const float cov = std::clamp(radius + 0.6f - d, 0.f, 1.f);
            if (cov > 0.f)
                blendPixel(buf, w, h, px, py, c, alpha * cov);
        }
    }
}

// Rasterize BatteryLogic.buildHistorySvg faithfully into straight RGBA pixels:
// 5 horizontal gridlines (dashed at 25/50/75%), per-phase translucent area fill,
// 2px phase-colored polyline segments, and 3.5px tail dot.
inline RgbaBitmap renderBatteryChartRgba(const std::vector<DeviceState::BatteryHistoryPoint> &points, int w, int h,
                                         Color gridColor, Color chargeColor, Color dischargeColor) {
    RgbaBitmap bmp;
    bmp.width = std::max(120, w);
    bmp.height = std::max(80, h);
    bmp.rgba.assign(size_t(bmp.width) * size_t(bmp.height) * 4, 0);

    const float padX = 6.f, padY = 8.f;
    const float plotW = std::max(10.f, float(bmp.width) - padX * 2.f);
    const float plotH = std::max(10.f, float(bmp.height) - padY * 2.f);

    // 5 horizontal guide lines: 0, 25, 50, 75, 100
    for (int level : {0, 25, 50, 75, 100}) {
        const int gy = int(std::lround(padY + plotH * (1.f - float(level) / 100.f)));
        const bool dashed = (level != 0 && level != 100);
        for (int px = int(padX); px <= int(bmp.width - padX); ++px) {
            if (dashed && (((px - int(padX)) / 3) % 2 == 1))
                continue;
            blendPixel(bmp.rgba, bmp.width, bmp.height, px, gy, gridColor, 0.35f);
        }
    }

    if (points.empty())
        return bmp;

    const auto isCharge = [](int st) { return st == 1 || st == 4; };
    if (points.size() == 1) {
        const float sy = padY + plotH * (1.f - float(points[0].value) / 100.f);
        const Color col = isCharge(points[0].state) ? chargeColor : dischargeColor;
        drawLineAA(bmp.rgba, bmp.width, bmp.height, padX, sy, float(bmp.width) - padX, sy, 1.f, col, 1.f);
        drawCircleAA(bmp.rgba, bmp.width, bmp.height, float(bmp.width) - padX, sy, 3.5f, col, 1.f);
        return bmp;
    }

    const int64_t minTs = points.front().ts;
    const int64_t span = std::max<int64_t>(1, points.back().ts - minTs);
    struct Pt {
        float x, y;
        bool chg;
    };
    std::vector<Pt> coords;
    coords.reserve(points.size());
    for (const auto &pt : points) {
        const float x = padX + float(double(pt.ts - minTs) / double(span)) * plotW;
        const float y = padY + plotH * (1.f - float(pt.value) / 100.f);
        coords.push_back({x, y, isCharge(pt.state)});
    }

    const float baseY = padY + plotH;
    // Translucent area fill evaluated once per integer pixel column (zero seam overlap!)
    const int minPx = std::max(0, int(std::ceil(coords.front().x - 0.5f)));
    const int maxPx = std::min(bmp.width - 1, int(std::floor(coords.back().x - 0.5f)));
    size_t segIdx = 1;
    for (int px = minPx; px <= maxPx; ++px) {
        const float cx = float(px) + 0.5f;
        while (segIdx + 1 < coords.size() && coords[segIdx].x < cx)
            ++segIdx;
        const Pt &a = coords[segIdx - 1];
        const Pt &b = coords[segIdx];
        const Color col = b.chg ? chargeColor : dischargeColor;
        const float spanX = std::max(1e-4f, b.x - a.x);
        const float t = std::clamp((cx - a.x) / spanX, 0.f, 1.f);
        const float topY = a.y + (b.y - a.y) * t;
        const int yStart = std::max(0, int(std::floor(topY)));
        const int yEnd = std::min(bmp.height - 1, int(std::floor(baseY)));
        for (int py = yStart; py <= yEnd; ++py) {
            float cov = 1.f;
            if (float(py) < topY)
                cov = std::clamp(float(py) + 1.f - topY, 0.f, 1.f);
            blendPixel(bmp.rgba, bmp.width, bmp.height, px, py, col, 0.14f * cov);
        }
    }

    // 2px phase-colored polyline strokes
    for (size_t s = 1; s < coords.size(); ++s) {
        const Color col = coords[s].chg ? chargeColor : dischargeColor;
        drawLineAA(bmp.rgba, bmp.width, bmp.height, coords[s - 1].x, coords[s - 1].y, coords[s].x, coords[s].y, 1.0f,
                   col, 1.f);
    }

    // Tail sample dot
    const Pt &tail = coords.back();
    drawCircleAA(bmp.rgba, bmp.width, bmp.height, tail.x, tail.y, 3.5f, tail.chg ? chargeColor : dischargeColor, 1.f);
    return bmp;
}

} // namespace sidebar_chart
