#include "region_detect.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <unordered_set>

namespace capture {
namespace {

constexpr int kMaxGridDim = 640;
constexpr int kMinLogicalW = 36;
constexpr int kMinLogicalH = 26;

struct Grid {
    int w = 0;
    int h = 0;
    int logicalW = 0;
    int logicalH = 0;
    double scaleX = 1.0; // grid px per logical px
    double scaleY = 1.0;
    std::vector<std::uint8_t> rgb; // 3 bytes per pixel
    std::vector<std::uint8_t> gx;  // vertical border strength at (x, y): diff vs (x-1, y)
    std::vector<std::uint8_t> gy;  // horizontal border strength at (x, y): diff vs (x, y-1)

    std::uint8_t edgeH(int x, int y) const { return gy[static_cast<std::size_t>(y) * w + x]; }
    std::uint8_t edgeV(int x, int y) const { return gx[static_cast<std::size_t>(y) * w + x]; }
};

Grid buildGrid(const FrozenOutput &out) {
    Grid g;
    g.logicalW = out.logicalWidth;
    g.logicalH = out.logicalHeight;
    if (out.image.empty() || g.logicalW <= 0 || g.logicalH <= 0)
        return g;
    const double ratio = std::min(1.0, static_cast<double>(kMaxGridDim) / std::max(g.logicalW, g.logicalH));
    g.w = std::max(32, static_cast<int>(std::lround(g.logicalW * ratio)));
    g.h = std::max(32, static_cast<int>(std::lround(g.logicalH * ratio)));
    g.scaleX = static_cast<double>(g.w) / static_cast<double>(g.logicalW);
    g.scaleY = static_cast<double>(g.h) / static_cast<double>(g.logicalH);
    g.rgb.resize(static_cast<std::size_t>(g.w) * g.h * 3U);

    const int sw = out.image.width, sh = out.image.height;
    const double mapX = static_cast<double>(sw) / g.w;
    const double mapY = static_cast<double>(sh) / g.h;
    const auto *src = out.image.rgba.data();
    // 2x2 box-averaged sampling suppresses subpixel text noise while preserving crisp borders.
    for (int y = 0; y < g.h; ++y) {
        const int sy0 = std::clamp(static_cast<int>(y * mapY), 0, sh - 1);
        const int sy1 = std::clamp(static_cast<int>((y + 0.5) * mapY), 0, sh - 1);
        for (int x = 0; x < g.w; ++x) {
            const int sx0 = std::clamp(static_cast<int>(x * mapX), 0, sw - 1);
            const int sx1 = std::clamp(static_cast<int>((x + 0.5) * mapX), 0, sw - 1);
            const auto *p00 = src + (static_cast<std::size_t>(sy0) * sw + sx0) * 4U;
            const auto *p10 = src + (static_cast<std::size_t>(sy0) * sw + sx1) * 4U;
            const auto *p01 = src + (static_cast<std::size_t>(sy1) * sw + sx0) * 4U;
            const auto *p11 = src + (static_cast<std::size_t>(sy1) * sw + sx1) * 4U;
            auto *dst = g.rgb.data() + (static_cast<std::size_t>(y) * g.w + x) * 3U;
            for (int c = 0; c < 3; ++c)
                dst[c] = static_cast<std::uint8_t>((int(p00[c]) + p10[c] + p01[c] + p11[c] + 2) >> 2);
        }
    }

    g.gx.assign(static_cast<std::size_t>(g.w) * g.h, 0);
    g.gy.assign(static_cast<std::size_t>(g.w) * g.h, 0);
    for (int y = 1; y < g.h; ++y) {
        for (int x = 1; x < g.w; ++x) {
            const auto *cur = g.rgb.data() + (static_cast<std::size_t>(y) * g.w + x) * 3U;
            const auto *left = cur - 3;
            const auto *up = cur - static_cast<std::size_t>(g.w) * 3U;
            const int dx = std::max({std::abs(int(cur[0]) - left[0]), std::abs(int(cur[1]) - left[1]),
                                     std::abs(int(cur[2]) - left[2])});
            const int dy = std::max({std::abs(int(cur[0]) - up[0]), std::abs(int(cur[1]) - up[1]),
                                     std::abs(int(cur[2]) - up[2])});
            g.gx[static_cast<std::size_t>(y) * g.w + x] = static_cast<std::uint8_t>(std::min(255, dx));
            g.gy[static_cast<std::size_t>(y) * g.w + x] = static_cast<std::uint8_t>(std::min(255, dy));
        }
    }
    return g;
}

struct GridRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float score = 0.f;
};

struct SideStats {
    float support = 0.f;
    int breaks = 0;
};

SideStats sideStatsH(const Grid &g, int y, int x0, int x1, int thr) {
    if (x1 <= x0 || y < 1 || y >= g.h - 1)
        return {};
    int hits = 0;
    int breaks = 0;
    bool inHit = false;
    const int span = x1 - x0;
    for (int x = x0; x < x1; ++x) {
        const int v = std::max({int(g.edgeH(x, y)), int(g.edgeH(x, y - 1)), int(g.edgeH(x, y + 1))});
        const bool hit = v >= thr;
        if (hit) {
            ++hits;
        } else if (inHit) {
            ++breaks;
        }
        inHit = hit;
    }
    return {static_cast<float>(hits) / static_cast<float>(span), breaks};
}

SideStats sideStatsV(const Grid &g, int x, int y0, int y1, int thr) {
    if (y1 <= y0 || x < 1 || x >= g.w - 1)
        return {};
    int hits = 0;
    int breaks = 0;
    bool inHit = false;
    const int span = y1 - y0;
    for (int y = y0; y < y1; ++y) {
        const int v = std::max({int(g.edgeV(x, y)), int(g.edgeV(x - 1, y)), int(g.edgeV(x + 1, y))});
        const bool hit = v >= thr;
        if (hit) {
            ++hits;
        } else if (inHit) {
            ++breaks;
        }
        inHit = hit;
    }
    return {static_cast<float>(hits) / static_cast<float>(span), breaks};
}

float sideSupportH(const Grid &g, int y, int x0, int x1, int thr) {
    const int span = x1 - x0;
    if (span <= 0)
        return 0.f;
    const auto st = sideStatsH(g, y, x0, x1, thr);
    // Reject comb-like text lines that break repeatedly across letter/word gaps.
    if (st.breaks > std::max(3, span / 24))
        return 0.f;
    return st.support;
}

float sideSupportV(const Grid &g, int x, int y0, int y1, int thr) {
    const int span = y1 - y0;
    if (span <= 0)
        return 0.f;
    const auto st = sideStatsV(g, x, y0, y1, thr);
    if (st.breaks > std::max(3, span / 24))
        return 0.f;
    return st.support;
}

struct Segment {
    int pos = 0;
    int start = 0;
    int end = 0;
};

std::vector<Segment> extractHorizSegments(const Grid &g, int thr, int minLen) {
    std::vector<Segment> segs;
    for (int y = 2; y < g.h - 2; ++y) {
        int x = 1;
        while (x < g.w - 1) {
            if (g.edgeH(x, y) < thr) {
                ++x;
                continue;
            }
            const int start = x;
            int gap = 0;
            int lastHit = x;
            int hits = 0;
            int breaks = 0;
            bool inHit = false;
            while (x < g.w - 1) {
                if (g.edgeH(x, y) >= thr) {
                    lastHit = x;
                    ++hits;
                    gap = 0;
                    inHit = true;
                } else {
                    if (inHit) {
                        ++breaks;
                        inHit = false;
                    }
                    ++gap;
                    if (gap > 1)
                        break;
                }
                ++x;
            }
            const int span = lastHit - start + 1;
            if (span >= minLen && hits * 100 >= span * 82 && breaks <= std::max(2, span / 28))
                segs.push_back({y, start, lastHit + 1});
        }
    }
    // Deduplicate adjacent-row duplicate lines (keep strongest row within 2px).
    std::vector<Segment> merged;
    merged.reserve(segs.size());
    for (const auto &s : segs) {
        bool dup = false;
        for (auto &m : merged) {
            if (std::abs(m.pos - s.pos) <= 2) {
                const int ov = std::min(m.end, s.end) - std::max(m.start, s.start);
                const int minSpan = std::min(m.end - m.start, s.end - s.start);
                if (minSpan > 0 && ov * 10 >= minSpan * 7) {
                    m.start = std::min(m.start, s.start);
                    m.end = std::max(m.end, s.end);
                    dup = true;
                    break;
                }
            }
        }
        if (!dup)
            merged.push_back(s);
    }
    return merged;
}

std::vector<Segment> extractVertSegments(const Grid &g, int thr, int minLen) {
    std::vector<Segment> segs;
    for (int x = 2; x < g.w - 2; ++x) {
        int y = 1;
        while (y < g.h - 1) {
            if (g.edgeV(x, y) < thr) {
                ++y;
                continue;
            }
            const int start = y;
            int gap = 0;
            int lastHit = y;
            int hits = 0;
            int breaks = 0;
            bool inHit = false;
            while (y < g.h - 1) {
                if (g.edgeV(x, y) >= thr) {
                    lastHit = y;
                    ++hits;
                    gap = 0;
                    inHit = true;
                } else {
                    if (inHit) {
                        ++breaks;
                        inHit = false;
                    }
                    ++gap;
                    if (gap > 1)
                        break;
                }
                ++y;
            }
            const int span = lastHit - start + 1;
            if (span >= minLen && hits * 100 >= span * 82 && breaks <= std::max(2, span / 28))
                segs.push_back({x, start, lastHit + 1});
        }
    }
    std::vector<Segment> merged;
    merged.reserve(segs.size());
    for (const auto &s : segs) {
        bool dup = false;
        for (auto &m : merged) {
            if (std::abs(m.pos - s.pos) <= 2) {
                const int ov = std::min(m.end, s.end) - std::max(m.start, s.start);
                const int minSpan = std::min(m.end - m.start, s.end - s.start);
                if (minSpan > 0 && ov * 10 >= minSpan * 7) {
                    m.start = std::min(m.start, s.start);
                    m.end = std::max(m.end, s.end);
                    dup = true;
                    break;
                }
            }
        }
        if (!dup)
            merged.push_back(s);
    }
    return merged;
}

void detectSegmentBoxes(const Grid &g, std::vector<GridRect> &out, int edgeThr = 16) {
    const int kThr = edgeThr;
    const int minW = std::max(14, static_cast<int>(std::floor(kMinLogicalW * g.scaleX)));
    const int minH = std::max(12, static_cast<int>(std::floor(kMinLogicalH * g.scaleY)));
    auto hSegs = extractHorizSegments(g, kThr, minW);
    auto vSegs = extractVertSegments(g, kThr, minH);

    // Keep longest segments first to cap O(N^2) work cleanly on very noisy images.
    constexpr std::size_t kMaxSegs = 96;
    if (hSegs.size() > kMaxSegs) {
        std::ranges::nth_element(hSegs, hSegs.begin() + kMaxSegs, [](const Segment &a, const Segment &b) {
            return (a.end - a.start) > (b.end - b.start);
        });
        hSegs.resize(kMaxSegs);
    }
    if (vSegs.size() > kMaxSegs) {
        std::ranges::nth_element(vSegs, vSegs.begin() + kMaxSegs, [](const Segment &a, const Segment &b) {
            return (a.end - a.start) > (b.end - b.start);
        });
        vSegs.resize(kMaxSegs);
    }

    // Form candidate boxes from aligned H-pairs verified against vertical side support.
    for (std::size_t i = 0; i < hSegs.size(); ++i) {
        for (std::size_t j = i + 1; j < hSegs.size(); ++j) {
            const auto &a = hSegs[i];
            const auto &b = hSegs[j];
            const int y0 = std::min(a.pos, b.pos);
            const int y1 = std::max(a.pos, b.pos);
            if (y1 - y0 < minH)
                continue;
            const int x0 = std::max(a.start, b.start);
            const int x1 = std::min(a.end, b.end);
            const int span = x1 - x0;
            if (span < minW)
                continue;
            const int unionSpan = std::max(a.end, b.end) - std::min(a.start, b.start);
            if (unionSpan <= 0 || span * 10 < unionSpan * 6)
                continue;
            const float lSup = sideSupportV(g, x0, y0, y1, kThr);
            const float rSup = sideSupportV(g, x1 - 1, y0, y1, kThr);
            const float tSup = sideSupportH(g, y0, x0, x1, kThr);
            const float bSup = sideSupportH(g, y1, x0, x1, kThr);
            // Every interior side must have real edge support (only viewport edges may omit a border).
            const bool lOk = lSup >= 0.58f || x0 <= 2;
            const bool rOk = rSup >= 0.58f || x1 >= g.w - 2;
            const bool tOk = tSup >= 0.65f || y0 <= 2;
            const bool bOk = bSup >= 0.65f || y1 >= g.h - 2;
            const float avg = (lSup + rSup + tSup + bSup) * 0.25f;
            if (lOk && rOk && tOk && bOk && avg >= 0.62f)
                out.push_back({x0, y0, x1, y1, avg});
        }
    }

    // Symmetric pass from V-pairs (catches tall sidebars & tiled columns whose top/bottom hit monitor edge).
    for (std::size_t i = 0; i < vSegs.size(); ++i) {
        for (std::size_t j = i + 1; j < vSegs.size(); ++j) {
            const auto &a = vSegs[i];
            const auto &b = vSegs[j];
            const int x0 = std::min(a.pos, b.pos);
            const int x1 = std::max(a.pos, b.pos);
            if (x1 - x0 < minW)
                continue;
            const int y0 = std::max(a.start, b.start);
            const int y1 = std::min(a.end, b.end);
            const int span = y1 - y0;
            if (span < minH)
                continue;
            const int unionSpan = std::max(a.end, b.end) - std::min(a.start, b.start);
            if (unionSpan <= 0 || span * 10 < unionSpan * 6)
                continue;
            const float lSup = sideSupportV(g, x0, y0, y1, kThr);
            const float rSup = sideSupportV(g, x1, y0, y1, kThr);
            const float tSup = sideSupportH(g, y0, x0, x1, kThr);
            const float bSup = sideSupportH(g, y1 - 1, x0, x1, kThr);
            const bool lOk = lSup >= 0.65f || x0 <= 2;
            const bool rOk = rSup >= 0.65f || x1 >= g.w - 2;
            const bool tOk = tSup >= 0.58f || y0 <= 2;
            const bool bOk = bSup >= 0.58f || y1 >= g.h - 2;
            const float avg = (lSup + rSup + tSup + bSup) * 0.25f;
            if (lOk && rOk && tOk && bOk && avg >= 0.62f)
                out.push_back({x0, y0, x1, y1, avg});
        }
    }
}

// Recursive split-pane subdivision: finds full-span interior horizontal & vertical
// dividers inside a region (great for Niri tiled columns, IDE panes, browser layouts).
void subdividePanes(const Grid &g, int x0, int y0, int x1, int y1, int depth, std::vector<GridRect> &out) {
    if (depth <= 0)
        return;
    const int minW = std::max(28, static_cast<int>(std::floor(80 * g.scaleX)));
    const int minH = std::max(24, static_cast<int>(std::floor(64 * g.scaleY)));
    const int rw = x1 - x0;
    const int rh = y1 - y0;
    if (rw < minW * 2 && rh < minH * 2)
        return;

    constexpr int kDivThr = 14;
    std::vector<int> vSplits;
    if (rw >= minW * 2) {
        int lastX = x0;
        for (int x = x0 + minW; x <= x1 - minW; ++x) {
            const float sup = sideSupportV(g, x, y0 + 2, y1 - 2, kDivThr);
            if (sup >= 0.80f && x - lastX >= minW / 2) {
                // Pick local maximum within ±3px
                int bestX = x;
                float bestSup = sup;
                for (int nx = x + 1; nx <= std::min(x1 - minW, x + 3); ++nx) {
                    const float ns = sideSupportV(g, nx, y0 + 2, y1 - 2, kDivThr);
                    if (ns > bestSup) {
                        bestSup = ns;
                        bestX = nx;
                    }
                }
                vSplits.push_back(bestX);
                lastX = bestX;
                x = bestX + 4;
            }
        }
    }

    std::vector<int> hSplits;
    if (rh >= minH * 2) {
        int lastY = y0;
        for (int y = y0 + minH; y <= y1 - minH; ++y) {
            const float sup = sideSupportH(g, y, x0 + 2, x1 - 2, kDivThr);
            if (sup >= 0.80f && y - lastY >= minH / 2) {
                int bestY = y;
                float bestSup = sup;
                for (int ny = y + 1; ny <= std::min(y1 - minH, y + 3); ++ny) {
                    const float ns = sideSupportH(g, ny, x0 + 2, x1 - 2, kDivThr);
                    if (ns > bestSup) {
                        bestSup = ns;
                        bestY = ny;
                    }
                }
                hSplits.push_back(bestY);
                lastY = bestY;
                y = bestY + 4;
            }
        }
    }

    if (!vSplits.empty() && vSplits.size() <= 5) {
        int prev = x0;
        vSplits.push_back(x1);
        for (int sx : vSplits) {
            if (sx - prev >= minW) {
                out.push_back({prev, y0, sx, y1, 0.72f});
                subdividePanes(g, prev, y0, sx, y1, depth - 1, out);
            }
            prev = sx;
        }
    }
    if (!hSplits.empty() && hSplits.size() <= 5) {
        int prev = y0;
        hSplits.push_back(y1);
        for (int sy : hSplits) {
            if (sy - prev >= minH) {
                out.push_back({x0, prev, x1, sy, 0.70f});
                subdividePanes(g, x0, prev, x1, sy, depth - 1, out);
            }
            prev = sy;
        }
    }
}

// Connected edge-contour bounding boxes for floating dialogs, cards, thumbnails.
void detectContourBoxes(const Grid &g, std::vector<GridRect> &out, int edgeThr = 24) {
    const int cw = std::max(32, g.w / 2);
    const int ch = std::max(32, g.h / 2);
    std::vector<std::uint8_t> mask(static_cast<std::size_t>(cw) * ch, 0);
    const int kThr = edgeThr;
    for (int y = 0; y < ch; ++y) {
        for (int x = 0; x < cw; ++x) {
            int peak = 0;
            for (int dy = 0; dy < 2 && y * 2 + dy < g.h; ++dy) {
                for (int dx = 0; dx < 2 && x * 2 + dx < g.w; ++dx) {
                    const int gx = g.edgeV(x * 2 + dx, y * 2 + dy);
                    const int gy = g.edgeH(x * 2 + dx, y * 2 + dy);
                    peak = std::max({peak, gx, gy});
                }
            }
            if (peak >= kThr)
                mask[static_cast<std::size_t>(y) * cw + x] = 1;
        }
    }

    std::vector<std::uint8_t> visited(mask.size(), 0);
    std::queue<int> q;
    const int minW = std::max(10, static_cast<int>(std::floor(kMinLogicalW * g.scaleX * 0.5)));
    const int minH = std::max(8, static_cast<int>(std::floor(kMinLogicalH * g.scaleY * 0.5)));

    for (int y = 1; y < ch - 1; ++y) {
        for (int x = 1; x < cw - 1; ++x) {
            const int idx = y * cw + x;
            if (!mask[idx] || visited[idx])
                continue;
            visited[idx] = 1;
            q.push(idx);
            int bx0 = x, by0 = y, bx1 = x, by1 = y;
            int count = 0;
            while (!q.empty()) {
                const int cur = q.front();
                q.pop();
                ++count;
                const int cx = cur % cw;
                const int cy = cur / cw;
                bx0 = std::min(bx0, cx);
                by0 = std::min(by0, cy);
                bx1 = std::max(bx1, cx);
                by1 = std::max(by1, cy);
                static constexpr int kDx[4] = {-1, 1, 0, 0};
                static constexpr int kDy[4] = {0, 0, -1, 1};
                for (int d = 0; d < 4; ++d) {
                    const int nx = cx + kDx[d], ny = cy + kDy[d];
                    if (nx <= 0 || nx >= cw - 1 || ny <= 0 || ny >= ch - 1)
                        continue;
                    const int nIdx = ny * cw + nx;
                    if (mask[nIdx] && !visited[nIdx]) {
                        visited[nIdx] = 1;
                        q.push(nIdx);
                    }
                }
            }
            const int bw = bx1 - bx0 + 1;
            const int bh = by1 - by0 + 1;
            if (bw < minW || bh < minH || count < 18)
                continue;
            if (bw * bh > cw * ch * 92 / 100)
                continue;
            const int gx0 = std::clamp(bx0 * 2, 0, g.w - 1);
            const int gy0 = std::clamp(by0 * 2, 0, g.h - 1);
            const int gx1 = std::clamp((bx1 + 1) * 2, gx0 + 1, g.w);
            const int gy1 = std::clamp((by1 + 1) * 2, gy0 + 1, g.h);
            const float tSup = sideSupportH(g, gy0, gx0, gx1, 16);
            const float bSup = sideSupportH(g, gy1 - 1, gx0, gx1, 16);
            const float lSup = sideSupportV(g, gx0, gy0, gy1, 16);
            const float rSup = sideSupportV(g, gx1 - 1, gy0, gy1, 16);
            const float avg = (tSup + bSup + lSup + rSup) * 0.25f;
            if (std::min({tSup, bSup, lSup, rSup}) >= 0.40f && avg >= 0.56f)
                out.push_back({gx0, gy0, gx1, gy1, avg * 0.9f});
        }
    }
}

LogicalRect gridToGlobalLogical(const FrozenOutput &out, const Grid &g, const GridRect &r) {
    const int x0 = std::clamp(static_cast<int>(std::lround(r.x0 / g.scaleX)), 0, out.logicalWidth);
    const int y0 = std::clamp(static_cast<int>(std::lround(r.y0 / g.scaleY)), 0, out.logicalHeight);
    const int x1 = std::clamp(static_cast<int>(std::lround(r.x1 / g.scaleX)), x0, out.logicalWidth);
    const int y1 = std::clamp(static_cast<int>(std::lround(r.y1 / g.scaleY)), y0, out.logicalHeight);
    return {out.logicalX + x0, out.logicalY + y0, x1 - x0, y1 - y0};
}

// Snap coarse-grid candidate edges onto the exact full-resolution image gradients (±6 logical px).
// Eliminates the 2–5 logical px quantization drift from kMaxGridDim / contour downscaling on HiDPI displays.
void refineRectToImageEdges(const FrozenOutput &out, LogicalRect &lr) {
    if (out.image.empty() || out.logicalWidth <= 0 || out.logicalHeight <= 0 || !lr.valid())
        return;
    const int sw = out.image.width;
    const int sh = out.image.height;
    if (sw < 8 || sh < 8)
        return;

    const double sx = static_cast<double>(sw) / static_cast<double>(out.logicalWidth);
    const double sy = static_cast<double>(sh) / static_cast<double>(out.logicalHeight);
    const auto *rgba = out.image.rgba.data();

    int lx0 = lr.x - out.logicalX;
    int ly0 = lr.y - out.logicalY;
    int lx1 = lx0 + lr.width;
    int ly1 = ly0 + lr.height;

    constexpr int kSearchLogical = 6;
    constexpr int kSamples = 48;
    const int radX = std::clamp(static_cast<int>(std::ceil(kSearchLogical * sx)), 4, 16);
    const int radY = std::clamp(static_cast<int>(std::ceil(kSearchLogical * sy)), 4, 16);

    auto pxDiff = [&](int x0, int y0, int x1, int y1) -> int {
        const auto *a = rgba + (static_cast<std::size_t>(y0) * sw + x0) * 4U;
        const auto *b = rgba + (static_cast<std::size_t>(y1) * sw + x1) * 4U;
        return std::max({std::abs(int(a[0]) - int(b[0])), std::abs(int(a[1]) - int(b[1])),
                         std::abs(int(a[2]) - int(b[2]))});
    };

    auto refineVertical = [&](int logicalX, int spanY0, int spanY1, bool preferOuterMin) -> int {
        if (logicalX <= 1 || logicalX >= out.logicalWidth - 1)
            return logicalX;
        const int pySpan = spanY1 - spanY0;
        if (pySpan < 8)
            return logicalX;
        const int inset = std::max(2, pySpan / 12);
        const int yStart = std::clamp(spanY0 + inset, 0, sh - 1);
        const int yEnd = std::clamp(spanY1 - inset, yStart + 1, sh);
        const int center = std::clamp(static_cast<int>(std::lround(logicalX * sx)), 1, sw - 1);
        const int lo = std::max(1, center - radX);
        const int hi = std::min(sw - 1, center + radX);

        double bestScore = 0.0;
        int bestPos = center;
        std::vector<double> scores(static_cast<std::size_t>(hi - lo + 1), 0.0);

        for (int x = lo; x <= hi; ++x) {
            double sum = 0.0;
            int hits = 0;
            for (int i = 0; i < kSamples; ++i) {
                const int y = yStart + ((yEnd - yStart - 1) * i) / std::max(1, kSamples - 1);
                const int d = pxDiff(x, y, x - 1, y);
                sum += static_cast<double>(std::min(96, d));
                if (d >= 14)
                    ++hits;
            }
            const double avg = sum / static_cast<double>(kSamples);
            const double sup = static_cast<double>(hits) / static_cast<double>(kSamples);
            const double sc = avg * (0.35 + 0.65 * sup);
            scores[static_cast<std::size_t>(x - lo)] = sc;
            if (sc > bestScore) {
                bestScore = sc;
                bestPos = x;
            }
        }
        if (bestScore < 10.0)
            return logicalX;

        const double keepThr = bestScore * 0.86;
        if (preferOuterMin) {
            for (int x = lo; x <= hi; ++x) {
                if (scores[static_cast<std::size_t>(x - lo)] >= keepThr) {
                    bestPos = x;
                    break;
                }
            }
        } else {
            for (int x = hi; x >= lo; --x) {
                if (scores[static_cast<std::size_t>(x - lo)] >= keepThr) {
                    bestPos = x;
                    break;
                }
            }
        }
        return std::clamp(static_cast<int>(std::lround(bestPos / sx)), 0, out.logicalWidth);
    };

    auto refineHorizontal = [&](int logicalY, int spanX0, int spanX1, bool preferOuterMin) -> int {
        if (logicalY <= 1 || logicalY >= out.logicalHeight - 1)
            return logicalY;
        const int pxSpan = spanX1 - spanX0;
        if (pxSpan < 8)
            return logicalY;
        const int inset = std::max(2, pxSpan / 12);
        const int xStart = std::clamp(spanX0 + inset, 0, sw - 1);
        const int xEnd = std::clamp(spanX1 - inset, xStart + 1, sw);
        const int center = std::clamp(static_cast<int>(std::lround(logicalY * sy)), 1, sh - 1);
        const int lo = std::max(1, center - radY);
        const int hi = std::min(sh - 1, center + radY);

        double bestScore = 0.0;
        int bestPos = center;
        std::vector<double> scores(static_cast<std::size_t>(hi - lo + 1), 0.0);

        for (int y = lo; y <= hi; ++y) {
            double sum = 0.0;
            int hits = 0;
            for (int i = 0; i < kSamples; ++i) {
                const int x = xStart + ((xEnd - xStart - 1) * i) / std::max(1, kSamples - 1);
                const int d = pxDiff(x, y, x, y - 1);
                sum += static_cast<double>(std::min(96, d));
                if (d >= 14)
                    ++hits;
            }
            const double avg = sum / static_cast<double>(kSamples);
            const double sup = static_cast<double>(hits) / static_cast<double>(kSamples);
            const double sc = avg * (0.35 + 0.65 * sup);
            scores[static_cast<std::size_t>(y - lo)] = sc;
            if (sc > bestScore) {
                bestScore = sc;
                bestPos = y;
            }
        }
        if (bestScore < 10.0)
            return logicalY;

        const double keepThr = bestScore * 0.86;
        if (preferOuterMin) {
            for (int y = lo; y <= hi; ++y) {
                if (scores[static_cast<std::size_t>(y - lo)] >= keepThr) {
                    bestPos = y;
                    break;
                }
            }
        } else {
            for (int y = hi; y >= lo; --y) {
                if (scores[static_cast<std::size_t>(y - lo)] >= keepThr) {
                    bestPos = y;
                    break;
                }
            }
        }
        return std::clamp(static_cast<int>(std::lround(bestPos / sy)), 0, out.logicalHeight);
    };

    const int py0 = std::clamp(static_cast<int>(std::lround(ly0 * sy)), 0, sh - 1);
    const int py1 = std::clamp(static_cast<int>(std::lround(ly1 * sy)), py0 + 1, sh);
    const int px0 = std::clamp(static_cast<int>(std::lround(lx0 * sx)), 0, sw - 1);
    const int px1 = std::clamp(static_cast<int>(std::lround(lx1 * sx)), px0 + 1, sw);

    const int nx0 = refineVertical(lx0, py0, py1, true);
    const int nx1 = refineVertical(lx1, py0, py1, false);
    const int ny0 = refineHorizontal(ly0, px0, px1, true);
    const int ny1 = refineHorizontal(ly1, px0, px1, false);

    if (nx1 - nx0 >= kMinLogicalW && ny1 - ny0 >= kMinLogicalH) {
        lr = {out.logicalX + nx0, out.logicalY + ny0, nx1 - nx0, ny1 - ny0};
    }
}

double rectIoU(const LogicalRect &a, const LogicalRect &b) {
    const int ix0 = std::max(a.x, b.x);
    const int iy0 = std::max(a.y, b.y);
    const int ix1 = std::min(a.x + a.width, b.x + b.width);
    const int iy1 = std::min(a.y + a.height, b.y + b.height);
    if (ix1 <= ix0 || iy1 <= iy0)
        return 0.0;
    const double inter = static_cast<double>(ix1 - ix0) * (iy1 - iy0);
    const double areaA = static_cast<double>(a.width) * a.height;
    const double areaB = static_cast<double>(b.width) * b.height;
    const double uni = areaA + areaB - inter;
    return uni > 0.0 ? inter / uni : 0.0;
}

bool nearIdentical(const LogicalRect &a, const LogicalRect &b) {
    if (std::abs(a.x - b.x) <= 8 && std::abs(a.y - b.y) <= 8 &&
        std::abs((a.x + a.width) - (b.x + b.width)) <= 8 &&
        std::abs((a.y + a.height) - (b.y + b.height)) <= 8)
        return true;
    return rectIoU(a, b) >= 0.90;
}

std::string windowDisplayLabel(const Niri::Window &w) {
    if (!w.appId.empty()) {
        std::string name = w.appId;
        if (auto dot = name.rfind('.'); dot != std::string::npos && dot + 1 < name.size())
            name = name.substr(dot + 1);
        return "窗口 · " + name;
    }
    if (!w.title.empty()) {
        std::string t = w.title;
        if (t.size() > 28)
            t.resize(28);
        return "窗口 · " + t;
    }
    return "窗口";
}

OutputInsets insetsForOutput(const std::vector<OutputInsets> &insets, const std::string &connector) {
    for (const auto &in : insets)
        if (!connector.empty() && in.connectorName == connector)
            return in;
    if (!insets.empty())
        return insets.front();
    return {};
}

std::vector<int> dedupSnapLines(std::vector<int> lines) {
    std::ranges::sort(lines);
    std::vector<int> out;
    for (int v : lines) {
        if (out.empty() || v - out.back() >= 4)
            out.push_back(v);
    }
    return out;
}

} // namespace

