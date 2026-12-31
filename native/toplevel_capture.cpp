#include "toplevel_capture.h"

#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "render/core/image_resize.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <limits>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

using namespace std;

namespace {

string lowerAscii(string_view s) {
    string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out.push_back(char(std::tolower(c)));
    return out;
}

int formatPreference(uint32_t format) noexcept {
    switch (format) {
    case WL_SHM_FORMAT_ARGB8888: return 4;
    case WL_SHM_FORMAT_ABGR8888: return 3;
    case WL_SHM_FORMAT_XRGB8888: return 2;
    case WL_SHM_FORMAT_XBGR8888: return 1;
    default: return 0;
    }
}

ResizeSourceLayout resizeLayoutFor(uint32_t format) noexcept {
    switch (format) {
    case WL_SHM_FORMAT_ARGB8888: return ResizeSourceLayout::BgraPremultiplied;
    case WL_SHM_FORMAT_XRGB8888: return ResizeSourceLayout::Bgrx;
    case WL_SHM_FORMAT_ABGR8888: return ResizeSourceLayout::RgbaPremultiplied;
    default: return ResizeSourceLayout::Rgbx;
    }
}

bool transformSwapsAxes(int32_t transform) noexcept {
    return transform == WL_OUTPUT_TRANSFORM_90 || transform == WL_OUTPUT_TRANSFORM_270 ||
           transform == WL_OUTPUT_TRANSFORM_FLIPPED_90 || transform == WL_OUTPUT_TRANSFORM_FLIPPED_270;
}

void orientRgbaForTransform(CapturedThumbnail &img, int32_t transform) {
    if (transform == WL_OUTPUT_TRANSFORM_NORMAL || !img.valid())
        return;
    const int srcW = img.width;
    const int srcH = img.height;
    const bool swap = transformSwapsAxes(transform);
    const int dstW = swap ? srcH : srcW;
    const int dstH = swap ? srcW : srcH;
    vector<uint8_t> out(size_t(dstW) * size_t(dstH) * 4U);
    for (int y = 0; y < srcH; ++y) {
        for (int x = 0; x < srcW; ++x) {
            int dx = x, dy = y;
            switch (transform) {
            case WL_OUTPUT_TRANSFORM_90:
                dx = srcH - 1 - y;
                dy = x;
                break;
            case WL_OUTPUT_TRANSFORM_180:
                dx = srcW - 1 - x;
                dy = srcH - 1 - y;
                break;
            case WL_OUTPUT_TRANSFORM_270:
                dx = y;
                dy = srcW - 1 - x;
                break;
            case WL_OUTPUT_TRANSFORM_FLIPPED:
                dx = srcW - 1 - x;
                dy = y;
                break;
            case WL_OUTPUT_TRANSFORM_FLIPPED_90:
                dx = y;
                dy = x;
                break;
            case WL_OUTPUT_TRANSFORM_FLIPPED_180:
                dx = x;
                dy = srcH - 1 - y;
                break;
            case WL_OUTPUT_TRANSFORM_FLIPPED_270:
                dx = srcH - 1 - y;
                dy = srcW - 1 - x;
                break;
            default:
                break;
            }
            const size_t srcOff = (size_t(y) * size_t(srcW) + size_t(x)) * 4U;
            const size_t dstOff = (size_t(dy) * size_t(dstW) + size_t(dx)) * 4U;
            std::memcpy(out.data() + dstOff, img.rgba.data() + srcOff, 4U);
        }
    }
    img.width = dstW;
    img.height = dstH;
    img.rgba = std::move(out);
}

optional<CapturedThumbnail> buildThumbnail(const uint8_t *pixels, size_t size, int width, int height, uint32_t format,
                                           int maxWidth, int maxHeight, int32_t transform) {
    if (!pixels || width <= 0 || height <= 0 || maxWidth <= 0 || maxHeight <= 0 || formatPreference(format) == 0)
        return nullopt;
    const size_t w = size_t(width);
    const size_t h = size_t(height);
    if (w > numeric_limits<size_t>::max() / 4U || h > numeric_limits<size_t>::max() / (w * 4U) || size < w * h * 4U)
        return nullopt;

    const bool swapsAxes = transformSwapsAxes(transform);
    const ImageExtent oriented = fitImageWithin(swapsAxes ? height : width, swapsAxes ? width : height, maxWidth,
                                                maxHeight);
    CapturedThumbnail img;
    img.width = swapsAxes ? oriented.height : oriented.width;
    img.height = swapsAxes ? oriented.width : oriented.height;
    img.rgba = resizeToRgba(pixels, width, height, resizeLayoutFor(format), img.width, img.height);
    if (!img.valid())
        return nullopt;
    orientRgbaForTransform(img, transform);
    return img;
}

} // namespace

