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
// Choreography mirrors the lock-screen password control:
//   Enter: rise from below the screen edge as a 68px icon pill -> expand symmetrically to full card.
//   Exit:  collapse symmetrically back to the 68px icon pill -> accelerate down past the screen edge.
class OsdOverlay final : public Surface {
    enum class Phase : uint8_t { Rising, Expanding, Active, Collapsing, Falling, Done };

    Controls &host;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    Node root;
    Node *card = nullptr;
    RectNode *shadow = nullptr;
    Box *bg = nullptr;
    Box *accentBar = nullptr;
    Node *iconNode = nullptr;
    Node *contentClip = nullptr;
    Box *track = nullptr;
    Box *fill = nullptr;

    OsdContent content;
    lazer::Look look;
    Phase phase = Phase::Done;
    long long phaseStartUs = 0;
    long long hideAtUs = 0;
    lazer::Tween riseTween;     // 0 = below screen edge, 1 = seated
    lazer::Tween expandTween;   // 0 = 68px icon pill, 1 = full width
    lazer::Tween widthTween;    // smooth width transitions between value/status cards while expanded
    lazer::Tween progressTween; // smooth progress bar fill

    float expandedW = 268.f;
    float cardH = 52.f;
    float iconW = 20.f;
    float iconH = 20.f;
    float expandedIconCenterX = 29.f;
    int appliedBottomMargin = -1;
    bool dirty = true;
    bool moving = false;
    bool reduce = false;
    bool hasShown = false;

    static constexpr float kSurfW = 360.f;
    static constexpr float kBottomGap = 48.f;
    static constexpr float kTopPad = 24.f;
    static constexpr float kCollapsedW = 68.f;
    static constexpr float kValueCardW = 268.f;
    static constexpr float kValueCardH = 52.f;
    static constexpr float kStatusCardH = 48.f;
    static constexpr float kStatusMinW = 148.f;
    static constexpr float kStatusMaxW = 320.f;
    static constexpr float kSurfH = kBottomGap + kValueCardH + kTopPad;
    static constexpr float kBarX = 50.f;
    static constexpr float kValueColW = 50.f;
    static constexpr float kRightPad = 16.f;
    static constexpr float kBarGap = 12.f;
    static constexpr float kBarW = kValueCardW - kBarX - kValueColW - kRightPad - kBarGap;
    static constexpr float kBarH = 6.f;

    // Lock-control inspired two-stage timing (ms).
    static constexpr float kRiseMs = 240.f;          // rise from below bottom edge (OutQuint)
    static constexpr float kExpandDelayMs = 80.f;    // overlap: start expanding once pill clears edge
    static constexpr float kExpandMs = 180.f;        // pill 68px -> full width (OutQuint)
    static constexpr float kWidthSwitchMs = 160.f;   // in-place width change between kinds (OutQuint)
    static constexpr float kCollapseMs = 160.f;      // full width -> 68px pill (OutQuint)
    static constexpr float kFallDelayMs = 110.f;     // start falling right as pill finishes closing
    static constexpr float kFallMs = 210.f;          // fall past bottom edge (InQuad)
    static constexpr float kProgressMs = 110.f;      // progress fill glide (OutCubic)
    static constexpr long long kHoldUs = 1'500'000;

    int computeBottomMargin() const;
    void applyBottomMargin();
    void rebuild(Renderer &r);
    void applyGeometry();
    void prepare();
    void onFrameCallbackDone() override;

  public:
    OsdOverlay(Controls &host, WaylandConnection &wayland, RenderContext &context, wl_output *target = nullptr);
    ~OsdOverlay() override;

    wl_output *targetOutput() const { return output; }
    bool isClosing() const { return phase == Phase::Collapsing || phase == Phase::Falling || phase == Phase::Done; }
    bool isFinished() const { return phase == Phase::Done; }
    bool isVisible() const { return !isClosing(); }
    long long due() const { return isVisible() ? hideAtUs : 0; }

    bool initialize() override;
    void show(const OsdContent &next);
    void hide(bool immediate = false);
    void refresh();
    void tick();
};
