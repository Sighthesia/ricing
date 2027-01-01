#include "screenshot_overlay.h"

#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "core/ui_phase.h"
#include "cursor-shape-v1-client-protocol.h"
#include "render/core/texture_manager.h"
#include "ui/controls/glyph.h"
#include "ui_controls.h"
#include "xdg-shell-client-protocol.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <linux/input-event-codes.h>
#include <utility>
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace std;
using namespace lazer;

namespace capture {
namespace {

constexpr double kHandleMargin = 14.0;
constexpr double kDragThreshold = 4.0;
constexpr int kLoupeGrid = 15;       // 15x15 source pixels
constexpr int kLoupeCell = 8;        // 8px per source pixel -> 120x120
constexpr int kLoupeImgSize = kLoupeGrid * kLoupeCell;
constexpr float kLoupeW = 136.f;
constexpr float kLoupeH = 166.f;
constexpr float kToolbarH = 42.f;
constexpr float kSubBarH = 34.f;
constexpr float kBtnSize = 32.f;
constexpr float kBtnGap = 4.f;

enum class DragMode : uint8_t {
    None,
    NewSelection,
    Move,
    TopEdge,
    BottomEdge,
    LeftEdge,
    RightEdge,
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
    Annotate,
};

uint32_t cursorForMode(DragMode mode, bool annotating) {
    if (annotating)
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR;
    switch (mode) {
    case DragMode::TopEdge:
    case DragMode::BottomEdge:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
    case DragMode::LeftEdge:
    case DragMode::RightEdge:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE;
    case DragMode::TopLeft:
    case DragMode::BottomRight:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE;
    case DragMode::TopRight:
    case DragMode::BottomLeft:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE;
    case DragMode::Move:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ALL_SCROLL;
    default:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR;
    }
}

DragMode hitTestSelection(double x, double y, double x0, double y0, double x1, double y1, double margin) {
    if (x < x0 - margin || x > x1 + margin || y < y0 - margin || y > y1 + margin)
        return DragMode::None;
    const double dL = fabs(x - x0), dR = fabs(x - x1);
    const double dT = fabs(y - y0), dB = fabs(y - y1);
    bool nearL = dL <= margin, nearR = dR <= margin;
    bool nearT = dT <= margin, nearB = dB <= margin;
    if (nearL && nearR) {
        if (dL < dR)
            nearR = false;
        else
            nearL = false;
    }
    if (nearT && nearB) {
        if (dT < dB)
            nearB = false;
        else
            nearT = false;
    }
    if (nearT && nearL)
        return DragMode::TopLeft;
    if (nearT && nearR)
        return DragMode::TopRight;
    if (nearB && nearL)
        return DragMode::BottomLeft;
    if (nearB && nearR)
        return DragMode::BottomRight;
    if (nearT && x >= x0 && x <= x1)
        return DragMode::TopEdge;
    if (nearB && x >= x0 && x <= x1)
        return DragMode::BottomEdge;
    if (nearL && y >= y0 && y <= y1)
        return DragMode::LeftEdge;
    if (nearR && y >= y0 && y <= y1)
        return DragMode::RightEdge;
    if (x > x0 && x < x1 && y > y0 && y < y1)
        return DragMode::Move;
    return DragMode::None;
}

struct RectF {
    float x0 = 0.f, y0 = 0.f, x1 = 0.f, y1 = 0.f;
    bool valid() const noexcept { return x1 > x0 && y1 > y0; }
    bool intersects(float ax0, float ay0, float ax1, float ay1, float pad = 4.f) const noexcept {
        return valid() && ax0 < x1 + pad && ax1 > x0 - pad && ay0 < y1 + pad && ay1 > y0 - pad;
    }
};

pair<float, float> placeBadge(float sw, float sh, float sx0, float sy0, float sx1, float sy1, float bw, float bh,
                              const RectF &avoid = {}) {
    constexpr float gap = 8.f, margin = 6.f;
    const float maxX = max(margin, sw - bw - margin);
    const float maxY = max(margin, sh - bh - margin);
    const float ax = clamp(sx0, margin, maxX);
    const float ay = clamp(sy0, margin, maxY);

    auto fitsClear = [&](float cx, float cy) {
        return cx >= margin - 0.5f && cy >= margin - 0.5f && cx + bw <= sw - margin + 0.5f &&
               cy + bh <= sh - margin + 0.5f && !avoid.intersects(cx, cy, cx + bw, cy + bh);
    };

    // 1. Above selection (top-left aligned), unless overlapping the flipped toolbar.
    if (sy0 - gap - bh >= margin && fitsClear(ax, sy0 - gap - bh))
        return {ax, sy0 - gap - bh};
    // 2. Below selection (bottom-left aligned).
    if (sy1 + gap + bh + margin <= sh && fitsClear(ax, sy1 + gap))
        return {ax, sy1 + gap};
    // 3. Inside top-left of selection if selection has comfortable room.
    if (sx1 - sx0 >= bw + gap * 2.f && sy1 - sy0 >= bh + gap * 2.f) {
        const float ix = clamp(sx0 + gap, margin, maxX);
        const float iy = clamp(sy0 + gap, margin, maxY);
        if (fitsClear(ix, iy))
            return {ix, iy};
    }
    // 4. Right / left edges outside selection.
    if (sx1 + gap + bw + margin <= sw && fitsClear(sx1 + gap, ay))
        return {sx1 + gap, ay};
    if (sx0 - gap - bw >= margin && fitsClear(sx0 - gap - bw, ay))
        return {sx0 - gap - bw, ay};
    // 5. Fallback: inside top-left (clamped to screen).
    return {clamp(sx0 + gap, margin, maxX), clamp(sy0 + gap, margin, maxY)};
}

Glyph *glyphIcon(Node &parent, string_view name, float size, Color color) {
    auto *g = child<Glyph>(parent);
    g->setGlyph(name);
    g->setGlyphSize(size);
    g->setColor(color);
    g->setHitTestVisible(false);
    return g;
}

struct OverlayLayerOpts {
    uint32_t layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY;
    uint32_t keyboard = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
    int32_t exclusiveZone = -1;
};

// Generic full-output overlay layer surface built directly on Afloat's Surface + LayerShell.
class OverlayLayerSurface final : public Surface {
  public:
    OverlayLayerSurface(WaylandConnection &w, RenderContext &rc, wl_output *target, string ns,
                        function<void(uint32_t, uint32_t)> onCfg, function<void()> onFrame,
                        OverlayLayerOpts opts = {})
        : Surface(w), wayland_(w), target_(target), namespace_(std::move(ns)), onCfg_(std::move(onCfg)),
          onFrame_(std::move(onFrame)), opts_(opts) {
        setRenderContext(&rc);
        setHoldFirstFrameForPendingContent(false);
        setDebugName(namespace_);
    }

    ~OverlayLayerSurface() override {
        if (wl_surface *s = wlSurface())
            wayland_.unregisterSurface(s);
        if (role_) {
            zwlr_layer_surface_v1_destroy(role_);
            role_ = nullptr;
        }
    }

    wl_output *targetOutput() const noexcept { return target_; }

    bool initialize() override {
        auto *shell = wayland_.extension<LayerShell>().shell;
        if (!shell || !createWlSurface())
            return false;
        wayland_.registerSurfaceOutput(wlSurface(), target_);
        if (const auto *wo = wayland_.findOutputByWl(target_))
            setConfiguredScaleNumerator(static_cast<uint32_t>(wo->configuredScaleNumerator));
        role_ = zwlr_layer_shell_v1_get_layer_surface(shell, wlSurface(), target_, opts_.layer, namespace_.c_str());
        if (!role_) {
            wayland_.unregisterSurface(wlSurface());
            return false;
        }
        static constexpr zwlr_layer_surface_v1_listener kListener = {
            .configure =
                [](void *data, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
                    auto *self = static_cast<OverlayLayerSurface *>(data);
                    zwlr_layer_surface_v1_ack_configure(s, serial);
                    if (w == 0 || h == 0) {
                        if (const auto *wo = self->wayland_.findOutputByWl(self->target_)) {
                            w = static_cast<uint32_t>(max(1, wo->effectiveLogicalWidth()));
                            h = static_cast<uint32_t>(max(1, wo->effectiveLogicalHeight()));
                        }
                    }
                    self->onConfigure(w, h);
                    if (self->onCfg_)
                        self->onCfg_(w, h);
                },
            .closed = [](void *, zwlr_layer_surface_v1 *) {},
        };
        zwlr_layer_surface_v1_add_listener(role_, &kListener, this);
        zwlr_layer_surface_v1_set_anchor(role_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                    ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                                    ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_size(role_, 0, 0);
        zwlr_layer_surface_v1_set_exclusive_zone(role_, opts_.exclusiveZone);
        zwlr_layer_surface_v1_set_keyboard_interactivity(role_, opts_.keyboard);
        setRunning(true);
        wl_surface_commit(wlSurface());
        wl_display_flush(wayland_.display());
        return true;
    }

  private:
    void onFrameCallbackDone() override {
        if (onFrame_)
            onFrame_();
    }

    WaylandConnection &wayland_;
    wl_output *target_ = nullptr;
    string namespace_;
    zwlr_layer_surface_v1 *role_ = nullptr;
    function<void(uint32_t, uint32_t)> onCfg_;
    function<void()> onFrame_;
    OverlayLayerOpts opts_;
};

// Non-blocking xdg_toplevel floating window surface (no wl_display_roundtrip inside callbacks).
// Participates in Niri's native floating window animations, focus ring, z-order above tiled windows,
// interactive move/resize, and Mod+Q close.
class FloatingToplevelSurface final : public Surface {
  public:
    FloatingToplevelSurface(WaylandConnection &w, RenderContext &rc, wl_output *target, string appId, string title,
                            uint32_t defaultW, uint32_t defaultH, uint32_t minW, uint32_t minH,
                            function<void(uint32_t, uint32_t)> onCfg, function<void()> onClosed)
        : Surface(w), wayland_(w), target_(target), appId_(std::move(appId)), title_(std::move(title)),
          defaultW_(max<uint32_t>(1, defaultW)), defaultH_(max<uint32_t>(1, defaultH)), minW_(minW), minH_(minH),
          onCfg_(std::move(onCfg)), onClosed_(std::move(onClosed)) {
        setRenderContext(&rc);
        setHoldFirstFrameForPendingContent(false);
        setDebugName(appId_);
    }

    ~FloatingToplevelSurface() override {
        if (wl_surface *s = wlSurface())
            wayland_.unregisterSurface(s);
        if (toplevel_) {
            xdg_toplevel_destroy(toplevel_);
            toplevel_ = nullptr;
        }
        if (xdgSurface_) {
            xdg_surface_destroy(xdgSurface_);
            xdgSurface_ = nullptr;
        }
    }

    bool initialize() override {
        xdg_wm_base *wmBase = wayland_.xdgWmBase();
        if (!wmBase || !createWlSurface())
            return false;
        if (target_) {
            wayland_.registerSurfaceOutput(wlSurface(), target_);
            if (const auto *wo = wayland_.findOutputByWl(target_))
                setConfiguredScaleNumerator(static_cast<uint32_t>(wo->configuredScaleNumerator));
        }
        xdgSurface_ = xdg_wm_base_get_xdg_surface(wmBase, wlSurface());
        if (!xdgSurface_) {
            wayland_.unregisterSurface(wlSurface());
            return false;
        }
        static constexpr xdg_surface_listener kXdgSurfaceListener = {
            .configure =
                [](void *data, xdg_surface *xs, uint32_t serial) {
                    auto *self = static_cast<FloatingToplevelSurface *>(data);
                    xdg_surface_ack_configure(xs, serial);
                    const uint32_t w = self->pendingW_ > 0 ? self->pendingW_ : self->defaultW_;
                    const uint32_t h = self->pendingH_ > 0 ? self->pendingH_ : self->defaultH_;
                    xdg_surface_set_window_geometry(xs, 0, 0, static_cast<int32_t>(w), static_cast<int32_t>(h));
                    self->onConfigure(w, h);
                    if (self->onCfg_)
                        self->onCfg_(w, h);
                },
        };
        xdg_surface_add_listener(xdgSurface_, &kXdgSurfaceListener, this);

        toplevel_ = xdg_surface_get_toplevel(xdgSurface_);
        if (!toplevel_) {
            xdg_surface_destroy(xdgSurface_);
            xdgSurface_ = nullptr;
            wayland_.unregisterSurface(wlSurface());
            return false;
        }
        static constexpr xdg_toplevel_listener kToplevelListener = {
            .configure =
                [](void *data, xdg_toplevel *, int32_t w, int32_t h, wl_array *) {
                    auto *self = static_cast<FloatingToplevelSurface *>(data);
                    self->pendingW_ = w > 0 ? static_cast<uint32_t>(w) : 0;
                    self->pendingH_ = h > 0 ? static_cast<uint32_t>(h) : 0;
                },
            .close =
                [](void *data, xdg_toplevel *) {
                    auto *self = static_cast<FloatingToplevelSurface *>(data);
                    if (self->onClosed_)
                        self->onClosed_();
                },
            .configure_bounds = [](void *, xdg_toplevel *, int32_t, int32_t) {},
            .wm_capabilities = [](void *, xdg_toplevel *, wl_array *) {},
        };
        xdg_toplevel_add_listener(toplevel_, &kToplevelListener, this);
        if (!appId_.empty())
            xdg_toplevel_set_app_id(toplevel_, appId_.c_str());
        if (!title_.empty())
            xdg_toplevel_set_title(toplevel_, title_.c_str());
        if (minW_ > 0 || minH_ > 0)
            xdg_toplevel_set_min_size(toplevel_, static_cast<int32_t>(minW_), static_cast<int32_t>(minH_));

        setRunning(true);
        wl_surface_commit(wlSurface());
        wl_display_flush(wayland_.display());
        return true;
    }

    void beginMove(uint32_t serial) {
        if (toplevel_ && wayland_.seat() && serial != 0)
            xdg_toplevel_move(toplevel_, wayland_.seat(), serial);
    }

    void beginResize(uint32_t serial, uint32_t edges) {
        if (toplevel_ && wayland_.seat() && serial != 0 && edges != XDG_TOPLEVEL_RESIZE_EDGE_NONE)
            xdg_toplevel_resize(toplevel_, wayland_.seat(), serial, edges);
    }

  private:
    WaylandConnection &wayland_;
    wl_output *target_ = nullptr;
    string appId_;
    string title_;
    uint32_t defaultW_ = 540;
    uint32_t defaultH_ = 450;
    uint32_t minW_ = 380;
    uint32_t minH_ = 320;
    uint32_t pendingW_ = 0;
    uint32_t pendingH_ = 0;
    xdg_surface *xdgSurface_ = nullptr;
    xdg_toplevel *toplevel_ = nullptr;
    function<void(uint32_t, uint32_t)> onCfg_;
    function<void()> onClosed_;
};

struct KeyCapSpec {
    const char *glyph = nullptr;
    const char *text = nullptr;
    bool accented = false;
};

struct HintItemSpec {
    vector<KeyCapSpec> keys;
    const char *label = nullptr;
};

pair<float, float> populateKeycapHintBar(Node &hintContent, Renderer &r, const Look &look,
                                         const vector<HintItemSpec> &items) {
    while (!hintContent.children().empty())
        hintContent.removeChild(hintContent.children().back().get());

    constexpr float padLeft = 18.f, padRight = 14.f, padY = 8.f, capH = 22.f, itemGap = 10.f, sepW = 1.f;
    float x = padLeft;
    const float barH = capH + padY * 2.f;

    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            place(*box(hintContent, withAlpha(look.ink, look.light ? 0.14f : 0.16f), 0.f), round(x),
                  round((barH - 14.f) * 0.5f), sepW, 14.f);
            x += sepW + itemGap;
        }
        const auto &it = items[i];
        for (size_t k = 0; k < it.keys.size(); ++k) {
            if (k > 0) {
                auto *plus = label(hintContent, "+", 11.f, withAlpha(look.muted, 0.85f), FontWeight::SemiBold);
                alignText(r, *plus, x, barH * 0.5f);
                x += plus->width() + 3.f;
            }
            const auto &cap = it.keys[k];
            const bool hasGlyph = cap.glyph && *cap.glyph;
            const bool hasText = cap.text && *cap.text;
            float innerW = 0.f;
            float glyphW = 0.f, glyphH = 0.f;
            float textW = 0.f, textH = 0.f;

            const Color capBg = cap.accented ? look.selectedFill : look.controlSurface;
            const Color capFg = cap.accented ? look.accent : look.ink;

            auto *pill = box(hintContent, capBg, 4.f);
            if (cap.accented)
                pill->setBorder(withAlpha(look.accent, 0.75f), 1.f);

            Glyph *g = nullptr;
            Label *tl = nullptr;
            if (hasGlyph) {
                g = glyphIcon(*pill, cap.glyph, 12.f, cap.accented ? look.accent : look.ink);
                g->measure(r);
                glyphW = g->width();
                glyphH = g->height();
                innerW += glyphW;
            }
            if (hasText) {
                tl = label(*pill, cap.text, 11.f, capFg, FontWeight::Bold);
                tl->measure(r);
                textW = tl->width();
                textH = tl->height();
                if (hasGlyph)
                    innerW += 4.f;
                innerW += textW;
            }
            const float capW = max(22.f, ceil(innerW) + 12.f);
            place(*pill, round(x), round((barH - capH) * 0.5f), capW, capH);

            float cx = round((capW - innerW) * 0.5f);
            if (g) {
                g->setPosition(cx, round((capH - glyphH) * 0.5f));
                cx += glyphW + 4.f;
            }
            if (tl) {
                tl->setPosition(round(cx), round((capH - textH) * 0.5f));
            }
            x += capW + 4.f;
        }
        if (it.label && *it.label) {
            x += 2.f;
            auto *lbl = label(hintContent, it.label, 12.f, look.muted, FontWeight::Medium);
            alignText(r, *lbl, x, barH * 0.5f);
            x += lbl->width() + itemGap;
        }
    }
    const float barW = x - itemGap + padRight;
    return {barW, barH};
}

struct HitBtn {
    float x = 0, y = 0, w = 0, h = 0;
    int id = 0;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

enum ToolbarBtnId : int {
    BtnRect = 1,
    BtnArrow,
    BtnLine,
    BtnBrush,
    BtnHighlight,
    BtnMosaic,
    BtnUndo,
    BtnRedo,
    BtnOcr,
    BtnSave,
    BtnCopy,
    BtnDone,
    BtnCancel,
    BtnSwatchBase = 100, // 100..105
    BtnSizeBase = 200,   // 200..202
};

} // namespace

// ============================================================================
// ScreenshotOverlay
// ============================================================================

struct ScreenshotOverlay::Impl {
    WaylandConnection &wayland;
    RenderContext &rc;
    Look look;
    CompleteCallback onComplete;
    RedetectCallback redetectCb;
    bool showCandidates = true;
    bool moveMoved = false;
    double moveStartX = 0.0;
    double moveStartY = 0.0;

