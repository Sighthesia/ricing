#pragma once

#include "core/timer_manager.h"
#include "wayland/wayland_connection.h"
#include "wayland/wayland_extension.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct zwlr_screencopy_manager_v1;
struct wl_output;

class ScreencopyExtension final : public WaylandExtension {
  public:
    explicit ScreencopyExtension(WaylandConnection &) {}
    void onGlobal(wl_registry *registry, std::uint32_t name, std::string_view interface,
                  std::uint32_t version) override;
    void releaseGlobals() override;
    zwlr_screencopy_manager_v1 *manager = nullptr;
};

namespace capture {

struct LogicalRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    bool valid() const noexcept { return width >= 2 && height >= 2; }
    bool operator==(const LogicalRect &) const = default;
};

struct PixelImage {
    int width = 0;
    int height = 0;
    bool yInvert = false;
    std::vector<std::uint8_t> rgba;

    bool empty() const noexcept { return width <= 0 || height <= 0 || rgba.empty(); }
};

struct FrozenOutput {
    wl_output *output = nullptr;
    std::string connectorName;
    int logicalX = 0;
    int logicalY = 0;
    int logicalWidth = 0;
    int logicalHeight = 0;
    int modeWidth = 0;
    int modeHeight = 0;
    double scale = 1.0;
    PixelImage image;
};

struct RegionPieceRatio {
    int cropWidth = 0;
    int cropHeight = 0;
    int outputWidth = 0;
    int outputLogicalWidth = 0;
    int outputHeight = 0;
    int outputLogicalHeight = 0;
    double outputScale = 1.0;
};

struct RegionCanvasSize {
    int width = 0;
    int height = 0;
};

// Pixels along one axis for logical span [lo, hi), matching crop floor/ceil/clamp
// bounds so badges report the saved image's exact dimensions.
constexpr int deviceSelectionExtent(int lo, int hi, double scale, int frameExtent) {
    const int start = std::clamp(static_cast<int>(std::floor(lo * scale)), 0, frameExtent);
    const int end = std::clamp(static_cast<int>(std::ceil(hi * scale)), 0, frameExtent);
    return std::max(0, end - start);
}

constexpr double devicePixelsPerLogicalUnit(int modeExtent, int logicalExtent, double resolvedOutputScale) {
    if (modeExtent > 0 && logicalExtent > 0)
        return static_cast<double>(modeExtent) / static_cast<double>(logicalExtent);
    return resolvedOutputScale > 1.0 ? resolvedOutputScale : 1.0;
}

constexpr RegionCanvasSize regionCanvasSize(int selectionWidth, int selectionHeight,
                                            std::span<const RegionPieceRatio> pieces) {
    if (pieces.size() == 1)
        return {pieces[0].cropWidth, pieces[0].cropHeight};
    if (pieces.empty())
        return {};
    double density = 1.0;
    for (const auto &piece : pieces) {
        density = std::max(density,
                           devicePixelsPerLogicalUnit(piece.outputWidth, piece.outputLogicalWidth, piece.outputScale));
        density = std::max(density, devicePixelsPerLogicalUnit(piece.outputHeight, piece.outputLogicalHeight,
                                                               piece.outputScale));
    }
    return {
        static_cast<int>(std::ceil(static_cast<double>(selectionWidth) * density)),
        static_cast<int>(std::ceil(static_cast<double>(selectionHeight) * density)),
    };
}

// Single-output asynchronous wlr-screencopy capture oriented to logical output space.
class ScreencopyCapture {
  public:
    using Completion = std::function<void(std::optional<PixelImage>, std::string error)>;

    explicit ScreencopyCapture(WaylandConnection &wayland);
    ~ScreencopyCapture();
    ScreencopyCapture(const ScreencopyCapture &) = delete;
    ScreencopyCapture &operator=(const ScreencopyCapture &) = delete;

    bool available() const noexcept;
    bool busy() const noexcept { return busy_; }

    void capture(wl_output *output, std::optional<LogicalRect> region, bool overlayCursor, Completion onComplete);
    void cancel();

    WaylandConnection &wayland() noexcept { return wayland_; }
    void fail(std::string error);
    void finish(PixelImage image);

  private:
    struct Pending;
    void destroyPending();

    WaylandConnection &wayland_;
    ScreencopyExtension &ext_;
    Timer timeout_;
    wl_output *targetOutput_ = nullptr;
    bool busy_ = false;
    Completion onComplete_;
    std::unique_ptr<Pending> pending_;
};

// Concurrent multi-output capture: captures every requested wl_output in parallel
// so freezing multi-monitor desktops takes a single compositor frame.
class MultiOutputCapture {
  public:
    using Completion = std::function<void(std::vector<FrozenOutput>, std::string error)>;

    explicit MultiOutputCapture(WaylandConnection &wayland);
    ~MultiOutputCapture();
    MultiOutputCapture(const MultiOutputCapture &) = delete;
    MultiOutputCapture &operator=(const MultiOutputCapture &) = delete;

    bool available() const noexcept;
    bool busy() const noexcept { return active_; }

    void captureAll(bool overlayCursor, Completion onComplete);
    void captureOutputs(std::vector<wl_output *> outputs, bool overlayCursor, Completion onComplete);
    void cancel();

  private:
    struct Slot {
        wl_output *output = nullptr;
        std::unique_ptr<ScreencopyCapture> capture;
        std::optional<PixelImage> image;
        bool done = false;
    };

    void checkComplete();

    WaylandConnection &wayland_;
    bool active_ = false;
    std::string firstError_;
    Completion onComplete_;
    std::vector<std::unique_ptr<Slot>> slots_;
};

void orientImageToOutput(PixelImage &image, const WaylandOutput &output);

std::optional<PixelImage> cropOutputImage(const PixelImage &source, int logicalWidth, int logicalHeight,
                                          LogicalRect localRegion);

std::optional<PixelImage> composeGlobalRegion(const std::vector<FrozenOutput> &frozen, LogicalRect globalRegion);

std::optional<PixelImage> stitchFrozenOutputs(const std::vector<FrozenOutput> &frozen);

PixelImage makeThumbnailRgba(const PixelImage &source, int maxDimension);

} // namespace capture
