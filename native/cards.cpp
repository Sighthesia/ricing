#include "cards.h"
#include "controls.h"
#include "style.h"
#include "core/ui_phase.h"
#include "render/core/texture_manager.h"
#include "ui/controls/glyph.h"
#include <linux/input-event-codes.h>
#include <optional>

using namespace std;
using namespace lazer;
namespace {
constexpr int cardWidth = 360;
constexpr float gap = 6;
bool buttons(const Notices::Entry &n) {
    return ranges::any_of(n.actions, [](auto &a) { return a.first != "default" && !a.second.empty(); });
}
void mark(Node &n, Renderer &r, string_view name, float x, float y, float size, Color color) {
    auto g = child<Glyph>(n);
    g->setGlyph(name);
    g->setGlyphSize(size);
    g->setColor(color);
    g->measure(r);
    g->setPosition(round(x - g->width() / 2), round(y - g->height() / 2));
}
} // namespace
float cardHeight(const Notices::Entry &n) { return (n.body.empty() ? 62.f : 98.f) + (buttons(n) ? 34.f : 0); }
void renderCard(Node &parent, Renderer &r, AppIndex &index, const Notices::Entry &n, float w, bool light,
                const function<void(CardHit)> &hit) {
    auto fg = light ? railInk : ink, dim = light ? hex("#625D70") : muted;
    float h = cardHeight(n);
    auto face = box(parent, light ? hex("#FAF8FF") : card, 6);
    place(*face, 0, 0, w, h);
    place(*box(*face, light ? hex("#E1DDE9") : railInk, 6), 0, 0, 40, h);
    if (n.urgency == 2)
        place(*box(*face, hex("#F492B8"), 1), 0, 9, 3, h - 18);
    auto path = index.iconPath(n.icon);
    if (n.image || !path.empty()) {
        auto icon = child<Image>(*face);
        place(*icon, 8, 15, 24, 24);
        if (n.image) {
            auto &im = *n.image;
            icon->setSourceRaw(r, im.rgba.data(), im.rgba.size(), im.width, im.height, im.width * 4,
                               PixmapFormat::RGBA);
        } else
            icon->setSourceFile(r, path);
    } else
        mark(*face, r, "bell", 20, 27, 20, dim);
    auto text = [&](string_view s, float x, float cy, float maxW, float size, Color c,
                    FontWeight wt = FontWeight::Normal) {
        auto l = label(*face, s, size, c, wt);
        l->setMaxWidth(max(1.f, maxW));
        alignText(r, *l, x, cy);
    };
    g_autoptr(GDateTime) stamp = g_date_time_new_from_unix_local(n.timestamp / 1000);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    bool today = g_date_time_get_day_of_year(now) == g_date_time_get_day_of_year(stamp) &&
                 g_date_time_get_year(now) == g_date_time_get_year(stamp);
    g_autofree char *time = g_date_time_format(stamp, today ? "%H:%M" : "%m/%d %H:%M");
    text(n.app, 52, 17, w - 177, 11, dim);
    text(time, w - (today ? 72 : 108), 17, 78, 11, dim);
    text(n.summary, 52, 39, w - 88, 14, fg, FontWeight::SemiBold);
    if (!n.body.empty()) {
        auto body = label(*face, n.body, 12, dim);
        body->setMaxWidth(max(1.f, w - 88));
        body->setMaxLines(2);
        body->measure(r);
        body->setPosition(52, 53);
    }
    mark(*face, r, "x", w - 15, 17, 15, dim);
    mark(*face, r, "pin", 20, h - 16, 15, n.sticky ? accent : dim);
    hit({CardHit::Close, {}, w - 30, 0, 30, 34});
    hit({CardHit::Pin, {}, 0, h - 32, 40, 32});
    int count = ranges::count_if(n.actions, [](auto &a) { return a.first != "default" && !a.second.empty(); });
    float x = 52;
    for (auto &[id, title] : n.actions) {
        if (id == "default" || title.empty())
            continue;
        const float step = (w - 62) / max(1, count);
        if (step < 18)
            break;
        auto fill = box(*face, withAlpha(fg, .08f), 4);
        place(*fill, x, h - 36, step - 6, 26);
        auto l = label(*face, title, 12, fg);
        l->setMaxWidth(max(1.f, step - 16));
        alignText(r, *l, x + (step - 6) / 2, h - 23, true);
        hit({CardHit::Button, id, x, h - 36, step - 6, 26});
        x += step;
    }
    hit({CardHit::Body, {}, 0, 0, w, h});
}
void clickNotice(Notices &server, uint32_t id, CardHit::Kind kind, const string &key, bool history) {
    auto it = ranges::find(server.history, id, &Notices::Entry::id);
    if (it == server.history.end())
        return;
    if (kind == CardHit::Pin)
        server.toggleSticky(id);
    else if (kind == CardHit::Close) {
        if (history)
            server.remove(id);
        else
            server.dismiss(id);
    } else if (kind == CardHit::Button)
        server.invoke(id, key);
    else if (ranges::any_of(it->actions, [](auto &a) { return a.first == "default"; }))
        server.invoke(id, "default");
    else if (!history)
        server.dismiss(id);
}