    bool active = false;
    bool closing = false;
    optional<OverlayCompletion> pendingComp;
    OverlayMode mode = OverlayMode::Region;
    OverlayConfig cfg;
    vector<FrozenOutput> frozen;
    DetectedScene detected;
    AnnotationDoc doc;

    // Enter / exit / toolbar / commit-flash animations.
    // Near-critically damped harmonic springs matching Afloat's unified physics (~460ms enter sweep).
    static constexpr SpringSpec kCircleRevealEnter{0.92f, 180.f, 0.0005f};
    static constexpr SpringSpec kCircleRevealExit{0.95f, 260.f, 0.0005f};
    static constexpr SpringSpec kCommitExit{0.95f, 420.f, 0.0005f};
    Spring overlayReveal;
    Tween toolbarReveal;
    Tween commitFlash;
    bool revealArmed = false;
    long long revealArmedAt = 0;
    bool revealStarted = false;
    bool cancelCircleExit = false;
    double revealOriginGlobalX = 0.0;
    double revealOriginGlobalY = 0.0;
    bool revealOriginLockedFromEnter = false;

    AnnotTool activeTool = AnnotTool::Select;
    int colorIndex = 0;
    int sizeIndex = 1;
    bool smartDetectActive = true;

    // Selection state in global logical coordinates.
    bool hasSelection = false;
    bool confirming = false;
    bool dragging = false;
    bool pressedPending = false;
    bool pressOnToolbar = false;
    DragMode dragMode = DragMode::None;
    double pressGlobalX = 0.0, pressGlobalY = 0.0;
    double selX0 = 0.0, selY0 = 0.0, selX1 = 0.0, selY1 = 0.0;
    double moveRefX = 0.0, moveRefY = 0.0;
    double anchorX = 0.0, anchorY = 0.0;
    double cursorGlobalX = 0.0, cursorGlobalY = 0.0;
    bool hasCursor = false;
    wl_output *cursorOutput = nullptr;
    wl_output *preferredOutput = nullptr;

    // Hover smart-region state + smooth glide animation.
    const DetectedRegion *hoveredRegion = nullptr;
    int hierarchyIndex = 0;
    int hierarchyCount = 0;
    Tween hoverX0, hoverY0, hoverX1, hoverY1;
    bool hoverAnimReady = false;

    // Double-click inside confirming selection commits Done.
    long long lastClickUs = 0;
    double lastClickX = 0.0, lastClickY = 0.0;

    // Sampled pixel color under cursor (for magnifier & ColorPick mode).
    uint8_t sampleR = 0, sampleG = 0, sampleB = 0;
    int samplePx = 0, samplePy = 0;
    bool hasSample = false;

    // Annotation raster cache (region-local).
    bool annotDirty = false;
    PixelImage baseCropCache;
    LogicalRect baseCropRect{};
    PixelImage annotOverlayCache;

    // Toolbar hover / flash state.
    int hoveredBtn = 0;

    struct Instance {
        wl_output *output = nullptr;
        unique_ptr<OverlayLayerSurface> surface;
        unique_ptr<Node> root;
        Image *backdrop = nullptr;
        bool backdropUploaded = false;
        RectNode *circleMask = nullptr;
        Box *dimTop = nullptr;
        Box *dimBottom = nullptr;
        Box *dimLeft = nullptr;
        Box *dimRight = nullptr;
        Node *candidateLayer = nullptr;
        vector<Box *> candidateBoxes;
        Image *annotImage = nullptr;
        uint64_t annotUploadGen = 0;
        Box *selectionBorder = nullptr;
        Box *flashBox = nullptr;
        array<Box *, 8> handles{};
        Box *badgeBox = nullptr;
        Label *badgeLabel = nullptr;
        string lastBadgeText;
        FloatingPill hintPill;
        int hintKey = -1;
        float hintW = 0.f;
        float hintH = 0.f;
        Box *loupeBox = nullptr;
        Image *loupeImg = nullptr;
        Box *loupeSwatch = nullptr;
        Label *loupeHex = nullptr;
        Label *loupePos = nullptr;
        int loupeSamplePx = -1;
        int loupeSamplePy = -1;
        wl_output *loupeSampleOut = nullptr;
        Node *toolbarLayer = nullptr;
        vector<HitBtn> toolbarHits;
        bool pointerInside = false;
    };

    vector<unique_ptr<Instance>> instances;
    uint64_t annotGen = 1;

    Impl(WaylandConnection &w, RenderContext &r) : wayland(w), rc(r) {}

    const FrozenOutput *findFrozen(wl_output *out) const {
        for (const auto &f : frozen)
            if (f.output == out)
                return &f;
        return nullptr;
    }

    optional<LogicalRect> currentRect() const {
        if (!hasSelection)
            return nullopt;
        const int x0 = static_cast<int>(floor(min(selX0, selX1)));
        const int y0 = static_cast<int>(floor(min(selY0, selY1)));
        const int x1 = static_cast<int>(ceil(max(selX0, selX1)));
        const int y1 = static_cast<int>(ceil(max(selY0, selY1)));
        LogicalRect r{x0, y0, x1 - x0, y1 - y0};
        return r.valid() ? optional<LogicalRect>(r) : nullopt;
    }

    RegionCanvasSize computeOutputPixelSize(LogicalRect r) const {
        vector<RegionPieceRatio> pieces;
        for (const auto &out : wayland.outputs()) {
            const int ow = out.effectiveLogicalWidth();
            const int oh = out.effectiveLogicalHeight();
            if (!out.output || ow <= 0 || oh <= 0)
                continue;
            const int ix0 = max(r.x, out.logicalX);
            const int iy0 = max(r.y, out.logicalY);
            const int ix1 = min(r.x + r.width, out.logicalX + ow);
            const int iy1 = min(r.y + r.height, out.logicalY + oh);
            if (ix1 <= ix0 || iy1 <= iy0)
                continue;
            const bool rot = (out.effectiveTransform() & 1) != 0;
            const int modeW = rot ? out.height : out.width;
            const int modeH = rot ? out.width : out.height;
            const double scale = out.configuredScale();
            const double sx = devicePixelsPerLogicalUnit(modeW, ow, scale);
            const double sy = devicePixelsPerLogicalUnit(modeH, oh, scale);
            pieces.push_back({
                .cropWidth = deviceSelectionExtent(ix0 - out.logicalX, ix1 - out.logicalX, sx, modeW > 0 ? modeW : ow),
                .cropHeight = deviceSelectionExtent(iy0 - out.logicalY, iy1 - out.logicalY, sy, modeH > 0 ? modeH : oh),
                .outputWidth = modeW > 0 ? modeW : ow,
                .outputLogicalWidth = ow,
                .outputHeight = modeH > 0 ? modeH : oh,
                .outputLogicalHeight = oh,
                .outputScale = scale,
            });
        }
        return regionCanvasSize(r.width, r.height, pieces);
    }

    void setCursorShape(uint32_t shape) {
        if (active)
            wayland.setCursorShape(0, shape);
    }

    void requestRedrawAll() {
        for (auto &inst : instances)
            if (inst && inst->surface) {
                inst->surface->requestUpdate();
                inst->surface->requestRedraw();
            }
    }

    void destroySurfaces() {
        for (auto &inst : instances) {
            if (!inst)
                continue;
            if (inst->surface) {
                if (rc.makeCurrent(inst->surface->renderTarget())) {
                    Renderer &r = inst->surface->renderTarget().renderer();
                    if (inst->backdrop)
                        inst->backdrop->clear(r);
                    if (inst->annotImage)
                        inst->annotImage->clear(r);
                    if (inst->loupeImg)
                        inst->loupeImg->clear(r);
                }
                inst->surface->setSceneRoot(nullptr);
            }
            inst->root.reset();
        }
        instances.clear();
    }

    void completeClosingNow() {
        if (!active && !closing)
            return;
        active = false;
        closing = false;
        wayland.stopKeyRepeat();
        auto comp = std::exchange(pendingComp, nullopt);
        DeferredCall::callLater([this, comp = std::move(comp)]() mutable {
            destroySurfaces();
            doc.clear();
            baseCropCache = {};
            annotOverlayCache = {};
            if (comp && onComplete)
                onComplete(std::move(*comp));
        });
    }

    void finishDeferred(OverlayAction action) {
        if (!active || closing)
            return;
        wayland.stopKeyRepeat();
        OverlayCompletion comp;
        comp.action = action;
        if (action == OverlayAction::PickColor) {
            comp.pickedR = sampleR;
            comp.pickedG = sampleG;
            comp.pickedB = sampleB;
        } else if (action != OverlayAction::Cancel) {
            comp.region = currentRect();
            comp.annotations = doc;
        }
        pendingComp = std::move(comp);
        // Non-frozen live capture must unmap immediately before screencopy grabs the clean desktop.
        if (look.reduce || reducedMotion() || !cfg.freezeScreen) {
            completeClosingNow();
            return;
        }
        closing = true;
        cancelCircleExit = (action == OverlayAction::Cancel || action == OverlayAction::PickColor);
        if (cancelCircleExit && hasCursor) {
            revealOriginGlobalX = cursorGlobalX;
            revealOriginGlobalY = cursorGlobalY;
        }
        dragging = false;
        pressedPending = false;
        pressOnToolbar = false;
        dragMode = DragMode::None;
        hoveredBtn = 0;
        overlayReveal.target(0.f, cancelCircleExit ? kCircleRevealExit : kCommitExit);
        for (auto &inst : instances)
            if (inst)
                inst->hintPill.hide(false);
        if (!cancelCircleExit) {
            commitFlash.jump(1.f);
            commitFlash.target(0.f);
        } else {
            commitFlash.jump(0.f);
        }
        requestRedrawAll();
    }

    bool hasSelectableRegions() const {
        return ranges::any_of(detected.regions, [](const DetectedRegion &r) {
            return r.rect.valid() && (r.kind == DetectedKind::Window || r.kind == DetectedKind::Element);
        });
    }

    void triggerRedetect() {
        if (!redetectCb || mode == OverlayMode::ColorPick || confirming)
            return;
        detected = redetectCb(true);
        smartDetectActive = true;
        hoveredRegion = nullptr;
        hierarchyCount = 0;
        hierarchyIndex = 0;
        for (auto &inst : instances)
            if (inst)
                inst->hintKey = -1;
        updateHoverDetection(true);
        requestRedrawAll();
    }

    void updateHoverDetection(bool resetIndex) {
        if (mode == OverlayMode::ColorPick || !smartDetectActive || !hasCursor || dragging || confirming) {
            hoveredRegion = nullptr;
            hierarchyCount = 0;
            return;
        }
        auto chain = detected.hierarchyAt(cursorGlobalX, cursorGlobalY);
        if (chain.empty()) {
            hoveredRegion = nullptr;
            hierarchyCount = 0;
            return;
        }
        hierarchyCount = static_cast<int>(chain.size());
        if (resetIndex)
            hierarchyIndex = 0;
        else
            hierarchyIndex = clamp(hierarchyIndex, 0, hierarchyCount - 1);

        const DetectedRegion *next = chain[static_cast<size_t>(hierarchyIndex)];
        if (next != hoveredRegion) {
            hoveredRegion = next;
            const auto &r = next->rect;
            if (!hoverAnimReady || look.reduce || reducedMotion()) {
                hoverX0.jump(static_cast<float>(r.x));
                hoverY0.jump(static_cast<float>(r.y));
                hoverX1.jump(static_cast<float>(r.x + r.width));
                hoverY1.jump(static_cast<float>(r.y + r.height));
                hoverAnimReady = true;
            } else {
                hoverX0.target(static_cast<float>(r.x));
                hoverY0.target(static_cast<float>(r.y));
                hoverX1.target(static_cast<float>(r.x + r.width));
                hoverY1.target(static_cast<float>(r.y + r.height));
            }
        }
    }

    void updateSamplePixel() {
        hasSample = false;
        if (!hasCursor)
            return;
        const FrozenOutput *f = findFrozen(cursorOutput);
        if (!f || f->image.empty() || f->logicalWidth <= 0 || f->logicalHeight <= 0)
            return;
        const double lx = clamp(cursorGlobalX - f->logicalX, 0.0, static_cast<double>(f->logicalWidth - 1));
        const double ly = clamp(cursorGlobalY - f->logicalY, 0.0, static_cast<double>(f->logicalHeight - 1));
        const double sx = static_cast<double>(f->image.width) / f->logicalWidth;
        const double sy = static_cast<double>(f->image.height) / f->logicalHeight;
        samplePx = clamp(static_cast<int>(floor(lx * sx)), 0, f->image.width - 1);
        samplePy = clamp(static_cast<int>(floor(ly * sy)), 0, f->image.height - 1);
        const auto *px =
            f->image.rgba.data() + (static_cast<size_t>(samplePy) * f->image.width + samplePx) * 4U;
        sampleR = px[0];
        sampleG = px[1];
        sampleB = px[2];
        hasSample = true;
    }

    void rebuildAnnotationCache() {
        annotDirty = false;
        const auto rect = currentRect();
        if (!rect || doc.empty()) {
            annotOverlayCache = {};
            ++annotGen;
            return;
        }
        if (baseCropRect != *rect || baseCropCache.empty()) {
            baseCropRect = *rect;
            auto cropped = composeGlobalRegion(frozen, *rect);
            baseCropCache = cropped ? std::move(*cropped) : PixelImage{};
        }
        const int tw = !baseCropCache.empty() ? baseCropCache.width : rect->width;
        const int th = !baseCropCache.empty() ? baseCropCache.height : rect->height;
        annotOverlayCache = rasterizeAnnotationOverlay(doc, baseCropCache.empty() ? nullptr : &baseCropCache,
                                                       rect->width, rect->height, tw, th);
        ++annotGen;
    }