struct ForeignToplevelExtension::HandleEntry {
    ForeignToplevelExtension *owner = nullptr;
    ForeignToplevelInfo info;

    ~HandleEntry() {
        if (info.handle) {
            ext_foreign_toplevel_handle_v1_destroy(info.handle);
            info.handle = nullptr;
        }
    }

    static void onClosed(void *data, ext_foreign_toplevel_handle_v1 *handle) {
        auto *entry = static_cast<HandleEntry *>(data);
        auto *owner = entry->owner;
        if (!owner)
            return;
        if (owner->onHandleClosed)
            owner->onHandleClosed(handle);
        auto &vec = owner->entries_;
        vec.erase(std::remove_if(vec.begin(), vec.end(),
                                 [entry](const unique_ptr<HandleEntry> &p) { return p.get() == entry; }),
                  vec.end());
    }

    static void onDone(void *data, ext_foreign_toplevel_handle_v1 *) {
        static_cast<HandleEntry *>(data)->info.done = true;
    }

    static void onTitle(void *data, ext_foreign_toplevel_handle_v1 *, const char *title) {
        static_cast<HandleEntry *>(data)->info.title = title ? title : "";
    }

    static void onAppId(void *data, ext_foreign_toplevel_handle_v1 *, const char *appId) {
        static_cast<HandleEntry *>(data)->info.appId = appId ? appId : "";
    }

    static void onIdentifier(void *data, ext_foreign_toplevel_handle_v1 *, const char *identifier) {
        static_cast<HandleEntry *>(data)->info.identifier = identifier ? identifier : "";
    }

    inline static const ext_foreign_toplevel_handle_v1_listener listener = {
        .closed = onClosed,
        .done = onDone,
        .title = onTitle,
        .app_id = onAppId,
        .identifier = onIdentifier,
    };
};

ForeignToplevelExtension::ForeignToplevelExtension(WaylandConnection &) {}

ForeignToplevelExtension::~ForeignToplevelExtension() { releaseGlobals(); }

void ForeignToplevelExtension::onListToplevel(void *data, ext_foreign_toplevel_list_v1 *,
                                              ext_foreign_toplevel_handle_v1 *handle) {
    auto *self = static_cast<ForeignToplevelExtension *>(data);
    if (!handle)
        return;
    auto entry = make_unique<HandleEntry>();
    entry->owner = self;
    entry->info.handle = handle;
    ext_foreign_toplevel_handle_v1_add_listener(handle, &HandleEntry::listener, entry.get());
    self->entries_.push_back(std::move(entry));
}

void ForeignToplevelExtension::onListFinished(void *data, ext_foreign_toplevel_list_v1 *list) {
    auto *self = static_cast<ForeignToplevelExtension *>(data);
    if (self->toplevelList == list) {
        ext_foreign_toplevel_list_v1_destroy(list);
        self->toplevelList = nullptr;
    }
}