std::vector<const DetectedRegion *> DetectedScene::hierarchyAt(double globalX, double globalY) const {
    std::vector<const DetectedRegion *> hits;
    for (const auto &r : regions) {
        if (!r.rect.valid())
            continue;
        if (globalX >= r.rect.x && globalX < r.rect.x + r.rect.width && globalY >= r.rect.y &&
            globalY < r.rect.y + r.rect.height) {
            hits.push_back(&r);
        }
    }
    std::ranges::stable_sort(hits, [](const DetectedRegion *a, const DetectedRegion *b) {
        const long long aa = static_cast<long long>(a->rect.width) * a->rect.height;
        const long long ab = static_cast<long long>(b->rect.width) * b->rect.height;
        if (aa != ab)
            return aa < ab;
        if (a->kind != b->kind)
            return static_cast<int>(a->kind) > static_cast<int>(b->kind);
        return a->score > b->score;
    });
    // Filter out tiny area steps so wheel/Tab cycling always makes a crisp visible jump.
    std::vector<const DetectedRegion *> steps;
    for (const auto *r : hits) {
        if (steps.empty()) {
            steps.push_back(r);
            continue;
        }
        const auto &prev = steps.back()->rect;
        const double areaPrev = static_cast<double>(prev.width) * prev.height;
        const double areaCur = static_cast<double>(r->rect.width) * r->rect.height;
        const int edgeDelta = std::max({std::abs(prev.x - r->rect.x), std::abs(prev.y - r->rect.y),
                                        std::abs((prev.x + prev.width) - (r->rect.x + r->rect.width)),
                                        std::abs((prev.y + prev.height) - (r->rect.y + r->rect.height))});
        if (r->kind == DetectedKind::Monitor || r->kind == DetectedKind::Window ||
            areaCur >= areaPrev * 1.14 || edgeDelta >= 16) {
            if (!nearIdentical(prev, r->rect))
                steps.push_back(r);
            else if (static_cast<int>(r->kind) > static_cast<int>(steps.back()->kind))
                steps.back() = r;
        }
    }
    return steps;
}

