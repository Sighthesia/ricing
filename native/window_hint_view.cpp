#include "window_hint_view.h"

#include <algorithm>
#include <cmath>
#include <linux/input-event-codes.h>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
using namespace std;
using namespace lazer;

constexpr int kMaxWindowRows = 5;
constexpr int kMaxSwitchSpan = 3;
constexpr float kCardClearance = 8.f;
constexpr float kIndicatorThickness = 3.f;
constexpr float kIndicatorRadius = 1.5f;
constexpr float kCellPaddingX = kCardClearance * 2.f + kIndicatorThickness; // 19
constexpr float kCellPaddingY = 12.f;
constexpr float kBandInset = 3.f;
constexpr float kBandOutset = WindowHintView::kSurfaceInset - kBandInset; // 5
constexpr float kStripY = kBandInset - WindowHintView::kSurfaceInset + kCellPaddingY; // 7
constexpr float kRowHeight = 28.f;
constexpr float kListSpacing = 6.f;
constexpr float kRowPitch = kRowHeight + kListSpacing; // 34
constexpr float kViewportHeight = kMaxWindowRows * kRowPitch - kListSpacing; // 164
constexpr float kGlyphInset = kCardClearance; // 8
constexpr float kGlyphWidth = 16.f;

constexpr float kRowEnterMs = 140.f;      // windowHintEnter / windowListReveal
constexpr float kRowExitSlotMs = 200.f;   // windowHintExit
constexpr float kRowGhostExitMs = 240.f;  // windowGhostExit
constexpr float kRowGhostDelayMs = 100.f; // windowGhostSlotDelay
constexpr float kRowMoveMs = 240.f;       // windowHintMove
constexpr float kRowGhostScale = 0.7f;
constexpr float kRowGhostOffset = 8.f;
constexpr float kFrameGlideMs = 300.f;    // settingsSidebarCollapse
constexpr float kTrailHeadMs = 160.f;     // medium
constexpr float kTrailTailMs = 480.f;     // slow * 2
constexpr float kSlideMs = 160.f;         // medium OutQuad
constexpr float kCrossingMs = 320.f;      // page InOutQuad
constexpr float kFlashMs = 320.f;         // page InOutQuad (indicator switch flash)
constexpr float kFollowRate = 0.2f;       // motionFollowRate / trailCatchUp per 16ms tick
constexpr float kEdgeTakeover = 80.f;
constexpr float kOverscrollMax = 88.f;
constexpr float kEdgeDriveMs = 80.f;
constexpr float kEdgeSettleDelayMs = 140.f;
constexpr float kEdgeSettleMs = 260.f;

static float easeInOutCubic(float t) {
    t = unit(t);
    return t < 0.5f ? 4.f * t * t * t : 1.f - powf(-2.f * t + 2.f, 3.f) / 2.f;
}

// Cubic-bezier(0.22, 1.0, 0.36, 1.0) (MotionTokens.outSoft).
static float easeOutSoft(float x) {
    x = unit(x);
    if (x <= 0.f || x >= 1.f)
        return x;
    constexpr float x1 = 0.22f, y1 = 1.0f, x2 = 0.36f, y2 = 1.0f;
    float t = x;
    for (int i = 0; i < 5; ++i) {
        const float mt = 1.f - t;
        const float cx = 3.f * mt * mt * t * x1 + 3.f * mt * t * t * x2 + t * t * t;
        const float dx = 3.f * mt * mt * x1 + 6.f * mt * t * (x2 - x1) + 3.f * t * t * (1.f - x2);
        if (fabsf(dx) < 1e-5f)
            break;
        t = clamp(t - (cx - x) / dx, 0.f, 1.f);
    }
    const float mt = 1.f - t;
    return 3.f * mt * mt * t * y1 + 3.f * mt * t * t * y2 + t * t * t;
}

struct StripPlan {
    int base = 0;
    int span = 0;
    int direction = 0;
    int activeSlot = 1;
    int activePosition = 0;
    int fromPosition = 0;
    int toPosition = 0;
    int slots = 3;
};

struct StripColumnData {
    int position = 0;
    vector<WindowHintState::Win> rows;
    int hidden = 0;
};

static int stepDir(int fromPos, int toPos) {
    if (fromPos < 0 || toPos < 0 || fromPos == toPos)
        return 0;
    return toPos > fromPos ? 1 : -1;
}

static optional<StripPlan> makeStripPlan(int fromPos, int toPos) {
    const int dir = stepDir(fromPos, toPos);
    if (dir == 0)
        return nullopt;
    const int span = abs(toPos - fromPos);
    if (span > kMaxSwitchSpan)
        return nullopt;
    const int base = min(fromPos, toPos) - 1;
    return StripPlan{base, span, dir, toPos - base, toPos, fromPos, toPos, span + 3};
}

static optional<StripPlan> makeRestPlan(const WindowHintState &h) {
    if (h.activeWorkspacePosition < 0)
        return nullopt;
    const int pos = h.activeWorkspacePosition;
    return StripPlan{pos - 1, 0, 0, 1, pos, pos, pos, 3};
}

static const vector<WindowHintState::Win> *columnRowsInFrame(const WindowHintState *h, int pos) {
    if (!h || !h->ready || h->activeWorkspacePosition < 0)
        return nullptr;
    if (pos == h->activeWorkspacePosition)
        return &h->windows;
    if (pos == h->activeWorkspacePosition - 1)
        return &h->previousWindows;
    if (pos == h->activeWorkspacePosition + 1)
        return &h->nextWindows;
    return nullptr;
}

static vector<StripColumnData> buildStripColumns(const WindowHintState *arriving, const WindowHintState *leaving,
                                                 const StripPlan &plan) {
    vector<StripColumnData> out;
    out.reserve(size_t(plan.slots));
    for (int slot = 0; slot < plan.slots; ++slot) {
        const int pos = plan.base + slot;
        const auto *src = columnRowsInFrame(arriving, pos);
        if (!src || src->empty()) {
            const auto *alt = columnRowsInFrame(leaving, pos);
            if (alt && !alt->empty())
                src = alt;
        }
        StripColumnData col;
        col.position = pos;
        if (src) {
            const bool isActive = (pos == plan.activePosition);
            if (isActive) {
                col.rows = *src;
                col.hidden = max(0, int(col.rows.size()) - kMaxWindowRows);
            } else {
                const size_t n = min<size_t>(src->size(), size_t(kMaxWindowRows));
                col.rows.assign(src->begin(), src->begin() + ptrdiff_t(n));
                col.hidden = max(0, int(src->size()) - kMaxWindowRows);
            }
        }
        out.push_back(std::move(col));
    }
    return out;
}

static int focusedIndexIn(const vector<WindowHintState::Win> &rows) {
    for (int i = 0; i < int(rows.size()); ++i)
        if (rows[size_t(i)].focused)
            return i;
    return -1;
}

static float slotX(float rel, float narrowPitch, float rightX) {
    if (rel >= 1.f)
        return rightX + (rel - 1.f) * narrowPitch;
    if (rel <= -1.f)
        return (rel + 1.f) * narrowPitch;
    if (rel >= 0.f)
        return narrowPitch + rel * (rightX - narrowPitch);
    return narrowPitch * (rel + 1.f);
}

static float slotWidth(float rel, float colW, float activeColW) {
    if (rel >= 1.f || rel <= -1.f)
        return colW;
    const float share = rel >= 0.f ? (1.f - rel) : (rel + 1.f);
    return colW + (activeColW - colW) * share;
}

static float revealScrollY(float scrollY, float rowTop, float rowH, float viewH, float maxY) {
    float target = scrollY;
    if (target > rowTop)
        target = rowTop;
    else if (target + viewH < rowTop + rowH)
        target = rowTop + rowH - viewH;
    return clamp(target, 0.f, max(0.f, maxY));
}

} // namespace

struct WindowHintView::Impl {
    const AppIndex &index;
    function<void(uint64_t)> onActivate;
    int barHeight = 48;

    // Layout metrics (scaled proportionally only if screen < 748px).
    float faceW = kFaceWidth;
    float panelW = kPanelWidth;
    float colW = kColumnWidth;
    float activeColW = kActiveColumnWidth;
    float gutter = kColumnGutter;
    float narrowPitch = kColumnWidth + kColumnGutter;
    float rightX = kColumnWidth + kColumnGutter + kActiveColumnWidth + kColumnGutter;

    // Data state.
    WindowHintState hint;
    WindowHintState lastFrame;
    optional<WindowHintState> leavingHint;
    optional<StripPlan> plan;
    vector<StripColumnData> columns;
    bool shownReady = false;
    bool hasHint = false;

    // Workspace crossing state (2 clocks: 160ms OutQuad strip, 320ms InOutQuad marker).
    bool swapping = false;
    bool markerCrossing = false;
    bool aiming = false;
    float positionFrom = 0.f;
    float positionTo = 0.f;
    Tween slideRun;
    Tween crossingRun;
    int journeyDirection = 1;
    int departingRowIndex = -1;
    float departingScroll = 0.f;
    float exitFromVal = 0.f;
    float frozenCrossingTo = 0.f;
    Tween crossingRetarget;
    bool crossingRetargeting = false;