void ForeignToplevelExtension::onGlobal(wl_registry *registry, uint32_t name, string_view interface, uint32_t version) {
    if (interface == ext_foreign_toplevel_list_v1_interface.name && !toplevelList) {
        toplevelList = static_cast<ext_foreign_toplevel_list_v1 *>(
            wl_registry_bind(registry, name, &ext_foreign_toplevel_list_v1_interface, min(1u, version)));
        if (toplevelList) {
            static constexpr ext_foreign_toplevel_list_v1_listener kListListener = {
                .toplevel = onListToplevel,
                .finished = onListFinished,
            };
            ext_foreign_toplevel_list_v1_add_listener(toplevelList, &kListListener, this);
        }
    } else if (interface == ext_foreign_toplevel_image_capture_source_manager_v1_interface.name && !sourceManager) {
        sourceManager = static_cast<ext_foreign_toplevel_image_capture_source_manager_v1 *>(wl_registry_bind(
            registry, name, &ext_foreign_toplevel_image_capture_source_manager_v1_interface, min(1u, version)));
    } else if (interface == ext_image_copy_capture_manager_v1_interface.name && !captureManager) {
        captureManager = static_cast<ext_image_copy_capture_manager_v1 *>(
            wl_registry_bind(registry, name, &ext_image_copy_capture_manager_v1_interface, min(1u, version)));
    }
}

void ForeignToplevelExtension::releaseGlobals() {
    onHandleClosed = {};
    entries_.clear();
    if (captureManager) {
        ext_image_copy_capture_manager_v1_destroy(captureManager);
        captureManager = nullptr;
    }
    if (sourceManager) {
        ext_foreign_toplevel_image_capture_source_manager_v1_destroy(sourceManager);
        sourceManager = nullptr;
    }
    if (toplevelList) {
        ext_foreign_toplevel_list_v1_stop(toplevelList);
        ext_foreign_toplevel_list_v1_destroy(toplevelList);
        toplevelList = nullptr;
    }
}

bool ForeignToplevelExtension::isHandleLive(ext_foreign_toplevel_handle_v1 *handle) const noexcept {
    if (!handle)
        return false;
    for (const auto &e : entries_)
        if (e->info.handle == handle)
            return true;
    return false;
}

ext_foreign_toplevel_handle_v1 *
ForeignToplevelExtension::findHandle(string_view appId, string_view title,
                                     const unordered_set<ext_foreign_toplevel_handle_v1 *> &used) const {
    const string lowApp = lowerAscii(appId);
    // 1. Exact (lower(appId), title) match, preferring unused handles.
    for (const auto &e : entries_) {
        if (!e->info.handle || used.contains(e->info.handle))
            continue;
        if (lowerAscii(e->info.appId) == lowApp && e->info.title == title)
            return e->info.handle;
    }
    // 2. Exact non-empty title match (unused).
    if (!title.empty()) {
        for (const auto &e : entries_) {
            if (!e->info.handle || used.contains(e->info.handle))
                continue;
            if (e->info.title == title)
                return e->info.handle;
        }
    }
    // 3. Matching lower(appId) (unused).
    if (!lowApp.empty()) {
        for (const auto &e : entries_) {
            if (!e->info.handle || used.contains(e->info.handle))
                continue;
            if (lowerAscii(e->info.appId) == lowApp)
                return e->info.handle;
        }
    }
    return nullptr;
}

struct ToplevelThumbnailCapturer::Pending {
    ToplevelThumbnailCapturer *owner = nullptr;
    ext_foreign_toplevel_handle_v1 *targetHandle = nullptr;
    ext_image_capture_source_v1 *source = nullptr;
    ext_image_copy_capture_session_v1 *session = nullptr;
    ext_image_copy_capture_frame_v1 *frame = nullptr;
    wl_shm_pool *pool = nullptr;
    wl_buffer *buffer = nullptr;
    void *mapped = MAP_FAILED;
    size_t mappedSize = 0;
    int fd = -1;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    bool hasFormat = false;
    bool receivingConstraints = false;
    uint32_t bufferFormat = 0;
    int bufferWidth = 0;
    int bufferHeight = 0;
    int maxWidth = 256;
    int maxHeight = 160;
    int32_t transform = WL_OUTPUT_TRANSFORM_NORMAL;