struct ToastStack::Impl {
    Controls &host;
    ToastStack &surface;
    Node root;
    struct Toast {
        Notices::Entry entry;
        Node *node = nullptr;
        vector<CardHit> hits;
        Tween reveal, fade, position, drag, highlight;
        Box *wash = nullptr;
        float x = 0, y = 0;
        float flingX = 0, flingY = 0, flingVx = 0, flingVy = 0;
        long long flingStart = 0;
        bool leaving = false;
    };
    vector<Toast> cards;
    bool bottom, left, center, dirty = true, moving = false, reduce = reducedMotion();
    uint32_t hovered = 0, pressed = 0;
    float origin = 0;
    optional<CardHit> press;
    vector<InputRect> input;
    Impl(Controls &c, ToastStack &s) : host(c), surface(s) {
        auto &pos = c.config.noticePosition;
        bottom = pos.starts_with("bottom");
        left = pos.ends_with("left");
        center = pos.ends_with("center");
    }
    void sync(Renderer &r) {
        dirty = false;
        root.setSize(surface.width(), surface.height());
        vector<Toast> next;
        float y = bottom ? surface.height() : 0;
        for (auto &n : host.notices->history) {
            if (!n.popup)
                continue;
            auto old = ranges::find_if(cards, [&](auto &c) { return c.entry.id == n.id; });
            auto &t = next.emplace_back();
            float h = cardHeight(n);
            if (bottom)
                y -= h;
            if (old != cards.end()) {
                t = std::move(*old);
                old->node = nullptr;
                if (t.node)
                    root.removeChild(t.node);
                t.position.target(y);
            } else
                t.position.jump(y);
            t.leaving = false;
            t.reveal.target(1);
            t.fade.target(1);
            t.entry = n;
            t.node = child<Node>(root);
            t.node->setSize(surface.width(), h);
            t.hits.clear();
            renderCard(*t.node, r, host.index, n, surface.width(), host.light,
                       [&](CardHit h) { t.hits.push_back(std::move(h)); });
            t.wash = box(*t.node, withAlpha(host.light ? railInk : ink, .10f), 5);
            if (!bottom)
                y += h;
            y += bottom ? -gap : gap;
        }
        for (auto &old : cards) {
            if (!old.node)
                continue;
            if (!old.leaving) {
                old.leaving = true;
                old.flingStart = micros();
                old.flingX = old.x;
                old.flingY = old.y;
                old.flingVx = (left ? -1.f : 1.f) * (center ? 0.f : 0.38f);
                old.flingVy = -0.15f;
                old.fade.target(0);
            }
            next.push_back(std::move(old));
        }
        cards = std::move(next);
    }
    void prepare() {
        UiPhaseScope scope(UiPhase::Layout);
        reduce = reducedMotion();
        if (dirty)
            sync(surface.renderTarget().renderer());
        vector<InputRect> regions;
        moving = false;
        for (auto &c : cards) {
            moving |= c.position.advance(travel, reduce, Ease::OutCubic);
            moving |= c.drag.advance(notificationSpringBack, reduce, Ease::OutQuint);
            moving |= c.highlight.advance(fast, reduce);
            if (!c.leaving) {
                moving |= c.reveal.advance(notificationEntrySlide, reduce, Ease::OutQuint);
                moving |= c.fade.advance(notificationEntryFade, reduce, Ease::OutQuad);
                float a = c.reveal.current;
                c.x = (left ? -1 : 1) * (center ? 0 : surface.width()) * (1 - a) + c.drag.current;
                c.y = c.position.current + (bottom ? 1 : -1) * (center ? 36 : 0) * (1 - a);
                c.node->setRotation(0.f);
            } else {
                moving |= c.fade.advance(notificationFlingFade, reduce, Ease::OutQuad);
                if (!reduce) {
                    const float dt = elapsed(c.flingStart);
                    constexpr float gravity = 0.005f;
                    c.x = c.flingX + c.flingVx * dt;
                    c.y = c.flingY + c.flingVy * dt + 0.5f * gravity * dt * dt;
                    c.node->setRotation((c.x - c.flingX) * 0.0008f);
                }
            }
            c.node->setPosition(round(c.x), round(c.y));
            c.node->setOpacity(c.fade.current);
            c.wash->setOpacity(c.highlight.current);
            if (!c.leaving)
                regions.push_back({int(round(c.x)), int(round(c.y)), int(surface.width()), int(c.node->height())});
        }
        erase_if(cards, [&](auto &c) {
            if (!c.leaving || c.fade.current > 0)
                return false;
            root.removeChild(c.node);
            return true;
        });
        if (input != regions) {
            input = std::move(regions);
            surface.setInputRegion(input);
        }
        if (cards.empty())
            surface.finished = true;
        surface.requestRedraw();
    }
    void pointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        uint32_t id = 0;
        optional<CardHit> hit;
        for (auto &c : cards) {
            if (c.leaving)
                continue;
            float x = e.sx - c.x, y = e.sy - c.y;
            if (e.type != P::Leave && !id)
                for (auto &h : c.hits)
                    if (x >= h.x && x < h.x + h.w && y >= h.y && y < h.y + h.h) {
                        hit = h;
                        id = c.entry.id;
                        place(*c.wash, h.x, h.y, h.w, h.h);
                        break;
                    }
            c.highlight.target(id == c.entry.id);
            if (c.entry.id == pressed && press && press->kind == CardHit::Body) {
                if (e.type == P::Motion)
                    c.drag.jump(e.sx - origin);
                if (e.type == P::Leave || (e.type == P::Button && !e.pressed)) {
                    if (abs(c.drag.current) > 85) {
                        host.notices->dismiss(pressed);
                        press.reset();
                    }
                    c.drag.target(0);
                }
            }
        }
        if (hovered != id) {
            hovered = id;
            host.notices->hover(id);
        }
        if (e.type == P::Leave) {
            pressed = 0;
            press.reset();
        }
        if (e.type == P::Button) {
            if (e.pressed) {
                pressed = id;
                press = hit;
                origin = e.sx;
            } else {
                if (pressed && id == pressed && press && hit && press->kind == hit->kind && press->key == hit->key) {
                    if (e.button == BTN_LEFT)
                        clickNotice(*host.notices, id, hit->kind, hit->key, false);
                    if (e.button == BTN_RIGHT)
                        host.notices->dismiss(id);
                    if (e.button == BTN_MIDDLE)
                        host.notices->toggleSticky(id);
                }
                pressed = 0;
                press.reset();
            }
        }
        surface.requestUpdate();
    }
};