    // At-rest focus frame + rotated dual-speed trail state.
    string selectionKey;
    float selectionTop = 0.f;
    float selectionFrameFrom = 0.f;
    float selectionHeadFrom = 0.f;
    float selectionTailFrom = 0.f;
    Tween selectionFrameGlide;
    Tween selectionHeadGlide;
    Tween selectionTailGlide;
    bool selectionPlaced = false;
    float layoutTailOffset = 0.f;

    // Crossing trail follower state (wall-clock exponential follow).
    float headY = 0.f;
    float tailY = 0.f;
    bool pinArmed = false;
    float pinHead = 0.f;
    float journeyScroll = 0.f;
    long long lastTickUs = 0;

    // Focus frame/indicator opacity fade.
    Tween markerOp;

    // Indicator switch flash (320ms InOutQuad).
    long long indFlashStart = 0;
    RectNode *indFlashBleed = nullptr;
    Box *indFlashWash = nullptr;

    // Active column scroll & rubber-band overscroll.
    float scrollOffset = 0.f;
    float maxScrollOffset = 0.f;
    Tween scrollAnim;
    enum class ScrollMode { None, Reveal, EdgeDrive, EdgeSettle } scrollMode = ScrollMode::None;
    long long edgeSettleDueUs = 0;
    bool edgeDriving = false;

    // Pointer hover/press tracking.
    float ptrX = -1.f, ptrY = -1.f;
    bool pointerInside = false;
    uint64_t hoveredWinId = 0;
    uint64_t pressedWinId = 0;
    uint64_t clickedWinId = 0;
    long long clickFlashStart = 0;

    // Active column persistent rows (keyed by windowId for enter/exit/reorder).
    struct ActiveRowState {
        WindowHintState::Win data;
        int liveIndex = 0;
        bool entering = false;
        bool exiting = false;
        long long enterStart = 0;
        long long exitStart = 0;
        float slotHeight = kRowPitch;
        float slotFrom = kRowPitch;
        long long slotStart = 0;
        bool slotClosing = false;
        float y = 0.f;
        float yFrom = 0.f;
        long long yStart = 0;
        bool yPlaced = false;
        // Frozen exit ghost coords in strip space.
        float ghostX = 0.f, ghostY = 0.f, ghostW = 0.f;
        Tween hoverT;
        Tween pressT;

        // Mounted scene nodes.
        Node *rootNode = nullptr;   // slot/row container inside activeContentNode
        Node *visualNode = nullptr; // card visual (detached to exitGhostLayer on exit)
        Box *bg = nullptr;
        Box *focusMask = nullptr;
        Image *iconImg = nullptr;
        Label *titleLbl = nullptr;
        Pulse clickPulse{};
        bool attachedToGhost = false;
        string mountedIcon;
        string mountedTitle;
        bool mountedFocused = false;
    };
    int activeRowsPosition = -999;
    vector<unique_ptr<ActiveRowState>> activeRows;

    // Neighbour & column scene structures.
    struct NeighbourRowNode {
        WindowHintState::Win data;
        Tween hoverT;
        Node *rootNode = nullptr;
        Box *bg = nullptr;
        Box *focusMask = nullptr;
        Image *iconImg = nullptr;
        Label *titleLbl = nullptr;
        int rowIndex = 0;
    };
    struct EmptySlotNode {
        Node *rootNode = nullptr;
        Box *outline = nullptr;
        Label *idxLbl = nullptr;
        string text;
    };
    struct ColumnNode {
        int position = 0;
        bool isActive = false;
        Node *rootNode = nullptr;
        Node *viewportNode = nullptr;
        Node *contentNode = nullptr;
        vector<unique_ptr<NeighbourRowNode>> neighbourRows;
        EmptySlotNode emptySlot;
        float x = 0.f;
        float w = kColumnWidth;
        float contentHeight = 0.f;
    };
    unordered_map<int, unique_ptr<ColumnNode>> columnNodes;

    // Top-level mounted scene handles (owned by Flyout's bodyLayer).
    Node *bodyHost = nullptr;
    Node *clipRoot = nullptr;
    Label *waitingLabel = nullptr;
    Node *stripNode = nullptr;
    Node *exitGhostLayer = nullptr;
    Node *columnsLayer = nullptr;
    Box *focusFrame = nullptr;
    Box *focusIndicator = nullptr;
    Look cachedLook{};
    bool sceneDirty = true;

    Impl(const AppIndex &idx, int bh, function<void(uint64_t)> cb)
        : index(idx), onActivate(std::move(cb)), barHeight(bh) {
        slideRun.jump(1.f);
        crossingRun.jump(1.f);
        crossingRetarget.jump(0.f);
        selectionFrameGlide.jump(1.f);
        selectionHeadGlide.jump(1.f);
        selectionTailGlide.jump(1.f);
        markerOp.jump(0.f);
        scrollAnim.jump(0.f);
    }

    float indicatorLength() const {
        const float bh = clamp(float(barHeight), 40.f, 64.f);
        return max(12.f, (bh - 6.f) - 16.f);
    }

    float markerOffset() const { return (kRowHeight - indicatorLength()) * 0.5f; }

    void updateScale(float targetFaceW) {
        faceW = max(320.f, min(kFaceWidth, targetFaceW));
        panelW = max(280.f, faceW - kSurfaceInset * 2.f);
        if (panelW >= kPanelWidth - 0.5f) {
            colW = kColumnWidth;
            activeColW = kActiveColumnWidth;
            gutter = kColumnGutter;
        } else {
            const float s = panelW / kPanelWidth;
            colW = kColumnWidth * s;
            activeColW = kActiveColumnWidth * s;
            gutter = kColumnGutter * s;
        }
        narrowPitch = colW + gutter;
        rightX = narrowPitch + activeColW + gutter;
    }

    float panelPosition() const { return lerp(positionFrom, positionTo, slideRun.current); }

    float columnXFor(int pos) const { return slotX(float(pos) - panelPosition(), narrowPitch, rightX); }
    float columnWidthFor(int pos) const { return slotWidth(float(pos) - panelPosition(), colW, activeColW); }

    const StripColumnData *activeColumnData() const {
        if (!plan || plan->activeSlot < 0 || plan->activeSlot >= int(columns.size()))
            return nullptr;
        return &columns[size_t(plan->activeSlot)];
    }

    int focusedRowIndex() const {
        const auto *col = activeColumnData();
        return col ? focusedIndexIn(col->rows) : -1;
    }

    uint64_t focusedWindowId() const {
        const auto *col = activeColumnData();
        const int idx = focusedRowIndex();
        if (!col || idx < 0 || idx >= int(col->rows.size()))
            return 0;
        return col->rows[size_t(idx)].id;
    }

    bool hasTarget() const { return focusedRowIndex() >= 0; }
    bool markerHasTarget() const { return hasTarget() || (markerCrossing && departingRowIndex >= 0); }

    string focusedWindowKey() const {
        if (uint64_t wid = focusedWindowId(); wid != 0)
            return "w" + to_string(wid);
        return "s" + to_string(plan ? plan->activePosition : 0);
    }

    float activeColumnContentHeight() const {
        float total = 0.f;
        int count = 0;
        for (const auto &row : activeRows) {
            if (row->slotHeight > 0.f) {
                total += row->slotHeight;
                ++count;
            }
        }
        if (count > 0)
            return max(0.f, total - kListSpacing);
        if (plan && !workspaceLabelFor(plan->activePosition).empty())
            return kRowHeight;
        return 0.f;
    }

    float stripContentHeight() const {
        float tallest = min(activeColumnContentHeight(), kViewportHeight);
        for (const auto &col : columns) {
            if (plan && col.position == plan->activePosition)
                continue;
            float h = 0.f;
            if (!col.rows.empty())
                h = float(col.rows.size()) * kRowPitch - kListSpacing;
            else if (!workspaceLabelFor(col.position).empty())
                h = kRowHeight;
            tallest = max(tallest, h);
        }
        return tallest;
    }

    float outgoingHeight() const {
        if (!swapping || !leavingHint)
            return 0.f;
        const size_t n = min<size_t>(leavingHint->windows.size(), size_t(kMaxWindowRows));
        if (n == 0)
            return kRowHeight;
        return min(float(n) * kRowPitch - kListSpacing, kViewportHeight);
    }

    float contentHeight() const {
        if (!shownReady)
            return 28.f;
        const float raw = max(outgoingHeight(), stripContentHeight());
        return min(kViewportHeight, max(kRowHeight, raw)) + kCellPaddingY * 2.f - kBandOutset * 2.f;
    }

    float desiredBodyHeight() const { return contentHeight() + kSurfaceInset * 2.f; }

    float offTop() const { return -kStripY - kRowHeight; }
    float offBottom() const { return contentHeight() - kStripY + kRowHeight; }

    float activeRowTopInStrip(uint64_t winId, int fallbackIndex) const {
        for (const auto &r : activeRows) {
            if (!r->exiting && r->data.id == winId && r->yPlaced)
                return r->y - scrollOffset;
        }
        return fallbackIndex >= 0 ? float(fallbackIndex) * kRowPitch - scrollOffset : offTop();
    }

    float focusedRowTop() const {
        const int idx = focusedRowIndex();
        if (idx < 0)
            return offTop();
        return activeRowTopInStrip(focusedWindowId(), idx);
    }

