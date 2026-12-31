#pragma once

#include "feedback.h"
#include "niri.h"
#include "notices.h"
#include "ocr_service.h"
#include "region_detect.h"
#include "screencopy.h"
#include "screenshot_overlay.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace capture {

struct ScreenshotSettings {
    bool freezeScreen = true;
    bool smartDetect = true;
    bool confirmRegion = true;
    bool rememberLastRegion = false;
    bool showMagnifier = true;
    bool showDimensions = true;
    bool hintTop = true;
    bool showCursor = false;
    float dimOpacity = 0.58f;

    bool saveToFile = true;
    bool copyToClipboard = true;
    std::string directory;
    std::string filenamePattern = "screenshot_%Y%m%d_%H%M%S";
    bool appendModeSuffix = true;
    std::string format = "png"; // "png", "webp", "jpeg", "jxl"
    int quality = 90;
    bool pipeToCommand = false;
    std::string pipeCommand;

    bool ocrEnabled = true;
    std::string ocrBackend = "auto";  // "auto", "tesseract", "command"
    std::string ocrLanguage = "auto"; // "auto", "chi_sim+eng", "eng", ...
    std::string ocrPsm = "auto";      // "auto", "3", "6", "7", "11"
    bool ocrAutoCopy = true;
    bool ocrShowResult = true;
    std::string ocrCommand;

    bool operator==(const ScreenshotSettings &) const = default;
};

// Coordinates Wayland wlr-screencopy captures, smart region/window detection,
// interactive overlay, off-main-thread encoding/saving/clipboard/pipe delivery,
// optional OCR, and rich local notifications.
class ScreenshotService {
  public:
    ScreenshotService(WaylandConnection &wayland, RenderContext &renderContext, Niri &niri);
    ~ScreenshotService();
    ScreenshotService(const ScreenshotService &) = delete;
    ScreenshotService &operator=(const ScreenshotService &) = delete;

    void setSettings(const ScreenshotSettings &settings);
    const ScreenshotSettings &settings() const noexcept;
    void setLook(const lazer::Look &look);
    void setNotices(Notices *notices);
    void setInsetsProvider(std::function<std::vector<OutputInsets>()> provider);
    void setBeforeCaptureHook(std::function<void()> hook);
    void setOnOcrCapabilitiesChanged(std::function<void()> hook);

    bool available() const noexcept;
    bool busy() const noexcept;
    bool overlayActive() const noexcept;
    std::string statusString() const;

    OcrCapabilities ocrCapabilities() const;
    void probeOcrAsync();

    // Capture triggers (set delayAfterHide=true when triggered from an open popup/launcher).
    bool startRegion(wl_output *preferred = nullptr, bool delayAfterHide = false);
    bool startFullscreen(wl_output *target = nullptr, bool delayAfterHide = false);
    bool startAllOutputs(bool delayAfterHide = false);
    bool startWindow(wl_output *preferred = nullptr, bool delayAfterHide = false);
    bool startOcrRegion(wl_output *preferred = nullptr, bool delayAfterHide = false);
    bool startOcrFullscreen(wl_output *target = nullptr, bool delayAfterHide = false);
    bool startColorPick(wl_output *preferred = nullptr, bool delayAfterHide = false);
    void cancel();

    // Dispatches notification action clicks for local:screenshot:* entries.
    void handleNotificationAction(const std::string &key, const std::string &action);

    // Event-loop integration.
    void addPoll(std::vector<pollfd> &fds) const;
    void dispatch(const std::vector<pollfd> &fds);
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