ToastStack::ToastStack(Controls &c, WaylandConnection &w, RenderContext &r, wl_output *targetOutput)
    : Surface(w), scene(make_unique<Impl>(c, *this)), output(targetOutput) {
    setRenderContext(&r);
    setSceneRoot(&scene->root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) { scene->prepare(); });
    setConfigureCallback([this](uint32_t, uint32_t) { refresh(); });
    setScaleChangedCallback([this](float) { refresh(); });
}
ToastStack::~ToastStack() {
    if (scene->hovered)
        scene->host.notices->hover(0);
    setSceneRoot(nullptr);
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (role)
        zwlr_layer_surface_v1_destroy(role);
}
bool ToastStack::initialize() {
    if (!createWlSurface())
        return false;
    role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                 ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-notifications");
    if (!role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(s, serial);
            static_cast<ToastStack *>(p)->onConfigure(w, h);
        },
        [](void *p, zwlr_layer_surface_v1 *) { static_cast<ToastStack *>(p)->finished = true; }};
    zwlr_layer_surface_v1_add_listener(role, &listener, this);
    auto &cfg = scene->host.config;
    int edge = cfg.height + cfg.margin;
    zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                               (scene->center ? 0
                                                : scene->left ? ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT
                                                              : ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT));
    zwlr_layer_surface_v1_set_size(role, cardWidth, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(role, -1);
    zwlr_layer_surface_v1_set_margin(role, 16 + (cfg.bottom ? 0 : edge), 16, 16 + (cfg.bottom ? edge : 0), 16);
    setInputRegion({});
    setRunning(true);
    wl_surface_commit(m_surface);
    return true;
}
void ToastStack::refresh() {
    scene->dirty = true;
    requestUpdate();
}
void ToastStack::pointer(const PointerEvent &e) { scene->pointer(e); }
void ToastStack::onFrameCallbackDone() {
    if (scene->moving)
        requestUpdate();
}
