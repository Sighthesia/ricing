#pragma once

#include "screencopy.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace capture {

struct OcrOptions {
    std::string backend = "auto";   // "auto", "tesseract", "command"
    std::string language = "auto";  // "auto", "chi_sim+eng", "eng", etc.
    std::string psm = "auto";       // "auto", "3", "6", "7", "11"
    std::string customCommand;
    bool cleanCjkSpaces = true;
};

struct OcrCapabilities {
    bool probed = false;
    bool hasTesseract = false;
    std::vector<std::string> tesseractLangs;
    std::string tesseractPath;
};

struct OcrResult {
    std::uint64_t requestId = 0;
    bool ok = false;
    std::string text;
    std::string engineLabel;  // e.g. "Tesseract · eng" or "自定义命令"
    std::string resolvedLang;
    std::string usedPsm;
    std::string detectedUrl;
    std::string hint;   // Non-fatal hint (e.g. missing chi_sim pack)
    std::string error;  // Fatal error when !ok
    int elapsedMs = 0;
};

// Optional, non-blocking OCR worker service. Zero hard library dependency on
// libtesseract or ImageMagick: preprocesses pixels in C++23 and invokes
// tesseract or a user-configured CLI command off the Wayland main loop.
class OcrService {
  public:
    OcrService();
    ~OcrService();
    OcrService(const OcrService &) = delete;
    OcrService &operator=(const OcrService &) = delete;

    int fd() const noexcept { return wakeFd_; }
    bool busy() const noexcept { return busy_.load(std::memory_order_acquire); }

    // Triggers an asynchronous probe of installed OCR engines & languages.
    void probeAsync();
    OcrCapabilities capabilities() const;

    // Queues a new OCR request (cancels any superseded pending request).
    // Returns the monotonically increasing requestId.
    std::uint64_t submit(PixelImage image, OcrOptions options);
    void cancel();

    // Drains eventfd and returns completed result if ready.
    std::optional<OcrResult> drain(bool *capsUpdatedOut = nullptr);

  private:
    struct Job {
        std::uint64_t id = 0;
        PixelImage image;
        OcrOptions options;
    };

    void workerLoop(std::stop_token stop);
    OcrCapabilities probeNow();
    OcrResult runJob(const Job &job, const OcrCapabilities &caps, std::stop_token stop);
    void notifyMain();

    int wakeFd_ = -1;
    std::atomic<bool> busy_{false};
    std::atomic<std::uint64_t> activeGeneration_{0};

    mutable std::mutex mutex_;
    std::condition_variable_any cv_;
    bool probeRequested_ = false;
    bool capsDirty_ = false;
    OcrCapabilities caps_;
    std::optional<Job> pendingJob_;
    std::optional<OcrResult> finishedResult_;

    std::jthread worker_;
};

} // namespace capture
