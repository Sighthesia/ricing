#include "screencopy.h"

#include "render/core/image_resize.h"
#include "wlr-screencopy-client-protocol.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <wayland-client-protocol.h>

void ScreencopyExtension::onGlobal(wl_registry *registry, std::uint32_t name, std::string_view interface,
                                   std::uint32_t version) {
    if (interface == zwlr_screencopy_manager_v1_interface.name && !manager) {
        manager = static_cast<zwlr_screencopy_manager_v1 *>(
            wl_registry_bind(registry, name, &zwlr_screencopy_manager_v1_interface, std::min(3u, version)));
    }
}

void ScreencopyExtension::releaseGlobals() {
    if (manager)
        zwlr_screencopy_manager_v1_destroy(manager);
    manager = nullptr;
}

namespace capture {
namespace {

void destroyShm(wl_shm_pool *&pool, wl_buffer *&buffer, void *&mapped, std::size_t &size, int &fd) {
    if (buffer) {
        wl_buffer_destroy(buffer);
        buffer = nullptr;
    }
    if (pool) {
        wl_shm_pool_destroy(pool);
        pool = nullptr;
    }
    if (mapped != MAP_FAILED) {
        munmap(mapped, size);
        mapped = MAP_FAILED;
        size = 0;
    }
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
}

int createAnonFile(std::size_t size) {
    const int fd = memfd_create("afloat-screencopy", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0)
        return -1;
    if (ftruncate(fd, static_cast<off_t>(size)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int bppFromStride(int width, int stride) {
    if (width <= 0 || stride <= 0)
        return 0;
    if (stride >= width * 4)
        return 4;
    if (stride >= width * 3)
        return 3;
    return 0;
}

bool isPacked2101010(std::uint32_t format) {
    switch (format) {
    case WL_SHM_FORMAT_XRGB2101010:
    case WL_SHM_FORMAT_ARGB2101010:
    case WL_SHM_FORMAT_XBGR2101010:
    case WL_SHM_FORMAT_ABGR2101010:
    case WL_SHM_FORMAT_RGBX1010102:
    case WL_SHM_FORMAT_RGBA1010102:
    case WL_SHM_FORMAT_BGRX1010102:
    case WL_SHM_FORMAT_BGRA1010102:
        return true;
    default:
        return false;
    }
}

void decodePacked2101010(const std::uint8_t *px, std::uint32_t format, std::uint8_t *dst) {
    const std::uint32_t v = static_cast<std::uint32_t>(px[0]) | (static_cast<std::uint32_t>(px[1]) << 8) |
                            (static_cast<std::uint32_t>(px[2]) << 16) | (static_cast<std::uint32_t>(px[3]) << 24);
    std::uint32_t r10 = 0, g10 = 0, b10 = 0, a2 = 3;
    bool hasAlpha = false;
    switch (format) {
    case WL_SHM_FORMAT_ARGB2101010:
        hasAlpha = true;
        [[fallthrough]];
    case WL_SHM_FORMAT_XRGB2101010:
        a2 = (v >> 30) & 0x3U;
        r10 = (v >> 20) & 0x3FFU;
        g10 = (v >> 10) & 0x3FFU;
        b10 = v & 0x3FFU;
        break;
    case WL_SHM_FORMAT_ABGR2101010:
        hasAlpha = true;
        [[fallthrough]];
    case WL_SHM_FORMAT_XBGR2101010:
        a2 = (v >> 30) & 0x3U;
        b10 = (v >> 20) & 0x3FFU;
        g10 = (v >> 10) & 0x3FFU;
        r10 = v & 0x3FFU;
        break;
    case WL_SHM_FORMAT_RGBA1010102:
        hasAlpha = true;
        [[fallthrough]];
    case WL_SHM_FORMAT_RGBX1010102:
        r10 = (v >> 22) & 0x3FFU;
        g10 = (v >> 12) & 0x3FFU;
        b10 = (v >> 2) & 0x3FFU;
        a2 = v & 0x3U;
        break;
    case WL_SHM_FORMAT_BGRA1010102:
        hasAlpha = true;
        [[fallthrough]];
    case WL_SHM_FORMAT_BGRX1010102:
        b10 = (v >> 22) & 0x3FFU;
        g10 = (v >> 12) & 0x3FFU;
        r10 = (v >> 2) & 0x3FFU;
        a2 = v & 0x3U;
        break;
    default:
        break;
    }
    dst[0] = static_cast<std::uint8_t>(r10 >> 2);
    dst[1] = static_cast<std::uint8_t>(g10 >> 2);
    dst[2] = static_cast<std::uint8_t>(b10 >> 2);
    dst[3] = hasAlpha ? static_cast<std::uint8_t>(a2 * 0x55U) : 255;
}

bool convertShmToRgba(const std::uint8_t *src, int width, int height, int stride, std::uint32_t format,
                      std::vector<std::uint8_t> &out) {
    const int bpp = bppFromStride(width, stride);
    if (bpp == 0)
        return false;
    const bool packed = bpp == 4 && isPacked2101010(format);
    out.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
    for (int y = 0; y < height; ++y) {
        const auto *row = src + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
        auto *dst = out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4U;
        for (int x = 0; x < width; ++x) {
            if (bpp == 3) {
                const auto *px = row + static_cast<std::size_t>(x) * 3U;
                dst[0] = px[0];
                dst[1] = px[1];
                dst[2] = px[2];
                dst[3] = 255;
            } else if (packed) {
                decodePacked2101010(row + static_cast<std::size_t>(x) * 4U, format, dst);
            } else {
                const auto *px = row + static_cast<std::size_t>(x) * 4U;
                if (format == WL_SHM_FORMAT_ARGB8888 || format == WL_SHM_FORMAT_XRGB8888) {
                    dst[0] = px[2];
                    dst[1] = px[1];
                    dst[2] = px[0];
                    dst[3] = format == WL_SHM_FORMAT_XRGB8888 ? 255 : px[3];
                } else if (format == WL_SHM_FORMAT_ABGR8888 || format == WL_SHM_FORMAT_XBGR8888) {
                    dst[0] = px[0];
                    dst[1] = px[1];
                    dst[2] = px[2];
                    dst[3] = format == WL_SHM_FORMAT_XBGR8888 ? 255 : px[3];
                } else {
                    dst[0] = px[0];
                    dst[1] = px[1];
                    dst[2] = px[2];
                    dst[3] = 255;
                }
            }
            dst += 4;
        }
    }
    return true;
}

void flipHorizontal(PixelImage &image) {
    const int w = image.width, h = image.height;
    for (int y = 0; y < h; ++y) {
        auto *row = image.rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4U;
        for (int x = 0; x < w / 2; ++x) {
            auto *l = row + static_cast<std::size_t>(x) * 4U;
            auto *r = row + static_cast<std::size_t>(w - 1 - x) * 4U;
            for (int c = 0; c < 4; ++c)
                std::swap(l[c], r[c]);
        }
    }
}

void flipVertical(PixelImage &image) {
    const int w = image.width, h = image.height;
    const std::size_t rowBytes = static_cast<std::size_t>(w) * 4U;
    std::vector<std::uint8_t> tmp(rowBytes);
    for (int y = 0; y < h / 2; ++y) {
        auto *top = image.rgba.data() + static_cast<std::size_t>(y) * rowBytes;
        auto *bot = image.rgba.data() + static_cast<std::size_t>(h - 1 - y) * rowBytes;
        std::memcpy(tmp.data(), top, rowBytes);
        std::memcpy(top, bot, rowBytes);
        std::memcpy(bot, tmp.data(), rowBytes);
    }
}

void rotateCw90(PixelImage &image) {
    const int sw = image.width, sh = image.height;
    const int dw = sh, dh = sw;
    std::vector<std::uint8_t> rot(static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 4U);
    for (int sy = 0; sy < sh; ++sy) {
        for (int sx = 0; sx < sw; ++sx) {
            const int dx = sh - 1 - sy;
            const int dy = sx;
            const auto *s = image.rgba.data() +
                            (static_cast<std::size_t>(sy) * static_cast<std::size_t>(sw) + sx) * 4U;
            auto *d = rot.data() + (static_cast<std::size_t>(dy) * static_cast<std::size_t>(dw) + dx) * 4U;
            std::memcpy(d, s, 4U);
        }
    }
    image.width = dw;
    image.height = dh;
    image.rgba = std::move(rot);
}

void rotate180(PixelImage &image) {
    const std::size_t total = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height);
    for (std::size_t i = 0; i < total / 2; ++i) {
        auto *a = image.rgba.data() + i * 4U;
        auto *b = image.rgba.data() + (total - 1 - i) * 4U;
        for (int c = 0; c < 4; ++c)
            std::swap(a[c], b[c]);
    }
}

void rotateCw270(PixelImage &image) {
    const int sw = image.width, sh = image.height;
    const int dw = sh, dh = sw;
    std::vector<std::uint8_t> rot(static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 4U);
    for (int sy = 0; sy < sh; ++sy) {
        for (int sx = 0; sx < sw; ++sx) {
            const int dx = sy;
            const int dy = sw - 1 - sx;
            const auto *s = image.rgba.data() +
                            (static_cast<std::size_t>(sy) * static_cast<std::size_t>(sw) + sx) * 4U;
            auto *d = rot.data() + (static_cast<std::size_t>(dy) * static_cast<std::size_t>(dw) + dx) * 4U;
            std::memcpy(d, s, 4U);
        }
    }
    image.width = dw;
    image.height = dh;
    image.rgba = std::move(rot);
}

void applyTransform(PixelImage &image, std::int32_t transform) {
    switch (transform) {
    case WL_OUTPUT_TRANSFORM_90:
        rotateCw90(image);
        break;
    case WL_OUTPUT_TRANSFORM_180:
        rotate180(image);
        break;
    case WL_OUTPUT_TRANSFORM_270:
        rotateCw270(image);
        break;
    case WL_OUTPUT_TRANSFORM_FLIPPED:
        flipHorizontal(image);
        break;
    case WL_OUTPUT_TRANSFORM_FLIPPED_90:
        flipHorizontal(image);
        rotateCw90(image);
        break;
    case WL_OUTPUT_TRANSFORM_FLIPPED_180:
        flipVertical(image);
        break;
    case WL_OUTPUT_TRANSFORM_FLIPPED_270:
        flipHorizontal(image);
        rotateCw270(image);
        break;
    default:
        break;
    }
}

void blitRgba(PixelImage &canvas, int destX, int destY, const PixelImage &src) {
    if (destX < 0 || destY < 0 || src.empty())
        return;
    const int cw = std::min(src.width, canvas.width - destX);
    const int ch = std::min(src.height, canvas.height - destY);
    if (cw <= 0 || ch <= 0)
        return;
    for (int y = 0; y < ch; ++y) {
        const auto *sr = src.rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(src.width) * 4U;
        auto *dr = canvas.rgba.data() +
                   (static_cast<std::size_t>(destY + y) * static_cast<std::size_t>(canvas.width) +
                    static_cast<std::size_t>(destX)) *
                       4U;
        std::memcpy(dr, sr, static_cast<std::size_t>(cw) * 4U);
    }
}

bool resampleRgba(PixelImage &image, int targetW, int targetH) {
    if (targetW <= 0 || targetH <= 0 || image.empty())
        return false;
    if (image.width == targetW && image.height == targetH)
        return true;
    auto resized =
        resizeToRgba(image.rgba.data(), image.width, image.height, ResizeSourceLayout::Rgba, targetW, targetH);
    if (resized.empty())
        return false;
    image.width = targetW;
    image.height = targetH;
    image.rgba = std::move(resized);
    return true;
}

int scaleFloor(int v, double s) { return static_cast<int>(std::floor(static_cast<double>(v) * s)); }
int scaleCeil(int v, double s) { return static_cast<int>(std::ceil(static_cast<double>(v) * s)); }

} // namespace

struct ScreencopyCapture::Pending {
    ScreencopyCapture *owner = nullptr;
    zwlr_screencopy_frame_v1 *frame = nullptr;
    wl_shm_pool *pool = nullptr;
    wl_buffer *buffer = nullptr;
    void *mapped = MAP_FAILED;
    std::size_t mappedSize = 0;
    int fd = -1;
    std::uint32_t shmFormat = 0;
    int width = 0;
    int height = 0;
    int stride = 0;
    bool bufferDone = false;
    bool yInvert = false;

    static void onBufferRelease(void *data, wl_buffer *) {
        auto *p = static_cast<Pending *>(data);
        if (p)
            destroyShm(p->pool, p->buffer, p->mapped, p->mappedSize, p->fd);
    }

    static constexpr wl_buffer_listener kBufferListener = {.release = onBufferRelease};

    void issueCopy() {
        if (!owner || !frame || !bufferDone || width <= 0 || height <= 0 || stride <= 0)
            return;
        wl_shm *shm = owner->wayland().shm();
        if (!shm) {
            owner->fail("wl_shm unavailable");
            return;
        }
        const std::size_t bytes = static_cast<std::size_t>(stride) * static_cast<std::size_t>(height);
        fd = createAnonFile(bytes);
        if (fd < 0) {
            owner->fail("failed to allocate SHM buffer");
            return;
        }
        mappedSize = bytes;
        mapped = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mapped == MAP_FAILED) {
            owner->fail("failed to map SHM buffer");
            return;
        }
        pool = wl_shm_create_pool(shm, fd, static_cast<std::int32_t>(bytes));
        buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride, shmFormat);
        wl_buffer_add_listener(buffer, &kBufferListener, this);
        zwlr_screencopy_frame_v1_copy(frame, buffer);
        wl_display_flush(owner->wayland().display());
    }

