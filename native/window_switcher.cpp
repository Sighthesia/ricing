#include "window_switcher.h"

#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "panel.h"
#include "render/core/image_resize.h"
#include "render/core/texture_manager.h"
#include "render/render_context.h"
#include "render/scene/node.h"
#include "render/scene/rect_node.h"
#include "screencopy.h"
#include "style.h"
#include "toplevel_capture.h"
#include "ui/controls/box.h"
#include "ui/controls/image.h"
#include "ui/controls/label.h"
#include "wayland/surface.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <linux/input-event-codes.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace std;
using namespace lazer;

namespace {

class ShortcutState {
  public:
    static constexpr uint32_t kModifierMask = KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super;

    void reset() noexcept {
        shortcutModifiers_ = 0;
        pendingReleaseModifiers_ = 0;
        currentModifiers_ = 0;
        releaseCheckPending_ = false;
        focusCheckPending_ = false;
    }

    void capture(uint32_t modifiers) noexcept {
        if (shortcutModifiers_ == 0)
            shortcutModifiers_ = modifiers & kModifierMask;
    }

    uint32_t modifiers() const noexcept { return shortcutModifiers_; }
    uint32_t currentModifiers() const noexcept { return currentModifiers_; }

    void expectHeldModifier() noexcept { focusCheckPending_ = true; }
    bool hasPendingFocusCheck() const noexcept { return focusCheckPending_; }

    [[nodiscard]] bool noteRelease(uint32_t releasedModifier, uint32_t currentModifiers) noexcept {
        capture(currentModifiers);
        capture(releasedModifier);
        const uint32_t matchingRelease = releasedModifier & shortcutModifiers_;
        if (matchingRelease == 0)
            return false;
        pendingReleaseModifiers_ |= matchingRelease;
        updateModifiers(currentModifiers);
        return true;
    }

    void updateModifiers(uint32_t modifiers) noexcept { currentModifiers_ = modifiers & kModifierMask; }

    bool hasPendingRelease() const noexcept { return pendingReleaseModifiers_ != 0; }

    [[nodiscard]] bool beginReleaseCheck() noexcept {
        if (releaseCheckPending_ || (!hasPendingRelease() && !focusCheckPending_))
            return false;
        releaseCheckPending_ = true;
        return true;
    }

    [[nodiscard]] bool completeReleaseCheck(uint32_t modifiers) noexcept {
        if (!releaseCheckPending_)
            return false;
        releaseCheckPending_ = false;
        updateModifiers(modifiers);
        if (focusCheckPending_) {
            focusCheckPending_ = false;
            if (currentModifiers_ == 0)
                return true;
            capture(currentModifiers_);
        }
        return (pendingReleaseModifiers_ & ~currentModifiers_) != 0;
    }

  private:
    uint32_t shortcutModifiers_ = 0;
    uint32_t pendingReleaseModifiers_ = 0;
    uint32_t currentModifiers_ = 0;
    bool releaseCheckPending_ = false;
    bool focusCheckPending_ = false;
};

string lowerAscii(string_view s) {
    string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out.push_back(char(std::tolower(c)));
    return out;
}

string initialGlyph(string_view appId, string_view title) {
    string_view src = !appId.empty() ? appId : title;
    for (unsigned char c : src) {
        if (std::isalnum(c))
            return string(1, char(std::toupper(c)));
    }
    return "W";
}

const char *scopeDisplayLabel(WindowSwitcher::Scope scope) noexcept {
    switch (scope) {
    case WindowSwitcher::Scope::All: return "窗口切换";
    case WindowSwitcher::Scope::Workspace: return "当前工作区";
    case WindowSwitcher::Scope::Output: return "当前显示器";
    case WindowSwitcher::Scope::App: return "同应用窗口";
    }
    return "窗口切换";
}

struct Entry {
    uint64_t id = 0;
    uint64_t workspaceId = 0;
    int workspaceIndex = 0;
    string workspaceName;
    string outputName;
    string title;
    string appId;
    string iconPath;
    string subTag;
    bool focused = false;
    bool floating = false;
    bool crossOutput = false;
    ext_foreign_toplevel_handle_v1 *captureHandle = nullptr;
};

struct CardView {
    Node *root = nullptr;
    Box *face = nullptr;
    Box *hoverVeil = nullptr;
    Box *thumbWell = nullptr;
    Image *thumbImg = nullptr;
    Box *badgeBg = nullptr;
    Box *fallbackBadge = nullptr;
    Label *fallbackText = nullptr;
    Image *iconImg = nullptr;
    Box *focusedDot = nullptr;
    Label *titleLabel = nullptr;
    Label *subLabel = nullptr;
    Tween hoverTween;
    Tween thumbFade;
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
    uint64_t boundId = 0;
    uint64_t uploadedThumbRev = 0;
};

struct CachedThumb {
    CapturedThumbnail image;
    uint64_t rev = 0;
};

constexpr float kPadX = 12.f;
constexpr float kPadY = 12.f;
constexpr float kHeaderH = 34.f;
constexpr float kFooterH = 40.f;
constexpr float kAccentBarH = 2.f;
constexpr float kOpenDurationMs = 120.f;
constexpr float kSelSlideMs = 140.f;
constexpr float kThumbFadeMs = 160.f;

} // namespace

struct WindowSwitcher::Impl {
    class OverlaySurface final : public Surface {
      public:
        OverlaySurface(Impl &owner, WaylandConnection &wayland, RenderContext &context, wl_output *target)
            : Surface(wayland), owner_(owner), output_(target) {
            setDebugName("afloat-window-switcher");
            setRenderContext(&context);
            setSceneRoot(&root_);
            setHoldFirstFrameForPendingContent(false);
            setPrepareFrameCallback([this](bool, bool) { owner_.prepareFrame(); });
            setConfigureCallback([this](uint32_t w, uint32_t h) {
                trace("switcher_configure", "width=%u height=%u scale=%.3f", w, h, effectiveBufferScale());
                owner_.onSurfaceConfigured(w, h);
            });
            setScaleChangedCallback([this](float) { owner_.markLayoutDirty(); });
        }

        ~OverlaySurface() override {
            setSceneRoot(nullptr);
            if (m_surface)
                m_connection.unregisterSurface(m_surface);
            if (role_)
                zwlr_layer_surface_v1_destroy(role_);
            role_ = nullptr;
        }

