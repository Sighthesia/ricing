#pragma once

#include "render/core/color.h"
#include "wayland/wayland_connection.h"
#include "wayland/surface.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

struct ext_session_lock_manager_v1;
struct wl_registry;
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
// per output, PAM-backed authentication through the separate helper process,
// startup-lock marker, and the lockdown of desktop entry points while locked.
class LockScreen {
  public:
    struct Backdrop {
        bool light = false;
        Color floor = rgbHex(0x131217);
        Color accent = rgbHex(0xb9a8ff);
        std::string wallpaper;
    };

    LockScreen(WaylandConnection &, RenderContext &, bool enabled, SessionActions *actions = nullptr);
    ~LockScreen();
    LockScreen(const LockScreen &) = delete;
    LockScreen &operator=(const LockScreen &) = delete;

    bool available() const;
    bool active() const;
    bool locked() const;
    void setBackdrop(const Backdrop &);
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
