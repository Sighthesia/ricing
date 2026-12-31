#pragma once

#include "core/timer_manager.h"
#include "wayland/wayland_connection.h"
#include "wayland/wayland_extension.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

struct ext_foreign_toplevel_list_v1;
struct ext_foreign_toplevel_handle_v1;
struct ext_foreign_toplevel_image_capture_source_manager_v1;
struct ext_image_copy_capture_manager_v1;

struct CapturedThumbnail {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;

    bool valid() const noexcept {
        return width > 0 && height > 0 && rgba.size() == std::size_t(width) * std::size_t(height) * 4U;
    }
};

struct ForeignToplevelInfo {
    ext_foreign_toplevel_handle_v1 *handle = nullptr;
    std::string identifier;
    std::string appId;
    std::string title;
    bool done = false;
};

class ForeignToplevelExtension final : public WaylandExtension {
  public:
    explicit ForeignToplevelExtension(WaylandConnection &);
    ~ForeignToplevelExtension() override;

    void onGlobal(wl_registry *registry, std::uint32_t name, std::string_view interface,
                  std::uint32_t version) override;
    void releaseGlobals() override;

    bool hasCaptureSupport() const noexcept { return sourceManager != nullptr && captureManager != nullptr; }
    bool isHandleLive(ext_foreign_toplevel_handle_v1 *handle) const noexcept;
    ext_foreign_toplevel_handle_v1 *findHandle(std::string_view appId, std::string_view title,
                                               const std::unordered_set<ext_foreign_toplevel_handle_v1 *> &used) const;

    void setHandleClosedCallback(std::function<void(ext_foreign_toplevel_handle_v1 *)> cb) {
        onHandleClosed = std::move(cb);
    }

    ext_foreign_toplevel_list_v1 *toplevelList = nullptr;
    ext_foreign_toplevel_image_capture_source_manager_v1 *sourceManager = nullptr;
    ext_image_copy_capture_manager_v1 *captureManager = nullptr;

  private:
    struct HandleEntry;
    std::vector<std::unique_ptr<HandleEntry>> entries_;
    std::function<void(ext_foreign_toplevel_handle_v1 *)> onHandleClosed;

    static void onListToplevel(void *data, ext_foreign_toplevel_list_v1 *, ext_foreign_toplevel_handle_v1 *handle);
    static void onListFinished(void *data, ext_foreign_toplevel_list_v1 *);
};

class ToplevelThumbnailCapturer {
  public:
    using CompletionCallback = std::function<void(std::optional<CapturedThumbnail>, std::string error)>;

    explicit ToplevelThumbnailCapturer(WaylandConnection &wayland);
    ~ToplevelThumbnailCapturer();
    ToplevelThumbnailCapturer(const ToplevelThumbnailCapturer &) = delete;
    ToplevelThumbnailCapturer &operator=(const ToplevelThumbnailCapturer &) = delete;

    bool available() const noexcept;
    bool busy() const noexcept { return pending_ != nullptr; }
    ext_foreign_toplevel_handle_v1 *inFlightHandle() const noexcept;

    void capture(ext_foreign_toplevel_handle_v1 *handle, int maxWidth, int maxHeight, CompletionCallback onComplete);
    void cancel();

  private:
    struct Pending;
    void fail(std::string error);
    void finish(CapturedThumbnail image);

    WaylandConnection &wayland_;
    ForeignToplevelExtension &ext_;
    std::unique_ptr<Pending> pending_;
    CompletionCallback onComplete_;
    Timer timeout_;
};