    ~Pending() {
        if (frame)
            ext_image_copy_capture_frame_v1_destroy(frame);
        if (session)
            ext_image_copy_capture_session_v1_destroy(session);
        if (source)
            ext_image_capture_source_v1_destroy(source);
        if (buffer)
            wl_buffer_destroy(buffer);
        if (pool)
            wl_shm_pool_destroy(pool);
        if (mapped != MAP_FAILED)
            munmap(mapped, mappedSize);
        if (fd >= 0)
            close(fd);
    }

    void beginConstraints() {
        if (!receivingConstraints) {
            receivingConstraints = true;
            width = 0;
            height = 0;
            hasFormat = false;
        }
    }

    static void bufferSize(void *data, ext_image_copy_capture_session_v1 *, uint32_t w, uint32_t h) {
        auto &p = *static_cast<Pending *>(data);
        p.beginConstraints();
        p.width = w;
        p.height = h;
    }

    static void shmFormat(void *data, ext_image_copy_capture_session_v1 *, uint32_t fmt) {
        auto &p = *static_cast<Pending *>(data);
        p.beginConstraints();
        const int pref = formatPreference(fmt);
        if (pref > 0 && (!p.hasFormat || pref > formatPreference(p.format))) {
            p.format = fmt;
            p.hasFormat = true;
        }
    }

    static void dmabufDevice(void *data, ext_image_copy_capture_session_v1 *, wl_array *) {
        static_cast<Pending *>(data)->beginConstraints();
    }

    static void dmabufFormat(void *data, ext_image_copy_capture_session_v1 *, uint32_t, wl_array *) {
        static_cast<Pending *>(data)->beginConstraints();
    }

    static void constraintsDone(void *data, ext_image_copy_capture_session_v1 *) {
        auto &p = *static_cast<Pending *>(data);
        p.receivingConstraints = false;
        if (!p.frame)
            p.captureFrame();
    }

    static void stopped(void *data, ext_image_copy_capture_session_v1 *) {
        static_cast<Pending *>(data)->owner->fail("capture session stopped");
    }

    static void frameTransform(void *data, ext_image_copy_capture_frame_v1 *, uint32_t tr) {
        static_cast<Pending *>(data)->transform = int32_t(tr);
    }

    static void damage(void *, ext_image_copy_capture_frame_v1 *, int32_t, int32_t, int32_t, int32_t) {}
    static void presentationTime(void *, ext_image_copy_capture_frame_v1 *, uint32_t, uint32_t, uint32_t) {}

    static void ready(void *data, ext_image_copy_capture_frame_v1 *) {
        auto &p = *static_cast<Pending *>(data);
        auto thumb = buildThumbnail(static_cast<const uint8_t *>(p.mapped), p.mappedSize, p.bufferWidth,
                                    p.bufferHeight, p.bufferFormat, p.maxWidth, p.maxHeight, p.transform);
        if (!thumb) {
            p.owner->fail("failed to decode thumbnail");
            return;
        }
        p.owner->finish(std::move(*thumb));
    }

    static void failed(void *data, ext_image_copy_capture_frame_v1 *, uint32_t) {
        static_cast<Pending *>(data)->owner->fail("compositor capture failed");
    }

    inline static const ext_image_copy_capture_session_v1_listener sessionListener = {
        .buffer_size = bufferSize,
        .shm_format = shmFormat,
        .dmabuf_device = dmabufDevice,
        .dmabuf_format = dmabufFormat,
        .done = constraintsDone,
        .stopped = stopped,
    };

    inline static const ext_image_copy_capture_frame_v1_listener frameListener = {
        .transform = frameTransform,
        .damage = damage,
        .presentation_time = presentationTime,
        .ready = ready,
        .failed = failed,
    };

