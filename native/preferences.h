#pragma once
#include "feedback.h"
#include "render/scene/input_dispatcher.h"

namespace lazer {
// A child of the existing layer surface. The same seat, input method and
// focus dispatcher survive navigation, dropdowns and return to the launcher.
class PreferencesPage {
  public:
    enum Result { Active, Back, Closed };
    PreferencesPage(Node &, Panel &, InputDispatcher &, const AppIndex &, const Look &);
    ~PreferencesPage();
    void show(int target, bool fromLauncher);
    void hide();
    void refresh();
    void focus();
    void pointer(const PointerEvent &);
    void key(const KeyboardEvent &);
    Result draw(Renderer &, bool &moving);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace lazer