    string workspaceLabelFor(int pos) const {
        const auto &indices = hint.workspaceIndices;
        if (pos < 0 || pos >= int(indices.size()))
            return {};
        const int idx = indices[size_t(pos)];
        return idx > 0 ? to_string(idx) : to_string(pos + 1);
    }

    bool joinsMarkerJourney(const WindowHintState &next) const {
        return markerCrossing && plan && next.ready && plan->activePosition == next.activeWorkspacePosition;
    }

    void updateMaxScroll() {
        const float nextMax = max(0.f, activeColumnContentHeight() - kViewportHeight);
        if (fabsf(nextMax - maxScrollOffset) > 0.01f) {
            maxScrollOffset = nextMax;
            if (scrollOffset > maxScrollOffset || scrollOffset < 0.f) {
                scrollOffset = clamp(scrollOffset, 0.f, maxScrollOffset);
                scrollAnim.jump(scrollOffset);
                scrollMode = ScrollMode::None;
                edgeDriving = false;
                edgeSettleDueUs = 0;
            }
        }
    }

    void revealFocusedRow(bool allowAnim, bool reduce) {
        updateMaxScroll();
        const int idx = focusedRowIndex();
        if (idx < 0)
            return;
        const float rowTop = activeRowTopInStrip(focusedWindowId(), idx) + scrollOffset;
        const float target = revealScrollY(scrollOffset, rowTop, kRowHeight, kViewportHeight, maxScrollOffset);
        if (fabsf(target - scrollOffset) < 0.5f)
            return;
        edgeDriving = false;
        edgeSettleDueUs = 0;
        const bool anim = allowAnim && !swapping && !markerCrossing && !reduce;
        if (anim) {
            scrollAnim.jump(scrollOffset);
            scrollAnim.target(target);
            scrollMode = ScrollMode::Reveal;
        } else {
            scrollOffset = target;
            scrollAnim.jump(target);
            scrollMode = ScrollMode::None;
        }
    }

    void syncActiveRowsData(bool reduce, bool allowAnim) {
        const auto *col = activeColumnData();
        const int pos = plan ? plan->activePosition : -999;
        const bool changedWs = (activeRowsPosition != pos);
        if (changedWs) {
            detachAllActiveRowNodes();
            activeRows.clear();
            activeRowsPosition = pos;
        }
        const vector<WindowHintState::Win> empty;
        const auto &wanted = col ? col->rows : empty;
        const bool animate = allowAnim && !changedWs && !reduce;
        const long long now = micros();

        unordered_set<uint64_t> wantedIds;
        wantedIds.reserve(wanted.size());
        for (const auto &w : wanted)
            wantedIds.insert(w.id);

        // 1. Mark removed rows as exiting (or erase immediately if not animating).
        for (auto it = activeRows.begin(); it != activeRows.end();) {
            auto &r = **it;
            if (wantedIds.contains(r.data.id)) {
                if (r.exiting) {
                    r.exiting = false;
                    r.slotClosing = false;
                    r.slotFrom = r.slotHeight;
                    r.slotStart = now;
                }
                ++it;
                continue;
            }
            if (!animate) {
                destroyRowNodes(r);
                it = activeRows.erase(it);
                continue;
            }
            if (!r.exiting) {
                r.exiting = true;
                r.entering = false;
                r.exitStart = now;
                r.slotClosing = false;
                // Capture frozen strip-space geometry for exitGhostLayer.
                r.ghostX = (plan ? columnXFor(plan->activePosition) : narrowPitch) + kCellPaddingX;
                r.ghostY = r.y - scrollOffset;
                r.ghostW = max(0.f, (plan ? columnWidthFor(plan->activePosition) : activeColW) - kCellPaddingX * 2.f);
                detachVisualToGhost(r);
            }
            ++it;
        }

        auto liveSlotFor = [&](int liveIdx) -> int {
            int seen = 0;
            for (int i = 0; i < int(activeRows.size()); ++i) {
                if (!activeRows[size_t(i)]->exiting) {
                    if (seen == liveIdx)
                        return i;
                    ++seen;
                }
            }
            return int(activeRows.size());
        };

        bool hasGhosts = false;
        for (const auto &r : activeRows)
            hasGhosts |= r->exiting;

        // 2. Insert new rows and update/move existing rows while keeping ghosts in place.
        for (int j = 0; j < int(wanted.size()); ++j) {
            const auto &w = wanted[size_t(j)];
            int at = -1;
            for (int i = 0; i < int(activeRows.size()); ++i) {
                if (activeRows[size_t(i)]->data.id == w.id) {
                    at = i;
                    break;
                }
            }
            if (at < 0) {
                auto row = make_unique<ActiveRowState>();
                row->data = w;
                row->liveIndex = j;
                row->entering = animate;
                row->enterStart = now;
                row->slotHeight = animate ? 0.f : kRowPitch;
                row->slotFrom = row->slotHeight;
                row->slotStart = now;
                row->y = float(j) * kRowPitch;
                row->yFrom = row->y;
                row->yStart = now;
                row->yPlaced = true;
                row->hoverT.jump(0.f);
                row->pressT.jump(1.f);
                const int slot = liveSlotFor(j);
                activeRows.insert(activeRows.begin() + slot, std::move(row));
                sceneDirty = true;
            } else {
                const int slot = liveSlotFor(j);
                if (!hasGhosts && slot != at && slot < int(activeRows.size())) {
                    auto moved = std::move(activeRows[size_t(at)]);
                    activeRows.erase(activeRows.begin() + at);
                    const int dst = slot > at ? slot - 1 : slot;
                    activeRows.insert(activeRows.begin() + clamp(dst, 0, int(activeRows.size())), std::move(moved));
                    at = clamp(dst, 0, int(activeRows.size()) - 1);
                }
                auto &r = *activeRows[size_t(at)];
                if (r.data.title != w.title || r.data.icon != w.icon || r.data.focused != w.focused)
                    sceneDirty = true;
                r.data = w;
                r.liveIndex = j;
                r.exiting = false;
            }
        }

        // Update target Y for every live row (240ms OutQuint glide on reorder).
        float accY = 0.f;
        for (auto &rp : activeRows) {
            auto &r = *rp;
            if (!r.exiting) {
                if (!r.yPlaced || !animate) {
                    r.y = r.yFrom = accY;
                    r.yStart = 0;
                    r.yPlaced = true;
                } else if (fabsf(accY - targetRowY(r)) > 0.5f) {
                    r.yFrom = r.y;
                    r.yStart = now;
                }
            }
            accY += r.slotHeight;
        }
        updateMaxScroll();
    }

    float targetRowY(const ActiveRowState &target) const {
        float y = 0.f;
        for (const auto &rp : activeRows) {
            if (rp.get() == &target)
                return y;
            y += rp->slotHeight;
        }
        return y;
    }

    void triggerIndicatorFlash(bool reduce) {
        if (reduce)
            return;
        indFlashStart = micros();
    }

    void syncSelection(bool reduce) {
        const string key = focusedWindowKey();
        const float top = hasTarget() ? (focusedRowTop() + scrollOffset) : (offTop() + scrollOffset);
        if (selectionPlaced && key == selectionKey) {
            const float delta = top - selectionTop;
            if (!reduce && hasTarget() && fabsf(delta) > 0.01f)
                layoutTailOffset -= delta * selectionTailGlide.current;
            selectionTop = top;
            return;
        }
        const float curFrame = lerp(selectionFrameFrom, selectionTop, selectionFrameGlide.current);
        const float curHead = lerp(selectionHeadFrom, selectionTop, selectionHeadGlide.current);
        const float curTail = lerp(selectionTailFrom, selectionTop, selectionTailGlide.current) + layoutTailOffset;
        layoutTailOffset = 0.f;
        selectionTop = top;
        selectionKey = key;
        const bool animate = selectionPlaced && !reduce;
        selectionFrameFrom = curFrame;
        selectionHeadFrom = curHead;
        selectionTailFrom = curTail;
        if (animate) {
            selectionFrameGlide.jump(0.f);
            selectionFrameGlide.target(1.f);
            selectionHeadGlide.jump(0.f);
            selectionHeadGlide.target(1.f);
            selectionTailGlide.jump(0.f);
            selectionTailGlide.target(1.f);
            if (hasTarget())
                triggerIndicatorFlash(reduce);
        } else {
            selectionFrameGlide.jump(1.f);
            selectionHeadGlide.jump(1.f);
            selectionTailGlide.jump(1.f);
        }
        selectionPlaced = true;
    }

    float crossingTopNow() const {
        const float c = crossingRun.current;
        const bool onExitLeg = c < 0.5f;
        const float legP = onExitLeg ? (c * 2.f) : ((c - 0.5f) * 2.f);
        const bool up = journeyDirection < 0;
        const float exitTo = up ? offTop() : offBottom();
        const float crossingFrom = up ? offBottom() : offTop();
        const float crossingTo = crossingRetargeting ? crossingRetarget.current : frozenCrossingTo;
        return onExitLeg ? lerp(exitFromVal, exitTo, legP) : lerp(crossingFrom, crossingTo, legP);
    }

    void enterMarkerCrossing(bool reduce) {
        if (markerCrossing)
            return;
        markerCrossing = true;
        const float curHead = lerp(selectionHeadFrom, selectionTop, selectionHeadGlide.current);
        const float curTail = lerp(selectionTailFrom, selectionTop, selectionTailGlide.current) + layoutTailOffset;
        headY = curHead + markerOffset();
        tailY = curTail + markerOffset();
        pinArmed = true;
        pinHead = headY;
        lastTickUs = micros();
        (void)reduce;
    }