int DetectedScene::snapX(double x, double thresholdPx) const {
    int best = static_cast<int>(std::lround(x));
    double bestDist = thresholdPx + 1.0;
    for (int line : snapLinesX) {
        const double d = std::abs(x - static_cast<double>(line));
        if (d <= thresholdPx && d < bestDist) {
            bestDist = d;
            best = line;
        }
    }
    return best;
}

int DetectedScene::snapY(double y, double thresholdPx) const {
    int best = static_cast<int>(std::lround(y));
    double bestDist = thresholdPx + 1.0;
    for (int line : snapLinesY) {
        const double d = std::abs(y - static_cast<double>(line));
        if (d <= thresholdPx && d < bestDist) {
            bestDist = d;
            best = line;
        }
    }
    return best;
}

DetectedScene detectSmartRegions(const std::vector<FrozenOutput> &frozen, const Niri *niri,
                                 const std::vector<OutputInsets> &insets, bool sensitive) {
    DetectedScene scene;

    for (const auto &out : frozen) {
        if (out.logicalWidth <= 0 || out.logicalHeight <= 0)
            continue;

        const LogicalRect monitorRect{out.logicalX, out.logicalY, out.logicalWidth, out.logicalHeight};
        scene.snapLinesX.push_back(monitorRect.x);
        scene.snapLinesX.push_back(monitorRect.x + monitorRect.width);
        scene.snapLinesY.push_back(monitorRect.y);
        scene.snapLinesY.push_back(monitorRect.y + monitorRect.height);

        std::vector<DetectedRegion> perOut;
        perOut.push_back({
            .rect = monitorRect,
            .kind = DetectedKind::Monitor,
            .label = out.connectorName.empty() ? "全屏" : ("全屏 · " + out.connectorName),
            .score = 0.5f,
        });

        const auto in = insetsForOutput(insets, out.connectorName);
        const int workTop = std::clamp(in.top, 0, out.logicalHeight / 3);
        const int workBot = std::clamp(in.bottom, 0, out.logicalHeight / 3);
        LogicalRect workRect{out.logicalX, out.logicalY + workTop, out.logicalWidth,
                             std::max(1, out.logicalHeight - workTop - workBot)};
        if (workTop > 0 || workBot > 0) {
            scene.snapLinesY.push_back(workRect.y);
            scene.snapLinesY.push_back(workRect.y + workRect.height);
            perOut.push_back({
                .rect = workRect,
                .kind = DetectedKind::WorkArea,
                .label = "工作区",
                .score = 0.65f,
            });
        }

        // Gather active-workspace Niri windows on this output.
        std::vector<const Niri::Window *> activeWins;
        if (niri && niri->connected) {
            uint64_t activeWsId = 0;
            for (const auto &ws : niri->workspaces) {
                if (ws.active && (out.connectorName.empty() || ws.output == out.connectorName)) {
                    activeWsId = ws.id;
                    break;
                }
            }
            if (activeWsId != 0) {
                for (const auto &w : niri->windows) {
                    if (w.workspace == activeWsId)
                        activeWins.push_back(&w);
                }
            }
        }

        // Add exact Niri floating windows immediately.
        std::vector<const Niri::Window *> tiledWins;
        for (const auto *w : activeWins) {
            const int ww = static_cast<int>(std::lround(w->windowWidth > 0 ? w->windowWidth : w->tileWidth));
            const int wh = static_cast<int>(std::lround(w->windowHeight > 0 ? w->windowHeight : w->tileHeight));
            if (w->floating && w->hasViewPos && ww >= kMinLogicalW && wh >= kMinLogicalH) {
                const int lx = std::clamp(static_cast<int>(std::lround(w->viewX + w->offsetInTileX)), 0,
                                          std::max(0, out.logicalWidth - 2));
                const int ly = std::clamp(static_cast<int>(std::lround(w->viewY + w->offsetInTileY)) + workTop, 0,
                                          std::max(0, out.logicalHeight - 2));
                const int cw = std::clamp(ww, 2, out.logicalWidth - lx);
                const int ch = std::clamp(wh, 2, out.logicalHeight - ly);
                LogicalRect r{out.logicalX + lx, out.logicalY + ly, cw, ch};
                perOut.push_back({r, DetectedKind::Window, windowDisplayLabel(*w), 1.0f, w->id});
                scene.snapLinesX.push_back(r.x);
                scene.snapLinesX.push_back(r.x + r.width);
                scene.snapLinesY.push_back(r.y);
                scene.snapLinesY.push_back(r.y + r.height);
            } else if (!w->floating && ww >= kMinLogicalW && wh >= kMinLogicalH) {
                tiledWins.push_back(w);
            }
        }

        // Visual smart region detection on the frozen frame.
        std::unordered_set<uint64_t> matchedNiriIds;
        if (!out.image.empty()) {
            const Grid g = buildGrid(out);
            std::vector<GridRect> visual;
            detectSegmentBoxes(g, visual, sensitive ? 10 : 16);
            const int gyTop = std::clamp(static_cast<int>(std::lround(workTop * g.scaleY)), 0, g.h - 1);
            const int gyBot = std::clamp(static_cast<int>(std::lround((out.logicalHeight - workBot) * g.scaleY)),
                                         gyTop + 1, g.h);
            subdividePanes(g, 0, gyTop, g.w, gyBot, sensitive ? 3 : 2, visual);
            detectContourBoxes(g, visual, sensitive ? 14 : 24);

            // Convert to global logical rects and promote any that match Niri tiled window sizes.
            for (const auto &vr : visual) {
                LogicalRect lr = gridToGlobalLogical(out, g, vr);
                refineRectToImageEdges(out, lr);
                if (lr.width < kMinLogicalW || lr.height < kMinLogicalH)
                    continue;
                DetectedRegion cand{lr, DetectedKind::Element, "智能选区", vr.score, 0};

                // Match against active Niri tiled windows by width & height.
                int bestErr = 9999;
                const Niri::Window *bestWin = nullptr;
                for (const auto *tw : tiledWins) {
                    const int ww = static_cast<int>(std::lround(tw->windowWidth > 0 ? tw->windowWidth : tw->tileWidth));
                    const int wh =
                        static_cast<int>(std::lround(tw->windowHeight > 0 ? tw->windowHeight : tw->tileHeight));
                    const int errW = std::abs(lr.width - ww);
                    const int errH = std::abs(lr.height - wh);
                    if (errW <= 18 && errH <= 18 && (errW + errH) < bestErr) {
                        bestErr = errW + errH;
                        bestWin = tw;
                    }
                }
                if (bestWin) {
                    cand.kind = DetectedKind::Window;
                    cand.label = windowDisplayLabel(*bestWin);
                    cand.score = 0.96f;
                    cand.niriWindowId = bestWin->id;
                    matchedNiriIds.insert(bestWin->id);
                }
                perOut.push_back(std::move(cand));
                if (vr.score >= 0.65f) {
                    scene.snapLinesX.push_back(lr.x);
                    scene.snapLinesX.push_back(lr.x + lr.width);
                    scene.snapLinesY.push_back(lr.y);
                    scene.snapLinesY.push_back(lr.y + lr.height);
                }
            }
        }

        // Synthesize layout positions for any active-workspace Niri tiled windows that visual edge
        // matching missed (e.g., borderless/dark multi-column tiled windows or non-frozen mode).
        if (!tiledWins.empty()) {
            struct Column {
                unsigned colIdx = 0;
                int width = 0;
                bool hasFocused = false;
                std::vector<const Niri::Window *> wins;
            };
            std::vector<Column> cols;
            for (const auto *tw : tiledWins) {
                auto it = std::ranges::find(cols, tw->position.first, &Column::colIdx);
                if (it == cols.end()) {
                    cols.push_back({tw->position.first, 0, false, {}});
                    it = std::prev(cols.end());
                }
                const int cw = static_cast<int>(std::lround(tw->tileWidth > 0 ? tw->tileWidth : tw->windowWidth));
                it->width = std::max(it->width, cw);
                it->hasFocused |= tw->focused;
                it->wins.push_back(tw);
            }
            std::ranges::sort(cols, {}, &Column::colIdx);
            for (auto &c : cols) {
                std::ranges::sort(c.wins, [](const Niri::Window *a, const Niri::Window *b) {
                    return a->position.second < b->position.second;
                });
            }

            constexpr int kDefaultGap = 8;
            int totalW = 0;
            for (std::size_t i = 0; i < cols.size(); ++i)
                totalW += cols[i].width + (i > 0 ? kDefaultGap : 0);

            int startX = workRect.x;
            if (totalW <= workRect.width) {
                startX = workRect.x + (workRect.width - totalW) / 2;
            } else {
                // Anchor focused column inside the visible work area and lay out neighbors around it.
                int focCol = 0;
                for (int i = 0; i < static_cast<int>(cols.size()); ++i) {
                    if (cols[static_cast<std::size_t>(i)].hasFocused) {
                        focCol = i;
                        break;
                    }
                }
                int focOffset = 0;
                for (int i = 0; i < focCol; ++i)
                    focOffset += cols[static_cast<std::size_t>(i)].width + kDefaultGap;
                const int focW = cols[static_cast<std::size_t>(focCol)].width;
                const int desiredFocX = workRect.x + std::max(0, (workRect.width - focW) / 2);
                startX = desiredFocX - focOffset;
            }

            int colX = startX;
            for (const auto &c : cols) {
                int colTotalH = 0;
                for (std::size_t i = 0; i < c.wins.size(); ++i) {
                    const auto *tw = c.wins[i];
                    const int th =
                        static_cast<int>(std::lround(tw->tileHeight > 0 ? tw->tileHeight : tw->windowHeight));
                    colTotalH += th + (i > 0 ? kDefaultGap : 0);
                }
                int rowY = workRect.y + std::max(0, (workRect.height - colTotalH) / 2);
                for (const auto *tw : c.wins) {
                    const int twW =
                        static_cast<int>(std::lround(tw->tileWidth > 0 ? tw->tileWidth : tw->windowWidth));
                    const int twH =
                        static_cast<int>(std::lround(tw->tileHeight > 0 ? tw->tileHeight : tw->windowHeight));
                    const int ww =
                        static_cast<int>(std::lround(tw->windowWidth > 0 ? tw->windowWidth : twW));
                    const int wh =
                        static_cast<int>(std::lround(tw->windowHeight > 0 ? tw->windowHeight : twH));
                    const int rx = colX + static_cast<int>(std::lround(tw->offsetInTileX));
                    const int ry = rowY + static_cast<int>(std::lround(tw->offsetInTileY));
                    rowY += twH + kDefaultGap;

                    if (matchedNiriIds.contains(tw->id))
                        continue;

                    const int ix0 = std::max(workRect.x, rx);
                    const int iy0 = std::max(workRect.y, ry);
                    const int ix1 = std::min(workRect.x + workRect.width, rx + ww);
                    const int iy1 = std::min(workRect.y + workRect.height, ry + wh);
                    if (ix1 - ix0 < kMinLogicalW || iy1 - iy0 < kMinLogicalH)
                        continue;

                    LogicalRect r{ix0, iy0, ix1 - ix0, iy1 - iy0};
                    if (!out.image.empty())
                        refineRectToImageEdges(out, r);
                    perOut.push_back({r, DetectedKind::Window, windowDisplayLabel(*tw), 0.94f, tw->id});
                    scene.snapLinesX.push_back(r.x);
                    scene.snapLinesX.push_back(r.x + r.width);
                    scene.snapLinesY.push_back(r.y);
                    scene.snapLinesY.push_back(r.y + r.height);
                }
                colX += c.width + kDefaultGap;
            }
        }

        // Deduplicate per-output regions, keeping higher-priority kind & stronger score.
        std::ranges::stable_sort(perOut, [](const DetectedRegion &a, const DetectedRegion &b) {
            if (a.kind != b.kind)
                return static_cast<int>(a.kind) > static_cast<int>(b.kind);
            return a.score > b.score;
        });
        std::vector<DetectedRegion> uniqueOut;
        for (auto &cand : perOut) {
            bool dup = false;
            for (const auto &kept : uniqueOut) {
                if (nearIdentical(kept.rect, cand.rect)) {
                    dup = true;
                    break;
                }
            }
            if (!dup)
                uniqueOut.push_back(std::move(cand));
        }
        for (auto &r : uniqueOut)
            scene.regions.push_back(std::move(r));
    }

    scene.snapLinesX = dedupSnapLines(std::move(scene.snapLinesX));
    scene.snapLinesY = dedupSnapLines(std::move(scene.snapLinesY));
    return scene;
}

