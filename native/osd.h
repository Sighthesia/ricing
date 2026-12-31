#pragma once
#include "feedback.h"
#include <cstdint>
#include <optional>
#include <string>

class Controls;

enum class OsdKind : uint8_t {
    Volume,
    Microphone,
    Brightness,
    PowerProfile,
    Dnd,
    Bluetooth,
    Wifi,
    Media,
    LockKeys,
    KeyboardLayout,
    KeyboardBacklight,
    Custom,
};

struct OsdContent {
    OsdKind kind = OsdKind::Volume;
    std::string icon;
    std::string label;
    std::string value;
    float progress = 0.f;
    bool showProgress = true;
    bool overLimit = false;
    bool inactive = false;

    static OsdContent custom(std::string icon, std::string value, std::optional<float> progress = std::nullopt,
                             bool inactive = false);
};

// Lightweight click-through Overlay OSD managed by Controls.
// Motion reuses Niri's window-open Squash & Stretch harmonic spring (bottom-up rise +
// scale from 0.36 -> 1.0 around bottom-biased pivot, mirrored scale-down + drop on exit,
// zero container opacity fade; local icon swap uses subtle crossfade).
class OsdOverlay final : public Surface {
    Controls &host;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    Node root;
    Node *card = nullptr;
    RectNode *shadow = nullptr;
    Box *bg = nullptr;
    Box *accentBar = nullptr;
    Node *iconNode = nullptr;
    Node *prevIconNode = nullptr;
    Node *contentClip = nullptr;
    Box *track = nullptr;
    Box *fill = nullptr;

    OsdContent content;
    lazer::Look look;
    lazer::Spring openSpring{.spec = lazer::springWindowOpen};
    lazer::Tween closeTween;
    lazer::Tween widthTween;
    lazer::Tween progressTween;
    lazer::Tween iconFadeTween;

    std::string currentIconName;
    std::string prevIconName;
    Color prevIconColor{};
    float prevIconSize = 20.f;
    bool prevIconActive = false;

    long long hideAtUs = 0;
    float targetW = 268.f;
    float cardH = 52.f;
    float iconW = 20.f;
    float iconH = 20.f;
    float prevIconW = 20.f;
    float prevIconH = 20.f;
    float iconCenterX = 29.f;
    int appliedEdgeMargin = -1;
    bool appliedTopAnchor = true;
    bool closing = false;
    bool finished = false;
    bool dirty = true;
    bool moving = false;
    bool reduce = false;
    bool hasShown = false;

    static constexpr float kSurfW = 380.f;
    static constexpr float kEdgeGap = 24.f;
    static constexpr float kOuterPad = 28.f;
    static constexpr float kValueCardW = 268.f;
    static constexpr float kValueCardH = 52.f;
    static constexpr float kStatusCardH = 48.f;
    static constexpr float kStatusMinW = 148.f;
    static constexpr float kStatusMaxW = 320.f;
    static constexpr float kSurfH = kEdgeGap + kValueCardH + kOuterPad;
    static constexpr float kBarX = 50.f;
    static constexpr float kValueColW = 50.f;
    static constexpr float kRightPad = 16.f;
    static constexpr float kBarGap = 12.f;
    static constexpr float kBarW = kValueCardW - kBarX - kValueColW - kRightPad - kBarGap;
    static constexpr float kBarH = 6.f;

    static constexpr float kScale0 = 0.36f;
    static constexpr float kExitMs = 200.f;
    static constexpr float kWidthSwitchMs = 160.f;
    static constexpr float kProgressMs = 110.f;
    static constexpr float kIconCrossfadeMs = 140.f;
    static constexpr long long kHoldUs = 1'500'000;

    bool isTop() const;
    int computeEdgeMargin(bool top) const;
    void applyAnchorAndMargin();
    void rebuild(Renderer &r);
    void applyGeometry();
    void prepare();
    void onFrameCallbackDone() override;

  public:
    OsdOverlay(Controls &host, WaylandConnection &wayland, RenderContext &context, wl_output *target = nullptr);
    ~OsdOverlay() override;

    wl_output *targetOutput() const { return output; }
    bool isClosing() const { return closing; }
    bool isFinished() const { return finished; }
    bool isVisible() const { return !closing && !finished; }
    long long due() const { return isVisible() ? hideAtUs : 0; }

    bool initialize() override;
    void show(const OsdContent &next);
    void hide(bool immediate = false);
    void refresh();
    void tick();
};