    static void onBuffer(void *data, zwlr_screencopy_frame_v1 *, std::uint32_t format, std::uint32_t w, std::uint32_t h,
                         std::uint32_t stride) {
        auto *p = static_cast<Pending *>(data);
        if (!p)
            return;
        p->shmFormat = format;
        p->width = static_cast<int>(w);
        p->height = static_cast<int>(h);
        p->stride = static_cast<int>(stride);
    }

    static void onFlags(void *data, zwlr_screencopy_frame_v1 *, std::uint32_t flags) {
        if (auto *p = static_cast<Pending *>(data))
            p->yInvert = (flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT) != 0;
    }

    static void onReady(void *data, zwlr_screencopy_frame_v1 *frame, std::uint32_t, std::uint32_t, std::uint32_t) {
        auto *p = static_cast<Pending *>(data);
        if (!p || !p->owner) {
            zwlr_screencopy_frame_v1_destroy(frame);
            return;
        }
        PixelImage image;
        image.width = p->width;
        image.height = p->height;
        image.yInvert = p->yInvert;
        const bool ok =
            p->mapped != MAP_FAILED &&
            convertShmToRgba(static_cast<const std::uint8_t *>(p->mapped), p->width, p->height, p->stride, p->shmFormat,
                             image.rgba);
        zwlr_screencopy_frame_v1_destroy(frame);
        p->frame = nullptr;
        destroyShm(p->pool, p->buffer, p->mapped, p->mappedSize, p->fd);
        if (!ok) {
            p->owner->fail("unsupported screencopy pixel layout");
            return;
        }
        p->owner->finish(std::move(image));
    }