    RectF buildToolbarUi(Instance &inst, Renderer &r, float sw, float sh, float hx0, float hy0, float hx1, float hy1) {
        inst.toolbarHits.clear();
        if (!inst.toolbarLayer)
            return {};
        while (!inst.toolbarLayer->children().empty())
            inst.toolbarLayer->removeChild(inst.toolbarLayer->children().back().get());

        if (!confirming || dragging || !hasSelection) {
            inst.toolbarLayer->setVisible(false);
            return {};
        }
        inst.toolbarLayer->setVisible(true);

        struct Spec {
            int id;
            const char *glyph;
            const char *text;
            bool primary;
            bool active;
            bool disabled;
            bool sepBefore;
        };
        vector<Spec> specs;
        specs.push_back({BtnRect, "square", nullptr, false, activeTool == AnnotTool::Rectangle, false, false});
        specs.push_back({BtnArrow, "arrow-up-right", nullptr, false, activeTool == AnnotTool::Arrow, false, false});
        specs.push_back({BtnLine, "line", nullptr, false, activeTool == AnnotTool::Line, false, false});
        specs.push_back({BtnBrush, "brush", nullptr, false, activeTool == AnnotTool::Brush, false, false});
        specs.push_back({BtnHighlight, "highlight", nullptr, false, activeTool == AnnotTool::Highlighter, false, false});
        specs.push_back({BtnMosaic, "blur", nullptr, false, activeTool == AnnotTool::Mosaic, false, false});
        specs.push_back({BtnUndo, "arrow-back-up", nullptr, false, false, !doc.canUndo(), true});
        specs.push_back({BtnRedo, "arrow-forward-up", nullptr, false, false, !doc.canRedo(), false});
        if (cfg.ocrEnabled)
            specs.push_back({BtnOcr, "text-recognition", "OCR", false, false, false, true});
        specs.push_back({BtnSave, "device-floppy", nullptr, false, false, false, !cfg.ocrEnabled});
        specs.push_back({BtnCopy, "copy", nullptr, false, false, false, false});
        specs.push_back({BtnDone, "check", "完成", true, false, false, false});
        specs.push_back({BtnCancel, "x", nullptr, false, false, false, false});

        // Compute total width cleanly.
        constexpr float padH = 8.f, padV = 5.f, sepW = 9.f;
        float totalW = padH * 2.f;
        vector<float> widths(specs.size(), kBtnSize);
        for (size_t i = 0; i < specs.size(); ++i) {
            if (specs[i].sepBefore)
                totalW += sepW;
            if (specs[i].text) {
                widths[i] = specs[i].id == BtnOcr ? 64.f : 66.f;
            }
            totalW += widths[i] + (i + 1 < specs.size() ? kBtnGap : 0.f);
        }

        const bool hasSub = activeTool != AnnotTool::Select;
        const float subGap = 6.f;
        const float stackH = kToolbarH + (hasSub ? subGap + kSubBarH : 0.f);
        constexpr float margin = 8.f, selGap = 10.f;

        float tx = clamp(hx1 - totalW, margin, max(margin, sw - totalW - margin));
        float ty = hy1 + selGap;
        bool subBelow = true;
        if (ty + stackH + margin > sh) {
            if (hy0 - selGap - stackH >= margin) {
                ty = hy0 - selGap - kToolbarH;
                subBelow = false;
            } else {
                ty = max(margin, sh - stackH - margin);
                subBelow = true;
            }
        }

        auto *bar = box(*inst.toolbarLayer, look.face, cardRadius);
        place(*bar, round(tx), round(ty), round(totalW), kToolbarH);
        RectF bounds{tx, ty, tx + totalW, ty + kToolbarH};

        const Color pVeil = primaryHoverVeil(look);
        const Color aVeil = actionHoverVeil(look);
        const Color primaryHov = blendColor(look.accent, withAlpha(pVeil, 1.f), pVeil.a);
        const Color activeHov = blendColor(look.selectedFill, withAlpha(aVeil, 1.f), aVeil.a);

        float cx = tx + padH;
        const float cy = ty + padV;
        for (size_t i = 0; i < specs.size(); ++i) {
            const auto &sp = specs[i];
            if (sp.sepBefore) {
                place(*box(*inst.toolbarLayer, withAlpha(look.ink, 0.14f), 0.f), round(cx + 3.f), round(ty + 9.f), 1.f,
                      kToolbarH - 18.f);
                cx += sepW;
            }
            const float bw = widths[i];
            const bool hov = !sp.disabled && hoveredBtn == sp.id;
            Color bg = transparent;
            Color fg = look.ink;
            if (sp.primary) {
                bg = hov ? primaryHov : look.accent;
                fg = look.onPrimary;
            } else if (sp.active) {
                bg = hov ? activeHov : look.selectedFill;
                fg = look.accent;
            } else if (hov) {
                bg = aVeil;
            }
            if (sp.disabled)
                fg = withAlpha(look.muted, kDisabledButtonOpacity);

            auto *btn = box(*inst.toolbarLayer, bg, choiceRadius);
            place(*btn, round(cx), round(cy), round(bw), kBtnSize);

            if (sp.text) {
                auto *g = glyphIcon(*btn, sp.glyph, 16.f, fg);
                g->measure(r);
                g->setPosition(8.f, round((kBtnSize - g->height()) * 0.5f));
                auto *lbl = label(*btn, sp.text, 12.f, fg, FontWeight::Bold);
                alignText(r, *lbl, 28.f, kBtnSize * 0.5f);
            } else {
                auto *g = glyphIcon(*btn, sp.glyph, 16.f, fg);
                g->measure(r);
                g->setPosition(round((bw - g->width()) * 0.5f), round((kBtnSize - g->height()) * 0.5f));
            }
            if (!sp.disabled)
                inst.toolbarHits.push_back({cx, cy, bw, kBtnSize, sp.id});
            cx += bw + kBtnGap;
        }

        // Secondary color + stroke size strip when an annotation tool is active.
        if (hasSub) {
            const bool needsColor = activeTool != AnnotTool::Mosaic;
            const float swW = needsColor ? (6.f * 22.f + 5.f * 6.f + 14.f) : 0.f;
            const float szW = 3.f * 26.f + 2.f * 4.f;
            const float subW = 16.f + swW + szW;
            const float sx = clamp(tx, margin, max(margin, sw - subW - margin));
            const float sy = subBelow ? (ty + kToolbarH + subGap) : (ty - subGap - kSubBarH);

            auto *sub = box(*inst.toolbarLayer, look.face, cardRadius);
            place(*sub, round(sx), round(sy), round(subW), kSubBarH);
            bounds.x0 = min(bounds.x0, sx);
            bounds.y0 = min(bounds.y0, sy);
            bounds.x1 = max(bounds.x1, sx + subW);
            bounds.y1 = max(bounds.y1, sy + kSubBarH);

            float px = sx + 8.f;
            if (needsColor) {
                for (int c = 0; c < int(kAnnotSwatches.size()); ++c) {
                    const bool sel = c == colorIndex;
                    const bool hov = hoveredBtn == BtnSwatchBase + c;
                    auto *chip = box(*inst.toolbarLayer, kAnnotSwatches[size_t(c)], 4.f);
                    if (hov)
                        chip->setBorder(withAlpha(hex("#FFFFFF"), 0.35f), 1.5f);
                    place(*chip, round(px), round(sy + 4.f), 22.f, 22.f);
                    if (sel)
                        place(*box(*inst.toolbarLayer, look.accent, 1.f), round(px), round(sy + 28.f), 22.f, 2.5f);
                    inst.toolbarHits.push_back({px, sy + 4.f, 22.f, 26.f, BtnSwatchBase + c});
                    px += 28.f;
                }
                place(*box(*inst.toolbarLayer, withAlpha(look.ink, 0.14f), 0.f), round(px + 2.f), round(sy + 7.f), 1.f,
                      kSubBarH - 14.f);
                px += 10.f;
            }
            static constexpr array<float, 3> kDotSizes{6.f, 10.f, 14.f};
            for (int s = 0; s < 3; ++s) {
                const bool sel = s == sizeIndex;
                const bool hov = hoveredBtn == BtnSizeBase + s;
                auto *cell = box(*inst.toolbarLayer, sel ? look.selectedFill : (hov ? aVeil : transparent), 4.f);
                place(*cell, round(px), round(sy + 4.f), 26.f, 26.f);
                const float ds = kDotSizes[size_t(s)];
                place(*box(*cell, sel ? look.accent : look.ink, ds * 0.5f), round((26.f - ds) * 0.5f),
                      round((26.f - ds) * 0.5f), ds, ds);
                inst.toolbarHits.push_back({px, sy + 4.f, 26.f, 26.f, BtnSizeBase + s});
                px += 30.f;
            }
        }
        return bounds;
    }

    void updateLoupe(Instance &inst, Renderer &r, float sw, float sh) {
        if (!inst.loupeBox || !inst.loupeImg)
            return;
        const bool wantLoupe =
            cfg.showMagnifier && hasSample && inst.output == cursorOutput &&
            (mode == OverlayMode::ColorPick || (!confirming) ||
             (dragging && dragMode != DragMode::Move && dragMode != DragMode::Annotate));
        if (!wantLoupe) {
            inst.loupeBox->setVisible(false);
            return;
        }
        const FrozenOutput *f = findFrozen(inst.output);
        if (!f || f->image.empty()) {
            inst.loupeBox->setVisible(false);
            return;
        }

        // Only rebuild & upload the zoomed patch when the sampled pixel actually changes.
        if (inst.loupeSamplePx != samplePx || inst.loupeSamplePy != samplePy || inst.loupeSampleOut != inst.output) {
            static vector<uint8_t> patch;
            const uint8_t fb = look.light ? 236 : 24;
            patch.assign(static_cast<size_t>(kLoupeImgSize) * kLoupeImgSize * 4U, fb);
            const int half = kLoupeGrid / 2;
            for (int gy = 0; gy < kLoupeGrid; ++gy) {
                const int sy = samplePy + gy - half;
                for (int gx = 0; gx < kLoupeGrid; ++gx) {
                    const int sx = samplePx + gx - half;
                    uint8_t pr = fb, pg = fb, pb = look.light ? 242 : 30;
                    if (sx >= 0 && sx < f->image.width && sy >= 0 && sy < f->image.height) {
                        const auto *src =
                            f->image.rgba.data() + (static_cast<size_t>(sy) * f->image.width + sx) * 4U;
                        pr = src[0];
                        pg = src[1];
                        pb = src[2];
                    }
                    const bool isCenter = (gx == half && gy == half);
                    for (int dy = 0; dy < kLoupeCell; ++dy) {
                        auto *row = patch.data() +
                                    (static_cast<size_t>(gy * kLoupeCell + dy) * kLoupeImgSize + gx * kLoupeCell) * 4U;
                        for (int dx = 0; dx < kLoupeCell; ++dx) {
                            uint8_t cr = pr, cg = pg, cb = pb;
                            // Subtle pixel grid + crisp center highlight box.
                            if (isCenter && (dx == 0 || dy == 0 || dx == kLoupeCell - 1 || dy == kLoupeCell - 1)) {
                                cr = static_cast<uint8_t>(clamp(int(look.accent.r * 255.f), 0, 255));
                                cg = static_cast<uint8_t>(clamp(int(look.accent.g * 255.f), 0, 255));
                                cb = static_cast<uint8_t>(clamp(int(look.accent.b * 255.f), 0, 255));
                            } else if (dx == 0 || dy == 0) {
                                cr = static_cast<uint8_t>((int(cr) * 7 + 40) / 8);
                                cg = static_cast<uint8_t>((int(cg) * 7 + 40) / 8);
                                cb = static_cast<uint8_t>((int(cb) * 7 + 40) / 8);
                            }
                            row[dx * 4U + 0] = cr;
                            row[dx * 4U + 1] = cg;
                            row[dx * 4U + 2] = cb;
                            row[dx * 4U + 3] = 255;
                        }
                    }
                }
            }

            inst.loupeImg->setSourceRaw(r, patch.data(), patch.size(), kLoupeImgSize, kLoupeImgSize, kLoupeImgSize * 4,
                                        PixmapFormat::RGBA, false);
            const Color sampledColor = rgba(sampleR / 255.f, sampleG / 255.f, sampleB / 255.f, 1.f);
            if (inst.loupeSwatch)
                inst.loupeSwatch->setFill(sampledColor);
            char hexBuf[16];
            snprintf(hexBuf, sizeof(hexBuf), "#%02X%02X%02X", sampleR, sampleG, sampleB);
            if (inst.loupeHex) {
                inst.loupeHex->setText(hexBuf);
                alignText(r, *inst.loupeHex, 30.f, kLoupeImgSize + 20.f);
            }
            char posBuf[24];
            snprintf(posBuf, sizeof(posBuf), "%d, %d", samplePx, samplePy);
            if (inst.loupePos) {
                inst.loupePos->setText(posBuf);
                alignText(r, *inst.loupePos, 8.f, kLoupeImgSize + 36.f);
            }
            inst.loupeSamplePx = samplePx;
            inst.loupeSamplePy = samplePy;
            inst.loupeSampleOut = inst.output;
        }

        const float localX = static_cast<float>(cursorGlobalX - f->logicalX);
        const float localY = static_cast<float>(cursorGlobalY - f->logicalY);
        constexpr float off = 20.f, margin = 8.f;
        float lx = localX + off;
        float ly = localY + off;
        if (lx + kLoupeW + margin > sw)
            lx = localX - off - kLoupeW;
        if (ly + kLoupeH + margin > sh)
            ly = localY - off - kLoupeH;
        lx = clamp(lx, margin, max(margin, sw - kLoupeW - margin));
        ly = clamp(ly, margin, max(margin, sh - kLoupeH - margin));
        inst.loupeBox->setPosition(round(lx), round(ly));
        inst.loupeBox->setVisible(true);
    }

