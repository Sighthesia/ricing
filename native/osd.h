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
class OsdOverlay final : public Surface {
    Controls &host;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    Node root;
    Node *card = nullptr;
    RectNode *shadow = nullptr;
    Box *bg = nullptr;
    Box *accentBar = nullptr;
    Box *track = nullptr;
    Box *fill = nullptr;
    OsdContent content;
    lazer::Look look;
    lazer::Tween reveal;
    lazer::Tween progressTween;
    long long hideAtUs = 0;
    int appliedBottomMargin = -1;
    bool closing = false;
    bool finished = false;
    bool dirty = true;
    bool moving = false;
    bool reduce = false;
    bool hasShown = false;

    static constexpr float kSurfW = 360.f;
    static constexpr float kSurfH = 96.f;
    static constexpr float kPadX = 20.f;
    static constexpr float kPadY = 20.f;
    static constexpr float kValueCardW = 268.f;
    static constexpr float kValueCardH = 52.f;
    static constexpr float kStatusCardH = 48.f;
    static constexpr float kStatusMinW = 136.f;
    static constexpr float kStatusMaxW = 320.f;
    static constexpr float kBarX = 50.f;
    static constexpr float kValueColW = 50.f;
    static constexpr float kRightPad = 16.f;
    static constexpr float kBarGap = 12.f;
    static constexpr float kBarW = kValueCardW - kBarX - kValueColW - kRightPad - kBarGap;
    static constexpr float kBarH = 6.f;
    static constexpr float kEnterMs = 150.f;
    static constexpr float kLeaveMs = 200.f;
    static constexpr float kProgressMs = 110.f;
    static constexpr long long kHoldUs = 1'500'000;

    int computeBottomMargin() const;
    void applyBottomMargin();
    void rebuild(Renderer &r);
    void prepare();
    void onFrameCallbackDone() override;

  public:
    OsdOverlay(Controls &host, WaylandConnection &wayland, RenderContext &context, wl_output *target = nullptr);
    ~OsdOverlay() override;

    wl_output *targetOutput() const { return output; }
    bool isClosing() const { return closing; }
    bool isFinished() const { return finished; }
    bool isVisible() const { return !closing && !finished; }
    long long due() const { return (!closing && !finished) ? hideAtUs : 0; }

    bool initialize() override;
    void show(const OsdContent &next);
    void hide(bool immediate = false);
    void refresh();
    void tick();
};