    void leaveMarkerCrossing(bool reduce) {
        if (!markerCrossing)
            return;
        const float endCrossingTop = crossingTopNow();
        markerCrossing = false;
        departingRowIndex = -1;
        departingScroll = 0.f;
        exitFromVal = 0.f;
        journeyScroll = scrollOffset;
        journeyDirection = 1;
        pinArmed = false;
        crossingRetargeting = false;

        selectionPlaced = false;
        syncSelection(reduce);
        selectionFrameFrom = endCrossingTop + scrollOffset;
        selectionHeadFrom = headY - markerOffset();
        selectionTailFrom = tailY - markerOffset();
        selectionFrameGlide.jump(1.f);
        if (reduce) {
            selectionHeadGlide.jump(1.f);
            selectionTailGlide.jump(1.f);
        } else {
            selectionHeadGlide.jump(0.f);
            selectionHeadGlide.target(1.f);
            selectionTailGlide.jump(0.f);
            selectionTailGlide.target(1.f);
        }
    }

    void carryAcrossPublish() {
        aiming = false;
        const float target = crossingTopNow() + markerOffset() + scrollOffset;
        if (pinArmed) {
            const float diff = target - pinHead;
            headY += diff;
            tailY += diff;
        } else {
            headY = tailY = target;
            pinArmed = true;
        }
        pinHead = target;
        journeyScroll = scrollOffset;
    }

    void commitHint(bool reduce) {
        const auto rest = makeRestPlan(hint);
        if (rest && plan && !swapping && !markerCrossing && plan->activePosition == rest->activePosition) {
            plan = rest;
            columns = buildStripColumns(&hint, nullptr, *rest);
            shownReady = hint.ready;
            syncActiveRowsData(reduce, true);
            revealFocusedRow(true, reduce);
            syncSelection(reduce);
            sceneDirty = true;
            return;
        }
        swapping = false;
        slideRun.jump(1.f);
        leavingHint.reset();
        if (markerCrossing)
            leaveMarkerCrossing(reduce);
        crossingRun.jump(1.f);
        crossingRetargeting = false;
        departingRowIndex = -1;
        departingScroll = 0.f;
        exitFromVal = 0.f;
        journeyDirection = 1;
        plan = rest;
        shownReady = hint.ready && rest.has_value();
        if (rest) {
            positionFrom = positionTo = float(rest->toPosition);
            columns = buildStripColumns(&hint, nullptr, *rest);
        } else {
            columns.clear();
        }
        syncActiveRowsData(reduce, false);
        revealFocusedRow(false, reduce);
        selectionPlaced = false;
        syncSelection(reduce);
        sceneDirty = true;
    }

    void startSlide(const StripPlan &nextPlan, bool reduce) {
        departingScroll = scrollOffset;
        journeyScroll = scrollOffset;
        aiming = true;
        enterMarkerCrossing(reduce);
        swapping = true;

        plan = nextPlan;
        columns = buildStripColumns(&hint, leavingHint ? &*leavingHint : nullptr, nextPlan);
        shownReady = hint.ready;
        journeyDirection = nextPlan.direction;

        syncActiveRowsData(reduce, false);
        revealFocusedRow(false, reduce);

        departingRowIndex = leavingHint ? focusedIndexIn(leavingHint->windows) : -1;
        const bool up = journeyDirection < 0;
        const float exitTo = up ? offTop() : offBottom();
        exitFromVal = departingRowIndex < 0 ? exitTo : float(departingRowIndex) * kRowPitch - departingScroll;
        const float crossingFrom = up ? offBottom() : offTop();
        crossingRetargeting = false;
        frozenCrossingTo = hasTarget() ? focusedRowTop() : crossingFrom;

        positionFrom = float(nextPlan.fromPosition);
        positionTo = float(nextPlan.toPosition);
        slideRun.jump(0.f);
        slideRun.target(1.f);
        crossingRun.jump(0.f);
        crossingRun.target(1.f);
        triggerIndicatorFlash(reduce);
        carryAcrossPublish();
        sceneDirty = true;
    }

    void reaimSlide(const StripPlan &nextPlan, bool reduce) {
        aiming = true;
        const float here = panelPosition();
        const float markerHere = crossingTopNow();
        exitFromVal = markerHere;
        // Keep journeyDirection unchanged so the sweep does not bend mid-flight.
        plan = nextPlan;
        columns = buildStripColumns(&hint, leavingHint ? &*leavingHint : nullptr, nextPlan);
        shownReady = hint.ready;
        swapping = true;
        markerCrossing = true;

        syncActiveRowsData(reduce, false);
        revealFocusedRow(false, reduce);

        const bool up = journeyDirection < 0;
        const float crossingFrom = up ? offBottom() : offTop();
        crossingRetargeting = false;
        frozenCrossingTo = hasTarget() ? focusedRowTop() : crossingFrom;

        positionFrom = here;
        positionTo = float(nextPlan.toPosition);
        slideRun.jump(0.f);
        slideRun.target(1.f);
        crossingRun.jump(0.f);
        crossingRun.target(1.f);
        triggerIndicatorFlash(reduce);
        carryAcrossPublish();
        sceneDirty = true;
    }

    void replaceArriving(bool reduce) {
        if (!plan)
            return;
        const string prevKey = focusedWindowKey();
        columns = buildStripColumns(&hint, leavingHint ? &*leavingHint : nullptr, *plan);
        shownReady = hint.ready;
        syncActiveRowsData(reduce, false);
        revealFocusedRow(false, reduce);
        const string nextKey = focusedWindowKey();
        if (nextKey != prevKey && hasTarget()) {
            const float curTo = crossingRetargeting ? crossingRetarget.current : frozenCrossingTo;
            const float nextTo = focusedRowTop();
            crossingRetarget.jump(curTo);
            crossingRetarget.target(nextTo);
            crossingRetargeting = !reduce;
            frozenCrossingTo = nextTo;
            triggerIndicatorFlash(reduce);
        }
        sceneDirty = true;
    }

    void applyHint(const WindowHintState &next, bool reduce) {
        hint = next;
        hasHint = true;
        if (reduce || !shownReady) {
            lastFrame = next;
            commitHint(reduce);
            return;
        }
        const int dir = stepDir(next.previousActiveWorkspacePosition, next.activeWorkspacePosition);
        if (dir == 0) {
            lastFrame = next;
            if (joinsMarkerJourney(next))
                replaceArriving(reduce);
            else
                commitHint(reduce);
            return;
        }
        const auto nextPlan = makeStripPlan(next.previousActiveWorkspacePosition, next.activeWorkspacePosition);
        if (!nextPlan) {
            lastFrame = next;
            commitHint(reduce);
            return;
        }
        WindowHintState leaving = lastFrame;
        lastFrame = next;
        leavingHint = std::move(leaving);
        if (swapping)
            reaimSlide(*nextPlan, reduce);
        else
            startSlide(*nextPlan, reduce);
    }

    // ---- Scene mounting & destruction helpers ----

    void detachVisualToGhost(ActiveRowState &r) {
        if (!r.visualNode || !exitGhostLayer || r.attachedToGhost)
            return;
        if (r.rootNode)
            r.rootNode->removeChild(r.visualNode);
        // Re-create a lightweight ghost visual on exitGhostLayer in rebuildScene;
        // clearing pointers here ensures clean ownership.
        r.visualNode = nullptr;
        r.bg = nullptr;
        r.focusMask = nullptr;
        r.iconImg = nullptr;
        r.titleLbl = nullptr;
        r.clickPulse = {};
        r.attachedToGhost = true;
        sceneDirty = true;
    }

    void destroyRowNodes(ActiveRowState &r) {
        if (r.rootNode && r.rootNode->parent())
            r.rootNode->parent()->removeChild(r.rootNode);
        if (r.attachedToGhost && r.visualNode && exitGhostLayer)
            exitGhostLayer->removeChild(r.visualNode);
        r.rootNode = nullptr;
        r.visualNode = nullptr;
        r.bg = nullptr;
        r.focusMask = nullptr;
        r.iconImg = nullptr;
        r.titleLbl = nullptr;
        r.clickPulse = {};
        r.attachedToGhost = false;
    }

    void detachAllActiveRowNodes() {
        for (auto &rp : activeRows) {
            rp->rootNode = nullptr;
            rp->visualNode = nullptr;
            rp->bg = nullptr;
            rp->focusMask = nullptr;
            rp->iconImg = nullptr;
            rp->titleLbl = nullptr;
            rp->clickPulse = {};
            rp->attachedToGhost = false;
        }
    }

    void detach() {
        bodyHost = nullptr;
        clipRoot = nullptr;
        waitingLabel = nullptr;
        stripNode = nullptr;
        exitGhostLayer = nullptr;
        columnsLayer = nullptr;
        focusFrame = nullptr;
        focusIndicator = nullptr;
        indFlashBleed = nullptr;
        indFlashWash = nullptr;
        columnNodes.clear();
        detachAllActiveRowNodes();
        sceneDirty = true;
    }

