#pragma once
#include "feedback.h"
#include "notices.h"
#include "panel.h"
#include <functional>

class Controls;
class Renderer;
class Node;
struct CardHit {
    enum Kind { Body, Close, Pin, Button } kind;
    std::string key;
    float x, y, w, h;
};
float cardHeight(const Notices::Entry &);
void renderCard(Node &, Renderer &, AppIndex &, const Notices::Entry &, float width, const lazer::Look &,
                const std::function<void(CardHit)> &);
void clickNotice(Notices &, uint32_t, CardHit::Kind, const std::string &, bool history);

class ToastStack final : public Surface {
    struct Impl;
    std::unique_ptr<Impl> scene;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    void onFrameCallbackDone() override;

  public:
    bool finished = false;
    ToastStack(Controls &, WaylandConnection &, RenderContext &, wl_output *targetOutput = nullptr);
    ~ToastStack() override;
    wl_output *targetOutput() const { return output; }
    std::pair<int, int> outputExtent() const;
    bool initialize() override;
    void refresh();
    void wakeRipple();
    void pointer(const PointerEvent &);
};
