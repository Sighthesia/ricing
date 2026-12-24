#pragma once

#include "palette.h"
#include "render/core/color.h"
#include "wayland/surface.h"
#include "wayland/wayland_connection.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

struct ext_session_lock_manager_v1;
struct wl_registry;
class ClockPlacementService;
class RenderContext;
class SessionActions;

// Binds the compositor's single-session-lock manager. Missing on compositors
// without ext-session-lock; the lock screen then stays unavailable instead of
// falling back to an unprivileged overlay.
class SessionLockExtension final : public WaylandExtension {
  public:
    explicit SessionLockExtension(WaylandConnection &) {}
    void onGlobal(wl_registry *registry, std::uint32_t name, std::string_view interface, std::uint32_t version) override;
    void releaseGlobals() override;
    ext_session_lock_manager_v1 *manager = nullptr;
};

// Owns the compositor session lock for the standalone shell: one lock surface
// per output, DesktopStandby + grim screenshot choreography, four-band
// osu!lazer wave reveal/exit, rolling clock with semantic auto-placement,
// OsuPasswordDot + OsuTextCaret + entry-tier ClickFlash/GlowBleed feedback,
// PAM-backed authentication through afloat-native-pam, and LockActionBar.
class LockScreen {
  public:
    struct Backdrop {
        bool light = false;
        bool adapt = true;
        bool flashGlow = true;
        bool lockClockAutoPlacement = true;
        NativePalette palette;
        std::string wallpaper;
        std::string monoFontFamily = "monospace";
        std::string uiFontFamily;
        ClockPlacementService *clockPlacement = nullptr;
    };

    LockScreen(WaylandConnection &, RenderContext &, bool enabled, SessionActions *actions = nullptr);
    ~LockScreen();
    LockScreen(const LockScreen &) = delete;
    LockScreen &operator=(const LockScreen &) = delete;

    void setStandbyHooks(std::function<void(bool active, bool photograph)> onStandby,
                         std::function<bool()> isDesktopClear);
    void setWorkspaceHooks(std::function<bool()> available, std::function<void()> pushToEmpty,
                           std::function<void()> restoreSaved);

    bool available() const;
    bool active() const;
    bool holdsDesktop() const;
    bool photographsDesktop() const;
    bool locked() const;
    void setBackdrop(const Backdrop &);
    void notifyPlacementChanged();
    void startup();
    bool request(bool startup = false);
    bool unlockIpc();
    void keyboard(const KeyboardEvent &);
    void pointer(const PointerEvent &);
    void tick();
    int timeoutMs() const;
    int authFd() const;
    void drainAuth();
    void syncOutputs();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