    void mount(Node &bodyLayer, Renderer &r, const Look &look, float targetFaceW, bool reduce) {
        detach();
        bodyHost = &bodyLayer;
        cachedLook = look;
        updateScale(targetFaceW);

        clipRoot = child<Node>(bodyLayer);
        clipRoot->setClipChildren(true);
        place(*clipRoot, kSurfaceInset, kSurfaceInset, panelW, contentHeight());

        waitingLabel = label(*clipRoot, "等待活动工作区", 11.f, look.muted);
        waitingLabel->setVisible(!shownReady);

        stripNode = child<Node>(*clipRoot);
        place(*stripNode, 0.f, kStripY, panelW, max(0.f, contentHeight() - kStripY * 2.f));

        exitGhostLayer = child<Node>(*stripNode);
        exitGhostLayer->setZIndex(-1);
        exitGhostLayer->setHitTestVisible(false);

        columnsLayer = child<Node>(*stripNode);
        columnsLayer->setZIndex(0);

        focusFrame = box(*stripNode, transparent, 6.f);
        focusFrame->setZIndex(5);
        focusFrame->setHitTestVisible(false);
        focusFrame->setBorder(look.accent, 1.5f);

        indFlashBleed = child<RectNode>(*stripNode);
        indFlashBleed->setZIndex(6);
        indFlashBleed->setHitTestVisible(false);
        indFlashBleed->setVisible(false);

        focusIndicator = box(*stripNode, look.accent, kIndicatorRadius);
        focusIndicator->setZIndex(6);
        focusIndicator->setHitTestVisible(false);

        indFlashWash = box(*stripNode, look.tick, kIndicatorRadius);
        indFlashWash->setZIndex(7);
        indFlashWash->setHitTestVisible(false);
        indFlashWash->setVisible(false);

        syncIndicatorFlashStyle(look);
        rebuildColumnsScene(r, look);
        prepare(r, look, reduce);
    }

    void syncIndicatorFlashStyle(const Look &look) {
        if (!indFlashBleed || !indFlashWash)
            return;
        // On light surfaces, palette's tick (#FFFFFF) and tickHalo (~99% white) vanish.
        // Use a rich accent outer bloom + crisp bright-accent inner sheen so the indicator
        // highlight remains clearly visible on white backgrounds; dark mode is unchanged.
        const bool glowOn = look.tickHalo.a > 0.001f;
        const Color glow = glowOn ? (look.light ? blendColor(look.accent, hex("#000000"), 0.10f) : look.tickHalo)
                                  : transparent;
        const Color wash = look.light ? blendColor(look.accent, hex("#FFFFFF"), 0.55f) : look.tick;
        indFlashBleed->setStyle({.fill = withAlpha(glow, glow.a * (look.light ? 1.f : 0.7f)),
                                 .radius = kIndicatorRadius,
                                 .softness = (look.light ? 10.f : 8.f) * 1.25f,
                                 .outerShadow = true});
        indFlashWash->setFill(wash);
    }

    void populateEmptySlot(Node &parent, Renderer &r, const Look &look, EmptySlotNode &slot, const string &text,
                           float cardW) {
        slot.rootNode = child<Node>(parent);
        place(*slot.rootNode, kCellPaddingX, 0.f, cardW, kRowHeight);
        slot.rootNode->setHitTestVisible(false);
        slot.outline = box(*slot.rootNode, transparent, 6.f);
        slot.outline->setBorder(withAlpha(look.muted, 0.28f), 1.f);
        place(*slot.outline, 0.f, 0.f, cardW, kRowHeight);
        slot.idxLbl = label(*slot.rootNode, text, 11.f, look.muted);
        slot.idxLbl->setMaxWidth(max(1.f, cardW - 16.f));
        alignText(r, *slot.idxLbl, cardW * 0.5f, kRowHeight * 0.5f, true);
        slot.text = text;
    }

    void buildActiveRowVisual(ActiveRowState &row, Node &parent, Renderer &r, const Look &look, float cardW) {
        auto *vis = child<Node>(parent);
        row.visualNode = vis;
        place(*vis, 0.f, 0.f, cardW, kRowHeight);

        row.bg = box(*vis, look.face, 6.f);
        place(*row.bg, 0.f, 0.f, cardW, kRowHeight);

        row.focusMask = box(*vis, look.selectedFill, 6.f);
        row.focusMask->setHitTestVisible(false);
        row.focusMask->setVisible(false);

        string iconPath = row.data.icon;
        if (iconPath.empty() && !row.data.appId.empty())
            iconPath = index.iconPath(row.data.appId);
        const bool hasIcon = !iconPath.empty();
        if (hasIcon) {
            row.iconImg = child<Image>(*vis);
            place(*row.iconImg, kGlyphInset, (kRowHeight - kGlyphWidth) * 0.5f, kGlyphWidth, kGlyphWidth);
            row.iconImg->setSourceFile(r, iconPath);
        } else {
            row.iconImg = nullptr;
        }
        const float textX = hasIcon ? (kGlyphInset + kGlyphWidth + 8.f) : 8.f;
        const Color txtCol = row.data.focused ? look.ink : withAlpha(look.ink, 0.82f);
        row.titleLbl =
            label(*vis, row.data.title, 12.f, txtCol, row.data.focused ? FontWeight::Bold : FontWeight::Normal);
        row.titleLbl->setMaxWidth(max(1.f, cardW - textX - 8.f));
        alignText(r, *row.titleLbl, textX, kRowHeight * 0.5f);
        row.mountedIcon = iconPath;
        row.mountedTitle = row.data.title;
        row.mountedFocused = row.data.focused;
    }

    void rebuildColumnsScene(Renderer &r, const Look &look) {
        if (!stripNode || !columnsLayer || !exitGhostLayer)
            return;
        sceneDirty = false;
        stripNode->removeChild(columnsLayer);
        columnsLayer = child<Node>(*stripNode);
        columnsLayer->setZIndex(0);
        stripNode->removeChild(exitGhostLayer);
        exitGhostLayer = child<Node>(*stripNode);
        exitGhostLayer->setZIndex(-1);
        exitGhostLayer->setHitTestVisible(false);
        columnNodes.clear();
        detachAllActiveRowNodes();

        if (!shownReady || !plan)
            return;

        for (const auto &colData : columns) {
            auto cn = make_unique<ColumnNode>();
            cn->position = colData.position;
            cn->isActive = (colData.position == plan->activePosition);
            cn->x = columnXFor(colData.position);
            cn->w = columnWidthFor(colData.position);
            const float cardW = max(0.f, cn->w - kCellPaddingX * 2.f);

            cn->rootNode = child<Node>(*columnsLayer);
            place(*cn->rootNode, cn->x, 0.f, cn->w, kViewportHeight);

            if (cn->isActive) {
                cn->viewportNode = child<Node>(*cn->rootNode);
                cn->viewportNode->setClipChildren(true);
                place(*cn->viewportNode, 0.f, 0.f, cn->w, min(activeColumnContentHeight(), kViewportHeight));

                cn->contentNode = child<Node>(*cn->viewportNode);
                place(*cn->contentNode, 0.f, -scrollOffset, cn->w, max(kRowHeight, activeColumnContentHeight()));

                bool anyLive = false;
                for (auto &rp : activeRows) {
                    auto &row = *rp;
                    if (row.exiting) {
                        row.attachedToGhost = true;
                        buildActiveRowVisual(row, *exitGhostLayer, r, look, max(1.f, row.ghostW));
                        continue;
                    }
                    anyLive = true;
                    row.attachedToGhost = false;
                    row.rootNode = child<Node>(*cn->contentNode);
                    place(*row.rootNode, kCellPaddingX, row.y, cardW, kRowHeight);
                    buildActiveRowVisual(row, *row.rootNode, r, look, cardW);
                }
                if (!anyLive) {
                    if (string wsLbl = workspaceLabelFor(colData.position); !wsLbl.empty())
                        populateEmptySlot(*cn->contentNode, r, look, cn->emptySlot, wsLbl, cardW);
                }
            } else {
                cn->contentNode = child<Node>(*cn->rootNode);
                place(*cn->contentNode, 0.f, 0.f, cn->w, kViewportHeight);
                if (colData.rows.empty()) {
                    if (string wsLbl = workspaceLabelFor(colData.position); !wsLbl.empty())
                        populateEmptySlot(*cn->contentNode, r, look, cn->emptySlot, wsLbl, cardW);
                } else {
                    for (int i = 0; i < int(colData.rows.size()); ++i) {
                        auto nr = make_unique<NeighbourRowNode>();
                        nr->data = colData.rows[size_t(i)];
                        nr->rowIndex = i;
                        nr->hoverT.jump(hoveredWinId == nr->data.id ? 1.f : 0.f);

                        nr->rootNode = child<Node>(*cn->contentNode);
                        place(*nr->rootNode, kCellPaddingX, float(i) * kRowPitch, cardW, kRowHeight);

                        nr->bg = box(*nr->rootNode, look.face, 6.f);
                        place(*nr->bg, 0.f, 0.f, cardW, kRowHeight);
                        nr->bg->setOpacity(lerp(0.40f, 0.72f, nr->hoverT.current));

                        nr->focusMask = box(*nr->rootNode, look.selectedFill, 6.f);
                        nr->focusMask->setHitTestVisible(false);
                        nr->focusMask->setVisible(false);

                        string iconPath = nr->data.icon;
                        if (iconPath.empty() && !nr->data.appId.empty())
                            iconPath = index.iconPath(nr->data.appId);
                        const bool hasIcon = !iconPath.empty();
                        if (hasIcon) {
                            nr->iconImg = child<Image>(*nr->rootNode);
                            place(*nr->iconImg, kGlyphInset, (kRowHeight - kGlyphWidth) * 0.5f, kGlyphWidth,
                                  kGlyphWidth);
                            nr->iconImg->setSourceFile(r, iconPath);
                            nr->iconImg->setOpacity(lerp(0.55f, 1.f, nr->hoverT.current));
                        }
                        const float textX = hasIcon ? (kGlyphInset + kGlyphWidth + 8.f) : 8.f;
                        nr->titleLbl = label(*nr->rootNode, nr->data.title, 12.f,
                                             blendColor(look.muted, look.ink, nr->hoverT.current));
                        nr->titleLbl->setMaxWidth(max(1.f, cardW - textX - 6.f));
                        alignText(r, *nr->titleLbl, textX, kRowHeight * 0.5f);
                        cn->neighbourRows.push_back(std::move(nr));
                    }
                }
            }
            columnNodes[colData.position] = std::move(cn);
        }
    }

