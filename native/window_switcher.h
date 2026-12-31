#pragma once

#include "apps.h"
#include "feedback.h"
#include "niri.h"
#include "wayland/wayland_connection.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

class RenderContext;

class WindowSwitcher {
  public:
    enum class Scope : std::uint8_t {
        All,
        Workspace,
        Output,
        App,
    };

    enum class Style : std::uint8_t {
        Grid,
        Carousel,
        Compact,
        Icons,
    };

    struct Config {
        Style style = Style::Grid;
        bool showThumbnails = true;
        Scope defaultScope = Scope::All;
        float backdropOpacity = 0.28f;
        int cardScale = 100; // 80..130 (%)
        bool showHints = true;
    };

    WindowSwitcher(WaylandConnection &wayland, RenderContext &renderContext, Niri &niri, const AppIndex &index);
    ~WindowSwitcher();
    WindowSwitcher(const WindowSwitcher &) = delete;
    WindowSwitcher &operator=(const WindowSwitcher &) = delete;

    void setLook(const lazer::Look &look);
    void setConfig(const Config &config);
    void setTopInset(int topInset);
    const Config &config() const noexcept;
    bool isOpen() const noexcept;
    wl_output *targetOutput() const noexcept;

    // IPC entrypoints:
    // - scope == nullopt uses config().defaultScope.
    // - next/prev: if closed, opens in shortcut mode (focusCheckPending = true) and selects index 1 / last.
    //              if open, cycles selection in-place.
    // - toggle: if open, cancels and closes; if closed, opens in interactive mode.
    bool next(std::optional<Scope> scope, wl_output *output);
    bool prev(std::optional<Scope> scope, wl_output *output);
    bool toggle(std::optional<Scope> scope, wl_output *output);
    void close();

    // Event routing from main loop.
    bool onKeyboardEvent(const KeyboardEvent &event);
    void onKeyboardFocus(wl_surface *surface, bool entered);
    void onKeyboardModifiers(std::uint32_t modifiers);
    bool onPointerEvent(const PointerEvent &event);
    void onNiriChanged();
    void onAppsChanged();
    void onOutputRemoved(wl_output *output);

    static bool parseScope(std::string_view text, Scope &out) noexcept;
    static const char *scopeName(Scope scope) noexcept;
    static bool parseStyle(std::string_view text, Style &out) noexcept;
    static const char *styleName(Style style) noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