    static void onFailed(void *data, zwlr_screencopy_frame_v1 *frame) {
        auto *p = static_cast<Pending *>(data);
        zwlr_screencopy_frame_v1_destroy(frame);
        if (p) {
            p->frame = nullptr;
            if (p->owner)
                p->owner->fail("screencopy frame failed");
        }
    }

    static void onDamage(void *, zwlr_screencopy_frame_v1 *, std::uint32_t, std::uint32_t, std::uint32_t,
                         std::uint32_t) {}
    static void onDmabuf(void *, zwlr_screencopy_frame_v1 *, std::uint32_t, std::uint32_t, std::uint32_t) {}
    static void onBufferDone(void *data, zwlr_screencopy_frame_v1 *) {
        if (auto *p = static_cast<Pending *>(data)) {
            p->bufferDone = true;
            p->issueCopy();
        }
    }

    static constexpr zwlr_screencopy_frame_v1_listener kFrameListener = {
        .buffer = onBuffer,
        .flags = onFlags,
        .ready = onReady,
        .failed = onFailed,
        .damage = onDamage,
        .linux_dmabuf = onDmabuf,
        .buffer_done = onBufferDone,
    };
};

ScreencopyCapture::ScreencopyCapture(WaylandConnection &wayland)
    : wayland_(wayland), ext_(wayland.extension<ScreencopyExtension>()) {}

ScreencopyCapture::~ScreencopyCapture() { cancel(); }

bool ScreencopyCapture::available() const noexcept { return ext_.manager != nullptr && wayland_.shm() != nullptr; }

void ScreencopyCapture::capture(wl_output *output, std::optional<LogicalRect> region, bool overlayCursor,
                                Completion onComplete) {
    if (busy_) {
        if (onComplete)
            onComplete(std::nullopt, "capture already in progress");
        return;
    }
    if (!available() || !output) {
        if (onComplete)
            onComplete(std::nullopt, "screencopy unavailable");
        return;
    }
    destroyPending();
    busy_ = true;
    targetOutput_ = output;
    onComplete_ = std::move(onComplete);
    pending_ = std::make_unique<Pending>();
    pending_->owner = this;
    if (region && region->width > 0 && region->height > 0) {
        pending_->frame = zwlr_screencopy_manager_v1_capture_output_region(
            ext_.manager, overlayCursor ? 1 : 0, output, region->x, region->y, region->width, region->height);
    } else {
        pending_->frame = zwlr_screencopy_manager_v1_capture_output(ext_.manager, overlayCursor ? 1 : 0, output);
    }
    if (!pending_->frame) {
        fail("failed to create screencopy frame");
        return;
    }
    zwlr_screencopy_frame_v1_add_listener(pending_->frame, &Pending::kFrameListener, pending_.get());
    timeout_.start(std::chrono::milliseconds(1500), [this] { fail("screencopy timed out"); });
    wl_display_flush(wayland_.display());
}

void ScreencopyCapture::cancel() {
    timeout_.stop();
    destroyPending();
    busy_ = false;
    targetOutput_ = nullptr;
    onComplete_ = {};
}

void ScreencopyCapture::fail(std::string error) {
    timeout_.stop();
    destroyPending();
    busy_ = false;
    targetOutput_ = nullptr;
    auto cb = std::exchange(onComplete_, {});
    if (cb)
        cb(std::nullopt, std::move(error));
}

void ScreencopyCapture::finish(PixelImage image) {
    timeout_.stop();
    destroyPending();
    busy_ = false;
    wl_output *out = std::exchange(targetOutput_, nullptr);
    if (const auto *wo = wayland_.findOutputByWl(out))
        orientImageToOutput(image, *wo);
    auto cb = std::exchange(onComplete_, {});
    if (cb)
        cb(std::move(image), {});
}

void ScreencopyCapture::destroyPending() {
    if (!pending_)
        return;
    if (pending_->frame) {
        zwlr_screencopy_frame_v1_destroy(pending_->frame);
        pending_->frame = nullptr;
    }
    destroyShm(pending_->pool, pending_->buffer, pending_->mapped, pending_->mappedSize, pending_->fd);
    pending_.reset();
}

MultiOutputCapture::MultiOutputCapture(WaylandConnection &wayland) : wayland_(wayland) {}
MultiOutputCapture::~MultiOutputCapture() { cancel(); }

bool MultiOutputCapture::available() const noexcept {
    auto &ext = wayland_.extension<ScreencopyExtension>();
    return ext.manager != nullptr && wayland_.shm() != nullptr;
}

void MultiOutputCapture::captureAll(bool overlayCursor, Completion onComplete) {
    std::vector<wl_output *> targets;
    for (const auto &out : wayland_.outputs()) {
        if (out.output && out.effectiveLogicalWidth() > 0 && out.effectiveLogicalHeight() > 0)
            targets.push_back(out.output);
    }
    captureOutputs(std::move(targets), overlayCursor, std::move(onComplete));
}

void MultiOutputCapture::captureOutputs(std::vector<wl_output *> outputs, bool overlayCursor, Completion onComplete) {
    if (active_) {
        if (onComplete)
            onComplete({}, "multi-output capture already in progress");
        return;
    }
    if (!available()) {
        if (onComplete)
            onComplete({}, "screencopy unavailable");
        return;
    }
    if (outputs.empty()) {
        if (onComplete)
            onComplete({}, "no active outputs");
        return;
    }
    active_ = true;
    firstError_.clear();
    onComplete_ = std::move(onComplete);
    slots_.clear();
    slots_.reserve(outputs.size());
    for (wl_output *out : outputs) {
        auto slot = std::make_unique<Slot>();
        slot->output = out;
        slot->capture = std::make_unique<ScreencopyCapture>(wayland_);
        slots_.push_back(std::move(slot));
    }
    for (auto &slot : slots_) {
        Slot *sp = slot.get();
        sp->capture->capture(sp->output, std::nullopt, overlayCursor,
                             [this, sp](std::optional<PixelImage> img, std::string err) {
                                 if (!active_)
                                     return;
                                 sp->done = true;
                                 if (img && !img->empty())
                                     sp->image = std::move(*img);
                                 else if (firstError_.empty())
                                     firstError_ = err.empty() ? "screencopy failed" : std::move(err);
                                 checkComplete();
                             });
    }
}

void MultiOutputCapture::cancel() {
    active_ = false;
    firstError_.clear();
    onComplete_ = {};
    for (auto &slot : slots_)
        if (slot && slot->capture)
            slot->capture->cancel();
    slots_.clear();
}

void MultiOutputCapture::checkComplete() {
    for (const auto &slot : slots_)
        if (!slot->done)
            return;
    std::vector<FrozenOutput> results;
    for (auto &slot : slots_) {
        if (!slot->image)
            continue;
        const auto *wo = wayland_.findOutputByWl(slot->output);
        if (!wo)
            continue;
        const bool rotated = (wo->effectiveTransform() & 1) != 0;
        const int modeW = rotated ? wo->height : wo->width;
        const int modeH = rotated ? wo->width : wo->height;
        results.push_back(FrozenOutput{
            .output = slot->output,
            .connectorName = wo->connectorName,
            .logicalX = wo->logicalX,
            .logicalY = wo->logicalY,
            .logicalWidth = wo->effectiveLogicalWidth(),
            .logicalHeight = wo->effectiveLogicalHeight(),
            .modeWidth = modeW > 0 ? modeW : slot->image->width,
            .modeHeight = modeH > 0 ? modeH : slot->image->height,
            .scale = wo->configuredScale(),
            .image = std::move(*slot->image),
        });
    }
    auto cb = std::exchange(onComplete_, {});
    std::string err = std::exchange(firstError_, {});
    active_ = false;
    slots_.clear();
    if (cb)
        cb(std::move(results), results.empty() ? (err.empty() ? "screencopy failed" : std::move(err)) : std::string{});
}

void orientImageToOutput(PixelImage &image, const WaylandOutput &output) {
    if (image.empty())
        return;
    if (image.yInvert) {
        flipVertical(image);
        image.yInvert = false;
    }
    const std::int32_t transform = output.effectiveTransform();
    if (transform == WL_OUTPUT_TRANSFORM_NORMAL)
        return;
    const bool dimsMatchLogical = image.width == output.logicalWidth && image.height == output.logicalHeight;
    const bool dimsMatchPhysical =
        output.width > 0 && output.height > 0 && image.width == output.width && image.height == output.height;
    if (!dimsMatchLogical || dimsMatchPhysical)
        applyTransform(image, transform);
}

std::optional<PixelImage> cropOutputImage(const PixelImage &source, int logicalWidth, int logicalHeight,
                                          LogicalRect localRegion) {
    if (source.empty() || logicalWidth <= 0 || logicalHeight <= 0 || localRegion.width <= 0 || localRegion.height <= 0)
        return std::nullopt;
    const double scaleX = static_cast<double>(source.width) / static_cast<double>(logicalWidth);
    const double scaleY = static_cast<double>(source.height) / static_cast<double>(logicalHeight);
    LogicalRect c;
    c.x = std::clamp(localRegion.x, 0, logicalWidth);
    c.y = std::clamp(localRegion.y, 0, logicalHeight);
    c.width = std::clamp(localRegion.width, 0, logicalWidth - c.x);
    c.height = std::clamp(localRegion.height, 0, logicalHeight - c.y);
    if (c.width <= 0 || c.height <= 0)
        return std::nullopt;
    const int sx0 = std::clamp(static_cast<int>(std::floor(c.x * scaleX)), 0, source.width);
    const int sy0 = std::clamp(static_cast<int>(std::floor(c.y * scaleY)), 0, source.height);
    const int sx1 = std::clamp(static_cast<int>(std::ceil((c.x + c.width) * scaleX)), 0, source.width);
    const int sy1 = std::clamp(static_cast<int>(std::ceil((c.y + c.height) * scaleY)), 0, source.height);
    const int ow = sx1 - sx0;
    const int oh = sy1 - sy0;
    if (ow <= 0 || oh <= 0)
        return std::nullopt;
    PixelImage out;
    out.width = ow;
    out.height = oh;
    out.rgba.resize(static_cast<std::size_t>(ow) * static_cast<std::size_t>(oh) * 4U);
    for (int y = 0; y < oh; ++y) {
        const auto *srcRow =
            source.rgba.data() +
            (static_cast<std::size_t>(sy0 + y) * static_cast<std::size_t>(source.width) + static_cast<std::size_t>(sx0)) *
                4U;
        auto *dstRow = out.rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(ow) * 4U;
        std::memcpy(dstRow, srcRow, static_cast<std::size_t>(ow) * 4U);
    }
    return out;
}

std::optional<PixelImage> composeGlobalRegion(const std::vector<FrozenOutput> &frozen, LogicalRect globalRegion) {
    if (globalRegion.width <= 0 || globalRegion.height <= 0 || frozen.empty())
        return std::nullopt;
    struct Piece {
        const FrozenOutput *out = nullptr;
        LogicalRect local{};
        PixelImage image;
    };
    std::vector<Piece> pieces;
    const int gx0 = globalRegion.x, gy0 = globalRegion.y;
    const int gx1 = gx0 + globalRegion.width, gy1 = gy0 + globalRegion.height;
    for (const auto &f : frozen) {
        if (f.image.empty() || f.logicalWidth <= 0 || f.logicalHeight <= 0)
            continue;
        const int ix0 = std::max(gx0, f.logicalX);
        const int iy0 = std::max(gy0, f.logicalY);
        const int ix1 = std::min(gx1, f.logicalX + f.logicalWidth);
        const int iy1 = std::min(gy1, f.logicalY + f.logicalHeight);
        if (ix1 <= ix0 || iy1 <= iy0)
            continue;
        LogicalRect local{ix0 - f.logicalX, iy0 - f.logicalY, ix1 - ix0, iy1 - iy0};
        auto cropped = cropOutputImage(f.image, f.logicalWidth, f.logicalHeight, local);
        if (cropped)
            pieces.push_back({&f, local, std::move(*cropped)});
    }
    if (pieces.empty())
        return std::nullopt;
    if (pieces.size() == 1)
        return std::move(pieces.front().image);

    double density = 1.0;
    for (const auto &p : pieces) {
        density = std::max({
            density,
            devicePixelsPerLogicalUnit(p.out->modeWidth, p.out->logicalWidth, p.out->scale),
            devicePixelsPerLogicalUnit(p.out->modeHeight, p.out->logicalHeight, p.out->scale),
        });
    }
    const int cw = scaleCeil(globalRegion.width, density);
    const int ch = scaleCeil(globalRegion.height, density);
    if (cw <= 0 || ch <= 0)
        return std::nullopt;

    PixelImage canvas;
    canvas.width = cw;
    canvas.height = ch;
    canvas.rgba.assign(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch) * 4U, 0);
    for (auto &p : pieces) {
        const int ox = p.out->logicalX + p.local.x - globalRegion.x;
        const int oy = p.out->logicalY + p.local.y - globalRegion.y;
        const int dx = scaleFloor(ox, density);
        const int dy = scaleFloor(oy, density);
        const int tw = scaleCeil(ox + p.local.width, density) - dx;
        const int th = scaleCeil(oy + p.local.height, density) - dy;
        if (!resampleRgba(p.image, tw, th))
            return std::nullopt;
        blitRgba(canvas, dx, dy, p.image);
    }
    return canvas;
}