    void updateInstanceVisuals(Instance &inst, Renderer &r) {
        if (!inst.surface || !inst.root)
            return;
        const float sw = static_cast<float>(inst.surface->width());
        const float sh = static_cast<float>(inst.surface->height());
        if (sw <= 0.f || sh <= 0.f)
            return;

        if (inst.backdrop && !inst.backdropUploaded) {
            if (const auto *f = findFrozen(inst.output); f && !f->image.empty()) {
                inst.backdrop->setSourceRaw(r, f->image.rgba.data(), f->image.rgba.size(), f->image.width,
                                            f->image.height, f->image.width * 4, PixmapFormat::RGBA, false);
                inst.backdropUploaded = true;
            }
        }

        const auto *wo = wayland.findOutputByWl(inst.output);
        if (!wo)
            return;

        const float alpha = clamp(overlayReveal.clamped(), 0.f, 1.f);
        const float dimTarget = clamp(cfg.dimOpacity, 0.f, 0.92f);

        const int outLeft = wo->logicalX;
        const int outTop = wo->logicalY;
        const int outW = wo->effectiveLogicalWidth();
        const int outH = wo->effectiveLogicalHeight();

        // Fast cursor-origin circular mask wave on enter and cancel-exit.
        const float ox = static_cast<float>(revealOriginGlobalX - outLeft);
        const float oy = static_cast<float>(revealOriginGlobalY - outTop);
        const float maxR = hypot(max(fabs(ox), fabs(sw - ox)), max(fabs(oy), fabs(sh - oy))) + 6.f;

        float stripAlpha = dimTarget;
        float uiAlpha = alpha;
        if (inst.circleMask) {
            if (!closing && alpha < 0.995f) {
                const float handoff = clamp((alpha - 0.88f) / 0.12f, 0.f, 1.f);
                const float R = max(1.f, maxR * alpha);
                const float circleFillAlpha = dimTarget * (1.f - handoff);
                // Exact compensating alpha so outside-cutout scrim stays constant during handoff.
                stripAlpha = (dimTarget - circleFillAlpha) / max(0.001f, 1.f - circleFillAlpha);
                const float rimAlpha = 0.82f * (1.f - alpha) * min(1.f, alpha * 6.f);
                inst.circleMask->setStyle({
                    .fill = rgba(0.f, 0.f, 0.f, circleFillAlpha),
                    .border = withAlpha(look.accent, rimAlpha),
                    .radius = R,
                    .softness = 2.f,
                    .borderWidth = rimAlpha > 0.02f ? 2.5f : 0.f,
                });
                place(*inst.circleMask, ox - R, oy - R, R * 2.f, R * 2.f);
                inst.circleMask->setVisible(true);
                uiAlpha = clamp((alpha - 0.30f) / 0.70f, 0.f, 1.f);
            } else if (closing && cancelCircleExit) {
                const float R = max(0.f, maxR * alpha);
                const float rimAlpha = 0.65f * (1.f - alpha) * min(1.f, alpha * 4.f);
                inst.circleMask->setStyle({
                    .fill = rgba(0.f, 0.f, 0.f, dimTarget),
                    .border = withAlpha(look.accent, rimAlpha),
                    .radius = R,
                    .softness = 2.f,
                    .borderWidth = rimAlpha > 0.02f ? 2.f : 0.f,
                });
                place(*inst.circleMask, ox - R, oy - R, R * 2.f, R * 2.f);
                inst.circleMask->setVisible(R > 0.5f);
                stripAlpha = 0.f;
                uiAlpha = alpha * alpha;
            } else {
                inst.circleMask->setVisible(false);
                stripAlpha = closing ? dimTarget * alpha : dimTarget;
                uiAlpha = alpha;
            }
        } else {
            stripAlpha = dimTarget * alpha;
            uiAlpha = alpha;
        }

        const Color scrim = rgba(0.f, 0.f, 0.f, clamp(stripAlpha, 0.f, 0.92f));
        const auto layoutDim = [&](float hx0, float hy0, float hx1, float hy1) {
            if (stripAlpha <= 0.002f) {
                inst.dimTop->setVisible(false);
                inst.dimBottom->setVisible(false);
                inst.dimLeft->setVisible(false);
                inst.dimRight->setVisible(false);
                return;
            }
            inst.dimTop->setVisible(true);
            inst.dimBottom->setVisible(true);
            inst.dimLeft->setVisible(true);
            inst.dimRight->setVisible(true);
            hx0 = clamp(hx0, 0.f, sw);
            hx1 = clamp(hx1, 0.f, sw);
            hy0 = clamp(hy0, 0.f, sh);
            hy1 = clamp(hy1, 0.f, sh);
            if (hx1 <= hx0 || hy1 <= hy0)
                hx0 = hy0 = hx1 = hy1 = 0.f;
            inst.dimTop->setFill(scrim);
            inst.dimBottom->setFill(scrim);
            inst.dimLeft->setFill(scrim);
            inst.dimRight->setFill(scrim);
            place(*inst.dimTop, 0.f, 0.f, sw, hy0);
            place(*inst.dimBottom, 0.f, hy1, sw, sh - hy1);
            place(*inst.dimLeft, 0.f, hy0, hx0, hy1 - hy0);
            place(*inst.dimRight, hx1, hy0, sw - hx1, hy1 - hy0);
        };

        // Determine active visual rectangle (real selection or hovered smart-detected region).
        bool showRect = false;
        bool isHoverPreview = false;
        double gx0 = 0, gy0 = 0, gx1 = 0, gy1 = 0;
        if (mode != OverlayMode::ColorPick) {
            if (hasSelection) {
                gx0 = min(selX0, selX1);
                gy0 = min(selY0, selY1);
                gx1 = max(selX0, selX1);
                gy1 = max(selY0, selY1);
                showRect = (gx1 - gx0 >= 2.0 && gy1 - gy0 >= 2.0);
            } else if (hoveredRegion && hoverAnimReady) {
                gx0 = hoverX0.current;
                gy0 = hoverY0.current;
                gx1 = hoverX1.current;
                gy1 = hoverY1.current;
                showRect = (gx1 - gx0 >= 2.0 && gy1 - gy0 >= 2.0);
                isHoverPreview = true;
            }
        }

        RectF activeSelBounds{};
        RectF activeToolbarBounds{};

        // Subtle outlines for all detected candidate regions (windows & elements) during hover
        // so the user can see every selectable target at a glance.
        if (inst.candidateLayer) {
            const bool wantCandidates = !confirming && !dragging && !closing && smartDetectActive && showCandidates &&
                                        mode != OverlayMode::ColorPick && uiAlpha > 0.05f;
            inst.candidateLayer->setVisible(wantCandidates);
            if (wantCandidates) {
                const float pScale = max(1.f, inst.surface->effectiveBufferScale());
                auto snap = [pScale](float v) { return round(v * pScale) / pScale; };
                size_t used = 0;
                constexpr size_t kMaxCandidateBoxes = 24;
                for (const auto &reg : detected.regions) {
                    if (used >= kMaxCandidateBoxes)
                        break;
                    if (reg.kind != DetectedKind::Window && reg.kind != DetectedKind::Element)
                        continue;
                    if (hoveredRegion && &reg == hoveredRegion)
                        continue;
                    const float cx0 = static_cast<float>(max(double(reg.rect.x), double(outLeft)) - outLeft);
                    const float cy0 = static_cast<float>(max(double(reg.rect.y), double(outTop)) - outTop);
                    const float cx1 =
                        static_cast<float>(min(double(reg.rect.x + reg.rect.width), double(outLeft + outW)) - outLeft);
                    const float cy1 =
                        static_cast<float>(min(double(reg.rect.y + reg.rect.height), double(outTop + outH)) - outTop);
                    if (cx1 - cx0 < 16.f || cy1 - cy0 < 16.f)
                        continue;
                    if (used >= inst.candidateBoxes.size()) {
                        auto *b = box(*inst.candidateLayer, transparent, 0.f);
                        b->setHitTestVisible(false);
                        inst.candidateBoxes.push_back(b);
                    }
                    Box *b = inst.candidateBoxes[used++];
                    const bool isWin = reg.kind == DetectedKind::Window;
                    b->setFill(isWin ? withAlpha(look.accent, 0.04f * uiAlpha) : transparent);
                    b->setBorder(isWin ? withAlpha(look.accent, 0.48f * uiAlpha)
                                       : withAlpha(look.ink, 0.22f * uiAlpha),
                                 isWin ? 1.5f : 1.f);
                    place(*b, snap(cx0), snap(cy0), snap(cx1 - cx0), snap(cy1 - cy0));
                    b->setVisible(true);
                }
                for (size_t i = used; i < inst.candidateBoxes.size(); ++i)
                    inst.candidateBoxes[i]->setVisible(false);
            }
        }

        if (!showRect) {
            layoutDim(0.f, 0.f, 0.f, 0.f);
            inst.selectionBorder->setVisible(false);
            if (inst.flashBox)
                inst.flashBox->setVisible(false);
            for (auto *h : inst.handles)
                h->setVisible(false);
            inst.annotImage->setVisible(false);
            inst.badgeBox->setVisible(false);
            if (inst.toolbarLayer)
                inst.toolbarLayer->setVisible(false);
        } else {
            const float ix0 = static_cast<float>(max(gx0, double(outLeft)) - outLeft);
            const float iy0 = static_cast<float>(max(gy0, double(outTop)) - outTop);
            const float ix1 = static_cast<float>(min(gx1, double(outLeft + outW)) - outLeft);
            const float iy1 = static_cast<float>(min(gy1, double(outTop + outH)) - outTop);
            if (ix1 <= ix0 || iy1 <= iy0) {
                layoutDim(0.f, 0.f, 0.f, 0.f);
                inst.selectionBorder->setVisible(false);
                if (inst.flashBox)
                    inst.flashBox->setVisible(false);
                for (auto *h : inst.handles)
                    h->setVisible(false);
                inst.annotImage->setVisible(false);
                inst.badgeBox->setVisible(false);
                if (inst.toolbarLayer)
                    inst.toolbarLayer->setVisible(false);
            } else {
                // Device-pixel snap prevents fractional-scale AA seam between abutting scrim strips.
                const float pScale = max(1.f, inst.surface->effectiveBufferScale());
                auto snap = [pScale](float v) { return round(v * pScale) / pScale; };
                const float hx0 = snap(ix0), hy0 = snap(iy0), hx1 = snap(ix1), hy1 = snap(iy1);
                layoutDim(hx0, hy0, hx1, hy1);
                activeSelBounds = {hx0, hy0, hx1, hy1};

                // Subtle outward settle on enter for crisp osu!lazer arrival.
                const float settle = (!closing && !hasSelection) ? (1.f - uiAlpha) * 3.f : 0.f;
                const float bw = cfg.borderWidth;
                const Color borderCol = withAlpha(look.accent, (isHoverPreview ? 0.92f : 1.f) * uiAlpha);
                inst.selectionBorder->setBorder(borderCol, bw);
                place(*inst.selectionBorder, snap(hx0 - bw - settle), snap(hy0 - bw - settle),
                      snap((hx1 - hx0) + (bw + settle) * 2.f), snap((hy1 - hy0) + (bw + settle) * 2.f));
                inst.selectionBorder->setVisible(uiAlpha > 0.01f);

                // Crisp confirmation shutter flash inside the captured box during commit exit.
                if (inst.flashBox) {
                    if (closing && commitFlash.current > 0.01f) {
                        inst.flashBox->setFill(withAlpha(look.ink, 0.30f * commitFlash.current));
                        inst.flashBox->setBorder(withAlpha(look.accent, 0.95f * commitFlash.current), 2.f);
                        place(*inst.flashBox, hx0, hy0, hx1 - hx0, hy1 - hy0);
                        inst.flashBox->setVisible(true);
                    } else {
                        inst.flashBox->setVisible(false);
                    }
                }

                // 8 resize handles when confirming (hidden while actively drawing annotations or exiting).
                const bool showHandles = confirming && !closing && !dragging && activeTool == AnnotTool::Select;
                const float hs = 7.f;
                const float midX = (hx0 + hx1) * 0.5f;
                const float midY = (hy0 + hy1) * 0.5f;
                const array<pair<float, float>, 8> hpos{{
                    {hx0, hy0}, {midX, hy0}, {hx1, hy0}, {hx1, midY},
                    {hx1, hy1}, {midX, hy1}, {hx0, hy1}, {hx0, midY},
                }};
                for (size_t i = 0; i < 8; ++i) {
                    inst.handles[i]->setVisible(showHandles && uiAlpha > 0.05f);
                    if (showHandles && uiAlpha > 0.05f) {
                        inst.handles[i]->setFill(look.ink);
                        inst.handles[i]->setBorder(look.accent, 1.5f);
                        inst.handles[i]->setOpacity(1.f);
                        place(*inst.handles[i], snap(hpos[i].first - hs * 0.5f), snap(hpos[i].second - hs * 0.5f), hs,
                              hs);
                    }
                }

                // Live annotation overlay inside the cutout hole.
                if (annotDirty)
                    rebuildAnnotationCache();
                if (hasSelection && !annotOverlayCache.empty() && !doc.empty()) {
                    if (inst.annotUploadGen != annotGen) {
                        inst.annotImage->setSourceRaw(r, annotOverlayCache.rgba.data(), annotOverlayCache.rgba.size(),
                                                      annotOverlayCache.width, annotOverlayCache.height,
                                                      annotOverlayCache.width * 4, PixmapFormat::RGBA, false);
                        inst.annotUploadGen = annotGen;
                    }
                    place(*inst.annotImage, hx0, hy0, hx1 - hx0, hy1 - hy0);
                    inst.annotImage->setVisible(true);
                } else {
                    inst.annotImage->setVisible(false);
                }

                // Floating action + annotation toolbar (compute before badge so badge avoids toolbar overlap).
                RectF toolbarBounds{};
                const bool toolbarOwner =
                    (!cursorOutput && inst.output == instances.front()->output) || inst.output == cursorOutput ||
                    instances.size() == 1;
                if (toolbarOwner && !closing) {
                    toolbarBounds = buildToolbarUi(inst, r, sw, sh, hx0, hy0, hx1, hy1);
                    if (inst.toolbarLayer) {
                        const float tbT = clamp(toolbarReveal.current, 0.f, 1.f);
                        inst.toolbarLayer->setPosition(0.f, round((1.f - tbT) * 10.f));
                        inst.toolbarLayer->setOpacity(1.f);
                        inst.toolbarLayer->setVisible(uiAlpha > 0.05f && tbT > 0.01f);
                    }
                } else if (inst.toolbarLayer) {
                    inst.toolbarLayer->setOpacity(1.f);
                    inst.toolbarLayer->setVisible(false);
                }
                activeToolbarBounds = toolbarBounds;

                // Dimensions + target badge.
                const bool badgeOwner = !cursorOutput || inst.output == cursorOutput ||
                                        (gx0 >= outLeft && gx0 < outLeft + outW);
                if (cfg.showDimensions && badgeOwner && uiAlpha > 0.01f) {
                    LogicalRect lr{static_cast<int>(floor(gx0)), static_cast<int>(floor(gy0)),
                                   static_cast<int>(ceil(gx1) - floor(gx0)), static_cast<int>(ceil(gy1) - floor(gy0))};
                    const auto pxSize = computeOutputPixelSize(lr);
                    char dimBuf[96];
                    if (isHoverPreview && hoveredRegion) {
                        if (hierarchyCount > 1) {
                            snprintf(dimBuf, sizeof(dimBuf), "%s · %d × %d · 滚轮 %d/%d",
                                     hoveredRegion->label.c_str(), pxSize.width, pxSize.height, hierarchyIndex + 1,
                                     hierarchyCount);
                        } else {
                            snprintf(dimBuf, sizeof(dimBuf), "%s · %d × %d", hoveredRegion->label.c_str(), pxSize.width,
                                     pxSize.height);
                        }
                    } else if (mode == OverlayMode::OcrRegion) {
                        snprintf(dimBuf, sizeof(dimBuf), "OCR · %d × %d", pxSize.width, pxSize.height);
                    } else {
                        snprintf(dimBuf, sizeof(dimBuf), "%d × %d", pxSize.width, pxSize.height);
                    }
                    if (inst.lastBadgeText != dimBuf) {
                        inst.badgeLabel->setText(dimBuf);
                        inst.badgeLabel->measure(r);
                        inst.lastBadgeText = dimBuf;
                    }
                    const float badgeW = inst.badgeLabel->width() + 16.f;
                    const float badgeH = inst.badgeLabel->height() + 10.f;
                    const auto [bx, by] =
                        placeBadge(sw, sh, hx0 - bw, hy0 - bw, hx1 + bw, hy1 + bw, badgeW, badgeH, toolbarBounds);
                    place(*inst.badgeBox, round(bx), round(by), round(badgeW), round(badgeH));
                    inst.badgeLabel->setPosition(8.f, 5.f);
                    inst.badgeBox->setOpacity(1.f);
                    inst.badgeBox->setVisible(true);
                } else {
                    inst.badgeBox->setVisible(false);
                }
            }
        }

        // Keycap shortcut hint bar reusing Afloat's shared FloatingPill (top by default, follows osdPosition).
        const bool wantHint = cfg.showDimensions && !closing && (!cursorOutput || inst.output == cursorOutput) &&
                              uiAlpha > 0.05f;
        const bool hasRegions = hasSelectableRegions();
        if (inst.hintPill.host) {
            if (wantHint) {
                const int key = (int(mode) << 6) | ((confirming ? 1 : 0) << 4) | ((smartDetectActive ? 1 : 0) << 3) |
                                ((showCandidates ? 1 : 0) << 2) | ((hasRegions ? 1 : 0) << 1) |
                                (cfg.ocrEnabled ? 1 : 0);
                if (inst.hintKey != key) {
                    vector<HintItemSpec> items;
                    if (mode == OverlayMode::ColorPick) {
                        items.push_back({{{"mouse", "左键"}}, "复制色值"});
                        items.push_back({{{"corner-down-left", "Enter"}}, "确认"});
                        items.push_back({{{"arrows-move", "方向键"}}, "微移 1px"});
                        items.push_back({{{nullptr, "Shift"}}, "10px"});
                        items.push_back({{{nullptr, "Esc"}}, "取消"});
                    } else if (confirming) {
                        items.push_back({{{"mouse", "左键"}, {"corner-down-left", "Enter"}}, "完成"});
                        if (cfg.ocrEnabled)
                            items.push_back({{{"text-recognition", "O"}}, "OCR"});
                        items.push_back({{{nullptr, "Ctrl"}, {nullptr, "C"}}, "复制"});
                        items.push_back({{{nullptr, "Ctrl"}, {nullptr, "S"}}, "保存"});
                        items.push_back({{{"mouse", "右键"}}, "重选"});
                        items.push_back({{{nullptr, "Esc"}}, "取消"});
                    } else if (mode == OverlayMode::OcrRegion) {
                        items.push_back({{{"mouse", "左键"}}, smartDetectActive ? "点选窗口/区域" : "拖拽框选"});
                        if (smartDetectActive && hasRegions)
                            items.push_back({{{"arrows-move-vertical", "滚轮"}}, "切层级"});
                        items.push_back({{{"focus-auto", "S", smartDetectActive}}, "智能识别"});
                        if (smartDetectActive)
                            items.push_back({{{"refresh", "R", !hasRegions}}, hasRegions ? "重检" : "重新识别"});
                        items.push_back({{{nullptr, "Ctrl"}, {nullptr, "A"}}, "全屏"});
                        items.push_back({{{nullptr, "Esc"}}, "取消"});
                    } else {
                        items.push_back({{{"mouse", "左键"}}, smartDetectActive ? "点选窗口/区域" : "拖拽框选"});
                        if (smartDetectActive && hasRegions)
                            items.push_back({{{"arrows-move-vertical", "滚轮"}}, "切层级"});
                        items.push_back({{{"focus-auto", "S", smartDetectActive}}, "智能识别"});
                        if (smartDetectActive && hasRegions)
                            items.push_back({{{nullptr, "V", showCandidates}}, "选区框"});
                        if (smartDetectActive)
                            items.push_back({{{"refresh", "R", !hasRegions}}, hasRegions ? "重检" : "重新识别"});
                        items.push_back({{{"color-picker", "C"}}, "取色"});
                        items.push_back({{{nullptr, "Esc"}}, "取消"});
                    }
                    auto [hw, hh] = populateKeycapHintBar(*inst.hintPill.content, r, look, items);
                    inst.hintW = hw;
                    inst.hintH = hh;
                    inst.hintKey = key;
                    inst.hintPill.restyle(look, look.accent);
                }
                const float hx = round((sw - inst.hintW) * 0.5f);
                const float hyBase = cfg.hintTop ? 22.f : round(max(12.f, sh - inst.hintH - 22.f));
                const float edgeY = cfg.hintTop ? 0.f : sh;
                const bool overlapsConfirm =
                    confirming && (activeToolbarBounds.intersects(hx, hyBase, hx + inst.hintW, hyBase + inst.hintH, 8.f) ||
                                   activeSelBounds.intersects(hx, hyBase, hx + inst.hintW, hyBase + inst.hintH, 6.f));
                const bool red = look.reduce || reducedMotion();
                if (overlapsConfirm) {
                    inst.hintPill.hide(red);
                } else {
                    inst.hintPill.show(inst.hintW, inst.hintH, red, true);
                }
                inst.hintPill.advanceAndLayout(sw * 0.5f, hyBase, red, edgeY, cfg.hintTop);
            } else {
                const bool red = look.reduce || reducedMotion();
                const float hyBase = cfg.hintTop ? 22.f : round(max(12.f, sh - max(38.f, inst.hintH) - 22.f));
                const float edgeY = cfg.hintTop ? 0.f : sh;
                inst.hintPill.hide(red);
                inst.hintPill.advanceAndLayout(sw * 0.5f, hyBase, red, edgeY, cfg.hintTop);
            }
        }

        if (!closing && alpha < 0.70f) {
            if (inst.loupeBox)
                inst.loupeBox->setVisible(false);
        } else {
            updateLoupe(inst, r, sw, sh);
            if (inst.loupeBox && inst.loupeBox->visible())
                inst.loupeBox->setOpacity(1.f);
        }
    }