    // ---- Per-frame animation & geometric placement ----

    bool prepare(Renderer &r, const Look &look, bool reduce) {
        if (!clipRoot)
            return false;
        if (look.light != cachedLook.light || !(look.accent == cachedLook.accent) ||
            !(look.tick == cachedLook.tick) || !(look.tickHalo == cachedLook.tickHalo))
            syncIndicatorFlashStyle(look);
        cachedLook = look;
        bool moving = false;
        const long long now = micros();
        const float dtMs = lastTickUs > 0 ? clamp(float(now - lastTickUs) * 0.001f, 0.5f, 64.f) : 16.f;
        lastTickUs = now;

        // 1. Advance strip crossing clock (160ms OutQuad).
        if (swapping) {
            moving |= slideRun.advance(kSlideMs, reduce, Ease::OutQuad);
            if (slideRun.current >= 1.f) {
                leavingHint.reset();
                swapping = false;
                if (auto rest = makeRestPlan(hint)) {
                    plan = rest;
                    positionFrom = positionTo = float(rest->toPosition);
                    columns = buildStripColumns(&hint, nullptr, *rest);
                }
                slideRun.jump(1.f);
                sceneDirty = true;
            }
        }

        // 2. Advance 2-leg marker crossing clock (320ms InOutQuad).
        if (markerCrossing) {
            if (crossingRetargeting) {
                moving |= crossingRetarget.advance(kRowMoveMs, reduce, Ease::OutQuint);
                if (crossingRetarget.current == crossingRetarget.to)
                    crossingRetargeting = false;
            }
            moving |= crossingRun.advance(kCrossingMs, reduce, Ease::InOutQuad);
            // Update crossing trail head & exponential wall-clock follower.
            if (!aiming) {
                if (fabsf(scrollOffset - journeyScroll) > 0.001f) {
                    tailY += (scrollOffset - journeyScroll);
                    journeyScroll = scrollOffset;
                }
                const float target = crossingTopNow() + markerOffset() + scrollOffset;
                const float step = target - pinHead;
                if (pinArmed && step * float(journeyDirection) < 0.f) {
                    // Corner wrap or height blip: carry tail so wake never spikes across panel.
                    tailY += step;
                }
                headY = target;
                pinHead = target;
                pinArmed = true;
                if (reduce) {
                    tailY = headY;
                } else {
                    const float alpha = 1.f - powf(1.f - kFollowRate, dtMs / 16.f);
                    tailY += (headY - tailY) * alpha;
                }
            }
            if (crossingRun.current >= 1.f) {
                leaveMarkerCrossing(reduce);
                moving = true;
            }
        } else {
            // At-rest focus frame & dual-speed trail glides.
            moving |= selectionFrameGlide.advance(kFrameGlideMs, reduce, Ease::OutQuint);
            moving |= selectionHeadGlide.advance(kTrailHeadMs, reduce, Ease::OutQuad);
            moving |= selectionTailGlide.advance(kTrailTailMs, reduce, Ease::OutSine);
            if (fabsf(layoutTailOffset) > 0.01f) {
                if (reduce || fabsf(layoutTailOffset) < 0.1f) {
                    layoutTailOffset = 0.f;
                } else {
                    layoutTailOffset *= powf(1.f - kFollowRate, dtMs / 16.f);
                    moving = true;
                }
            }
        }

        // 3. Advance active row enter / exit / reorder animations.
        bool dropGhost = false;
        for (auto &rp : activeRows) {
            auto &row = *rp;
            if (row.entering) {
                const float t = reduce ? 1.f : unit(float(now - row.enterStart) * 0.001f / kRowEnterMs);
                row.slotHeight = lerp(0.f, kRowPitch, ease(t));
                if (t >= 1.f) {
                    row.slotHeight = kRowPitch;
                    row.entering = false;
                } else {
                    moving = true;
                }
            } else if (row.exiting) {
                const float ageMs = float(now - row.exitStart) * 0.001f;
                if (!row.slotClosing && ageMs >= kRowGhostDelayMs) {
                    row.slotClosing = true;
                    row.slotFrom = row.slotHeight;
                    row.slotStart = now;
                }
                if (row.slotClosing) {
                    const float st = reduce ? 1.f : unit(float(now - row.slotStart) * 0.001f / kRowExitSlotMs);
                    row.slotHeight = lerp(row.slotFrom, 0.f, ease(st));
                }
                const float totalMs = max(kRowGhostExitMs, kRowGhostDelayMs + kRowExitSlotMs);
                if (reduce || ageMs >= totalMs)
                    dropGhost = true;
                else
                    moving = true;
            } else {
                row.slotHeight = kRowPitch;
            }
        }
        if (dropGhost) {
            for (auto it = activeRows.begin(); it != activeRows.end();) {
                const auto &row = **it;
                const float ageMs = float(now - row.exitStart) * 0.001f;
                const float totalMs = max(kRowGhostExitMs, kRowGhostDelayMs + kRowExitSlotMs);
                if (row.exiting && (reduce || ageMs >= totalMs)) {
                    it = activeRows.erase(it);
                    sceneDirty = true;
                } else {
                    ++it;
                }
            }
            // Re-run target Y updates once ghosts clear.
            updateMaxScroll();
        }

        float accY = 0.f;
        for (auto &rp : activeRows) {
            auto &row = *rp;
            if (!row.exiting) {
                if (row.yStart > 0 && !reduce) {
                    const float t = unit(float(now - row.yStart) * 0.001f / kRowMoveMs);
                    row.y = lerp(row.yFrom, accY, ease(t));
                    if (t >= 1.f) {
                        row.y = accY;
                        row.yStart = 0;
                    } else {
                        moving = true;
                    }
                } else {
                    row.y = accY;
                    row.yStart = 0;
                }
            }
            accY += row.slotHeight;
        }
        updateMaxScroll();

        // 4. Advance scroll & edge-overscroll settle.
        if (edgeSettleDueUs > 0 && now >= edgeSettleDueUs) {
            edgeSettleDueUs = 0;
            edgeDriving = false;
            const float clamped = clamp(scrollOffset, 0.f, maxScrollOffset);
            if (fabsf(clamped - scrollOffset) > 0.25f && !reduce) {
                scrollAnim.jump(scrollOffset);
                scrollAnim.target(clamped);
                scrollMode = ScrollMode::EdgeSettle;
            } else {
                scrollOffset = clamped;
                scrollMode = ScrollMode::None;
            }
        } else if (edgeSettleDueUs > 0) {
            moving = true;
        }
        if (scrollMode != ScrollMode::None) {
            const float dur = scrollMode == ScrollMode::Reveal     ? scrollMs
                              : scrollMode == ScrollMode::EdgeDrive ? kEdgeDriveMs
                                                                    : kEdgeSettleMs;
            if (scrollMode == ScrollMode::EdgeSettle) {
                const float t = reduce ? 1.f : unit(elapsed(scrollAnim.start) / dur);
                scrollAnim.current = lerp(scrollAnim.from, scrollAnim.to, easeInOutCubic(t));
                scrollOffset = scrollAnim.current;
                if (t < 1.f)
                    moving = true;
                else
                    scrollMode = ScrollMode::None;
            } else {
                const bool m = scrollAnim.advance(dur, reduce, Ease::OutQuint);
                scrollOffset = scrollAnim.current;
                if (m)
                    moving = true;
                else
                    scrollMode = ScrollMode::None;
            }
        }

        // 5. Rebuild scene tree if columns/rows changed.
        if (sceneDirty)
            rebuildColumnsScene(r, look);

        // 6. Position root clip, waiting label, and strip.
        const float ch = contentHeight();
        place(*clipRoot, kSurfaceInset, kSurfaceInset, panelW, ch);
        if (waitingLabel) {
            waitingLabel->setVisible(!shownReady);
            if (!shownReady)
                alignText(r, *waitingLabel, panelW * 0.5f, ch * 0.5f, true);
        }
        if (stripNode) {
            stripNode->setVisible(shownReady);
            place(*stripNode, 0.f, kStripY, panelW, max(0.f, ch - kStripY * 2.f));
        }
        if (!shownReady || !plan)
            return moving;

        // 7. Compute live focus frame & trail indicator geometry in strip space.
        const float activeColX = columnXFor(plan->activePosition);
        const float activeColWNow = columnWidthFor(plan->activePosition);
        const int leavingPos = plan->fromPosition;
        const bool onExitLeg = markerCrossing && crossingRun.current < 0.5f;
        const float markerColX = (markerCrossing && onExitLeg) ? columnXFor(leavingPos) : activeColX;
        const float markerColW = (markerCrossing && onExitLeg) ? columnWidthFor(leavingPos) : activeColWNow;
        const float frameLeft = markerColX + kCellPaddingX;
        const float frameWidth = max(0.f, markerColW - kCellPaddingX * 2.f);
        const float frameTop = markerCrossing
                                   ? crossingTopNow()
                                   : (lerp(selectionFrameFrom, selectionTop, selectionFrameGlide.current) - scrollOffset);

        markerOp.target(markerHasTarget() ? 1.f : 0.f);
        moving |= markerOp.advance(fast, reduce, Ease::OutQuint);

        if (focusFrame) {
            focusFrame->setVisible(markerOp.current > 0.001f);
            focusFrame->setOpacity(markerOp.current);
            focusFrame->setBorder(look.accent, hasTarget() || markerCrossing ? 1.5f : 0.f);
            place(*focusFrame, frameLeft, frameTop, frameWidth, kRowHeight);
        }

        // Indicator bar geometry (rotated 90° from workspace bar).
        float barTop = 0.f, barLen = indicatorLength();
        if (markerCrossing) {
            barTop = min(headY, tailY) - scrollOffset;
            barLen = indicatorLength() + fabsf(headY - tailY);
        } else {
            const float curHead = lerp(selectionHeadFrom, selectionTop, selectionHeadGlide.current);
            const float curTail = lerp(selectionTailFrom, selectionTop, selectionTailGlide.current) + layoutTailOffset;
            barTop = min(curHead, curTail) + markerOffset() - scrollOffset;
            barLen = indicatorLength() + fabsf(curHead - curTail);
        }
        const float indX = markerColX + kCardClearance;
        if (focusIndicator) {
            focusIndicator->setVisible(markerOp.current > 0.001f);
            focusIndicator->setOpacity(markerOp.current);
            focusIndicator->setFill(look.accent);
            place(*focusIndicator, indX, barTop, kIndicatorThickness, barLen);
        }

        // Indicator switch flash (320ms InOutQuad).
        if (indFlashStart > 0 && !reduce && indFlashBleed && indFlashWash) {
            const float t = unit(elapsed(indFlashStart) / kFlashMs);
            const float level = 1.f - easeInOutQuad(t);
            if (level <= 0.001f) {
                indFlashStart = 0;
                indFlashBleed->setVisible(false);
                indFlashWash->setVisible(false);
            } else {
                const float washPeak = look.light ? 0.68f : 0.30f;
                place(*indFlashBleed, indX, barTop, kIndicatorThickness, barLen);
                place(*indFlashWash, indX, barTop, kIndicatorThickness, barLen);
                indFlashBleed->setVisible(true);
                indFlashWash->setVisible(true);
                indFlashBleed->setOpacity(min(1.f, (look.light ? 1.35f : 1.1f) * level));
                indFlashWash->setOpacity(washPeak * level);
                moving = true;
            }
        } else if (indFlashBleed && indFlashWash) {
            indFlashBleed->setVisible(false);
            indFlashWash->setVisible(false);
        }

        // Helper: update a card's exact 2D focus mask intersection with focusFrame.
        auto updateFocusMask = [&](Box *mask, float cardLeft, float cardTop, float cardW) {
            if (!mask)
                return;
            if (markerOp.current <= 0.001f) {
                mask->setVisible(false);
                return;
            }
            const float xOverlap = min(cardLeft + cardW, frameLeft + frameWidth) - max(cardLeft, frameLeft);
            if (xOverlap <= 0.f) {
                mask->setVisible(false);
                return;
            }
            const float mTop = max(cardTop, frameTop);
            const float mBot = min(cardTop + kRowHeight, frameTop + kRowHeight);
            const float mH = mBot - mTop;
            if (mH <= 0.f) {
                mask->setVisible(false);
                return;
            }
            mask->setVisible(true);
            mask->setFill(look.selectedFill);
            mask->setOpacity(markerOp.current);
            place(*mask, 0.f, mTop - cardTop, cardW, mH);
        };

        // 8. Place all strip columns, rows, ghosts, hover/press/flash, and geometric focus masks.
        for (auto &[pos, cnPtr] : columnNodes) {
            auto &cn = *cnPtr;
            cn.x = columnXFor(pos);
            cn.w = columnWidthFor(pos);
            const float cardW = max(0.f, cn.w - kCellPaddingX * 2.f);
            const float cardLeft = cn.x + kCellPaddingX;
            place(*cn.rootNode, cn.x, 0.f, cn.w, kViewportHeight);

            if (cn.isActive) {
                const float actH = activeColumnContentHeight();
                if (cn.viewportNode)
                    place(*cn.viewportNode, 0.f, 0.f, cn.w, min(actH, kViewportHeight));
                if (cn.contentNode)
                    place(*cn.contentNode, 0.f, -scrollOffset, cn.w, max(kRowHeight, actH));
                if (cn.emptySlot.rootNode) {
                    place(*cn.emptySlot.rootNode, kCellPaddingX, 0.f, cardW, kRowHeight);
                    if (cn.emptySlot.outline)
                        place(*cn.emptySlot.outline, 0.f, 0.f, cardW, kRowHeight);
                    if (cn.emptySlot.idxLbl) {
                        cn.emptySlot.idxLbl->setMaxWidth(max(1.f, cardW - 16.f));
                        alignText(r, *cn.emptySlot.idxLbl, cardW * 0.5f, kRowHeight * 0.5f, true);
                    }
                }
                for (auto &rp : activeRows) {
                    auto &row = *rp;
                    if (row.exiting) {
                        if (!row.visualNode)
                            continue;
                        const float ageMs = float(now - row.exitStart) * 0.001f;
                        const float tOp = reduce ? 1.f : unit(ageMs / kRowGhostExitMs);
                        const float tSc = reduce ? 1.f : easeOutSoft(unit(ageMs / kRowGhostExitMs));
                        const float tOff = reduce ? 1.f : ease(unit(ageMs / kRowGhostExitMs));
                        const float sc = lerp(1.f, kRowGhostScale, tSc);
                        const float off = lerp(0.f, kRowGhostOffset, tOff);
                        row.visualNode->setTransformOrigin(0.f, 0.f);
                        row.visualNode->setScale(sc);
                        row.visualNode->setOpacity(1.f - tOp);
                        place(*row.visualNode, row.ghostX + off, row.ghostY + off, max(1.f, row.ghostW), kRowHeight);
                        if (row.focusMask)
                            row.focusMask->setVisible(false);
                        continue;
                    }
                    if (!row.rootNode || !row.visualNode)
                        continue;
                    place(*row.rootNode, kCellPaddingX, row.y, cardW, kRowHeight);

                    // Enter visual transform (opacity 140ms OutQuad, scale 0.7->1 240ms outSoft, offset +8->0 240ms OutQuint).
                    float visOp = 1.f, visSc = 1.f, visOff = 0.f;
                    if (row.enterStart > 0 && !reduce) {
                        const float ageMs = float(now - row.enterStart) * 0.001f;
                        if (ageMs < kRowGhostExitMs) {
                            visOp = easeOutQuad(unit(ageMs / kRowEnterMs));
                            visSc = lerp(kRowGhostScale, 1.f, easeOutSoft(unit(ageMs / kRowGhostExitMs)));
                            visOff = lerp(kRowGhostOffset, 0.f, ease(unit(ageMs / kRowGhostExitMs)));
                            moving = true;
                        } else {
                            row.enterStart = 0;
                        }
                    }

                    const bool canInteract = !swapping && !row.entering && !row.exiting;
                    row.hoverT.target(canInteract && hoveredWinId == row.data.id ? 1.f : 0.f);
                    moving |= row.hoverT.advance(fast, reduce, Ease::OutQuint);
                    row.pressT.target(canInteract && !reduce && pressedWinId == row.data.id ? 0.985f : 1.f);
                    moving |= row.pressT.advance(fast, reduce, Ease::OutQuint);

                    row.visualNode->setTransformOrigin(visOff > 0.01f ? 0.f : cardW * 0.5f,
                                                       visOff > 0.01f ? 0.f : kRowHeight * 0.5f);
                    row.visualNode->setScale(visSc * row.pressT.current);
                    row.visualNode->setOpacity(visOp);
                    place(*row.visualNode, visOff, visOff, cardW, kRowHeight);

                    if (row.bg) {
                        place(*row.bg, 0.f, 0.f, cardW, kRowHeight);
                        row.bg->setFill(blendColor(look.face, look.hoverFill, row.hoverT.current));
                    }
                    if (row.titleLbl) {
                        const float textX = row.iconImg ? (kGlyphInset + kGlyphWidth + 8.f) : 8.f;
                        row.titleLbl->setMaxWidth(max(1.f, cardW - textX - 8.f));
                    }

                    // Active row click flash (800ms OutQuint).
                    if (!reduce && clickedWinId == row.data.id && elapsed(clickFlashStart) < clickFlashDuration) {
                        if (!row.clickPulse.wash)
                            row.clickPulse.mount(*row.visualNode, look, 6.f);
                        row.clickPulse.start = clickFlashStart;
                        moving |= row.clickPulse.draw(0.f, 0.f, cardW, kRowHeight);
                    } else if (row.clickPulse.start) {
                        row.clickPulse.cancel();
                    }

                    updateFocusMask(row.focusMask, cardLeft, row.y - scrollOffset, cardW);
                }
            } else {
                if (cn.contentNode)
                    place(*cn.contentNode, 0.f, 0.f, cn.w, kViewportHeight);
                if (cn.emptySlot.rootNode) {
                    place(*cn.emptySlot.rootNode, kCellPaddingX, 0.f, cardW, kRowHeight);
                    if (cn.emptySlot.outline)
                        place(*cn.emptySlot.outline, 0.f, 0.f, cardW, kRowHeight);
                    if (cn.emptySlot.idxLbl) {
                        cn.emptySlot.idxLbl->setMaxWidth(max(1.f, cardW - 16.f));
                        alignText(r, *cn.emptySlot.idxLbl, cardW * 0.5f, kRowHeight * 0.5f, true);
                    }
                }
                for (auto &nrPtr : cn.neighbourRows) {
                    auto &nr = *nrPtr;
                    const float ry = float(nr.rowIndex) * kRowPitch;
                    place(*nr.rootNode, kCellPaddingX, ry, cardW, kRowHeight);
                    if (nr.bg)
                        place(*nr.bg, 0.f, 0.f, cardW, kRowHeight);
                    nr.hoverT.target(!swapping && hoveredWinId == nr.data.id ? 1.f : 0.f);
                    moving |= nr.hoverT.advance(fast, reduce, Ease::OutQuint);
                    if (nr.bg)
                        nr.bg->setOpacity(lerp(0.40f, 0.72f, nr.hoverT.current));
                    if (nr.iconImg)
                        nr.iconImg->setOpacity(lerp(0.55f, 1.f, nr.hoverT.current));
                    if (nr.titleLbl) {
                        const float textX = nr.iconImg ? (kGlyphInset + kGlyphWidth + 8.f) : 8.f;
                        nr.titleLbl->setMaxWidth(max(1.f, cardW - textX - 6.f));
                        nr.titleLbl->setColor(blendColor(look.muted, look.ink, nr.hoverT.current));
                    }
                    updateFocusMask(nr.focusMask, cardLeft, ry, cardW);
                }
            }
        }
        return moving;
    }