std::optional<LogicalRect> resolveFocusedWindowRect(const std::vector<FrozenOutput> &frozen, const Niri &niri,
                                                    const std::vector<OutputInsets> &insets) {
    if (!niri.connected || frozen.empty())
        return std::nullopt;
    const Niri::Window *focused = nullptr;
    for (const auto &w : niri.windows) {
        if (w.focused) {
            focused = &w;
            break;
        }
    }
    if (!focused)
        return std::nullopt;

    const auto scene = detectSmartRegions(frozen, &niri, insets);
    for (const auto &r : scene.regions) {
        if (r.niriWindowId == focused->id && r.rect.valid())
            return r.rect;
    }

    // Fallback: locate the focused workspace's output and center the window_size inside work area.
    std::string outName;
    for (const auto &ws : niri.workspaces) {
        if (ws.id == focused->workspace) {
            outName = ws.output;
            break;
        }
    }
    const FrozenOutput *target = nullptr;
    for (const auto &f : frozen) {
        if (!outName.empty() && f.connectorName == outName) {
            target = &f;
            break;
        }
    }
    if (!target)
        target = &frozen.front();
    const auto in = insetsForOutput(insets, target->connectorName);
    const int workTop = std::clamp(in.top, 0, target->logicalHeight / 3);
    const int workBot = std::clamp(in.bottom, 0, target->logicalHeight / 3);
    const int workW = target->logicalWidth;
    const int workH = std::max(2, target->logicalHeight - workTop - workBot);
    const int ww = std::clamp(static_cast<int>(std::lround(focused->windowWidth > 0 ? focused->windowWidth : workW)), 2,
                              workW);
    const int wh =
        std::clamp(static_cast<int>(std::lround(focused->windowHeight > 0 ? focused->windowHeight : workH)), 2, workH);
    const int lx = (workW - ww) / 2;
    const int ly = workTop + (workH - wh) / 2;
    return LogicalRect{target->logicalX + lx, target->logicalY + ly, ww, wh};
}

} // namespace capture