    void prepareInstanceFrame(Instance &inst) {
        if (!active || !inst.surface)
            return;
        const uint32_t w = inst.surface->width();
        const uint32_t h = inst.surface->height();
        if (w == 0 || h == 0)
            return;
        if (!rc.makeCurrent(inst.surface->renderTarget()))
            return;
        Renderer &r = inst.surface->renderTarget().renderer();

        const bool rebuild = !inst.root || static_cast<uint32_t>(round(inst.root->width())) != w ||
                             static_cast<uint32_t>(round(inst.root->height())) != h;
        if (rebuild) {
            UiPhaseScope layoutPhase(UiPhase::Layout);
            inst.root = make_unique<Node>();
            place(*inst.root, 0.f, 0.f, static_cast<float>(w), static_cast<float>(h));

            if (cfg.freezeScreen && findFrozen(inst.output)) {
                inst.backdrop = child<Image>(*inst.root);
                inst.backdrop->setFit(ImageFit::Stretch);
                place(*inst.backdrop, 0.f, 0.f, static_cast<float>(w), static_cast<float>(h));
                inst.backdropUploaded = false;
            } else {
                inst.backdrop = nullptr;
            }

            const Color scrim = rgba(0.f, 0.f, 0.f, clamp(cfg.dimOpacity, 0.f, 0.92f));
            inst.circleMask = child<RectNode>(*inst.root);
            inst.circleMask->setVisible(false);
            inst.dimTop = box(*inst.root, scrim, 0.f);
            inst.dimBottom = box(*inst.root, scrim, 0.f);
            inst.dimLeft = box(*inst.root, scrim, 0.f);
            inst.dimRight = box(*inst.root, scrim, 0.f);

            inst.candidateLayer = child<Node>(*inst.root);
            inst.candidateLayer->setHitTestVisible(false);
            inst.candidateLayer->setVisible(false);
            inst.candidateBoxes.clear();

            inst.annotImage = child<Image>(*inst.root);
            inst.annotImage->setFit(ImageFit::Stretch);
            inst.annotImage->setVisible(false);
            inst.annotUploadGen = 0;

            inst.selectionBorder = box(*inst.root, transparent, 0.f);
            inst.selectionBorder->setBorder(look.accent, cfg.borderWidth);
            inst.selectionBorder->setVisible(false);

            inst.flashBox = box(*inst.root, transparent, 0.f);
            inst.flashBox->setVisible(false);

            for (size_t i = 0; i < 8; ++i) {
                inst.handles[i] = box(*inst.root, look.ink, 1.f);
                inst.handles[i]->setVisible(false);
            }

            inst.badgeBox = box(*inst.root, look.face, 4.f);
            inst.badgeBox->setVisible(false);
            inst.badgeLabel = label(*inst.badgeBox, "", 12.f, look.ink, FontWeight::SemiBold);
            inst.badgeLabel->setFontFamily("monospace");
            inst.lastBadgeText.clear();

            inst.hintPill = {};
            inst.hintPill.mount(*inst.root, look, look.accent);
            inst.hintKey = -1;

            inst.loupeBox = box(*inst.root, look.face, cardRadius);
            inst.loupeBox->setBorder(look.accent, 1.5f);
            inst.loupeBox->setVisible(false);
            place(*inst.loupeBox, 0.f, 0.f, kLoupeW, kLoupeH);
            inst.loupeImg = child<Image>(*inst.loupeBox);
            inst.loupeImg->setFit(ImageFit::Stretch);
            place(*inst.loupeImg, 8.f, 8.f, static_cast<float>(kLoupeImgSize), static_cast<float>(kLoupeImgSize));
            inst.loupeSwatch = box(*inst.loupeBox, look.accent, 4.f);
            inst.loupeSwatch->setBorder(withAlpha(look.ink, 0.3f), 1.f);
            place(*inst.loupeSwatch, 8.f, kLoupeImgSize + 13.f, 14.f, 14.f);
            inst.loupeHex = label(*inst.loupeBox, "#000000", 11.f, look.ink, FontWeight::Bold);
            inst.loupeHex->setFontFamily("monospace");
            inst.loupePos = label(*inst.loupeBox, "0, 0", 10.f, look.muted);
            inst.loupePos->setFontFamily("monospace");
            inst.loupeSamplePx = -1;
            inst.loupeSamplePy = -1;
            inst.loupeSampleOut = nullptr;

            inst.toolbarLayer = child<Node>(*inst.root);
            place(*inst.toolbarLayer, 0.f, 0.f, static_cast<float>(w), static_cast<float>(h));
            inst.toolbarLayer->setVisible(false);

            inst.surface->setSceneRoot(inst.root.get());
        }

        updateInstanceVisuals(inst, r);
        // Arm the circular reveal AFTER the heavy backdrop GPU upload completes so t=0 never stalls.
        if (!revealArmed && !closing) {
            revealArmed = true;
            revealArmedAt = micros();
            if (look.reduce || reducedMotion()) {
                revealStarted = true;
                overlayReveal.jump(1.f);
            }
        }
    }

    void onSurfaceFrameDone() {
        if (!active)
            return;
        if (revealArmed && !revealStarted && !closing) {
            revealStarted = true;
            overlayReveal.jump(0.f);
            overlayReveal.target(1.f, kCircleRevealEnter);
            requestRedrawAll();
            return;
        }
        tick();
    }

    void handleToolbarClick(int btnId) {
        if (btnId >= BtnSwatchBase && btnId < BtnSwatchBase + int(kAnnotSwatches.size())) {
            colorIndex = btnId - BtnSwatchBase;
            requestRedrawAll();
            return;
        }
        if (btnId >= BtnSizeBase && btnId < BtnSizeBase + 3) {
            sizeIndex = btnId - BtnSizeBase;
            requestRedrawAll();
            return;
        }
        auto toggleTool = [&](AnnotTool t) {
            activeTool = (activeTool == t) ? AnnotTool::Select : t;
            setCursorShape(cursorForMode(DragMode::None, activeTool != AnnotTool::Select));
            requestRedrawAll();
        };
        switch (btnId) {
        case BtnRect:
            toggleTool(AnnotTool::Rectangle);
            break;
        case BtnArrow:
            toggleTool(AnnotTool::Arrow);
            break;
        case BtnLine:
            toggleTool(AnnotTool::Line);
            break;
        case BtnBrush:
            toggleTool(AnnotTool::Brush);
            break;
        case BtnHighlight:
            toggleTool(AnnotTool::Highlighter);
            break;
        case BtnMosaic:
            toggleTool(AnnotTool::Mosaic);
            break;
        case BtnUndo:
            if (doc.undo()) {
                annotDirty = true;
                requestRedrawAll();
            }
            break;
        case BtnRedo:
            if (doc.redo()) {
                annotDirty = true;
                requestRedrawAll();
            }
            break;
        case BtnOcr:
            if (cfg.ocrEnabled)
                finishDeferred(OverlayAction::RunOcr);
            break;
        case BtnSave:
            finishDeferred(OverlayAction::ForceSave);
            break;
        case BtnCopy:
            finishDeferred(OverlayAction::ForceCopy);
            break;
        case BtnDone:
            finishDeferred(OverlayAction::Done);
            break;
        case BtnCancel:
            finishDeferred(OverlayAction::Cancel);
            break;
        default:
            break;
        }
    }

    void completeSelectionAfterGesture() {
        const auto rect = currentRect();
        if (!rect) {
            hasSelection = false;
            confirming = false;
            requestRedrawAll();
            return;
        }
        selX0 = rect->x;
        selY0 = rect->y;
        selX1 = rect->x + rect->width;
        selY1 = rect->y + rect->height;
        hasSelection = true;

        if (mode == OverlayMode::OcrRegion) {
            finishDeferred(OverlayAction::RunOcr);
            return;
        }
        if (!cfg.confirmRegion) {
            finishDeferred(OverlayAction::Done);
            return;
        }
        const bool wasConfirming = confirming;
        confirming = true;
        if (!wasConfirming) {
            if (look.reduce || reducedMotion())
                toolbarReveal.jump(1.f);
            else {
                toolbarReveal.jump(0.f);
                toolbarReveal.target(1.f);
            }
        }
        requestRedrawAll();
    }

    void selectEntireDesktop() {
        if (mode == OverlayMode::ColorPick)
            return;
        bool any = false;
        int minX = 0, minY = 0, maxX = 0, maxY = 0;
        for (const auto &o : wayland.outputs()) {
            const int ow = o.effectiveLogicalWidth();
            const int oh = o.effectiveLogicalHeight();
            if (!o.output || ow <= 0 || oh <= 0)
                continue;
            if (!any) {
                minX = o.logicalX;
                minY = o.logicalY;
                maxX = o.logicalX + ow;
                maxY = o.logicalY + oh;
                any = true;
            } else {
                minX = min(minX, o.logicalX);
                minY = min(minY, o.logicalY);
                maxX = max(maxX, o.logicalX + ow);
                maxY = max(maxY, o.logicalY + oh);
            }
        }
        if (!any)
            return;
        doc.clear();
        annotDirty = true;
        selX0 = minX;
        selY0 = minY;
        selX1 = maxX;
        selY1 = maxY;
        hasSelection = true;
        dragging = false;
        completeSelectionAfterGesture();
    }

    void nudgeSelection(int dx, int dy) {
        if (!confirming || !hasSelection)
            return;
        selX0 += dx;
        selX1 += dx;
        selY0 += dy;
        selY1 += dy;
        annotDirty = true;
        requestRedrawAll();
    }

    void nudgeColorSample(int dx, int dy) {
        if (mode != OverlayMode::ColorPick)
            return;
        if (!cursorOutput && !frozen.empty()) {
            cursorOutput = frozen.front().output;
            cursorGlobalX = frozen.front().logicalX + frozen.front().logicalWidth * 0.5;
            cursorGlobalY = frozen.front().logicalY + frozen.front().logicalHeight * 0.5;
            hasCursor = true;
        }
        const FrozenOutput *f = findFrozen(cursorOutput);
        if (!f || f->image.empty())
            return;
        const double sx = static_cast<double>(f->image.width) / max(1, f->logicalWidth);
        const double sy = static_cast<double>(f->image.height) / max(1, f->logicalHeight);
        cursorGlobalX = clamp(cursorGlobalX + dx / max(1.0, sx), double(f->logicalX),
                              double(f->logicalX + f->logicalWidth - 1));
        cursorGlobalY = clamp(cursorGlobalY + dy / max(1.0, sy), double(f->logicalY),
                              double(f->logicalY + f->logicalHeight - 1));
        updateSamplePixel();
        requestRedrawAll();
    }

    Instance *findInstance(wl_surface *s) {
        for (auto &inst : instances)
            if (inst && inst->surface && inst->surface->wlSurface() == s)
                return inst.get();
        for (auto &inst : instances)
            if (inst && inst->pointerInside)
                return inst.get();
        return nullptr;
    }

    bool handlePointer(const PointerEvent &e) {
        if (!active)
            return false;
        if (closing)
            return true;
        Instance *inst = findInstance(e.surface);
        if (!inst)
            return false;
        const auto *wo = wayland.findOutputByWl(inst->output);
        if (!wo)
            return false;

        const double gx = wo->logicalX + e.sx;
        const double gy = wo->logicalY + e.sy;

        if (e.type == PointerEvent::Type::Enter) {
            inst->pointerInside = true;
            cursorOutput = inst->output;
            cursorGlobalX = gx;
            cursorGlobalY = gy;
            hasCursor = true;
            if (!revealOriginLockedFromEnter && !closing && (!revealStarted || elapsed(overlayReveal.start) < 120.f)) {
                revealOriginGlobalX = gx;
                revealOriginGlobalY = gy;
                revealOriginLockedFromEnter = true;
            }
            updateSamplePixel();
            updateHoverDetection(true);
            setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR);
            requestRedrawAll();
            return true;
        }
        if (e.type == PointerEvent::Type::Leave) {
            inst->pointerInside = false;
            return true;
        }
        if (e.type == PointerEvent::Type::Axis) {
            // Wheel cycles nested smart-detected regions while hovering!
            if (!confirming && !dragging && mode != OverlayMode::ColorPick && smartDetectActive && hierarchyCount > 1) {
                const double dir = e.axisDiscrete != 0 ? e.axisDiscrete : e.axisValue;
                if (dir > 0)
                    hierarchyIndex = min(hierarchyCount - 1, hierarchyIndex + 1);
                else if (dir < 0)
                    hierarchyIndex = max(0, hierarchyIndex - 1);
                updateHoverDetection(false);
                requestRedrawAll();
            }
            return true;
        }
        if (e.type == PointerEvent::Type::Motion) {
            inst->pointerInside = true;
            cursorOutput = inst->output;
            cursorGlobalX = gx;
            cursorGlobalY = gy;
            hasCursor = true;
            updateSamplePixel();

            if (mode == OverlayMode::ColorPick) {
                requestRedrawAll();
                return true;
            }

            const bool altHeld = (wayland.keyboardModifiers() & KeyMod::Alt) != 0;
            const bool shiftHeld = (wayland.keyboardModifiers() & KeyMod::Shift) != 0;

            // Upgrade pending click into manual drag once pointer moves past threshold.
            if (pressedPending && !dragging &&
                hypot(gx - pressGlobalX, gy - pressGlobalY) >= kDragThreshold) {
                pressedPending = false;
                dragging = true;
                dragMode = DragMode::NewSelection;
                confirming = false;
                doc.clear();
                annotDirty = true;
                activeTool = AnnotTool::Select;
                const double sx0 = (!altHeld && smartDetectActive) ? detected.snapX(pressGlobalX) : pressGlobalX;
                const double sy0 = (!altHeld && smartDetectActive) ? detected.snapY(pressGlobalY) : pressGlobalY;
                selX0 = sx0;
                selY0 = sy0;
                selX1 = gx;
                selY1 = gy;
                hasSelection = true;
            }

            if (dragging) {
                if (dragMode == DragMode::Annotate) {
                    const double lx = gx - min(selX0, selX1);
                    const double ly = gy - min(selY0, selY1);
                    doc.updateStroke({lx, ly}, shiftHeld);
                    annotDirty = true;
                } else if (dragMode == DragMode::Move) {
                    if (!moveMoved && hypot(gx - moveStartX, gy - moveStartY) >= 4.0)
                        moveMoved = true;
                    if (moveMoved) {
                        const double dx = gx - moveRefX;
                        const double dy = gy - moveRefY;
                        selX0 += dx;
                        selX1 += dx;
                        selY0 += dy;
                        selY1 += dy;
                        moveRefX = gx;
                        moveRefY = gy;
                    }
                } else {
                    const double snapGx = (!altHeld && smartDetectActive) ? detected.snapX(gx) : gx;
                    const double snapGy = (!altHeld && smartDetectActive) ? detected.snapY(gy) : gy;
                    if (dragMode == DragMode::NewSelection) {
                        selX1 = snapGx;
                        selY1 = snapGy;
                    } else {
                        const bool rx = dragMode != DragMode::TopEdge && dragMode != DragMode::BottomEdge;
                        const bool ry = dragMode != DragMode::LeftEdge && dragMode != DragMode::RightEdge;
                        if (rx)
                            selX1 = snapGx;
                        if (ry)
                            selY1 = snapGy;
                        annotDirty = true;
                    }
                }
                requestRedrawAll();
                return true;
            }

            // Idle hover: check toolbar hits first, then resize handles, then smart detection.
            if (confirming) {
                int nextHover = 0;
                for (const auto &hb : inst->toolbarHits) {
                    if (hb.contains(static_cast<float>(e.sx), static_cast<float>(e.sy))) {
                        nextHover = hb.id;
                        break;
                    }
                }
                if (nextHover != hoveredBtn) {
                    hoveredBtn = nextHover;
                    requestRedrawAll();
                }
                if (nextHover != 0) {
                    setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER);
                } else if (activeTool != AnnotTool::Select) {
                    setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR);
                } else {
                    const double x0 = min(selX0, selX1), y0 = min(selY0, selY1);
                    const double x1 = max(selX0, selX1), y1 = max(selY0, selY1);
                    const auto hm = hitTestSelection(gx, gy, x0, y0, x1, y1, kHandleMargin);
                    setCursorShape(cursorForMode(hm, false));
                }
                return true;
            }