    // ---- Hit testing & pointer interaction ----

    struct Hit {
        uint64_t id = 0;
        bool isActive = false;
    };

    Hit hitTest(float bx, float by) const {
        if (!shownReady || !plan || swapping)
            return {};
        const float sx = bx - kSurfaceInset;
        const float sy = by - kSurfaceInset - kStripY;
        if (sx < 0.f || sx > panelW || sy < 0.f || sy > kViewportHeight)
            return {};
        for (const auto &col : columns) {
            const float cx = columnXFor(col.position);
            const float cw = columnWidthFor(col.position);
            const float cardLeft = cx + kCellPaddingX;
            const float cardW = max(0.f, cw - kCellPaddingX * 2.f);
            if (sx < cardLeft || sx > cardLeft + cardW)
                continue;
            if (col.position == plan->activePosition) {
                const float viewH = min(activeColumnContentHeight(), kViewportHeight);
                if (sy > viewH)
                    return {};
                const float ly = sy + scrollOffset;
                for (const auto &rp : activeRows) {
                    const auto &row = *rp;
                    if (row.exiting || row.entering)
                        continue;
                    if (ly >= row.y && ly <= row.y + kRowHeight)
                        return {row.data.id, true};
                }
            } else {
                for (int i = 0; i < int(col.rows.size()); ++i) {
                    const float ry = float(i) * kRowPitch;
                    if (sy >= ry && sy <= ry + kRowHeight)
                        return {col.rows[size_t(i)].id, false};
                }
            }
        }
        return {};
    }