    void captureFrame() {
        if (width == 0 || height == 0 || !hasFormat) {
            owner->fail("unsupported buffer constraints");
            return;
        }
        const auto maxPool = uint32_t(numeric_limits<int32_t>::max());
        if (width > maxPool / 4U || height > maxPool / (width * 4U)) {
            owner->fail("buffer too large");
            return;
        }
        bufferWidth = int(width);
        bufferHeight = int(height);
        bufferFormat = format;
        const int stride = bufferWidth * 4;
        mappedSize = size_t(stride) * size_t(height);
        fd = memfd_create("afloat-toplevel-thumb", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        if (fd < 0 || ftruncate(fd, off_t(mappedSize)) < 0) {
            owner->fail("memfd allocation failed");
            return;
        }
        mapped = mmap(nullptr, mappedSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mapped == MAP_FAILED) {
            owner->fail("mmap failed");
            return;
        }
        pool = wl_shm_create_pool(owner->wayland_.shm(), fd, int32_t(mappedSize));
        if (!pool) {
            owner->fail("wl_shm_create_pool failed");
            return;
        }
        buffer = wl_shm_pool_create_buffer(pool, 0, bufferWidth, bufferHeight, stride, bufferFormat);
        if (!buffer) {
            owner->fail("wl_shm_pool_create_buffer failed");
            return;
        }
        frame = ext_image_copy_capture_session_v1_create_frame(session);
        if (!frame) {
            owner->fail("create_frame failed");
            return;
        }
        ext_image_copy_capture_frame_v1_add_listener(frame, &frameListener, this);
        ext_image_copy_capture_frame_v1_attach_buffer(frame, buffer);
        ext_image_copy_capture_frame_v1_capture(frame);
        wl_display_flush(owner->wayland_.display());
    }
};

ToplevelThumbnailCapturer::ToplevelThumbnailCapturer(WaylandConnection &wayland)
    : wayland_(wayland), ext_(wayland.extension<ForeignToplevelExtension>()) {
    ext_.setHandleClosedCallback([this](ext_foreign_toplevel_handle_v1 *handle) {
        if (pending_ && pending_->targetHandle == handle)
            fail("toplevel closed");
    });
}

ToplevelThumbnailCapturer::~ToplevelThumbnailCapturer() {
    cancel();
    ext_.setHandleClosedCallback({});
}

bool ToplevelThumbnailCapturer::available() const noexcept {
    return wayland_.isConnected() && wayland_.shm() != nullptr && ext_.hasCaptureSupport();
}

ext_foreign_toplevel_handle_v1 *ToplevelThumbnailCapturer::inFlightHandle() const noexcept {
    return pending_ ? pending_->targetHandle : nullptr;
}

void ToplevelThumbnailCapturer::capture(ext_foreign_toplevel_handle_v1 *handle, int maxWidth, int maxHeight,
                                        CompletionCallback onComplete) {
    cancel();
    onComplete_ = std::move(onComplete);
    if (!available() || !handle || !ext_.isHandleLive(handle)) {
        fail("capture unavailable");
        return;
    }
    auto p = make_unique<Pending>();
    p->owner = this;
    p->targetHandle = handle;
    p->maxWidth = max(16, maxWidth);
    p->maxHeight = max(16, maxHeight);
    p->source = ext_foreign_toplevel_image_capture_source_manager_v1_create_source(ext_.sourceManager, handle);
    if (!p->source) {
        fail("create_source failed");
        return;
    }
    p->session = ext_image_copy_capture_manager_v1_create_session(ext_.captureManager, p->source, 0);
    if (!p->session) {
        fail("create_session failed");
        return;
    }
    ext_image_copy_capture_session_v1_add_listener(p->session, &Pending::sessionListener, p.get());
    pending_ = std::move(p);
    timeout_.start(chrono::milliseconds(1500), [this] { fail("capture timed out"); });
    wl_display_flush(wayland_.display());
}

void ToplevelThumbnailCapturer::cancel() {
    timeout_.stop();
    onComplete_ = {};
    pending_.reset();
}

void ToplevelThumbnailCapturer::fail(string error) {
    timeout_.stop();
    auto cb = std::move(onComplete_);
    pending_.reset();
    if (cb)
        cb(nullopt, std::move(error));
}

void ToplevelThumbnailCapturer::finish(CapturedThumbnail image) {
    timeout_.stop();
    auto cb = std::move(onComplete_);
    pending_.reset();
    if (cb)
        cb(std::move(image), {});
}