            updateHoverDetection(true);
            requestRedrawAll();
            return true;
        }

        if (e.type == PointerEvent::Type::Button) {
            cursorOutput = inst->output;
            cursorGlobalX = gx;
            cursorGlobalY = gy;
            hasCursor = true;
            updateSamplePixel();

            if (e.button == BTN_RIGHT) {
                if (e.pressed) {
                    if (confirming) {
                        // Right-click while confirming returns to smart hover selection.
                        confirming = false;
                        hasSelection = false;
                        dragging = false;
                        activeTool = AnnotTool::Select;
                        doc.clear();
                        annotDirty = true;
                        hoveredBtn = 0;
                        updateHoverDetection(true);
                        setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR);
                        requestRedrawAll();
                    } else {
                        finishDeferred(OverlayAction::Cancel);
                    }
                }
                return true;
            }
            if (e.button != BTN_LEFT)
                return true;

            if (mode == OverlayMode::ColorPick) {
                if (!e.pressed)
                    finishDeferred(OverlayAction::PickColor);
                return true;
            }

            if (e.pressed) {
                // Check toolbar buttons first.
                if (confirming) {
                    for (const auto &hb : inst->toolbarHits) {
                        if (hb.contains(static_cast<float>(e.sx), static_cast<float>(e.sy))) {
                            pressOnToolbar = true;
                            handleToolbarClick(hb.id);
                            return true;
                        }
                    }
                }
                pressOnToolbar = false;

                if (confirming) {
                    const double x0 = min(selX0, selX1), y0 = min(selY0, selY1);
                    const double x1 = max(selX0, selX1), y1 = max(selY0, selY1);
                    const bool inside = gx >= x0 && gx <= x1 && gy >= y0 && gy <= y1;

                    // Active annotation tool draws inside selection.
                    if (activeTool != AnnotTool::Select && inside) {
                        dragging = true;
                        dragMode = DragMode::Annotate;
                        doc.beginStroke(activeTool, kAnnotSwatches[size_t(colorIndex)],
                                        kAnnotSizePresets[size_t(sizeIndex)], {gx - x0, gy - y0});
                        annotDirty = true;
                        requestRedrawAll();
                        return true;
                    }

                    // Double-click inside selection in Select mode commits immediately!
                    const long long now = micros();
                    if (activeTool == AnnotTool::Select && inside && (now - lastClickUs) < 340'000 &&
                        hypot(gx - lastClickX, gy - lastClickY) < 8.0) {
                        lastClickUs = 0;
                        finishDeferred(OverlayAction::Done);
                        return true;
                    }
                    lastClickUs = now;
                    lastClickX = gx;
                    lastClickY = gy;

                    const auto hm = hitTestSelection(gx, gy, x0, y0, x1, y1, kHandleMargin);
                    if (hm != DragMode::None) {
                        dragging = true;
                        dragMode = hm;
                        if (hm == DragMode::Move) {
                            moveMoved = false;
                            moveStartX = gx;
                            moveStartY = gy;
                            moveRefX = gx;
                            moveRefY = gy;
                        } else {
                            // Anchor opposite edge/corner.
                            if (hm == DragMode::LeftEdge || hm == DragMode::TopLeft || hm == DragMode::BottomLeft) {
                                selX0 = x1;
                                selX1 = x0;
                            } else {
                                selX0 = x0;
                                selX1 = x1;
                            }
                            if (hm == DragMode::TopEdge || hm == DragMode::TopLeft || hm == DragMode::TopRight) {
                                selY0 = y1;
                                selY1 = y0;
                            } else {
                                selY0 = y0;
                                selY1 = y1;
                            }
                        }
                        setCursorShape(cursorForMode(dragMode, false));
                        requestRedrawAll();
                        return true;
                    }
                }

                // Press outside or while hovering: defer click-select vs drag until release or move.
                pressedPending = true;
                pressGlobalX = gx;
                pressGlobalY = gy;
                return true;
            } else {
                // Button release.
                if (pressOnToolbar) {
                    pressOnToolbar = false;
                    return true;
                }
                if (dragging) {
                    const auto endedMode = dragMode;
                    dragging = false;
                    dragMode = DragMode::None;
                    if (endedMode == DragMode::Annotate) {
                        doc.endStroke();
                        annotDirty = true;
                        requestRedrawAll();
                    } else if (endedMode == DragMode::Move && !moveMoved) {
                        // Re-clicking inside the confirmed selection without dragging finishes capture.
                        finishDeferred(OverlayAction::Done);
                    } else {
                        completeSelectionAfterGesture();
                    }
                    return true;
                }
                if (pressedPending) {
                    pressedPending = false;
                    // Single click while hovering smart-detected region locks that region!
                    if (hoveredRegion && hoveredRegion->rect.valid()) {
                        const auto &r = hoveredRegion->rect;
                        doc.clear();
                        annotDirty = true;
                        selX0 = r.x;
                        selY0 = r.y;
                        selX1 = r.x + r.width;
                        selY1 = r.y + r.height;
                        hasSelection = true;
                        completeSelectionAfterGesture();
                    } else if (confirming) {
                        // Clicking outside when confirming clears selection back to hover.
                        confirming = false;
                        hasSelection = false;
                        doc.clear();
                        annotDirty = true;
                        updateHoverDetection(true);
                        requestRedrawAll();
                    }
                    return true;
                }
            }
        }
        return true;
    }

    bool handleKeyboard(const KeyboardEvent &e) {
        if (!active)
            return false;
        if (!e.pressed)
            return true;
        if (closing) {
            if (!e.repeat && e.sym == XKB_KEY_Escape)
                completeClosingNow();
            return true;
        }

        const bool ctrl = (e.modifiers & KeyMod::Ctrl) != 0;
        const bool shift = (e.modifiers & KeyMod::Shift) != 0;

        if (e.sym == XKB_KEY_Escape) {
            if (e.repeat)
                return true;
            if (confirming && activeTool != AnnotTool::Select) {
                activeTool = AnnotTool::Select;
                setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR);
                requestRedrawAll();
                return true;
            }
            finishDeferred(OverlayAction::Cancel);
            return true;
        }

        if (mode == OverlayMode::ColorPick) {
            if (!e.repeat && (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter || e.sym == XKB_KEY_space)) {
                finishDeferred(OverlayAction::PickColor);
                return true;
            }
            const int step = shift ? 10 : 1;
            if (e.sym == XKB_KEY_Left)
                nudgeColorSample(-step, 0);
            else if (e.sym == XKB_KEY_Right)
                nudgeColorSample(step, 0);
            else if (e.sym == XKB_KEY_Up)
                nudgeColorSample(0, -step);
            else if (e.sym == XKB_KEY_Down)
                nudgeColorSample(0, step);
            return true;
        }

        if (!e.repeat && ctrl && (e.sym == XKB_KEY_a || e.sym == XKB_KEY_A)) {
            selectEntireDesktop();
            return true;
        }
        if (ctrl && (e.sym == XKB_KEY_z || e.sym == XKB_KEY_Z)) {
            if (shift ? doc.redo() : doc.undo()) {
                annotDirty = true;
                requestRedrawAll();
            }
            return true;
        }
        if (ctrl && (e.sym == XKB_KEY_y || e.sym == XKB_KEY_Y)) {
            if (doc.redo()) {
                annotDirty = true;
                requestRedrawAll();
            }
            return true;
        }
        if (confirming) {
            if (!e.repeat && ctrl && (e.sym == XKB_KEY_c || e.sym == XKB_KEY_C)) {
                finishDeferred(OverlayAction::ForceCopy);
                return true;
            }
            if (!e.repeat && ctrl && (e.sym == XKB_KEY_s || e.sym == XKB_KEY_S)) {
                finishDeferred(OverlayAction::ForceSave);
                return true;
            }
            if (!e.repeat && (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter || e.sym == XKB_KEY_space)) {
                finishDeferred(OverlayAction::Done);
                return true;
            }
            if (!e.repeat && !ctrl && (e.sym == XKB_KEY_o || e.sym == XKB_KEY_O) && cfg.ocrEnabled) {
                finishDeferred(OverlayAction::RunOcr);
                return true;
            }
            if (!e.repeat && !ctrl) {
                auto toggle = [&](AnnotTool t) {
                    activeTool = (activeTool == t) ? AnnotTool::Select : t;
                    setCursorShape(cursorForMode(DragMode::None, activeTool != AnnotTool::Select));
                    requestRedrawAll();
                };
                if (e.sym == XKB_KEY_r || e.sym == XKB_KEY_R) {
                    toggle(AnnotTool::Rectangle);
                    return true;
                }
                if (e.sym == XKB_KEY_a || e.sym == XKB_KEY_A) {
                    toggle(AnnotTool::Arrow);
                    return true;
                }
                if (e.sym == XKB_KEY_l || e.sym == XKB_KEY_L) {
                    toggle(AnnotTool::Line);
                    return true;
                }
                if (e.sym == XKB_KEY_b || e.sym == XKB_KEY_B) {
                    toggle(AnnotTool::Brush);
                    return true;
                }
                if (e.sym == XKB_KEY_h || e.sym == XKB_KEY_H) {
                    toggle(AnnotTool::Highlighter);
                    return true;
                }
                if (e.sym == XKB_KEY_m || e.sym == XKB_KEY_M) {
                    toggle(AnnotTool::Mosaic);
                    return true;
                }
            }
            const int step = shift ? 10 : 1;
            if (e.sym == XKB_KEY_Left) {
                nudgeSelection(-step, 0);
                return true;
            }
            if (e.sym == XKB_KEY_Right) {
                nudgeSelection(step, 0);
                return true;
            }
            if (e.sym == XKB_KEY_Up) {
                nudgeSelection(0, -step);
                return true;
            }
            if (e.sym == XKB_KEY_Down) {
                nudgeSelection(0, step);
                return true;
            }
        } else {
            // Hovering state hotkeys.
            if (e.sym == XKB_KEY_Tab || e.sym == XKB_KEY_ISO_Left_Tab) {
                if (smartDetectActive && hierarchyCount > 1) {
                    if (shift || e.sym == XKB_KEY_ISO_Left_Tab)
                        hierarchyIndex = (hierarchyIndex + hierarchyCount - 1) % hierarchyCount;
                    else
                        hierarchyIndex = (hierarchyIndex + 1) % hierarchyCount;
                    updateHoverDetection(false);
                    requestRedrawAll();
                }
                return true;
            }
            if (!e.repeat && (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter)) {
                if (hoveredRegion && hoveredRegion->rect.valid()) {
                    const auto &r = hoveredRegion->rect;
                    selX0 = r.x;
                    selY0 = r.y;
                    selX1 = r.x + r.width;
                    selY1 = r.y + r.height;
                    hasSelection = true;
                    completeSelectionAfterGesture();
                }
                return true;
            }
            if (!e.repeat && !ctrl && (e.sym == XKB_KEY_s || e.sym == XKB_KEY_S)) {
                smartDetectActive = !smartDetectActive;
                if (!smartDetectActive) {
                    hoveredRegion = nullptr;
                } else if (!hasSelectableRegions() && redetectCb) {
                    triggerRedetect();
                    return true;
                } else {
                    updateHoverDetection(true);
                }
                requestRedrawAll();
                return true;
            }
            if (!e.repeat && !ctrl && (e.sym == XKB_KEY_r || e.sym == XKB_KEY_R)) {
                triggerRedetect();
                return true;
            }
            if (!e.repeat && !ctrl && (e.sym == XKB_KEY_v || e.sym == XKB_KEY_V)) {
                showCandidates = !showCandidates;
                requestRedrawAll();
                return true;
            }
            if (!e.repeat && !ctrl && (e.sym == XKB_KEY_c || e.sym == XKB_KEY_C) && hasSample) {
                finishDeferred(OverlayAction::PickColor);
                return true;
            }
            if (!e.repeat && !ctrl && (e.sym == XKB_KEY_f || e.sym == XKB_KEY_F)) {
                selectEntireDesktop();
                return true;
            }
        }
        return true;
    }

    void tick() {
        if (!active)
            return;
        const bool red = look.reduce || reducedMotion();
        // Fallback start if compositor delays the first wl_surface_frame callback.
        if (revealArmed && !revealStarted && !closing && (red || elapsed(revealArmedAt) >= 35.f)) {
            revealStarted = true;
            if (red) {
                overlayReveal.jump(1.f);
            } else {
                overlayReveal.jump(0.f);
                overlayReveal.target(1.f, kCircleRevealEnter);
            }
            requestRedrawAll();
            return;
        }
        bool moving = false;
        const float prevRev = overlayReveal.current;
        moving |= overlayReveal.advance(red);
        if (overlayReveal.current != prevRev)
            moving = true;

        const float prevTb = toolbarReveal.current;
        moving |= toolbarReveal.advance(lazer::medium, red, Ease::OutQuint);
        if (toolbarReveal.current != prevTb)
            moving = true;

        const float prevFl = commitFlash.current;
        moving |= commitFlash.advance(lazer::medium, red, Ease::OutQuint);
        if (commitFlash.current != prevFl)
            moving = true;

        if (!closing && hoverAnimReady && !confirming && !dragging) {
            moving |= hoverX0.advance(lazer::fast, red, Ease::OutQuint);
            moving |= hoverY0.advance(lazer::fast, red, Ease::OutQuint);
            moving |= hoverX1.advance(lazer::fast, red, Ease::OutQuint);
            moving |= hoverY1.advance(lazer::fast, red, Ease::OutQuint);
        }
        for (const auto &inst : instances)
            if (inst && inst->hintPill.isAnimating())
                moving = true;
        if (closing && overlayReveal.clamped() <= 0.008f) {
            completeClosingNow();
            return;
        }
        if (moving)
            requestRedrawAll();
    }

    int timeoutMs() const {
        if (!active)
            return -1;
        const bool red = look.reduce || reducedMotion();
        if (closing)
            return red ? 0 : 8;
        if (red)
            return -1;
        if (revealArmed && !revealStarted)
            return 8;
        if (overlayReveal.active || toolbarReveal.current != toolbarReveal.to ||
            commitFlash.current != commitFlash.to)
            return 8;
        for (const auto &inst : instances)
            if (inst && inst->hintPill.isAnimating())
                return 8;
        if (hoverAnimReady && !confirming && !dragging &&
            (hoverX0.current != hoverX0.to || hoverY0.current != hoverY0.to || hoverX1.current != hoverX1.to ||
             hoverY1.current != hoverY1.to))
            return 8;
        return -1;
    }
};

ScreenshotOverlay::ScreenshotOverlay(WaylandConnection &wayland, RenderContext &renderContext)
    : d(make_unique<Impl>(wayland, renderContext)) {}

ScreenshotOverlay::~ScreenshotOverlay() { cancel(); }

void ScreenshotOverlay::setLook(const Look &look) {
    d->look = look;
    if (d->active) {
        for (auto &inst : d->instances) {
            if (!inst)
                continue;
            if (inst->badgeBox)
                inst->badgeBox->setFill(look.face);
            if (inst->badgeLabel)
                inst->badgeLabel->setColor(look.ink);
            if (inst->loupeBox) {
                inst->loupeBox->setFill(look.face);
                inst->loupeBox->setBorder(look.accent, 1.5f);
            }
            if (inst->loupeHex)
                inst->loupeHex->setColor(look.ink);
            if (inst->loupePos)
                inst->loupePos->setColor(look.muted);
            if (inst->loupeSwatch)
                inst->loupeSwatch->setBorder(withAlpha(look.ink, 0.3f), 1.f);
            if (inst->hintPill.host) {
                inst->hintPill.restyle(look, look.accent);
                inst->hintKey = -1;
            }
        }
        d->requestRedrawAll();
    }
}

void ScreenshotOverlay::setCompleteCallback(CompleteCallback cb) { d->onComplete = std::move(cb); }

void ScreenshotOverlay::setRedetectCallback(RedetectCallback cb) { d->redetectCb = std::move(cb); }

