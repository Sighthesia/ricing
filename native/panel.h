#pragma once
#include "apps.h"
#include "resources.h"
#include "sources.h"
#include "wayland/wayland_connection.h"
#include "wayland/surface.h"
#include "wayland/text_input_service.h"
#include <wayland-client.h>
#include <functional>
// The wlr XML uses the C++ keyword namespace as a C parameter.
#define namespace layer_namespace
#include "layer-shell.h"
#undef namespace

inline const std::string &iconRoot() { return resources::icons(); }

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
class SessionActions;
namespace lazer {
struct Look;
class ConfigLease;
}
class Panel final : public Surface {
  public:
    Panel(WaylandConnection &, RenderContext &, TextInputService &, AppIndex &, Sources &, const lazer::Look &,
          wl_output *targetOutput = nullptr);
    wl_output *targetOutput() const { return output; }
    void selectMode(Sources::Mode);
    void openPreferences();
    void preferencesChanged();
    void setLook(const lazer::Look &);
    bool editingPreferences() const;
    void sourcesChanged();
    ~Panel() override;
    bool initialize() override;
    void setInsets(int top, int bottom);
    void setScreenCornerRadius(int radius);
    int topInset() const { return insetTop; }
    int bottomInset() const { return insetBottom; }
    int screenCornerRadius() const { return screenCornerRadius_; }
    void setOpen(bool open);
    void coverReply(const std::string &line);
    void coverSessionFinished(const std::string &action, bool ok);
    void fullBleed(bool enabled);
    bool focused = false;
    void keyboard(const KeyboardEvent &);
    void pointer(const PointerEvent &);
    void focus(bool entered);
    bool ctrlHeld() const;
    void indexChanged();
    struct ReturnState {
        std::string query, id;
        int category = 0;
    } returnState;
    void restore(const ReturnState &state);
    bool settled() const;
    bool coverActive() const;
    bool open = false, finished = false;
    std::string hostRequest;
    lazer::ConfigLease *configLease = nullptr;
    SessionActions *sessionActions = nullptr;
    std::function<void()> onConfigChanged;
    std::function<void(const std::string &)> onGeocodeCity;
    std::function<void()> onPreferencesOpened;
    std::function<void(int)> onOpenSettingsRow;

  private:
    int insetTop = 48, insetBottom = 0, screenCornerRadius_ = 0;
    void render() override;
    void onFrameCallbackDone() override;
    const long long sceneStart = micros();
    long long beforePresent = 0;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    std::unique_ptr<Scene> scene;
};

// Optional driver-cache prime. No shell role, seat focus, or IPC endpoint.
void warmRenderer(WaylandConnection &, RenderContext &, float scale = 1,
                  const std::function<bool()> &requestWaiting = {});
