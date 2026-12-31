#pragma once

#include "feedback.h"
#include "ocr_service.h"
#include "panel.h"
#include "region_detect.h"
#include "screencopy.h"
#include "screenshot_annotate.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace capture {

enum class OverlayMode : std::uint8_t {
    Region,
    OcrRegion,
    ColorPick,
};

enum class OverlayAction : std::uint8_t {
    Cancel,
    Done,
    ForceCopy,
    ForceSave,
    RunOcr,
    PickColor,
};

struct OverlayConfig {
    bool freezeScreen = true;
    bool smartDetect = true;
    bool confirmRegion = true;
    bool showMagnifier = true;
    bool showDimensions = true;
    bool hintTop = true;
    bool ocrEnabled = true;
    float dimOpacity = 0.58f;
    float borderWidth = 2.f;
};

struct OverlayCompletion {
    OverlayAction action = OverlayAction::Cancel;
    std::optional<LogicalRect> region;
    AnnotationDoc annotations;
    std::uint8_t pickedR = 0;
    std::uint8_t pickedG = 0;
    std::uint8_t pickedB = 0;
};

// Multi-output frozen-screen interactive screenshot selector featuring:
//  - Smart window / pane / UI-element detection with wheel/Tab hierarchy cycling
//  - Manual drag, 8-handle resize, interior move, magnetic edge snapping (Alt bypasses)
//  - Pixel magnifier & hex color loupe
//  - Built-in lightweight annotation tools (rect, arrow, line, brush, highlighter, mosaic)
//  - Optional OCR trigger button & hotkey ('O')
class ScreenshotOverlay {
  public:
    using CompleteCallback = std::function<void(OverlayCompletion)>;
    using RedetectCallback = std::function<DetectedScene(bool sensitive)>;

    ScreenshotOverlay(WaylandConnection &wayland, RenderContext &renderContext);
    ~ScreenshotOverlay();
    ScreenshotOverlay(const ScreenshotOverlay &) = delete;
    ScreenshotOverlay &operator=(const ScreenshotOverlay &) = delete;

    void setLook(const lazer::Look &look);
    void setCompleteCallback(CompleteCallback cb);
    void setRedetectCallback(RedetectCallback cb);

    void begin(OverlayMode mode, const OverlayConfig &config, std::vector<FrozenOutput> frozen,
               DetectedScene detected, std::optional<LogicalRect> initialRegion = std::nullopt,
               wl_output *preferredOutput = nullptr);
    void cancel();
    bool isActive() const noexcept;
    bool isClosing() const noexcept;

    // Transfers frozen output buffers back to the service on completion so
    // cropping happens without extra copies.
    std::vector<FrozenOutput> takeFrozenOutputs();
    const std::vector<FrozenOutput> &frozenOutputs() const;

    bool onPointerEvent(const PointerEvent &event);
    bool onKeyboardEvent(const KeyboardEvent &event);
    void onOutputRemoved(wl_output *output);
    void tick();
    int timeoutMs() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Floating osu!lazer OCR result card with thumbnail preview, scrollable text,
// PSM/language quick-retry on the same captured pixels, copy, save, URL open,
// and re-capture actions.
class OcrResultOverlay {
  public:
    struct Callbacks {
        std::function<void(const std::string &text)> onCopyText;
        std::function<void()> onSaveImage;
        std::function<void(const std::string &url)> onOpenUrl;
        std::function<void(const std::string &psm, const std::string &lang)> onRetry;
        std::function<void()> onRecapture;
        std::function<void()> onClose;
    };

    OcrResultOverlay(WaylandConnection &wayland, RenderContext &renderContext);
    ~OcrResultOverlay();
    OcrResultOverlay(const OcrResultOverlay &) = delete;
    OcrResultOverlay &operator=(const OcrResultOverlay &) = delete;

    void setLook(const lazer::Look &look);
    void setCallbacks(Callbacks callbacks);

    void openLoading(wl_output *targetOutput, PixelImage thumbnail, int srcW, int srcH,
                     const std::string &activePsm, const std::string &activeLang,
                     std::vector<std::string> availableLangs,
                     std::optional<LogicalRect> anchorRegion = std::nullopt);
    void applyResult(const OcrResult &result, bool autoCopied);
    void close();
    bool isActive() const noexcept;

    bool onPointerEvent(const PointerEvent &event);
    bool onKeyboardEvent(const KeyboardEvent &event);
    void onKeyboardFocus(wl_surface *surface, bool entered);
    void onOutputRemoved(wl_output *output);
    void tick();
    int timeoutMs() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace capture