void ScreenshotOverlay::begin(OverlayMode mode, const OverlayConfig &config, vector<FrozenOutput> frozen,
                              DetectedScene detected, optional<LogicalRect> initialRegion, wl_output *preferredOutput) {
    d->wayland.stopKeyRepeat();
    d->destroySurfaces();
    d->active = true;
    d->closing = false;
    d->pendingComp.reset();
    d->mode = mode;
    d->cfg = config;
    d->smartDetectActive = config.smartDetect;
    d->frozen = std::move(frozen);
    d->detected = std::move(detected);
    d->doc.clear();
    d->activeTool = AnnotTool::Select;
    d->hasSelection = false;
    d->confirming = false;
    d->dragging = false;
    d->pressedPending = false;
    d->pressOnToolbar = false;
    d->dragMode = DragMode::None;
    d->hoveredRegion = nullptr;
    d->hoverAnimReady = false;
    d->hoveredBtn = 0;
    d->preferredOutput = preferredOutput;
    d->baseCropCache = {};
    d->annotOverlayCache = {};
    d->annotDirty = false;
    d->commitFlash.jump(0.f);
    d->revealArmed = false;
    d->revealArmedAt = 0;
    d->revealStarted = false;
    const bool red = d->look.reduce || reducedMotion();
    if (red) {
        d->overlayReveal.jump(1.f);
        d->toolbarReveal.jump(1.f);
        d->revealArmed = true;
        d->revealStarted = true;
    } else {
        d->overlayReveal.jump(0.f);
        d->toolbarReveal.jump(0.f);
    }

    if (mode != OverlayMode::ColorPick && initialRegion && initialRegion->valid()) {
        d->selX0 = initialRegion->x;
        d->selY0 = initialRegion->y;
        d->selX1 = initialRegion->x + initialRegion->width;
        d->selY1 = initialRegion->y + initialRegion->height;
        d->hasSelection = true;
        d->confirming = true;
        if (red)
            d->toolbarReveal.jump(1.f);
        else
            d->toolbarReveal.target(1.f);
    }

    // Seed cursor & circular reveal origin from WaylandSeat's last known pointer position (or screen center).
    d->cursorOutput = preferredOutput ? preferredOutput : d->wayland.lastPointerOutput();
    if (!d->cursorOutput && !d->wayland.outputs().empty())
        d->cursorOutput = d->wayland.outputs().front().output;
    d->cancelCircleExit = false;
    d->revealOriginLockedFromEnter = false;
    if (d->wayland.hasPointerPosition()) {
        if (const auto *pwo = d->wayland.findOutputByWl(d->wayland.lastPointerOutput())) {
            d->revealOriginGlobalX = pwo->logicalX + d->wayland.lastPointerX();
            d->revealOriginGlobalY = pwo->logicalY + d->wayland.lastPointerY();
        } else if (const auto *wo = d->wayland.findOutputByWl(d->cursorOutput)) {
            d->revealOriginGlobalX = wo->logicalX + wo->effectiveLogicalWidth() * 0.5;
            d->revealOriginGlobalY = wo->logicalY + wo->effectiveLogicalHeight() * 0.5;
        }
    } else if (const auto *wo = d->wayland.findOutputByWl(d->cursorOutput)) {
        d->revealOriginGlobalX = wo->logicalX + wo->effectiveLogicalWidth() * 0.5;
        d->revealOriginGlobalY = wo->logicalY + wo->effectiveLogicalHeight() * 0.5;
    }

    for (const auto &out : d->wayland.outputs()) {
        if (!out.output || out.effectiveLogicalWidth() <= 0 || out.effectiveLogicalHeight() <= 0)
            continue;
        auto inst = make_unique<Impl::Instance>();
        inst->output = out.output;
        Impl::Instance *ip = inst.get();
        inst->surface = make_unique<OverlayLayerSurface>(
            d->wayland, d->rc, out.output, "afloat-native-screenshot",
            [ip](uint32_t, uint32_t) {
                if (ip->surface) {
                    ip->surface->requestUpdate();
                    ip->surface->requestRedraw();
                }
            },
            [this]() { d->onSurfaceFrameDone(); });
        inst->surface->setPrepareFrameCallback([this, ip](bool, bool) { d->prepareInstanceFrame(*ip); });
        if (inst->surface->initialize())
            d->instances.push_back(std::move(inst));
    }

    if (d->instances.empty()) {
        d->active = false;
        return;
    }
    d->requestRedrawAll();
}

void ScreenshotOverlay::cancel() {
    d->wayland.stopKeyRepeat();
    d->active = false;
    d->closing = false;
    d->pendingComp.reset();
    d->dragging = false;
    d->confirming = false;
    d->destroySurfaces();
    d->frozen.clear();
    d->doc.clear();
}

bool ScreenshotOverlay::isActive() const noexcept { return d->active; }

bool ScreenshotOverlay::isClosing() const noexcept { return d->active && d->closing; }

vector<FrozenOutput> ScreenshotOverlay::takeFrozenOutputs() {
    auto out = std::move(d->frozen);
    d->frozen.clear();
    return out;
}

const vector<FrozenOutput> &ScreenshotOverlay::frozenOutputs() const { return d->frozen; }

bool ScreenshotOverlay::onPointerEvent(const PointerEvent &event) { return d->handlePointer(event); }

bool ScreenshotOverlay::onKeyboardEvent(const KeyboardEvent &event) { return d->handleKeyboard(event); }

void ScreenshotOverlay::onOutputRemoved(wl_output *output) {
    if (!d->active || !output)
        return;
    const bool affected =
        ranges::any_of(d->instances, [output](const auto &inst) { return inst && inst->output == output; });
    if (affected)
        d->finishDeferred(OverlayAction::Cancel);
}

void ScreenshotOverlay::tick() { d->tick(); }

int ScreenshotOverlay::timeoutMs() const { return d->timeoutMs(); }

// ============================================================================
// OcrResultOverlay
// ============================================================================

namespace {
enum OcrBtnId : int {
    OcrClose = 1,
    OcrCopy = 2,
    OcrSave = 3,
    OcrOpenUrl = 4,
    OcrRecapture = 5,
    OcrLangToggle = 6,
    OcrPsmAuto = 10,
    OcrPsmBlock = 11,
    OcrPsmLine = 12,
    OcrPsmSparse = 13,
    OcrLangOptBase = 100,
};

uint32_t hitTestResizeEdges(float px, float py, float sw, float sh) {
    constexpr float m = 6.f;
    const bool l = px < m;
    const bool r = px >= sw - m;
    const bool t = py < m;
    const bool b = py >= sh - m;
    if (t && l)
        return XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT;
    if (t && r)
        return XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT;
    if (b && l)
        return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT;
    if (b && r)
        return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT;
    if (t)
        return XDG_TOPLEVEL_RESIZE_EDGE_TOP;
    if (b)
        return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    if (l)
        return XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
    if (r)
        return XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
    return XDG_TOPLEVEL_RESIZE_EDGE_NONE;
}

uint32_t cursorForResizeEdges(uint32_t edges) {
    switch (edges) {
    case XDG_TOPLEVEL_RESIZE_EDGE_TOP:
    case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
    case XDG_TOPLEVEL_RESIZE_EDGE_LEFT:
    case XDG_TOPLEVEL_RESIZE_EDGE_RIGHT:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE;
    case XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT:
    case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE;
    case XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT:
    case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE;
    default:
        return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    }
}
} // namespace

struct OcrResultOverlay::Impl {
    WaylandConnection &wayland;
    RenderContext &rc;
    Look look;
    Callbacks cb;

    bool active = false;
    bool keyboardFocused = false;
    bool loading = false;
    bool autoCopied = false;
    bool copiedFlash = false;
    long long copiedFlashUntil = 0;

    wl_output *targetOutput = nullptr;
    PixelImage thumbnail;
    int srcW = 0, srcH = 0;
    string activePsm = "auto";
    string activeLang = "auto";
    vector<string> availableLangs;
    OcrResult result;
    optional<LogicalRect> anchorRegion;

    float scrollY = 0.f;
    float maxScrollY = 0.f;
    float winW = 540.f, winH = 450.f;
    float headerH = 46.f;
    float textBoxX = 0.f, textBoxY = 0.f, textBoxW = 508.f, textBoxH = 220.f;
    int hoveredBtn = 0;
    bool hoveredHeader = false;
    bool langDropOpen = false;
    int langDropFirst = 0;
    float langDropX = 0.f, langDropY = 0.f, langDropW = 0.f, langDropH = 0.f;
    vector<HitBtn> hits;

    unique_ptr<FloatingToplevelSurface> surface;
    unique_ptr<Node> root;
    Image *thumbImg = nullptr;
    bool thumbUploaded = false;

    Impl(WaylandConnection &w, RenderContext &r) : wayland(w), rc(r) {}

    void destroySurface() {
        if (surface) {
            if (rc.makeCurrent(surface->renderTarget())) {
                Renderer &r = surface->renderTarget().renderer();
                if (thumbImg)
                    thumbImg->clear(r);
            }
            surface->setSceneRoot(nullptr);
        }
        thumbImg = nullptr;
        thumbUploaded = false;
        root.reset();
        surface.reset();
        hits.clear();
        keyboardFocused = false;
    }

    // Destroying the xdg_toplevel lets Niri play its native window-close animation immediately.
    void closeDeferred(bool fireCallback) {
        if (!active)
            return;
        active = false;
        keyboardFocused = false;
        hoveredBtn = 0;
        hoveredHeader = false;
        wayland.stopKeyRepeat();
        DeferredCall::callLater([this, fireCallback] {
            destroySurface();
            if (fireCallback && cb.onClose)
                cb.onClose();
        });
    }

    void requestRedraw() {
        if (surface) {
            surface->requestUpdate();
            surface->requestRedraw();
        }
    }

    vector<string> langChoices() const {
        vector<string> choices;
        choices.reserve(availableLangs.size() + 2);
        choices.emplace_back("auto");
        const bool hasChi = ranges::find(availableLangs, "chi_sim") != availableLangs.end();
        const bool hasEng = ranges::find(availableLangs, "eng") != availableLangs.end();
        if (hasChi && hasEng)
            choices.emplace_back("chi_sim+eng");
        for (const auto &l : availableLangs)
            if (ranges::find(choices, l) == choices.end())
                choices.push_back(l);
        return choices;
    }

    void toggleLangDropdown() {
        const auto choices = langChoices();
        if (choices.size() <= 1)
            return;
        if (langDropOpen) {
            langDropOpen = false;
            requestRedraw();
            return;
        }
        auto it = ranges::find(choices, activeLang);
        const int selIdx = (it == choices.end()) ? 0 : int(it - choices.begin());
        const int vis = min(ui_controls::kDropdownMaxVisible, int(choices.size()));
        langDropFirst = clamp(selIdx - vis / 2, 0, max(0, int(choices.size()) - vis));
        langDropOpen = true;
        requestRedraw();
    }

    void selectLanguageIndex(int idx) {
        langDropOpen = false;
        const auto choices = langChoices();
        if (idx < 0 || idx >= int(choices.size())) {
            requestRedraw();
            return;
        }
        if (choices[size_t(idx)] == activeLang) {
            requestRedraw();
            return;
        }
        activeLang = choices[size_t(idx)];
        loading = true;
        scrollY = 0.f;
        requestRedraw();
        if (cb.onRetry)
            cb.onRetry(activePsm, activeLang);
    }

    void triggerCopy() {
        if (loading || !result.ok || result.text.empty())
            return;
        copiedFlash = true;
        copiedFlashUntil = micros() + 1800'000;
        if (cb.onCopyText)
            cb.onCopyText(result.text);
        requestRedraw();
    }

    void handleButton(int id) {
        switch (id) {
        case OcrClose:
            closeDeferred(true);
            break;
        case OcrCopy:
            triggerCopy();
            break;
        case OcrSave:
            if (cb.onSaveImage)
                cb.onSaveImage();
            break;
        case OcrOpenUrl:
            if (!result.detectedUrl.empty() && cb.onOpenUrl)
                cb.onOpenUrl(result.detectedUrl);
            break;
        case OcrRecapture: {
            auto fn = cb.onRecapture;
            closeDeferred(false);
            if (fn)
                DeferredCall::callLater([fn = std::move(fn)] { fn(); });
            break;
        }
        case OcrLangToggle:
            toggleLangDropdown();
            break;
        case OcrPsmAuto:
        case OcrPsmBlock:
        case OcrPsmLine:
        case OcrPsmSparse: {
            langDropOpen = false;
            const char *psm = id == OcrPsmBlock ? "6" : id == OcrPsmLine ? "7" : id == OcrPsmSparse ? "11" : "auto";
            activePsm = psm;
            loading = true;
            scrollY = 0.f;
            requestRedraw();
            if (cb.onRetry)
                cb.onRetry(activePsm, activeLang);
            break;
        }
        default:
            if (id >= OcrLangOptBase)
                selectLanguageIndex(id - OcrLangOptBase);
            break;
        }
    }