        bool initialize() override {
            if (!createWlSurface())
                return false;
            auto *shell = m_connection.extension<LayerShell>().shell;
            if (!shell)
                return false;
            role_ = zwlr_layer_shell_v1_get_layer_surface(shell, m_surface, output_, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
                                                          "afloat-window-switcher");
            if (!role_)
                return false;
            static const zwlr_layer_surface_v1_listener listener{
                [](void *data, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
                    zwlr_layer_surface_v1_ack_configure(s, serial);
                    static_cast<OverlaySurface *>(data)->onConfigure(w, h);
                },
                [](void *data, zwlr_layer_surface_v1 *) {
                    static_cast<OverlaySurface *>(data)->owner_.closeFromCompositor();
                }};
            zwlr_layer_surface_v1_add_listener(role_, &listener, this);
            zwlr_layer_surface_v1_set_size(role_, 0, 0);
            zwlr_layer_surface_v1_set_anchor(role_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                                        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                                        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
            zwlr_layer_surface_v1_set_exclusive_zone(role_, -1);
            zwlr_layer_surface_v1_set_keyboard_interactivity(role_,
                                                             ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
            wl_surface_set_input_region(m_surface, nullptr);
            setRunning(true);
            wl_surface_commit(m_surface);
            return true;
        }

        void onFrameCallbackDone() override {
            if (owner_.animating)
                requestUpdate();
        }

        wl_output *targetOutput() const noexcept { return output_; }
        Node &root() noexcept { return root_; }

      private:
        Impl &owner_;
        wl_output *output_ = nullptr;
        zwlr_layer_surface_v1 *role_ = nullptr;
        Node root_;
    };

    WaylandConnection &wayland;
    RenderContext &renderContext;
    Niri &niri;
    const AppIndex &index;
    lazer::Look look;
    Config config;

    ForeignToplevelExtension &toplevelExt;
    ToplevelThumbnailCapturer capturer;
    capture::MultiOutputCapture screenCapture;
    int topInset = 0;

    unique_ptr<OverlaySurface> surface;
    wl_output *output = nullptr;
    Scope scope = Scope::All;
    bool open = false;
    bool shortcutSession = false;
    bool hasKeyboardFocus = false;
    bool animating = false;
    bool sceneDirty = true;
    bool layoutDirty = true;

    uint64_t anchorWorkspaceId = 0;
    uint64_t anchorFocusedId = 0;
    string anchorOutputName;
    string anchorAppId;

    vector<Entry> items;
    int selectedIndex = 0;
    int hoveredIndex = -1;
    int cols = 1;
    int rows = 1;

    float surfaceW = 0.f, surfaceH = 0.f;
    float panelX = 0.f, panelY = 0.f, panelW = 0.f, panelH = 0.f;
    float viewportW = 0.f, viewportH = 0.f, contentW = 0.f, contentH = 0.f;
    LazerScroll scrollV;
    LazerScroll scrollH;

    Tween openTween;
    Tween selX, selY, selW, selH;
    bool selInitialized = false;

    // Thumbnail state (cleared immediately on close).
    unordered_map<uint64_t, CachedThumb> thumbnails;
    unordered_set<uint64_t> attemptedCapture;
    deque<uint64_t> captureQueue;
    uint64_t thumbRevCounter = 0;
    int captureMaxW = 320;
    int captureMaxH = 200;

    // Scene nodes owned by surface->root().
    Box *backdrop = nullptr;
    Node *panelNode = nullptr;
    RectNode *panelShadow = nullptr;
    Box *panelBg = nullptr;
    Box *panelAccentTop = nullptr;
    Box *panelBorderTop = nullptr;
    Box *panelBorderBottom = nullptr;
    Box *panelBorderLeft = nullptr;
    Box *panelBorderRight = nullptr;
    Box *headerBg = nullptr;
    Label *headerTitle = nullptr;
    Label *headerCount = nullptr;
    Label *headerHint = nullptr;
    Box *footerBg = nullptr;
    Label *footerTitle = nullptr;
    Label *footerSub = nullptr;
    Node *gridClip = nullptr;
    Node *gridContent = nullptr;
    RectNode *selGlow = nullptr;
    Box *selHighlight = nullptr;
    Box *selAccentBar = nullptr;
    Box *scrollThumb = nullptr;
    vector<CardView> cards;

    unordered_map<string, string> iconCache;

    ShortcutState shortcutState;
    wl_callback *releaseSync = nullptr;
    uint64_t sessionGeneration = 0;

    Impl(WaylandConnection &w, RenderContext &rc, Niri &n, const AppIndex &idx)
        : wayland(w), renderContext(rc), niri(n), index(idx),
          toplevelExt(w.extension<ForeignToplevelExtension>()), capturer(w), screenCapture(w) {}

    ~Impl() { close(); }

    bool thumbnailsEnabled() const noexcept {
        return config.showThumbnails && config.style != Style::Icons &&
               (capturer.available() || screenCapture.available());
    }

    float scaleFactor() const noexcept { return clamp(float(config.cardScale) / 100.f, 0.8f, 1.3f); }

    void clearScenePointers() {
        backdrop = nullptr;
        panelNode = nullptr;
        panelShadow = nullptr;
        panelBg = nullptr;
        panelAccentTop = nullptr;
        panelBorderTop = nullptr;
        panelBorderBottom = nullptr;
        panelBorderLeft = nullptr;
        panelBorderRight = nullptr;
        headerBg = nullptr;
        headerTitle = nullptr;
        headerCount = nullptr;
        headerHint = nullptr;
        footerBg = nullptr;
        footerTitle = nullptr;
        footerSub = nullptr;
        gridClip = nullptr;
        gridContent = nullptr;
        selGlow = nullptr;
        selHighlight = nullptr;
        selAccentBar = nullptr;
        scrollThumb = nullptr;
        cards.clear();
    }

    string resolveIcon(const string &appId) {
        if (appId.empty())
            return {};
        if (auto it = iconCache.find(appId); it != iconCache.end())
            return it->second;

        const string low = lowerAscii(appId);
        vector<string> candidates;
        auto pushCand = [&](const string &c) {
            if (!c.empty() && ranges::find(candidates, c) == candidates.end())
                candidates.push_back(c);
        };
        if (low != appId)
            pushCand(low);
        if (low == "jlceda-pro" || low == "lceda-pro") {
            pushCand("lceda-pro");
            pushCand("jlceda-pro");
            pushCand("easyeda");
            pushCand("easyeda-pro");
        } else if (low == "linuxqq" || low == "qq") {
            pushCand("qq");
            pushCand("linuxqq");
        }
        pushCand(appId);

        for (const auto &cand : candidates) {
            const string folded = fold(cand);
            for (const auto &a : index.apps) {
                if (a.icon.empty())
                    continue;
                string stripped = a.id.ends_with(".desktop") ? a.id.substr(0, a.id.size() - 8) : a.id;
                if (fold(stripped) == folded || fold(a.id) == folded) {
                    iconCache[appId] = a.icon;
                    return a.icon;
                }
            }
            for (const auto &a : index.apps) {
                if (a.icon.empty() || a.wmClass.empty())
                    continue;
                if (fold(a.wmClass) == folded) {
                    iconCache[appId] = a.icon;
                    return a.icon;
                }
            }
        }
        for (const auto &cand : candidates) {
            string path = index.iconPath(cand);
            if (!path.empty()) {
                iconCache[appId] = path;
                return path;
            }
        }
        iconCache[appId] = {};
        return {};
    }

    string outputNameForWl(wl_output *out) const {
        if (!out)
            return {};
        if (const auto *wo = wayland.findOutputByWl(out))
            return wo->connectorName;
        return {};
    }

    void resolveAnchors(wl_output *targetOut) {
        anchorWorkspaceId = 0;
        anchorFocusedId = 0;
        anchorOutputName = outputNameForWl(targetOut);
        anchorAppId.clear();

        const Niri::Window *focusedWin = nullptr;
        uint64_t bestRecency = 0;
        for (const auto &w : niri.windows) {
            if (w.focused) {
                focusedWin = &w;
                break;
            }
            const uint64_t rec = niri.windowRecency(w.id);
            if (!focusedWin || rec > bestRecency) {
                focusedWin = &w;
                bestRecency = rec;
            }
        }
        if (focusedWin) {
            anchorWorkspaceId = focusedWin->workspace;
            anchorFocusedId = focusedWin->id;
            anchorAppId = focusedWin->appId;
        }
        if (anchorWorkspaceId != 0) {
            for (const auto &ws : niri.workspaces) {
                if (ws.id == anchorWorkspaceId) {
                    if (!ws.output.empty())
                        anchorOutputName = ws.output;
                    break;
                }
            }
        } else {
            for (const auto &ws : niri.workspaces) {
                if (ws.focused || ws.active) {
                    anchorWorkspaceId = ws.id;
                    if (!ws.output.empty())
                        anchorOutputName = ws.output;
                    if (ws.focused)
                        break;
                }
            }
        }
    }

    vector<Entry> collectEntries(Scope activeScope) {
        unordered_map<uint64_t, const Niri::Workspace *> wsById;
        vector<string> distinctOutputs;
        for (const auto &ws : niri.workspaces) {
            wsById[ws.id] = &ws;
            if (!ws.output.empty() && ranges::find(distinctOutputs, ws.output) == distinctOutputs.end())
                distinctOutputs.push_back(ws.output);
        }
        const bool multiOutput = distinctOutputs.size() > 1;
        const string foldedAnchorApp = fold(anchorAppId);

        vector<const Niri::Window *> filtered;
        filtered.reserve(niri.windows.size());
        for (const auto &w : niri.windows) {
            const Niri::Workspace *ws = nullptr;
            if (auto it = wsById.find(w.workspace); it != wsById.end())
                ws = it->second;
            const string winOutput = ws ? ws->output : string{};

            bool keep = true;
            switch (activeScope) {
            case Scope::All:
                keep = true;
                break;
            case Scope::Workspace:
                keep = anchorWorkspaceId == 0 || w.workspace == anchorWorkspaceId;
                break;
            case Scope::Output:
                keep = anchorOutputName.empty() || winOutput == anchorOutputName;
                break;
            case Scope::App:
                if (!foldedAnchorApp.empty())
                    keep = fold(w.appId) == foldedAnchorApp;
                else
                    keep = w.focused;
                break;
            }
            if (keep)
                filtered.push_back(&w);
        }

        ranges::sort(filtered, [&](const Niri::Window *a, const Niri::Window *b) {
            if (a->focused != b->focused)
                return a->focused > b->focused;
            const uint64_t ra = niri.windowRecency(a->id);
            const uint64_t rb = niri.windowRecency(b->id);
            if (ra != rb)
                return ra > rb;
            const uint64_t wra = niri.workspaceRecency(a->workspace);
            const uint64_t wrb = niri.workspaceRecency(b->workspace);
            if (wra != wrb)
                return wra > wrb;
            return a->id < b->id;
        });

        unordered_set<ext_foreign_toplevel_handle_v1 *> usedHandles;
        vector<Entry> out;
        out.reserve(filtered.size());
        for (const Niri::Window *w : filtered) {
            Entry e;
            e.id = w->id;
            e.workspaceId = w->workspace;
            if (auto it = wsById.find(w->workspace); it != wsById.end()) {
                e.workspaceIndex = it->second->index;
                e.workspaceName = it->second->name;
                e.outputName = it->second->output;
            }
            e.title = !w->title.empty() ? w->title : (!w->appId.empty() ? w->appId : "Window");
            e.appId = w->appId;
            e.iconPath = resolveIcon(w->appId);
            e.focused = w->focused || (anchorFocusedId != 0 && w->id == anchorFocusedId);
            e.floating = w->floating;
            e.crossOutput = multiOutput && !e.outputName.empty() && !anchorOutputName.empty() &&
                            e.outputName != anchorOutputName;

            if (!e.workspaceName.empty())
                e.subTag = e.workspaceName;
            else if (e.workspaceIndex > 0)
                e.subTag = "W" + to_string(e.workspaceIndex);
            else
                e.subTag = "W?";
            if (e.crossOutput)
                e.subTag += " · " + e.outputName;
            if (e.floating)
                e.subTag += " · 浮动";

            if (toplevelExt.hasCaptureSupport()) {
                if (auto *h = toplevelExt.findHandle(w->appId, w->title, usedHandles)) {
                    e.captureHandle = h;
                    usedHandles.insert(h);
                }
            }
            out.push_back(std::move(e));
        }
        return out;
    }

    void resetThumbnails(bool clearCache = true) {
        capturer.cancel();
        screenCapture.cancel();
        attemptedCapture.clear();
        captureQueue.clear();
        if (clearCache)
            thumbnails.clear();
    }

    void pruneClosedThumbnails() {
        if (thumbnails.empty())
            return;
        for (auto it = thumbnails.begin(); it != thumbnails.end();) {
            if (ranges::find(niri.windows, it->first, &Niri::Window::id) == niri.windows.end())
                it = thumbnails.erase(it);
            else
                ++it;
        }
    }

    void startScreencopyCapture() {
        if (!screenCapture.available())
            return;
        const uint64_t gen = sessionGeneration;
        const float dpr = surface ? max(1.f, surface->effectiveBufferScale()) : 1.f;
        const int reqW = max(96, int(ceil(float(captureMaxW) * dpr)));
        const int reqH = max(64, int(ceil(float(captureMaxH) * dpr)));
        screenCapture.captureAll(false, [this, gen, reqW, reqH](vector<capture::FrozenOutput> frozen, string err) {
            if (gen != sessionGeneration || !open)
                return;
            if (frozen.empty()) {
                trace("switcher_screencopy_fail", "err=%s", err.c_str());
                return;
            }
            bool anyUpdated = false;
            for (const auto &fo : frozen) {
                if (fo.image.empty() || fo.logicalWidth <= 0 || fo.logicalHeight <= 0)
                    continue;
                uint64_t activeWsId = 0;
                for (const auto &ws : niri.workspaces) {
                    if (ws.active && (ws.output == fo.connectorName || (frozen.size() == 1 && ws.output.empty()))) {
                        activeWsId = ws.id;
                        break;
                    }
                }
                if (activeWsId == 0)
                    continue;
                auto storeCrop = [&](uint64_t winId, int x0, int y0, int x1, int y1) {
                    x0 = clamp(x0, 0, fo.logicalWidth);
                    y0 = clamp(y0, 0, fo.logicalHeight);
                    x1 = clamp(x1, 0, fo.logicalWidth);
                    y1 = clamp(y1, 0, fo.logicalHeight);
                    if (x1 - x0 < 32 || y1 - y0 < 32)
                        return;
                    auto cropped = capture::cropOutputImage(fo.image, fo.logicalWidth, fo.logicalHeight,
                                                            capture::LogicalRect{x0, y0, x1 - x0, y1 - y0});
                    if (!cropped || cropped->empty())
                        return;
                    const ImageExtent fit = fitImageWithin(cropped->width, cropped->height, reqW, reqH);
                    auto scaled = resizeToRgba(cropped->rgba.data(), cropped->width, cropped->height,
                                               ResizeSourceLayout::Rgba, fit.width, fit.height);
                    if (scaled.empty())
                        return;
                    CachedThumb ct;
                    ct.image.width = fit.width;
                    ct.image.height = fit.height;
                    ct.image.rgba = std::move(scaled);
                    ct.rev = ++thumbRevCounter;
                    thumbnails[winId] = std::move(ct);
                    anyUpdated = true;
                    trace("switcher_thumb_ready", "id=%llu w=%d h=%d src=screencopy",
                          static_cast<unsigned long long>(winId), fit.width, fit.height);
                };

                // 1. Floating windows have exact workspace-view coordinates from Niri.
                vector<const Niri::Window *> tiled;
                for (const auto &w : niri.windows) {
                    if (w.workspace != activeWsId)
                        continue;
                    const double ww = w.windowWidth > 0 ? w.windowWidth : w.tileWidth;
                    const double wh = w.windowHeight > 0 ? w.windowHeight : w.tileHeight;
                    if (ww < 32.0 || wh < 32.0)
                        continue;
                    if (w.floating && w.hasViewPos) {
                        const int x0 = int(lround(w.viewX + w.offsetInTileX));
                        const int y0 = int(lround(w.viewY + w.offsetInTileY)) + topInset;
                        storeCrop(w.id, x0, y0, x0 + int(lround(ww)), y0 + int(lround(wh)));
                    } else if (!w.floating && w.position.first != ~0u && w.position.second != ~0u) {
                        tiled.push_back(&w);
                    }
                }

                // 2. Tiled windows in Niri scrolling layout (tile_pos_in_workspace_view is null).
                if (!tiled.empty()) {
                    ranges::sort(tiled, [](const Niri::Window *a, const Niri::Window *b) {
                        return a->position < b->position;
                    });
                    // Group by column index and compute column widths and row heights.
                    struct ColGroup {
                        unsigned col = 0;
                        double width = 0.0;
                        double x = 0.0;
                        vector<const Niri::Window *> wins;
                    };
                    vector<ColGroup> colGroups;
                    for (const Niri::Window *w : tiled) {
                        if (colGroups.empty() || colGroups.back().col != w->position.first)
                            colGroups.push_back({w->position.first, 0.0, 0.0, {}});
                        auto &g = colGroups.back();
                        g.width = max(g.width, w->tileWidth > 0 ? w->tileWidth : w->windowWidth);
                        g.wins.push_back(w);
                    }
                    // Infer outer/inner gap from work area height vs first single-row column height.
                    const double workH = max(1.0, double(fo.logicalHeight - topInset));
                    double gap = 12.0;
                    for (const auto &g : colGroups) {
                        if (g.wins.size() == 1) {
                            const double th = g.wins[0]->tileHeight > 0 ? g.wins[0]->tileHeight : g.wins[0]->windowHeight;
                            if (th > 0.0 && workH - th >= 0.0 && workH - th <= 64.0) {
                                gap = (workH - th) * 0.5;
                                break;
                            }
                        }
                    }
                    double curX = gap;
                    int activeColIdx = -1;
                    for (int ci = 0; ci < int(colGroups.size()); ++ci) {
                        colGroups[ci].x = curX;
                        curX += colGroups[ci].width + gap;
                        for (const Niri::Window *w : colGroups[ci].wins) {
                            if (w->focused || (anchorFocusedId != 0 && w->id == anchorFocusedId))
                                activeColIdx = ci;
                        }
                    }
                    double scrollX = 0.0;
                    if (curX > double(fo.logicalWidth) && activeColIdx >= 0) {
                        const auto &ag = colGroups[activeColIdx];
                        if (ag.x + ag.width + gap > double(fo.logicalWidth))
                            scrollX = ag.x + ag.width + gap - double(fo.logicalWidth);
                    }
                    for (const auto &g : colGroups) {
                        const double screenX = g.x - scrollX;
                        if (screenX + g.width < 32.0 || screenX > double(fo.logicalWidth) - 32.0)
                            continue;
                        double curY = double(topInset) + gap;
                        for (const Niri::Window *w : g.wins) {
                            const double tw = w->tileWidth > 0 ? w->tileWidth : w->windowWidth;
                            const double th = w->tileHeight > 0 ? w->tileHeight : w->windowHeight;
                            const double ww = w->windowWidth > 0 ? w->windowWidth : tw;
                            const double wh = w->windowHeight > 0 ? w->windowHeight : th;
                            const int x0 = int(lround(screenX + w->offsetInTileX));
                            const int y0 = int(lround(curY + w->offsetInTileY));
                            const int x1 = x0 + int(lround(ww));
                            const int y1 = y0 + int(lround(wh));
                            const int visW = min(x1, fo.logicalWidth) - max(x0, 0);
                            if (visW >= int(lround(ww * 0.45)))
                                storeCrop(w->id, x0, y0, x1, y1);
                            curY += th + gap;
                        }
                    }
                }
            }
            if (anyUpdated && surface)
                surface->requestUpdate();
        });
    }

    void rebuildCaptureQueue() {
        captureQueue.clear();
        if (!open || !thumbnailsEnabled() || !capturer.available() || items.empty())
            return;
        const int n = int(items.size());
        auto enqueueIdx = [&](int idx) {
            if (idx < 0 || idx >= n)
                return;
            const auto &e = items[idx];
            if (!e.captureHandle || attemptedCapture.contains(e.id) || thumbnails.contains(e.id))
                return;
            if (ranges::find(captureQueue, e.id) == captureQueue.end())
                captureQueue.push_back(e.id);
        };
        // Prioritize selected item first, then expand outward to neighbors.
        enqueueIdx(selectedIndex);
        for (int dist = 1; dist < n; ++dist) {
            enqueueIdx((selectedIndex + dist) % n);
            enqueueIdx(((selectedIndex - dist) % n + n) % n);
        }
        pumpCaptureQueue();
    }

    void promoteSelectedInQueue() {
        if (!open || !thumbnailsEnabled() || selectedIndex < 0 || selectedIndex >= int(items.size()))
            return;
        const auto &e = items[selectedIndex];
        if (!e.captureHandle || attemptedCapture.contains(e.id) || thumbnails.contains(e.id))
            return;
        auto it = ranges::find(captureQueue, e.id);
        if (it != captureQueue.end())
            captureQueue.erase(it);
        captureQueue.push_front(e.id);
        pumpCaptureQueue();
    }

    void pumpCaptureQueue() {
        if (!open || !thumbnailsEnabled() || capturer.busy())
            return;
        while (!captureQueue.empty()) {
            const uint64_t winId = captureQueue.front();
            captureQueue.pop_front();
            if (attemptedCapture.contains(winId) || thumbnails.contains(winId))
                continue;
            const Entry *target = nullptr;
            for (const auto &e : items) {
                if (e.id == winId) {
                    target = &e;
                    break;
                }
            }
            if (!target || !target->captureHandle || !toplevelExt.isHandleLive(target->captureHandle))
                continue;

            attemptedCapture.insert(winId);
            const uint64_t gen = sessionGeneration;
            const float dpr = surface ? max(1.f, surface->effectiveBufferScale()) : 1.f;
            const int reqW = max(64, int(ceil(float(captureMaxW) * dpr)));
            const int reqH = max(48, int(ceil(float(captureMaxH) * dpr)));
            capturer.capture(target->captureHandle, reqW, reqH,
                             [this, gen, winId](optional<CapturedThumbnail> img, string err) {
                                 if (gen != sessionGeneration || !open)
                                     return;
                                 if (img && img->valid()) {
                                     CachedThumb ct;
                                     ct.image = std::move(*img);
                                     ct.rev = ++thumbRevCounter;
                                     thumbnails[winId] = std::move(ct);
                                     trace("switcher_thumb_ready", "id=%llu w=%d h=%d",
                                           static_cast<unsigned long long>(winId), thumbnails[winId].image.width,
                                           thumbnails[winId].image.height);
                                     if (surface)
                                         surface->requestUpdate();
                                 } else {
                                     trace("switcher_thumb_fail", "id=%llu err=%s",
                                           static_cast<unsigned long long>(winId), err.c_str());
                                 }
                                 pumpCaptureQueue();
                             });
            return;
        }
    }

    void cancelReleaseCheck() {
        if (releaseSync) {
            wl_callback_destroy(releaseSync);
            releaseSync = nullptr;
        }
    }

    static void handleReleaseSyncDone(void *data, wl_callback *cb, uint32_t) {
        auto *self = static_cast<Impl *>(data);
        if (self->releaseSync != cb)
            return;
        self->releaseSync = nullptr;
        wl_callback_destroy(cb);
        self->completeReleaseCheck();
    }

    void scheduleReleaseCheck() {
        if (!open || !shortcutSession)
            return;
        if (!shortcutState.beginReleaseCheck())
            return;
        if (wayland.display()) {
            releaseSync = wl_display_sync(wayland.display());
            if (releaseSync) {
                static constexpr wl_callback_listener kListener = {
                    .done = &Impl::handleReleaseSyncDone,
                };
                if (wl_callback_add_listener(releaseSync, &kListener, this) == 0)
                    return;
                wl_callback_destroy(releaseSync);
                releaseSync = nullptr;
            }
        }
        const uint64_t gen = sessionGeneration;
        DeferredCall::callLater([this, gen] {
            if (gen != sessionGeneration)
                return;
            completeReleaseCheck();
        });
    }

    void completeReleaseCheck() {
        if (!open || !shortcutSession)
            return;
        const uint32_t mods = wayland.keyboardModifiers();
        if (!shortcutState.completeReleaseCheck(mods))
            return;
        trace("switcher_shortcut_confirm", "mods=%u selected=%d count=%zu", mods, selectedIndex, items.size());
        confirmAndClose();
    }

    bool openSession(Scope activeScope, wl_output *targetOut, int initialStep, bool fromShortcut) {
        resetThumbnails(false);
        pruneClosedThumbnails();
        resolveAnchors(targetOut);
        scope = activeScope;
        items = collectEntries(scope);
        if (items.empty()) {
            trace("switcher_empty", "scope=%s", WindowSwitcher::scopeName(scope));
            return false;
        }

        if (items.size() == 1)
            selectedIndex = 0;
        else if (initialStep > 0)
            selectedIndex = 1;
        else if (initialStep < 0)
            selectedIndex = int(items.size()) - 1;
        else
            selectedIndex = 1;

        hoveredIndex = -1;
        shortcutSession = fromShortcut;
        hasKeyboardFocus = false;
        ++sessionGeneration;
        cancelReleaseCheck();
        shortcutState.reset();
        if (shortcutSession)
            shortcutState.expectHeldModifier();

        output = targetOut;
        surfaceW = 0.f;
        surfaceH = 0.f;
        scrollV.jump(0.f);
        scrollH.jump(0.f);
        selInitialized = false;

        const bool reduce = look.reduce || lazer::reducedMotion();
        openTween.jump(reduce ? 1.f : 0.f);
        if (!reduce)
            openTween.target(1.f);

        clearScenePointers();
        const bool useScreencopyFallback = thumbnailsEnabled() && !capturer.available() && screenCapture.available();
        if (useScreencopyFallback) {
            // Issue screencopy BEFORE creating & committing our overlay surface so the
            // captured desktop frame is clean without the switcher drawn on top.
            open = true;
            startScreencopyCapture();
        }
        surface = make_unique<OverlaySurface>(*this, wayland, renderContext, output);
        if (!surface->initialize()) {
            surface.reset();
            screenCapture.cancel();
            open = false;
            return false;
        }

        open = true;
        sceneDirty = true;
        layoutDirty = true;
        trace("switcher_open", "scope=%s style=%s thumbs=%d count=%zu selected=%d shortcut=%d",
              WindowSwitcher::scopeName(scope), WindowSwitcher::styleName(config.style), thumbnailsEnabled() ? 1 : 0,
              items.size(), selectedIndex, shortcutSession ? 1 : 0);
        if (capturer.available())
            rebuildCaptureQueue();
        surface->requestUpdate();
        return true;
    }

    void close() {
        if (!open && !surface)
            return;
        ++sessionGeneration;
        cancelReleaseCheck();
        resetThumbnails(false);
        shortcutState.reset();
        open = false;
        shortcutSession = false;
        hasKeyboardFocus = false;
        animating = false;
        hoveredIndex = -1;
        wayland.stopKeyRepeat();
        clearScenePointers();
        surface.reset();
        output = nullptr;
        items.clear();
        trace("switcher_close", "");
    }

    void closeFromCompositor() {
        if (!open)
            return;
        DeferredCall::callLater([this, gen = sessionGeneration] {
            if (gen == sessionGeneration)
                close();
        });
    }

    void confirmAndClose() {
        uint64_t targetId = 0;
        if (open && selectedIndex >= 0 && selectedIndex < int(items.size()))
            targetId = items[selectedIndex].id;
        close();
        if (targetId != 0) {
            trace("switcher_focus", "id=%llu", static_cast<unsigned long long>(targetId));
            niri.focusWindow(targetId);
        }
    }

    void closeSelectedWindow(int idx) {
        if (!open || idx < 0 || idx >= int(items.size()))
            return;
        const uint64_t id = items[idx].id;
        trace("switcher_close_window", "id=%llu", static_cast<unsigned long long>(id));
        niri.closeWindow(id);
    }

    void step(int delta) {
        if (!open || items.empty())
            return;
        const int n = int(items.size());
        selectedIndex = ((selectedIndex + delta) % n + n) % n;
        promoteSelectedInQueue();
        layoutDirty = true;
        if (surface)
            surface->requestUpdate();
    }

    void stepGrid(int dCol, int dRow) {
        if (!open || items.empty())
            return;
        const int n = int(items.size());
        if (config.style == Style::Compact) {
            step(dRow != 0 ? dRow : dCol);
            return;
        }
        if (config.style == Style::Carousel || config.style == Style::Icons || rows <= 1) {
            step(dCol != 0 ? dCol : dRow);
            return;
        }
        if (dCol != 0) {
            step(dCol);
            return;
        }
        if (dRow != 0) {
            int r = selectedIndex / cols;
            int c = selectedIndex % cols;
            r = ((r + dRow) % rows + rows) % rows;
            int next = r * cols + c;
            if (next >= n)
                next = n - 1;
            selectedIndex = next;
            promoteSelectedInQueue();
            layoutDirty = true;
            if (surface)
                surface->requestUpdate();
        }
    }

    void ensureSelectedVisible() {
        if (items.empty() || selectedIndex < 0 || selectedIndex >= int(cards.size()))
            return;
        const bool reduce = look.reduce || lazer::reducedMotion();
        const auto &sc = cards[selectedIndex];
        if (config.style == Style::Carousel || config.style == Style::Icons) {
            const float maxScrollX = max(0.f, contentW - viewportW);
            if (maxScrollX > 0.f) {
                const float targetX = clamp(sc.x + sc.w * 0.5f - viewportW * 0.5f, 0.f, maxScrollX);
                scrollH.scrollTo(targetX, reduce, LazerScroll::kDecayJump, maxScrollX, false);
            } else {
                scrollH.jump(0.f);
            }
            scrollV.jump(0.f);
            return;
        }
        scrollH.jump(0.f);
        const float maxScrollY = max(0.f, contentH - viewportH);
        if (maxScrollY <= 0.f) {
            scrollV.jump(0.f);
            return;
        }
        if (sc.y - kPadY < scrollV.to)
            scrollV.scrollTo(max(0.f, sc.y - kPadY), reduce, LazerScroll::kDecayJump, maxScrollY, false);
        else if (sc.y + sc.h + kPadY > scrollV.to + viewportH)
            scrollV.scrollTo(min(maxScrollY, sc.y + sc.h + kPadY - viewportH), reduce, LazerScroll::kDecayJump,
                             maxScrollY, false);
    }

    void onSurfaceConfigured(uint32_t w, uint32_t h) {
        surfaceW = float(w);
        surfaceH = float(h);
        layoutDirty = true;
        if (surface)
            surface->requestUpdate();
    }

    void markLayoutDirty() {
        layoutDirty = true;
        if (surface)
            surface->requestUpdate();
    }

    void onNiriChanged() {
        pruneClosedThumbnails();
        if (!open)
            return;
        const uint64_t anchorId =
            (selectedIndex >= 0 && selectedIndex < int(items.size())) ? items[selectedIndex].id : 0;
        const int oldIndex = selectedIndex;

        vector<Entry> fresh = collectEntries(scope);
        if (fresh.empty()) {
            close();
            return;
        }

        unordered_map<uint64_t, Entry> freshById;
        freshById.reserve(fresh.size());
        for (auto &e : fresh)
            freshById.emplace(e.id, std::move(e));

        vector<Entry> merged;
        merged.reserve(freshById.size());
        for (const auto &old : items) {
            if (auto it = freshById.find(old.id); it != freshById.end()) {
                merged.push_back(std::move(it->second));
                freshById.erase(it);
            }
        }
        for (auto &[id, e] : freshById)
            merged.push_back(std::move(e));

        items = std::move(merged);
        int nextIdx = -1;
        if (anchorId != 0) {
            for (int i = 0; i < int(items.size()); ++i) {
                if (items[i].id == anchorId) {
                    nextIdx = i;
                    break;
                }
            }
        }
        if (nextIdx < 0)
            nextIdx = clamp(oldIndex, 0, int(items.size()) - 1);
        selectedIndex = nextIdx;
        if (hoveredIndex >= int(items.size()))
            hoveredIndex = -1;

        sceneDirty = true;
        layoutDirty = true;
        rebuildCaptureQueue();
        if (surface)
            surface->requestUpdate();
    }

    void onAppsChanged() {
        iconCache.clear();
        if (!open)
            return;
        for (auto &e : items)
            e.iconPath = resolveIcon(e.appId);
        sceneDirty = true;
        if (surface)
            surface->requestUpdate();
    }

    void rebuildScene(Renderer &r) {
        if (!surface)
            return;
        clearScenePointers();
        Node &root = surface->root();
        while (!root.children().empty())
            root.removeChild(root.children().back().get());

        const float veilAlpha = clamp(config.backdropOpacity, 0.f, 0.70f);
        const Color veilColor = rgba(0.f, 0.f, 0.f, look.light ? veilAlpha * 0.65f : veilAlpha);
        backdrop = box(root, veilColor, 0.f);
        backdrop->setHitTestVisible(false);

        panelNode = child<Node>(root);
        panelShadow = child<RectNode>(*panelNode);
        panelShadow->setStyle({.fill = rgba(0.f, 0.f, 0.f, look.light ? 0.22f : 0.50f),
                               .radius = Radii(0.f),
                               .softness = 18.f,
                               .outerShadow = true,
                               .linearGlow = false});
        panelShadow->setHitTestVisible(false);

        panelBg = box(*panelNode, look.surface, 0.f);
        panelBg->setHitTestVisible(false);

        headerBg = box(*panelNode, look.headerFill, 0.f);
        headerBg->setHitTestVisible(false);

        panelAccentTop = box(*panelNode, look.accent, 0.f);
        panelAccentTop->setHitTestVisible(false);

        const Color borderCol = withAlpha(look.ink, look.light ? 0.12f : 0.10f);
        panelBorderTop = box(*panelNode, borderCol, 0.f);
        panelBorderBottom = box(*panelNode, borderCol, 0.f);
        panelBorderLeft = box(*panelNode, borderCol, 0.f);
        panelBorderRight = box(*panelNode, borderCol, 0.f);
        for (auto *b : {panelBorderTop, panelBorderBottom, panelBorderLeft, panelBorderRight})
            b->setHitTestVisible(false);

        headerTitle = label(*panelNode, scopeDisplayLabel(scope), 12.f, look.ink, FontWeight::SemiBold);
        headerCount = label(*panelNode, "", 11.f, look.accent, FontWeight::Bold);
        headerCount->setFontFamily("monospace");
        headerHint = label(*panelNode, "Tab 切换 · Enter 确认 · Del 关闭 · Esc 取消", 10.5f, look.inactive);

        footerBg = box(*panelNode, look.headerFill, 0.f);
        footerBg->setHitTestVisible(false);
        footerTitle = label(*panelNode, "", 12.5f, look.ink, FontWeight::SemiBold);
        footerSub = label(*panelNode, "", 10.5f, look.muted, FontWeight::Normal);

        gridClip = child<Node>(*panelNode);
        gridClip->setClipChildren(true);
        gridContent = child<Node>(*gridClip);

        selGlow = child<RectNode>(*gridContent);
        const Color glowCol =
            look.halo.a > 0.001f ? glowColor(look.accent, look.surface, look.light, true) : transparent;
        selGlow->setStyle({.fill = withAlpha(glowCol, glowCol.a * flashGlowEdge(look.light) * 0.65f),
                           .radius = Radii(cardRadius),
                           .softness = kClickGlowSpread,
                           .outerShadow = true,
                           .linearGlow = true});
        selGlow->setHitTestVisible(false);
        selGlow->setZIndex(2);

        selHighlight = box(*gridContent, withAlpha(look.accent, look.light ? 0.14f : 0.20f), cardRadius);
        selHighlight->setBorder(look.accent, 1.5f);
        selHighlight->setHitTestVisible(false);
        selHighlight->setZIndex(3);

        selAccentBar = box(*gridContent, look.accent, 1.5f);
        selAccentBar->setHitTestVisible(false);
        selAccentBar->setZIndex(4);

        const bool useThumbs = thumbnailsEnabled();
        const float s = scaleFactor();
        const int iconTarget = int(ceil(48.f * s));

        cards.reserve(items.size());
        for (size_t i = 0; i < items.size(); ++i) {
            const auto &e = items[i];
            CardView cv;
            cv.boundId = e.id;
            cv.root = child<Node>(*gridContent);
            cv.root->setZIndex(1);

            cv.face = box(*cv.root, look.face, cardRadius);
            cv.face->setHitTestVisible(false);

            cv.hoverVeil = box(*cv.root, actionHoverVeil(look), cardRadius);
            cv.hoverVeil->setOpacity(0.f);
            cv.hoverVeil->setHitTestVisible(false);

            cv.thumbWell = box(*cv.root, inputWellSurface(look), 4.f);
            cv.thumbWell->setHitTestVisible(false);
            cv.thumbWell->setVisible(useThumbs);

            cv.thumbImg = child<Image>(*cv.root);
            cv.thumbImg->setFit(ImageFit::Contain);
            cv.thumbImg->setRadius(4.f);
            cv.thumbImg->setHitTestVisible(false);
            cv.thumbImg->setVisible(false);
            cv.thumbFade.jump(0.f);

            cv.badgeBg = box(*cv.root, withAlpha(look.headerFill, 0.85f), 4.f);
            cv.badgeBg->setHitTestVisible(false);
            cv.badgeBg->setVisible(false);

            cv.fallbackBadge = box(*cv.root, blendColor(look.face, look.accent, 0.24f), 8.f);
            cv.fallbackBadge->setHitTestVisible(false);
            cv.fallbackText = label(*cv.root, initialGlyph(e.appId, e.title), 16.f, look.ink, FontWeight::Bold);

            cv.iconImg = child<Image>(*cv.root);
            cv.iconImg->setHitTestVisible(false);
            if (!e.iconPath.empty()) {
                cv.iconImg->setSourceFile(r, e.iconPath, {.targetSize = iconTarget});
                cv.iconImg->setVisible(true);
                cv.fallbackBadge->setVisible(false);
                cv.fallbackText->setVisible(false);
            } else {
                cv.iconImg->setVisible(false);
                cv.fallbackBadge->setVisible(true);
                cv.fallbackText->setVisible(true);
            }

            cv.focusedDot = box(*cv.root, look.accent, 2.5f);
            cv.focusedDot->setVisible(e.focused);
            cv.focusedDot->setHitTestVisible(false);

            cv.titleLabel = label(*cv.root, e.title, 12.f, look.ink, FontWeight::SemiBold);
            cv.subLabel = label(*cv.root, e.subTag, 10.5f, look.muted, FontWeight::Normal);

            cards.push_back(std::move(cv));
        }

        scrollThumb = box(*gridClip, scrollbarThumbColor(look, false), scrollbarWidth * 0.5f);
        scrollThumb->setHitTestVisible(false);
        scrollThumb->setZIndex(5);
        scrollThumb->setVisible(false);

        sceneDirty = false;
        layoutDirty = true;
    }

    void syncCardThumbnails(Renderer &r, bool reduce, bool &moving) {
        const bool useThumbs = thumbnailsEnabled();
        for (int i = 0; i < int(cards.size()) && i < int(items.size()); ++i) {
            auto &cv = cards[i];
            const auto &e = items[i];
            auto it = thumbnails.find(e.id);
            const bool hasThumb = useThumbs && it != thumbnails.end() && it->second.image.valid();
            if (hasThumb && cv.uploadedThumbRev != it->second.rev) {
                const auto &img = it->second.image;
                cv.thumbImg->setSourceRaw(r, img.rgba.data(), img.rgba.size(), img.width, img.height, img.width * 4,
                                          PixmapFormat::RGBA, false);
                cv.uploadedThumbRev = it->second.rev;
                if (reduce)
                    cv.thumbFade.jump(1.f);
                else
                    cv.thumbFade.target(1.f);
                layoutDirty = true;
            }
            if (hasThumb && cv.thumbImg->hasImage()) {
                if (cv.thumbFade.advance(kThumbFadeMs, reduce, Ease::OutQuint))
                    moving = true;
                cv.thumbImg->setVisible(true);
                cv.thumbImg->setOpacity(cv.thumbFade.current);
            } else {
                cv.thumbImg->setVisible(false);
            }
        }
    }

    void layoutScene(Renderer &r) {
        if (!surface || surfaceW <= 0.f || surfaceH <= 0.f || !panelNode)
            return;

        place(*backdrop, 0.f, 0.f, surfaceW, surfaceH);

        const float s = scaleFactor();
        const bool useThumbs = thumbnailsEnabled();
        const int n = max(1, int(items.size()));
        const float maxPanelW = min(surfaceW * 0.88f, 1240.f);
        const bool showFooter = (config.style == Style::Icons);
        const float footerH = showFooter ? kFooterH : 0.f;

        if (config.style == Style::Compact) {
            const float rowW = min(maxPanelW - 2.f * kPadX, round(500.f * s));
            const float rowH = round((useThumbs ? 54.f : 44.f) * s);
            const float gap = 6.f;
            cols = 1;
            rows = n;
            panelW = max(360.f, rowW + 2.f * kPadX);
            viewportW = panelW;
            contentW = panelW;
            contentH = 2.f * kPadY + n * rowH + max(0, n - 1) * gap;
            const float maxViewportH = max(rowH + 2.f * kPadY, surfaceH * 0.78f - kHeaderH);
            viewportH = min(contentH, maxViewportH);
            captureMaxW = int(ceil(72.f * s));
            captureMaxH = int(ceil(44.f * s));

            for (int i = 0; i < int(cards.size()); ++i) {
                auto &cv = cards[i];
                const bool hasThumb = useThumbs && cv.thumbImg->hasImage();
                cv.x = kPadX;
                cv.y = kPadY + i * (rowH + gap);
                cv.w = rowW;
                cv.h = rowH;

                place(*cv.root, cv.x, cv.y, cv.w, cv.h);
                cv.root->setOpacity(1.f);
                place(*cv.face, 0.f, 0.f, cv.w, cv.h);
                place(*cv.hoverVeil, 0.f, 0.f, cv.w, cv.h);

                float textLeft = 12.f;
                if (useThumbs) {
                    const float tw = round(62.f * s);
                    const float th = round(rowH - 12.f);
                    place(*cv.thumbWell, 8.f, 6.f, tw, th);
                    cv.thumbWell->setVisible(true);
                    place(*cv.thumbImg, 8.f, 6.f, tw, th);
                    const float iconS = hasThumb ? round(16.f * s) : round(24.f * s);
                    const float ix = hasThumb ? (8.f + tw - iconS - 2.f) : (8.f + round((tw - iconS) * 0.5f));
                    const float iy = hasThumb ? (6.f + th - iconS - 2.f) : (6.f + round((th - iconS) * 0.5f));
                    cv.badgeBg->setVisible(hasThumb);
                    if (hasThumb)
                        place(*cv.badgeBg, ix - 2.f, iy - 2.f, iconS + 4.f, iconS + 4.f);
                    place(*cv.iconImg, ix, iy, iconS, iconS);
                    place(*cv.fallbackBadge, ix, iy, iconS, iconS);
                    if (cv.fallbackText->visible())
                        alignText(r, *cv.fallbackText, ix + iconS * 0.5f, iy + iconS * 0.5f, true);
                    textLeft = 8.f + tw + 12.f;
                } else {
                    cv.thumbWell->setVisible(false);
                    cv.badgeBg->setVisible(false);
                    const float iconS = round(26.f * s);
                    const float iy = round((rowH - iconS) * 0.5f);
                    place(*cv.iconImg, 12.f, iy, iconS, iconS);
                    place(*cv.fallbackBadge, 12.f, iy, iconS, iconS);
                    if (cv.fallbackText->visible())
                        alignText(r, *cv.fallbackText, 12.f + iconS * 0.5f, iy + iconS * 0.5f, true);
                    textLeft = 12.f + iconS + 10.f;
                }

                cv.subLabel->setVisible(true);
                cv.subLabel->setMaxWidth(140.f);
                cv.subLabel->measure(r);
                const float subX = cv.w - 14.f - cv.subLabel->width();
                cv.subLabel->setPosition(round(subX), round((rowH - cv.subLabel->height()) * 0.5f));

                cv.titleLabel->setVisible(true);
                cv.titleLabel->setMaxWidth(max(40.f, subX - textLeft - 12.f));
                cv.titleLabel->measure(r);
                cv.titleLabel->setPosition(round(textLeft), round((rowH - cv.titleLabel->height()) * 0.5f));

                place(*cv.focusedDot, cv.w - 9.f, 7.f, 5.f, 5.f);
            }
        } else if (config.style == Style::Icons) {
            const float tileS = round(76.f * s);
            const float gap = 8.f;
            cols = n;
            rows = 1;
            const float stripW = n * tileS + max(0, n - 1) * gap;
            panelW = min(maxPanelW, max(360.f, stripW + 2.f * kPadX));
            viewportW = panelW;
            contentW = max(panelW, stripW + 2.f * kPadX);
            contentH = tileS + 2.f * kPadY;
            viewportH = contentH;

            const float startX = contentW > panelW ? kPadX : round((panelW - stripW) * 0.5f);
            const float iconS = round(44.f * s);
            for (int i = 0; i < int(cards.size()); ++i) {
                auto &cv = cards[i];
                cv.x = startX + i * (tileS + gap);
                cv.y = kPadY;
                cv.w = tileS;
                cv.h = tileS;
                place(*cv.root, cv.x, cv.y, cv.w, cv.h);
                cv.root->setOpacity(1.f);
                place(*cv.face, 0.f, 0.f, cv.w, cv.h);
                place(*cv.hoverVeil, 0.f, 0.f, cv.w, cv.h);
                cv.thumbWell->setVisible(false);
                cv.badgeBg->setVisible(false);
                cv.titleLabel->setVisible(false);
                cv.subLabel->setVisible(false);

                const float ix = round((tileS - iconS) * 0.5f);
                const float iy = round((tileS - iconS) * 0.5f);
                place(*cv.iconImg, ix, iy, iconS, iconS);
                place(*cv.fallbackBadge, ix, iy, iconS, iconS);
                if (cv.fallbackText->visible())
                    alignText(r, *cv.fallbackText, tileS * 0.5f, tileS * 0.5f, true);
                place(*cv.focusedDot, cv.w - 11.f, 7.f, 5.f, 5.f);
            }
        } else if (config.style == Style::Carousel) {
            const float activeW = round((useThumbs ? 320.f : 220.f) * s);
            const float activeH = round((useThumbs ? 232.f : 146.f) * s);
            const float sideW = round((useThumbs ? 216.f : 168.f) * s);
            const float sideH = round((useThumbs ? 168.f : 118.f) * s);
            const float gap = 12.f;
            cols = n;
            rows = 1;

            float totalW = 0.f;
            for (int i = 0; i < n; ++i)
                totalW += (i == selectedIndex ? activeW : sideW) + (i > 0 ? gap : 0.f);

            panelW = min(maxPanelW, max(420.f, totalW + 2.f * kPadX));
            viewportW = panelW;
            contentW = max(panelW, totalW + 2.f * kPadX);
            contentH = activeH + 2.f * kPadY;
            viewportH = contentH;
            captureMaxW = int(ceil(activeW - 16.f));
            captureMaxH = int(ceil(activeH - 64.f));

            float cursorX = contentW > panelW ? kPadX : round((panelW - totalW) * 0.5f);
            for (int i = 0; i < int(cards.size()); ++i) {
                auto &cv = cards[i];
                const bool isSel = (i == selectedIndex);
                const bool hasThumb = useThumbs && cv.thumbImg->hasImage();
                cv.w = isSel ? activeW : sideW;
                cv.h = isSel ? activeH : sideH;
                cv.x = cursorX;
                cv.y = kPadY + round((activeH - cv.h) * 0.5f);
                cursorX += cv.w + gap;

                place(*cv.root, cv.x, cv.y, cv.w, cv.h);
                cv.root->setOpacity(isSel ? 1.f : 0.78f);
                place(*cv.face, 0.f, 0.f, cv.w, cv.h);
                place(*cv.hoverVeil, 0.f, 0.f, cv.w, cv.h);

                if (useThumbs) {
                    const float thumbPad = 8.f;
                    const float thumbW = cv.w - 2.f * thumbPad;
                    const float thumbH = cv.h - 56.f;
                    place(*cv.thumbWell, thumbPad, thumbPad, thumbW, thumbH);
                    cv.thumbWell->setVisible(true);
                    place(*cv.thumbImg, thumbPad, thumbPad, thumbW, thumbH);

                    const float iconS = hasThumb ? round(22.f * s) : round((isSel ? 48.f : 38.f) * s);
                    const float ix = hasThumb ? (thumbPad + thumbW - iconS - 6.f)
                                              : round((cv.w - iconS) * 0.5f);
                    const float iy = hasThumb ? (thumbPad + thumbH - iconS - 6.f)
                                              : (thumbPad + round((thumbH - iconS) * 0.5f));
                    cv.badgeBg->setVisible(hasThumb);
                    if (hasThumb)
                        place(*cv.badgeBg, ix - 3.f, iy - 3.f, iconS + 6.f, iconS + 6.f);
                    place(*cv.iconImg, ix, iy, iconS, iconS);
                    place(*cv.fallbackBadge, ix, iy, iconS, iconS);
                    if (cv.fallbackText->visible())
                        alignText(r, *cv.fallbackText, ix + iconS * 0.5f, iy + iconS * 0.5f, true);

                    cv.titleLabel->setVisible(true);
                    cv.titleLabel->setMaxWidth(cv.w - 20.f);
                    cv.titleLabel->measure(r);
                    cv.titleLabel->setPosition(round((cv.w - cv.titleLabel->width()) * 0.5f),
                                               thumbPad + thumbH + 7.f);

                    cv.subLabel->setVisible(true);
                    cv.subLabel->setMaxWidth(cv.w - 20.f);
                    cv.subLabel->measure(r);
                    cv.subLabel->setPosition(round((cv.w - cv.subLabel->width()) * 0.5f),
                                             thumbPad + thumbH + 28.f);
                } else {
                    cv.thumbWell->setVisible(false);
                    cv.badgeBg->setVisible(false);
                    const float iconS = round((isSel ? 52.f : 40.f) * s);
                    const float ix = round((cv.w - iconS) * 0.5f);
                    const float iy = 16.f;
                    place(*cv.iconImg, ix, iy, iconS, iconS);
                    place(*cv.fallbackBadge, ix, iy, iconS, iconS);
                    if (cv.fallbackText->visible())
                        alignText(r, *cv.fallbackText, cv.w * 0.5f, iy + iconS * 0.5f, true);

                    cv.titleLabel->setVisible(true);
                    cv.titleLabel->setMaxWidth(cv.w - 20.f);
                    cv.titleLabel->measure(r);
                    cv.titleLabel->setPosition(round((cv.w - cv.titleLabel->width()) * 0.5f), iy + iconS + 12.f);

                    cv.subLabel->setVisible(true);
                    cv.subLabel->setMaxWidth(cv.w - 20.f);
                    cv.subLabel->measure(r);
                    cv.subLabel->setPosition(round((cv.w - cv.subLabel->width()) * 0.5f), iy + iconS + 34.f);
                }
                place(*cv.focusedDot, cv.w - 13.f, 9.f, 5.f, 5.f);
            }
        } else {
            // Style::Grid
            const float cardW = round((useThumbs ? 228.f : 168.f) * s);
            const float cardH = round((useThumbs ? 168.f : 118.f) * s);
            const float gap = useThumbs ? 10.f : 8.f;
            const int maxCols = max(1, int(floor((maxPanelW - 2.f * kPadX + gap) / (cardW + gap))));
            cols = min(n, maxCols);
            rows = (n + cols - 1) / cols;

            const float gridW = cols * cardW + max(0, cols - 1) * gap;
            panelW = min(maxPanelW, max(360.f, gridW + 2.f * kPadX));
            viewportW = panelW;
            contentW = panelW;
            contentH = 2.f * kPadY + rows * cardH + max(0, rows - 1) * gap;
            const float maxViewportH = max(cardH + 2.f * kPadY, surfaceH * 0.78f - kHeaderH);
            viewportH = min(contentH, maxViewportH);
            captureMaxW = int(ceil(cardW - 16.f));
            captureMaxH = int(ceil(cardH - 60.f));

            const float startX = round((panelW - gridW) * 0.5f);
            for (int i = 0; i < int(cards.size()); ++i) {
                auto &cv = cards[i];
                const bool hasThumb = useThumbs && cv.thumbImg->hasImage();
                const int row = i / cols;
                const int col = i % cols;
                const int itemsInRow = (row == rows - 1) ? (n - row * cols) : cols;
                const float rowW = itemsInRow * cardW + max(0, itemsInRow - 1) * gap;
                const float rowStartX = (itemsInRow < cols) ? round((panelW - rowW) * 0.5f) : startX;

                cv.x = rowStartX + col * (cardW + gap);
                cv.y = kPadY + row * (cardH + gap);
                cv.w = cardW;
                cv.h = cardH;

                place(*cv.root, cv.x, cv.y, cv.w, cv.h);
                cv.root->setOpacity(1.f);
                place(*cv.face, 0.f, 0.f, cv.w, cv.h);
                place(*cv.hoverVeil, 0.f, 0.f, cv.w, cv.h);

                if (useThumbs) {
                    const float thumbPad = 8.f;
                    const float thumbW = cv.w - 2.f * thumbPad;
                    const float thumbH = cv.h - 56.f;
                    place(*cv.thumbWell, thumbPad, thumbPad, thumbW, thumbH);
                    cv.thumbWell->setVisible(true);
                    place(*cv.thumbImg, thumbPad, thumbPad, thumbW, thumbH);

                    const float iconS = hasThumb ? round(20.f * s) : round(42.f * s);
                    const float ix = hasThumb ? (thumbPad + thumbW - iconS - 5.f) : round((cv.w - iconS) * 0.5f);
                    const float iy = hasThumb ? (thumbPad + thumbH - iconS - 5.f)
                                              : (thumbPad + round((thumbH - iconS) * 0.5f));
                    cv.badgeBg->setVisible(hasThumb);
                    if (hasThumb)
                        place(*cv.badgeBg, ix - 3.f, iy - 3.f, iconS + 6.f, iconS + 6.f);
                    place(*cv.iconImg, ix, iy, iconS, iconS);
                    place(*cv.fallbackBadge, ix, iy, iconS, iconS);
                    if (cv.fallbackText->visible())
                        alignText(r, *cv.fallbackText, ix + iconS * 0.5f, iy + iconS * 0.5f, true);

                    cv.titleLabel->setVisible(true);
                    cv.titleLabel->setMaxWidth(cv.w - 20.f);
                    cv.titleLabel->measure(r);
                    cv.titleLabel->setPosition(round((cv.w - cv.titleLabel->width()) * 0.5f),
                                               thumbPad + thumbH + 7.f);

                    cv.subLabel->setVisible(true);
                    cv.subLabel->setMaxWidth(cv.w - 20.f);
                    cv.subLabel->measure(r);
                    cv.subLabel->setPosition(round((cv.w - cv.subLabel->width()) * 0.5f),
                                             thumbPad + thumbH + 28.f);
                } else {
                    cv.thumbWell->setVisible(false);
                    cv.badgeBg->setVisible(false);
                    const float iconS = round(44.f * s);
                    const float ix = round((cv.w - iconS) * 0.5f);
                    const float iy = 14.f;
                    place(*cv.iconImg, ix, iy, iconS, iconS);
                    place(*cv.fallbackBadge, ix, iy, iconS, iconS);
                    if (cv.fallbackText->visible())
                        alignText(r, *cv.fallbackText, cv.w * 0.5f, iy + iconS * 0.5f, true);

                    cv.titleLabel->setVisible(true);
                    cv.titleLabel->setMaxWidth(cv.w - 20.f);
                    cv.titleLabel->measure(r);
                    cv.titleLabel->setPosition(round((cv.w - cv.titleLabel->width()) * 0.5f), iy + iconS + 10.f);

                    cv.subLabel->setVisible(true);
                    cv.subLabel->setMaxWidth(cv.w - 20.f);
                    cv.subLabel->measure(r);
                    cv.subLabel->setPosition(round((cv.w - cv.subLabel->width()) * 0.5f), iy + iconS + 32.f);
                }
                place(*cv.focusedDot, cv.w - 13.f, 9.f, 5.f, 5.f);
            }
        }

        panelH = kHeaderH + viewportH + footerH;
        panelX = round((surfaceW - panelW) * 0.5f);
        panelY = round((surfaceH - panelH) * 0.5f);

        place(*panelNode, panelX, panelY, panelW, panelH);
        panelNode->setTransformOrigin(panelW * 0.5f, panelH * 0.5f);
        place(*panelShadow, 0.f, 0.f, panelW, panelH);
        place(*panelBg, 0.f, 0.f, panelW, panelH);
        place(*headerBg, 0.f, 0.f, panelW, kHeaderH);
        place(*panelAccentTop, 0.f, 0.f, panelW, kAccentBarH);

        place(*panelBorderTop, 0.f, kAccentBarH, panelW, 1.f);
        place(*panelBorderBottom, 0.f, panelH - 1.f, panelW, 1.f);
        place(*panelBorderLeft, 0.f, 0.f, 1.f, panelH);
        place(*panelBorderRight, panelW - 1.f, 0.f, 1.f, panelH);

        headerTitle->setText(scopeDisplayLabel(scope));
        headerTitle->measure(r);
        headerTitle->setPosition(kPadX, round((kHeaderH - headerTitle->height()) * 0.5f) + 1.f);

        headerCount->setText(to_string(selectedIndex + 1) + " / " + to_string(items.size()));
        headerCount->measure(r);
        headerCount->setPosition(kPadX + headerTitle->width() + 10.f,
                                 round((kHeaderH - headerCount->height()) * 0.5f) + 1.f);

        headerHint->measure(r);
        const float hintX = panelW - kPadX - headerHint->width();
        const bool showHintNow = config.showHints && hintX > headerCount->x() + headerCount->width() + 16.f;
        headerHint->setVisible(showHintNow);
        if (showHintNow)
            headerHint->setPosition(round(hintX), round((kHeaderH - headerHint->height()) * 0.5f) + 1.f);

        place(*gridClip, 0.f, kHeaderH, panelW, viewportH);

        footerBg->setVisible(showFooter);
        footerTitle->setVisible(showFooter);
        footerSub->setVisible(showFooter);
        if (showFooter && selectedIndex >= 0 && selectedIndex < int(items.size())) {
            const auto &se = items[selectedIndex];
            const float fy = kHeaderH + viewportH;
            place(*footerBg, 1.f, fy, panelW - 2.f, footerH - 1.f);
            footerTitle->setText(se.title);
            footerTitle->setMaxWidth(panelW - 2.f * kPadX - 110.f);
            footerTitle->measure(r);
            footerSub->setText(se.subTag);
            footerSub->setMaxWidth(100.f);
            footerSub->measure(r);
            const float combinedW = footerTitle->width() + 10.f + footerSub->width();
            const float fx = round((panelW - combinedW) * 0.5f);
            footerTitle->setPosition(fx, fy + round((footerH - footerTitle->height()) * 0.5f));
            footerSub->setPosition(fx + footerTitle->width() + 10.f, fy + round((footerH - footerSub->height()) * 0.5f));
        }

        if (selectedIndex >= 0 && selectedIndex < int(cards.size())) {
            const auto &sc = cards[selectedIndex];
            const bool reduce = look.reduce || lazer::reducedMotion();
            if (!selInitialized || reduce) {
                selX.jump(sc.x);
                selY.jump(sc.y);
                selW.jump(sc.w);
                selH.jump(sc.h);
                selInitialized = true;
            } else {
                selX.target(sc.x);
                selY.target(sc.y);
                selW.target(sc.w);
                selH.target(sc.h);
            }
        }

        ensureSelectedVisible();
        layoutDirty = false;
    }

    void prepareFrame() {
        if (!open || !surface)
            return;
        auto &r = surface->renderTarget().renderer();
        const bool reduce = look.reduce || lazer::reducedMotion();
        bool moving = false;

        if (sceneDirty)
            rebuildScene(r);
        syncCardThumbnails(r, reduce, moving);
        if (layoutDirty)
            layoutScene(r);
        if (!panelNode)
            return;

        if (openTween.advance(kOpenDurationMs, reduce, Ease::OutQuint))
            moving = true;

        const float openT = unit(openTween.current);
        backdrop->setOpacity(openT);
        panelNode->setOpacity(openT);
        panelNode->setScale(reduce ? 1.f : lerp(0.96f, 1.f, openT));

        if (selX.advance(kSelSlideMs, reduce, Ease::OutQuint))
            moving = true;
        if (selY.advance(kSelSlideMs, reduce, Ease::OutQuint))
            moving = true;
        if (selW.advance(kSelSlideMs, reduce, Ease::OutQuint))
            moving = true;
        if (selH.advance(kSelSlideMs, reduce, Ease::OutQuint))
            moving = true;

        if (selInitialized) {
            place(*selGlow, selX.current, selY.current, selW.current, selH.current);
            place(*selHighlight, selX.current, selY.current, selW.current, selH.current);
            if (config.style == Style::Compact) {
                const float barH = max(18.f, selH.current * 0.52f);
                place(*selAccentBar, selX.current, selY.current + (selH.current - barH) * 0.5f, 3.f, barH);
            } else {
                const float barW = max(24.f, selW.current * 0.42f);
                place(*selAccentBar, selX.current + (selW.current - barW) * 0.5f, selY.current + selH.current - 3.f,
                      barW, 3.f);
            }
        }

        for (int i = 0; i < int(cards.size()); ++i) {
            auto &cv = cards[i];
            cv.hoverTween.target(i == hoveredIndex ? 1.f : 0.f);
            if (cv.hoverTween.advance(lazer::fast, reduce, Ease::OutQuint))
                moving = true;
            cv.hoverVeil->setOpacity(cv.hoverTween.current);
        }

        const float maxScrollY = max(0.f, contentH - viewportH);
        const float maxScrollX = max(0.f, contentW - viewportW);
        if (scrollV.advance(maxScrollY, reduce))
            moving = true;
        if (scrollH.advance(maxScrollX, reduce))
            moving = true;
        place(*gridContent, -round(scrollH.current), -round(scrollV.current), contentW, contentH);

        if (maxScrollY > 0.f) {
            scrollThumb->setVisible(true);
            layoutScrollbarThumb(*scrollThumb, panelW, viewportH, contentH, scrollV.current, maxScrollY, look, false);
        } else {
            scrollThumb->setVisible(false);
        }

        animating = moving;
    }

    int hitTestCard(float sx, float sy) const {
        if (sx < panelX || sx > panelX + panelW || sy < panelY + kHeaderH || sy > panelY + kHeaderH + viewportH)
            return -1;
        const float gx = sx - panelX + scrollH.current;
        const float gy = sy - (panelY + kHeaderH) + scrollV.current;
        for (int i = 0; i < int(cards.size()); ++i) {
            const auto &cv = cards[i];
            if (gx >= cv.x && gx <= cv.x + cv.w && gy >= cv.y && gy <= cv.y + cv.h)
                return i;
        }
        return -1;
    }

    bool pointInPanel(float sx, float sy) const {
        return sx >= panelX && sx <= panelX + panelW && sy >= panelY && sy <= panelY + panelH;
    }
};

WindowSwitcher::WindowSwitcher(WaylandConnection &wayland, RenderContext &renderContext, Niri &niri,
                               const AppIndex &index)
    : d(make_unique<Impl>(wayland, renderContext, niri, index)) {}

WindowSwitcher::~WindowSwitcher() = default;

void WindowSwitcher::setLook(const lazer::Look &look) {
    d->look = look;
    if (d->open) {
        d->sceneDirty = true;
        if (d->surface)
            d->surface->requestUpdate();
    }
}

void WindowSwitcher::setConfig(const Config &config) {
    const bool thumbToggled = d->config.showThumbnails != config.showThumbnails;
    d->config = config;
    if (!config.showThumbnails)
        d->resetThumbnails(true);
    if (d->open) {
        d->selInitialized = false;
        d->sceneDirty = true;
        d->layoutDirty = true;
        if (thumbToggled && d->thumbnailsEnabled()) {
            if (d->capturer.available())
                d->rebuildCaptureQueue();
            else if (d->screenCapture.available())
                d->startScreencopyCapture();
        }
        if (d->surface)
            d->surface->requestUpdate();
    }
}

void WindowSwitcher::setTopInset(int topInset) { d->topInset = max(0, topInset); }

const WindowSwitcher::Config &WindowSwitcher::config() const noexcept { return d->config; }

bool WindowSwitcher::isOpen() const noexcept { return d->open; }

wl_output *WindowSwitcher::targetOutput() const noexcept { return d->open ? d->output : nullptr; }

bool WindowSwitcher::next(optional<Scope> scopeOpt, wl_output *output) {
    const Scope targetScope = scopeOpt.value_or(d->config.defaultScope);
    if (d->open) {
        if (d->scope != targetScope)
            return d->openSession(targetScope, output, +1, true);
        d->step(+1);
        return true;
    }
    return d->openSession(targetScope, output, +1, true);
}

bool WindowSwitcher::prev(optional<Scope> scopeOpt, wl_output *output) {
    const Scope targetScope = scopeOpt.value_or(d->config.defaultScope);
    if (d->open) {
        if (d->scope != targetScope)
            return d->openSession(targetScope, output, -1, true);
        d->step(-1);
        return true;
    }
    return d->openSession(targetScope, output, -1, true);
}

bool WindowSwitcher::toggle(optional<Scope> scopeOpt, wl_output *output) {
    const Scope targetScope = scopeOpt.value_or(d->config.defaultScope);
    if (d->open) {
        d->close();
        return true;
    }
    return d->openSession(targetScope, output, 0, false);
}

void WindowSwitcher::close() { d->close(); }

bool WindowSwitcher::onKeyboardEvent(const KeyboardEvent &event) {
    if (!d->open)
        return false;

    if (d->shortcutSession) {
        d->shortcutState.capture(event.modifiers);
        if (!event.pressed)
            d->shortcutState.capture(KeySymbol::modifierMask(event.sym));
    }

    if (!event.pressed && KeySymbol::isModifier(event.sym)) {
        if (d->shortcutSession &&
            d->shortcutState.noteRelease(KeySymbol::modifierMask(event.sym), event.modifiers)) {
            d->scheduleReleaseCheck();
        }
        return true;
    }

    if (!event.pressed || event.preedit)
        return true;

    if (KeySymbol::isEscape(event.sym)) {
        d->close();
        return true;
    }
    if (KeySymbol::isEnter(event.sym)) {
        d->confirmAndClose();
        return true;
    }
    if (event.sym == XKB_KEY_ISO_Left_Tab || (event.sym == XKB_KEY_Tab && (event.modifiers & KeyMod::Shift))) {
        d->step(-1);
        return true;
    }
    if (event.sym == XKB_KEY_Tab) {
        d->step(+1);
        return true;
    }
    if (KeySymbol::isRight(event.sym) || event.sym == XKB_KEY_l || event.sym == XKB_KEY_L) {
        d->stepGrid(+1, 0);
        return true;
    }
    if (KeySymbol::isLeft(event.sym) || event.sym == XKB_KEY_h || event.sym == XKB_KEY_H) {
        d->stepGrid(-1, 0);
        return true;
    }
    if (KeySymbol::isDown(event.sym) || event.sym == XKB_KEY_j || event.sym == XKB_KEY_J) {
        d->stepGrid(0, +1);
        return true;
    }
    if (KeySymbol::isUp(event.sym) || event.sym == XKB_KEY_k || event.sym == XKB_KEY_K) {
        d->stepGrid(0, -1);
        return true;
    }
    if (KeySymbol::isHome(event.sym)) {
        if (!d->items.empty()) {
            d->selectedIndex = 0;
            d->promoteSelectedInQueue();
            d->layoutDirty = true;
            if (d->surface)
                d->surface->requestUpdate();
        }
        return true;
    }
    if (KeySymbol::isEnd(event.sym)) {
        if (!d->items.empty()) {
            d->selectedIndex = int(d->items.size()) - 1;
            d->promoteSelectedInQueue();
            d->layoutDirty = true;
            if (d->surface)
                d->surface->requestUpdate();
        }
        return true;
    }
    if (KeySymbol::isBackspaceOrDelete(event.sym)) {
        d->closeSelectedWindow(d->selectedIndex);
        return true;
    }

    return true;
}

void WindowSwitcher::onKeyboardFocus(wl_surface *surface, bool entered) {
    if (!d->open || !d->surface || d->surface->wlSurface() != surface)
        return;
    d->hasKeyboardFocus = entered;
    trace("switcher_focus_event", "entered=%d shortcut=%d mods=%u", entered ? 1 : 0, d->shortcutSession ? 1 : 0,
          d->wayland.keyboardModifiers());
    if (entered && d->shortcutSession) {
        const uint32_t mods = d->wayland.keyboardModifiers();
        d->shortcutState.capture(mods);
        d->shortcutState.updateModifiers(mods);
        d->scheduleReleaseCheck();
    }
}

void WindowSwitcher::onKeyboardModifiers(uint32_t modifiers) {
    if (!d->open || !d->shortcutSession)
        return;
    const uint32_t prev = d->shortcutState.currentModifiers();
    const uint32_t released = (prev & ~modifiers) & ShortcutState::kModifierMask;
    if (released != 0 && d->shortcutState.noteRelease(released, modifiers)) {
        d->scheduleReleaseCheck();
    } else {
        d->shortcutState.updateModifiers(modifiers);
    }
}

bool WindowSwitcher::onPointerEvent(const PointerEvent &event) {
    if (!d->open || !d->surface || event.surface != d->surface->wlSurface())
        return false;

    const float sx = float(event.sx);
    const float sy = float(event.sy);

    switch (event.type) {
    case PointerEvent::Type::Enter:
    case PointerEvent::Type::Motion: {
        const int hit = d->hitTestCard(sx, sy);
        if (hit != d->hoveredIndex) {
            d->hoveredIndex = hit;
            d->surface->requestUpdate();
        }
        return true;
    }
    case PointerEvent::Type::Leave:
        if (d->hoveredIndex != -1) {
            d->hoveredIndex = -1;
            d->surface->requestUpdate();
        }
        return true;
    case PointerEvent::Type::Button:
        if (!event.pressed)
            return true;
        if (event.button == BTN_LEFT) {
            const int hit = d->hitTestCard(sx, sy);
            if (hit >= 0) {
                d->selectedIndex = hit;
                d->confirmAndClose();
            } else if (!d->pointInPanel(sx, sy)) {
                d->close();
            }
            return true;
        }
        if (event.button == BTN_MIDDLE) {
            const int hit = d->hitTestCard(sx, sy);
            if (hit >= 0)
                d->closeSelectedWindow(hit);
            return true;
        }
        if (event.button == BTN_RIGHT && !d->pointInPanel(sx, sy)) {
            d->close();
            return true;
        }
        return true;
    case PointerEvent::Type::Axis:
        if (event.axis == 0) {
            if (event.axisValue > 0.0)
                d->step(+1);
            else if (event.axisValue < 0.0)
                d->step(-1);
        }
        return true;
    }
    return true;
}

void WindowSwitcher::onNiriChanged() { d->onNiriChanged(); }

void WindowSwitcher::onAppsChanged() { d->onAppsChanged(); }

void WindowSwitcher::onOutputRemoved(wl_output *output) {
    if (d->open && output && d->output == output) {
        trace("switcher_output_removed", "");
        d->close();
    }
}

bool WindowSwitcher::parseScope(string_view text, Scope &out) noexcept {
    if (text.empty() || text == "all") {
        out = Scope::All;
        return true;
    }
    if (text == "workspace") {
        out = Scope::Workspace;
        return true;
    }
    if (text == "output") {
        out = Scope::Output;
        return true;
    }
    if (text == "app") {
        out = Scope::App;
        return true;
    }
    return false;
}

const char *WindowSwitcher::scopeName(Scope scope) noexcept {
    switch (scope) {
    case Scope::All: return "all";
    case Scope::Workspace: return "workspace";
    case Scope::Output: return "output";
    case Scope::App: return "app";
    }
    return "all";
}

bool WindowSwitcher::parseStyle(string_view text, Style &out) noexcept {
    if (text.empty() || text == "grid") {
        out = Style::Grid;
        return true;
    }
    if (text == "carousel") {
        out = Style::Carousel;
        return true;
    }
    if (text == "compact") {
        out = Style::Compact;
        return true;
    }
    if (text == "icons") {
        out = Style::Icons;
        return true;
    }
    return false;
}

const char *WindowSwitcher::styleName(Style style) noexcept {
    switch (style) {
    case Style::Grid: return "grid";
    case Style::Carousel: return "carousel";
    case Style::Compact: return "compact";
    case Style::Icons: return "icons";
    }
    return "grid";
}