std::optional<PixelImage> stitchFrozenOutputs(const std::vector<FrozenOutput> &frozen) {
    std::vector<const FrozenOutput *> valid;
    for (const auto &f : frozen)
        if (!f.image.empty() && f.logicalWidth > 0 && f.logicalHeight > 0)
            valid.push_back(&f);
    if (valid.empty())
        return std::nullopt;
    if (valid.size() == 1)
        return valid.front()->image;

    double density = 1.0;
    int minX = valid.front()->logicalX;
    int minY = valid.front()->logicalY;
    for (const auto *f : valid) {
        density = std::max({
            density,
            static_cast<double>(f->image.width) / static_cast<double>(f->logicalWidth),
            static_cast<double>(f->image.height) / static_cast<double>(f->logicalHeight),
        });
        minX = std::min(minX, f->logicalX);
        minY = std::min(minY, f->logicalY);
    }
    int cw = 0, ch = 0;
    for (const auto *f : valid) {
        const int x = scaleFloor(f->logicalX - minX, density);
        const int y = scaleFloor(f->logicalY - minY, density);
        const int w = scaleCeil(f->logicalX - minX + f->logicalWidth, density) - x;
        const int h = scaleCeil(f->logicalY - minY + f->logicalHeight, density) - y;
        cw = std::max(cw, x + w);
        ch = std::max(ch, y + h);
    }
    if (cw <= 0 || ch <= 0)
        return std::nullopt;
    PixelImage canvas;
    canvas.width = cw;
    canvas.height = ch;
    canvas.rgba.assign(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch) * 4U, 0);
    for (const auto *f : valid) {
        const int x = scaleFloor(f->logicalX - minX, density);
        const int y = scaleFloor(f->logicalY - minY, density);
        const int w = scaleCeil(f->logicalX - minX + f->logicalWidth, density) - x;
        const int h = scaleCeil(f->logicalY - minY + f->logicalHeight, density) - y;
        PixelImage copy = f->image;
        if (!resampleRgba(copy, w, h))
            return std::nullopt;
        blitRgba(canvas, x, y, copy);
    }
    return canvas;
}

PixelImage makeThumbnailRgba(const PixelImage &source, int maxDimension) {
    if (source.empty() || maxDimension <= 0)
        return {};
    int tw = source.width, th = source.height;
    if (tw > maxDimension || th > maxDimension) {
        const double ratio = std::min(static_cast<double>(maxDimension) / tw, static_cast<double>(maxDimension) / th);
        tw = std::max(1, static_cast<int>(std::lround(tw * ratio)));
        th = std::max(1, static_cast<int>(std::lround(th * ratio)));
    }
    PixelImage out = source;
    if (tw != source.width || th != source.height)
        resampleRgba(out, tw, th);
    return out;
}

} // namespace capture
