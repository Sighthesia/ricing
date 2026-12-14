#pragma once
#include "apps.h"
#include "sources.h"
#include "wayland/wayland_connection.h"
#include "wayland/surface.h"
#include "wayland/text_input_service.h"
#include <wayland-client.h>
// The wlr XML uses the C++ keyword namespace as a C parameter.
#define namespace layer_namespace
#include "layer-shell.h"
#undef namespace

// A portable lab snapshot may outlive its temporary Meson stage.
inline const std::string &iconRoot() {
    static const std::string root = g_getenv("AFLOAT_LAB_ICONS") ? g_getenv("AFLOAT_LAB_ICONS") : AFLOAT_ICONS;
    return root;
}

inline long long micros() { return g_get_monotonic_time(); }
template <typename... Args> void trace(const char *event, const char *fields = "", Args... args) {
    fprintf(stderr, "mono_us=%lld event=%s ", micros(), event);
    if (*fields)
        fprintf(stderr, fields, args...);
    fputc('\n', stderr);
}

class LayerShell final : public WaylandExtension {
  public:
    explicit LayerShell(WaylandConnection &) {}
    void onGlobal(wl_registry *registry, uint32_t name, std::string_view interface, uint32_t version) override;
    void releaseGlobals() override;
    zwlr_layer_shell_v1 *shell = nullptr;
};

class Scene;
namespace launcher {
struct Look;
}
class Panel final : public Surface {
  public:
    Panel(WaylandConnection &, RenderContext &, TextInputService &, AppIndex &, Sources &, const launcher::Look &);
    void selectMode(Sources::Mode);
    void sourcesChanged();
    ~Panel() override;
    bool initialize() override;
    void setInsets(int top, int bottom) {
        insetTop = top;
        insetBottom = bottom;
    }
    void setOpen(bool open);
    void keyboard(const KeyboardEvent &);
    void pointer(const PointerEvent &);
    void focus(bool entered);
    void indexChanged();
    bool settled() const;
    bool open = false, finished = false, classic = false;

  private:
    int insetTop = 48, insetBottom = 0;
    void render() override;
    void onFrameCallbackDone() override;
    const long long sceneStart = micros();
    long long beforePresent = 0;
    zwlr_layer_surface_v1 *role = nullptr;
    std::unique_ptr<Scene> scene;
};

// Optional driver-cache prime. No shell role, seat focus, or IPC endpoint.
void warmRenderer(WaylandConnection &, RenderContext &, float scale = 1);