    void renderScene() {
        if (!active || !surface)
            return;
        const float sw = static_cast<float>(surface->width());
        const float sh = static_cast<float>(surface->height());
        if (sw <= 0.f || sh <= 0.f)
            return;
        if (!rc.makeCurrent(surface->renderTarget()))
            return;
        Renderer &r = surface->renderTarget().renderer();

        UiPhaseScope layoutPhase(UiPhase::Layout);
        if (thumbImg) {
            thumbImg->clear(r);
            thumbImg = nullptr;
            thumbUploaded = false;
        }
        hits.clear();
        winW = sw;
        winH = sh;
        root = make_unique<Node>();
        place(*root, 0.f, 0.f, sw, sh);

        const bool hasBanner = (!loading && !result.ok && !result.error.empty()) || (!loading && !result.hint.empty());
        headerH = sectionHeaderH;
        const float previewH = thumbnail.empty() ? 0.f : 60.f;
        const float bannerH = hasBanner ? 34.f : 0.f;
        const float retryH = 36.f;
        const float footerH = 46.f;
        const float pad = 16.f;
        textBoxW = max(120.f, sw - pad * 2.f);
        textBoxH = max(84.f, sh - headerH - (previewH > 0 ? previewH + 10.f : 0.f) -
                                 (bannerH > 0 ? bannerH + 8.f : 0.f) - retryH - footerH - pad * 2.f - 14.f);

        auto *card = box(*root, panelSurface(look), 0.f);
        place(*card, 0.f, 0.f, sw, sh);

        // Native-draggable floating window header bar (sharp osu!lazer 48px railInk header).
        auto *hdr = box(*card, look.railInk, 0.f);
        place(*hdr, 0.f, 0.f, sw, headerH);
        auto *grip = glyphIcon(*hdr, "grip-horizontal", 15.f, hoveredHeader ? look.accent : withAlpha(look.muted, 0.72f));
        grip->measure(r);
        grip->setPosition(12.f, round((headerH - grip->height()) * 0.5f));
        auto *hIcon = glyphIcon(*hdr, "text-recognition", 16.f, look.accent);
        hIcon->measure(r);
        hIcon->setPosition(32.f, round((headerH - hIcon->height()) * 0.5f));
        auto *hTitle = label(*hdr, "OCR 悬浮窗", 14.f, look.ink, FontWeight::Bold);
        alignText(r, *hTitle, 55.f, headerH * 0.5f);

        // Engine / status chip in header.
        string chipText = loading ? "正在识别…" : (!result.engineLabel.empty() ? result.engineLabel : "OCR");
        auto *chipLbl = label(*hdr, chipText, 11.f, look.muted, FontWeight::Medium);
        chipLbl->measure(r);
        const float chipW = chipLbl->width() + 16.f;
        const float chipX = sw - 46.f - chipW;
        if (chipX > 155.f) {
            auto *chipBox = box(*hdr, look.controlSurface, 4.f);
            place(*chipBox, round(chipX), round((headerH - 24.f) * 0.5f), round(chipW), 24.f);
            chipLbl->setPosition(round(chipX + 8.f), round((headerH - chipLbl->height()) * 0.5f));
            chipLbl->setZIndex(2);
        } else {
            chipLbl->setVisible(false);
        }

        // Close button (SVG close.svg + actionHoverVeil).
        const Color aVeil = actionHoverVeil(look);
        const bool closeHov = hoveredBtn == OcrClose;
        auto *closeBtn = box(*hdr, closeHov ? aVeil : transparent, 4.f);
        place(*closeBtn, sw - 40.f, 8.f, 32.f, 32.f);
        svg(*closeBtn, r, "close.svg", 14.f, closeHov ? look.ink : look.muted)->setPosition(9.f, 9.f);
        hits.push_back({sw - 40.f, 8.f, 32.f, 32.f, OcrClose});

        float y = headerH + pad;

        // Preview strip.
        if (!thumbnail.empty()) {
            auto *strip = box(*card, look.face, cardRadius);
            place(*strip, pad, y, textBoxW, previewH);
            thumbImg = child<Image>(*strip);
            thumbImg->setFit(ImageFit::Contain);
            thumbImg->setRadius(4.f);
            place(*thumbImg, 8.f, 6.f, 84.f, 48.f);
            thumbImg->setSourceRaw(r, thumbnail.rgba.data(), thumbnail.rgba.size(), thumbnail.width, thumbnail.height,
                                   thumbnail.width * 4, PixmapFormat::RGBA, false);
            thumbUploaded = true;

            char meta[96];
            if (loading)
                snprintf(meta, sizeof(meta), "区域 %d × %d  ·  正在分析图像…", srcW, srcH);
            else if (result.ok)
                snprintf(meta, sizeof(meta), "区域 %d × %d  ·  耗时 %d ms  ·  PSM %s", srcW, srcH, result.elapsedMs,
                         result.usedPsm.empty() ? activePsm.c_str() : result.usedPsm.c_str());
            else
                snprintf(meta, sizeof(meta), "区域 %d × %d  ·  识别未完成", srcW, srcH);
            auto *m1 = label(*strip, meta, 12.f, look.ink, FontWeight::SemiBold);
            m1->setFontFamily("monospace");
            m1->setMaxWidth(max(80.f, textBoxW - 112.f));
            alignText(r, *m1, 104.f, 21.f);

            const bool showCopied = !loading && result.ok && !result.text.empty() && (autoCopied || copiedFlash);
            const char *subTxt =
                loading ? "正在预处理并调用引擎，请稍候"
                : !result.ok ? "请检查引擎配置或切换识别模式"
                : result.text.empty() ? "未在当前选区中检测到文字，可尝试切换 PSM 模式重试"
                : (showCopied ? "已复制到剪贴板 · 独立悬浮窗可拖动与缩放" : "拖动标题栏移动 · 边缘缩放 · Ctrl+C 复制");
            const Color subCol = showCopied ? look.success : look.muted;
            auto *m2 = label(*strip, subTxt, 11.f, subCol);
            m2->setMaxWidth(max(80.f, textBoxW - 112.f));
            alignText(r, *m2, 104.f, 41.f);
            y += previewH + 10.f;
        }

        // Optional hint or error banner (shared StatusBanner).
        if (hasBanner) {
            const bool isErr = !result.ok;
            auto ban = ui_controls::buildStatusBanner(
                *card, r, pad, y, textBoxW,
                isErr ? ui_controls::BannerTone::Error : ui_controls::BannerTone::Warning,
                isErr ? result.error : result.hint, {}, look);
            y += ban.height + 8.f;
        }

        // Scrollable recognized text well (borderless inputWellSurface + Lazer pill scrollbar).
        textBoxX = pad;
        textBoxY = y;
        auto *well = box(*card, inputWellSurface(look), choiceRadius);
        well->setClipChildren(true);
        place(*well, pad, y, textBoxW, textBoxH);

        const string displayText = loading ? "正在识别选中区域中的文字…"
                                 : !result.ok ? (result.error.empty() ? "识别失败" : result.error)
                                 : result.text.empty() ? "（未检测到可识别文本）"
                                                       : result.text;
        const Color txtCol = (loading || !result.ok || result.text.empty()) ? look.muted : look.ink;
        auto *bodyLbl = child<Label>(*well);
        bodyLbl->setFontSize(13.f);
        bodyLbl->setColor(txtCol);
        bodyLbl->setMaxLines(0);
        bodyLbl->setMaxWidth(max(80.f, textBoxW - 28.f));
        bodyLbl->setText(displayText);
        bodyLbl->measure(r);
        const float contentH = bodyLbl->height() + 24.f;
        maxScrollY = max(0.f, contentH - textBoxH);
        scrollY = clamp(scrollY, 0.f, maxScrollY);
        bodyLbl->setPosition(12.f, round(12.f - scrollY));
        mountScrollbar(*well, textBoxW, textBoxH, contentH, scrollY, maxScrollY, look, false);

        y += textBoxH + 10.f;

        // Quick retry row (generalized N-way SegmentedBar for PSM + canonical language dropdown trigger).
        const float retryRowY = y;
        auto *retryLbl = label(*card, "版面", 11.f, look.muted);
        alignText(r, *retryLbl, pad, y + 15.f);
        static constexpr array<pair<const char *, const char *>, 4> kPsmOpts = {{
            {"auto", "自动"},
            {"6", "段落"},
            {"7", "单行"},
            {"11", "稀疏"},
        }};
        static constexpr array<int, 4> kPsmIds = {OcrPsmAuto, OcrPsmBlock, OcrPsmLine, OcrPsmSparse};
        int activePsmIdx = 0;
        for (int i = 0; i < 4; ++i)
            if (activePsm == kPsmOpts[size_t(i)].first)
                activePsmIdx = i;

        const float segX = pad + 34.f;
        const float segW = min(216.f, max(148.f, textBoxW - 178.f));
        auto psmSeg = ui_controls::buildSegmentedBar(*card, r, segX, round(y + 1.f), segW, kPsmOpts,
                                                     float(activePsmIdx), look, !loading, true, false, false,
                                                     "monospace", 28.f);
        for (size_t i = 0; i < psmSeg.items.size(); ++i) {
            const auto &it = psmSeg.items[i];
            if (hoveredBtn == kPsmIds[i] && !it.selected) {
                auto *hv = box(*card, it.hoverColor, it.radius);
                place(*hv, it.x, it.y, it.w, it.h);
            }
            hits.push_back({it.x, it.y, it.w, it.h, kPsmIds[i]});
        }

        // Canonical language dropdown trigger (never hidden on narrow windows).
        const auto langs = langChoices();
        const string langTxt = "语言 · " + (activeLang.empty() ? string("auto") : activeLang);
        const float lx = segX + segW + 8.f;
        const float lw = max(92.f, sw - pad - lx);
        const bool langHov = hoveredBtn == OcrLangToggle || langDropOpen;
        const Color actBase = actionSurface(look);
        const Color actHov = compositeVeil(actBase, aVeil);
        auto *langBtn = box(*card, langHov ? actHov : actBase, choiceRadius);
        place(*langBtn, round(lx), round(y + 1.f), round(lw), 28.f);
        if (langDropOpen)
            langBtn->setBorder(look.accent, 1.5f);
        auto *langLbl = label(*langBtn, langTxt, 11.f, look.ink, FontWeight::SemiBold);
        langLbl->setMaxWidth(max(24.f, lw - 28.f));
        alignText(r, *langLbl, 10.f, 14.f);
        svg(*langBtn, r, langDropOpen ? "chevron-up.svg" : "chevron-down.svg", 12.f,
            langDropOpen ? look.accent : look.inactive)
            ->setPosition(round(lw - 18.f), 8.f);
        hits.push_back({lx, y + 1.f, lw, 28.f, OcrLangToggle});

        y += retryH + 6.f;

        // Footer actions (reusing canonical ui_controls::buildActionButton + native SVGs).
        float fx = pad;
        auto addFooterBtn = [&](int id, const char *iconRel, const char *text, bool primary, bool disabled, float w) {
            if (fx + w > sw - pad + 2.f)
                return;
            auto built = ui_controls::buildActionButton(*card, r, round(fx), round(y), round(w), text, iconRel, look,
                                                        primary, !disabled, false, false, false, true);
            if (!disabled && hoveredBtn == id && built.row) {
                auto *hv = box(*built.row, built.hoverColor, built.radius);
                place(*hv, 0.f, 0.f, round(w), built.height);
                hv->setZIndex(4);
            }
            if (!disabled)
                hits.push_back({fx, y, w, built.height, id});
            fx += w + 8.f;
        };

        const bool canCopy = !loading && result.ok && !result.text.empty();
        addFooterBtn(OcrCopy, "icons/clipboard.svg", copiedFlash ? "已复制" : "复制文字", true, !canCopy, 104.f);
        addFooterBtn(OcrSave, "icons/folder.svg", "保存截图", false, false, 98.f);
        if (!loading && result.ok && !result.detectedUrl.empty())
            addFooterBtn(OcrOpenUrl, "icons/globe.svg", "打开链接", false, false, 98.f);
        addFooterBtn(OcrRecapture, "icons/screenshot.svg", "重新选区", false, false, 98.f);

        // Open canonical language dropdown menu anchored above retry row so it stays inside window bounds.
        langDropW = langDropH = 0.f;
        if (langDropOpen && langs.size() > 1) {
            vector<ui_controls::DropdownOption> dOpts;
            dOpts.reserve(langs.size());
            int selIdx = 0;
            for (size_t i = 0; i < langs.size(); ++i) {
                dOpts.push_back({langs[i], {}});
                if (langs[i] == activeLang)
                    selIdx = int(i);
            }
            const float mw = clamp(max(lw, 176.f), 148.f, textBoxW);
            const float mh = ui_controls::dropdownFullHeight(int(dOpts.size()));
            const float mx = clamp(sw - pad - mw, pad, max(pad, sw - pad - mw));
            const float my = max(headerH + 8.f, retryRowY - mh - 4.f);
            langDropX = mx;
            langDropY = my;
            langDropW = mw;
            langDropH = mh;
            auto built = ui_controls::buildDropdownMenu(*card, r, round(mx), round(my), round(mw), dOpts, selIdx,
                                                        langDropFirst, 1.f, look, true, "monospace", 25);
            if (built.menu) {
                // Prepend dropdown option hits so they take priority over underlying controls.
                vector<HitBtn> dropHits;
                dropHits.reserve(built.items.size());
                for (const auto &it : built.items) {
                    const int optId = OcrLangOptBase + it.index;
                    if (hoveredBtn == optId) {
                        auto *hv = box(*built.menu, it.hoverColor, choiceRadius);
                        place(*hv, it.x, it.y, it.w, it.h);
                        hv->setZIndex(4);
                    }
                    dropHits.push_back({mx + it.x, my + it.y, it.w, it.h, optId});
                }
                hits.insert(hits.begin(), dropHits.begin(), dropHits.end());
            }
        }

        surface->setSceneRoot(root.get());
    }

    bool inHeaderDragArea(float px, float py) const {
        return px >= 6.f && px < winW - 44.f && py >= 6.f && py < headerH;
    }

    bool handlePointer(const PointerEvent &e) {
        if (!active || !surface || e.surface != surface->wlSurface())
            return false;
        const float px = static_cast<float>(e.sx);
        const float py = static_cast<float>(e.sy);

        if (e.type == PointerEvent::Type::Leave) {
            if (hoveredBtn != 0 || hoveredHeader) {
                hoveredBtn = 0;
                hoveredHeader = false;
                requestRedraw();
            }
            return true;
        }
        if (e.type == PointerEvent::Type::Axis) {
            if (langDropOpen && langDropW > 0.f && px >= langDropX && px < langDropX + langDropW && py >= langDropY &&
                py < langDropY + langDropH) {
                const int total = int(langChoices().size());
                if (total > ui_controls::kDropdownMaxVisible) {
                    const float delta = e.axisDiscrete != 0 ? float(e.axisDiscrete) : float(e.axisValue);
                    langDropFirst = clamp(langDropFirst + (delta < 0.f ? -1 : 1), 0,
                                          max(0, total - ui_controls::kDropdownMaxVisible));
                    requestRedraw();
                }
                return true;
            }
            if (maxScrollY > 0.f && px >= textBoxX && px < textBoxX + textBoxW && py >= textBoxY &&
                py < textBoxY + textBoxH) {
                const float delta = e.axisDiscrete != 0 ? float(e.axisDiscrete) * 32.f : float(e.axisValue) * 2.5f;
                scrollY = clamp(scrollY + delta, 0.f, maxScrollY);
                requestRedraw();
            }
            return true;
        }
        if (e.type == PointerEvent::Type::Motion || e.type == PointerEvent::Type::Enter) {
            int hov = 0;
            for (const auto &hb : hits) {
                if (hb.contains(px, py)) {
                    hov = hb.id;
                    break;
                }
            }
            const uint32_t edges = hov == 0 ? hitTestResizeEdges(px, py, winW, winH) : XDG_TOPLEVEL_RESIZE_EDGE_NONE;
            const bool hdrHov = hov == 0 && edges == XDG_TOPLEVEL_RESIZE_EDGE_NONE && inHeaderDragArea(px, py);
            const uint32_t cursor = hov != 0 ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER
                                  : edges != XDG_TOPLEVEL_RESIZE_EDGE_NONE ? cursorForResizeEdges(edges)
                                  : hdrHov ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB
                                           : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
            wayland.setCursorShape(0, cursor);
            if (hov != hoveredBtn || hdrHov != hoveredHeader) {
                hoveredBtn = hov;
                hoveredHeader = hdrHov;
                requestRedraw();
            }
            return true;
        }
        if (e.type == PointerEvent::Type::Button && e.button == BTN_LEFT && e.pressed) {
            for (const auto &hb : hits) {
                if (hb.contains(px, py)) {
                    handleButton(hb.id);
                    return true;
                }
            }
            if (langDropOpen) {
                langDropOpen = false;
                requestRedraw();
                return true;
            }
            const uint32_t serial = e.serial != 0 ? e.serial : wayland.lastInputSerial();
            const uint32_t edges = hitTestResizeEdges(px, py, winW, winH);
            if (edges != XDG_TOPLEVEL_RESIZE_EDGE_NONE) {
                surface->beginResize(serial, edges);
                return true;
            }
            if (inHeaderDragArea(px, py)) {
                surface->beginMove(serial);
                return true;
            }
            return true;
        }
        return true;
    }

    void handleKeyboardFocus(wl_surface *s, bool entered) {
        if (!surface || s != surface->wlSurface())
            return;
        if (keyboardFocused != entered) {
            keyboardFocused = entered;
            if (!entered)
                wayland.stopKeyRepeat();
            if (active)
                requestRedraw();
        }
    }

    bool handleKeyboard(const KeyboardEvent &e) {
        if (!active || !keyboardFocused)
            return false;
        if (!e.pressed)
            return true;
        const bool ctrl = (e.modifiers & KeyMod::Ctrl) != 0;
        if (!e.repeat && e.sym == XKB_KEY_Escape) {
            if (langDropOpen) {
                langDropOpen = false;
                requestRedraw();
                return true;
            }
            closeDeferred(true);
            return true;
        }
        if (!e.repeat && ((ctrl && (e.sym == XKB_KEY_c || e.sym == XKB_KEY_C)) || e.sym == XKB_KEY_Return ||
                          e.sym == XKB_KEY_KP_Enter)) {
            triggerCopy();
            return true;
        }
        if (e.sym == XKB_KEY_Down) {
            scrollY = clamp(scrollY + 28.f, 0.f, maxScrollY);
            requestRedraw();
            return true;
        }
        if (e.sym == XKB_KEY_Up) {
            scrollY = clamp(scrollY - 28.f, 0.f, maxScrollY);
            requestRedraw();
            return true;
        }
        if (e.sym == XKB_KEY_Page_Down) {
            scrollY = clamp(scrollY + textBoxH * 0.8f, 0.f, maxScrollY);
            requestRedraw();
            return true;
        }
        if (e.sym == XKB_KEY_Page_Up) {
            scrollY = clamp(scrollY - textBoxH * 0.8f, 0.f, maxScrollY);
            requestRedraw();
            return true;
        }
        return true;
    }

    void tick() {
        if (!active)
            return;
        if (copiedFlash && micros() >= copiedFlashUntil) {
            copiedFlash = false;
            requestRedraw();
        }
    }

    int timeoutMs() const {
        if (!active)
            return -1;
        if (copiedFlash) {
            const long long remain = copiedFlashUntil - micros();
            return remain <= 0 ? 0 : static_cast<int>((remain + 999) / 1000);
        }
        return -1;
    }
};

OcrResultOverlay::OcrResultOverlay(WaylandConnection &wayland, RenderContext &renderContext)
    : d(make_unique<Impl>(wayland, renderContext)) {}

OcrResultOverlay::~OcrResultOverlay() { close(); }

void OcrResultOverlay::setLook(const Look &look) {
    d->look = look;
    if (d->active)
        d->requestRedraw();
}

void OcrResultOverlay::setCallbacks(Callbacks callbacks) { d->cb = std::move(callbacks); }

void OcrResultOverlay::openLoading(wl_output *targetOutput, PixelImage thumbnail, int srcW, int srcH,
                                   const string &activePsm, const string &activeLang, vector<string> availableLangs,
                                   optional<LogicalRect> anchorRegion) {
    wl_output *resolved = targetOutput;
    if (!resolved && !d->wayland.outputs().empty())
        resolved = d->wayland.outputs().front().output;
    if (!resolved)
        return;

    const bool reuseSurface = d->active && d->surface;
    if (!reuseSurface) {
        d->destroySurface();
        d->targetOutput = resolved;
    }

    d->active = true;
    d->loading = true;
    d->autoCopied = false;
    d->copiedFlash = false;
    d->thumbnail = std::move(thumbnail);
    d->srcW = srcW;
    d->srcH = srcH;
    d->activePsm = activePsm.empty() ? "auto" : activePsm;
    d->activeLang = activeLang.empty() ? "auto" : activeLang;
    d->availableLangs = std::move(availableLangs);
    d->anchorRegion = anchorRegion;
    d->result = {};
    d->scrollY = 0.f;
    d->hoveredBtn = 0;
    d->hoveredHeader = false;

    if (!reuseSurface) {
        d->surface = make_unique<FloatingToplevelSurface>(
            d->wayland, d->rc, d->targetOutput, "afloat-ocr", "OCR 悬浮窗", 540, 450, 380, 320,
            [this](uint32_t, uint32_t) { d->requestRedraw(); }, [this]() { d->closeDeferred(true); });
        d->surface->setPrepareFrameCallback([this](bool, bool) { d->renderScene(); });
        if (!d->surface->initialize()) {
            d->active = false;
            d->surface.reset();
            return;
        }
    }
    d->requestRedraw();
}

void OcrResultOverlay::applyResult(const OcrResult &result, bool autoCopied) {
    if (!d->active)
        return;
    d->loading = false;
    d->result = result;
    d->autoCopied = autoCopied;
    d->scrollY = 0.f;
    d->requestRedraw();
}

void OcrResultOverlay::close() {
    d->wayland.stopKeyRepeat();
    d->active = false;
    d->destroySurface();
}

bool OcrResultOverlay::isActive() const noexcept { return d->active; }

bool OcrResultOverlay::onPointerEvent(const PointerEvent &event) { return d->handlePointer(event); }

bool OcrResultOverlay::onKeyboardEvent(const KeyboardEvent &event) { return d->handleKeyboard(event); }

void OcrResultOverlay::onKeyboardFocus(wl_surface *surface, bool entered) { d->handleKeyboardFocus(surface, entered); }

void OcrResultOverlay::onOutputRemoved(wl_output *output) {
    if (d->targetOutput == output)
        d->targetOutput = nullptr;
}

void OcrResultOverlay::tick() { d->tick(); }

int OcrResultOverlay::timeoutMs() const { return d->timeoutMs(); }

} // namespace capture