    bool handlePointerMove(float bx, float by) {
        ptrX = bx;
        ptrY = by;
        pointerInside = true;
        const auto h = hitTest(bx, by);
        if (h.id != hoveredWinId) {
            hoveredWinId = h.id;
            return true;
        }
        return false;
    }

    bool handlePointerLeave() {
        pointerInside = false;
        ptrX = ptrY = -1.f;
        bool changed = hoveredWinId != 0 || pressedWinId != 0;
        hoveredWinId = 0;
        pressedWinId = 0;
        return changed;
    }

    bool handlePointerButton(float bx, float by, uint32_t button, bool pressed) {
        ptrX = bx;
        ptrY = by;
        if (button != BTN_LEFT)
            return false;
        const auto h = hitTest(bx, by);
        if (pressed) {
            pressedWinId = h.id;
            hoveredWinId = h.id;
            return h.id != 0;
        }
        const uint64_t wasPressed = pressedWinId;
        pressedWinId = 0;
        if (wasPressed && h.id == wasPressed) {
            if (h.isActive) {
                clickedWinId = h.id;
                clickFlashStart = micros();
            }
            if (onActivate)
                onActivate(h.id);
            return true;
        }
        return wasPressed != 0;
    }

    bool handlePointerWheel(float bx, float by, float deltaY, bool reduce) {
        if (!shownReady || !plan || swapping || maxScrollOffset <= 0.f)
            return false;
        // Only scroll when pointer is within the body (active column is the sole scroller).
        const float sx = bx - kSurfaceInset;
        if (sx < 0.f || sx > panelW)
            return false;
        const bool down = deltaY < 0.f; // negative delta = scroll down (increase scrollOffset)
        const float current = scrollOffset;
        const bool nearTop = !down && current <= kEdgeTakeover;
        const bool nearBottom = down && (maxScrollOffset - current) <= kEdgeTakeover;
        if ((nearTop || nearBottom) && !reduce) {
            const float bound = current < 0.f ? 0.f : (current > maxScrollOffset ? maxScrollOffset : (nearTop ? 0.f : maxScrollOffset));
            const float over = current < 0.f ? -current : (current > maxScrollOffset ? current - maxScrollOffset : 0.f);
            const float tension = clamp(over / kOverscrollMax, 0.f, 1.f);
            const float proposed = clamp(current - deltaY * (1.f - tension), -kOverscrollMax, maxScrollOffset + kOverscrollMax);
            (void)bound;
            edgeDriving = true;
            scrollAnim.jump(current);
            scrollAnim.target(proposed);
            scrollMode = ScrollMode::EdgeDrive;
            edgeSettleDueUs = micros() + static_cast<long long>(kEdgeSettleDelayMs * 1000.f);
            return true;
        }
        if (edgeDriving) {
            edgeDriving = false;
            edgeSettleDueUs = micros() + static_cast<long long>(kEdgeSettleDelayMs * 1000.f);
        }
        const float next = reduce ? clamp(current - deltaY, 0.f, maxScrollOffset)
                                  : clamp(current - deltaY, -kOverscrollMax, maxScrollOffset + kOverscrollMax);
        scrollOffset = next;
        scrollAnim.jump(next);
        scrollMode = ScrollMode::None;
        if (!reduce && (next < 0.f || next > maxScrollOffset))
            edgeSettleDueUs = micros() + static_cast<long long>(kEdgeSettleDelayMs * 1000.f);
        return true;
    }
};

WindowHintView::WindowHintView(const AppIndex &index, int barHeight, function<void(uint64_t)> onActivate)
    : impl(make_unique<Impl>(index, barHeight, std::move(onActivate))) {}
WindowHintView::~WindowHintView() = default;

void WindowHintView::mount(Node &bodyLayer, Renderer &r, const Look &look, float faceWidth, bool reduce) {
    impl->mount(bodyLayer, r, look, faceWidth, reduce);
}
void WindowHintView::detach() { impl->detach(); }
bool WindowHintView::mounted() const { return impl->clipRoot != nullptr; }

void WindowHintView::setHint(const WindowHintState &hint, Renderer *r, const Look &look, bool reduce) {
    impl->applyHint(hint, reduce);
    if (r && impl->clipRoot)
        impl->prepare(*r, look, reduce);
}

void WindowHintView::setBarHeight(int barHeight) { impl->barHeight = barHeight; }
float WindowHintView::desiredBodyHeight() const { return impl->desiredBodyHeight(); }
float WindowHintView::desiredFaceWidth(float maxScreenW) const {
    return min(maxScreenW, kFaceWidth);
}
bool WindowHintView::prepare(Renderer &r, const Look &look, bool reduce) { return impl->prepare(r, look, reduce); }
bool WindowHintView::pointerMove(float bx, float by) { return impl->handlePointerMove(bx, by); }
bool WindowHintView::pointerLeave() { return impl->handlePointerLeave(); }
bool WindowHintView::pointerButton(float bx, float by, uint32_t button, bool pressed) {
    return impl->handlePointerButton(bx, by, button, pressed);
}
bool WindowHintView::pointerWheel(float bx, float by, float deltaY, bool reduce) {
    return impl->handlePointerWheel(bx, by, deltaY, reduce);
}
