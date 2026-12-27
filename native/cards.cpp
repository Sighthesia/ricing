#include "cards.h"
#include "controls.h"
#include "ripple.h"
#include "style.h"
#include "core/ui_phase.h"
#include "render/core/texture_manager.h"
#include <algorithm>
#include <cmath>
#include <linux/input-event-codes.h>
#include <optional>
#include <random>

using namespace std;
using namespace lazer;

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr int kCardWidth = 360;
constexpr float kCardRadius = 6.f;
constexpr float kIconStripW = 40.f;
constexpr float kCloseW = 28.f;
constexpr float kContentPad = 12.f;
constexpr float kContentSpacing = 4.f;
constexpr float kActionTopPad = 4.f;
constexpr float kActionHeight = 26.f;
constexpr float kActionRadius = 4.f;
constexpr float kActionGap = 6.f;
constexpr float kMinCardHeight = 72.f;
constexpr float kGap = 6.f;
constexpr float kGlowInset = 12.f;
constexpr float kFlingReserve = 560.f;
constexpr float kQuickFadeMs = 100.f;

bool hasButtons(const Notices::Entry &n) {
    return ranges::any_of(n.actions, [](const auto &a) { return a.first != "default" && !a.second.empty(); });
}

Look resolveCardLook(bool light, const optional<Look> &hostLook) {
    if (hostLook)
        return *hostLook;
    Look l;
    l.light = light;
    if (light) {
        l.surface = hex("#F2F0F5");
        l.railInk = hex("#DDD8E6");
        l.face = hex("#ECE8F2");
        l.hoverFill = hex("#DDD8E6");
        l.ink = railInk;
        l.muted = hex("#625D70");
        l.accent = lazer::accent;
        l.wash = lazer::accent;
        l.halo = blendColor(lazer::accent, hex("#FFFFFF"), 0.95f);
        l.hoverWash = withAlpha(railInk, 0x14 / 255.f);
    } else {
        l.face = lazer::card;
        l.hoverFill = hex("#272332");
        l.railInk = lazer::railInk;
        l.ink = lazer::ink;
        l.muted = lazer::muted;
        l.accent = lazer::accent;
        l.wash = lazer::ink;
        l.halo = blendColor(lazer::ink, hex("#FFFFFF"), 0.65f);
        l.hoverWash = hex("#FFFFFF18");
    }
    return l;
}

Color notifRailColor(const Look &look) {
    if (look.light)
        return look.railInk;
    return rgba(clamp(look.face.r / 1.4f, 0.f, 1.f), clamp(look.face.g / 1.4f, 0.f, 1.f),
                clamp(look.face.b / 1.4f, 0.f, 1.f), 1.f);
}

Color actionRestColor(const Look &look) {
    return look.light ? withAlpha(look.ink, 0x0A / 255.f) : rgba(1.f, 1.f, 1.f, 0x0F / 255.f);
}

Color actionHoverColor(const Look &look) {
    return look.light ? withAlpha(look.ink, 0x14 / 255.f) : rgba(1.f, 1.f, 1.f, 0x18 / 255.f);
}

Color glowForSurface(Color base, Color surface, bool light, bool enabled) {
    if (!enabled)
        return transparent;
    const Color lit = light ? blendColor(base, hex("#FFFFFF"), 0.95f) : blendColor(base, hex("#FFFFFF"), 0.65f);
    if (surface.a <= 0.001f)
        return lit;
    return blendColor(surface, lit, light ? 0.92f : 0.85f);
}

float easeInOutQuart(float t) {
    t = unit(t);
    return t < 0.5f ? 8.f * t * t * t * t : 1.f - powf(-2.f * t + 2.f, 4.f) * 0.5f;
}

float dampValue(float current, float target, float lambda, float dt) {
    return target + (current - target) * expf(-lambda * dt);
}

string formatMetaTime(int64_t timestampMs) {
    if (timestampMs <= 0)
        return {};
    g_autoptr(GDateTime) stamp = g_date_time_new_from_unix_local(timestampMs / 1000);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    if (!stamp || !now)
        return {};
    const bool today = g_date_time_get_day_of_year(now) == g_date_time_get_day_of_year(stamp) &&
                       g_date_time_get_year(now) == g_date_time_get_year(stamp);
    g_autofree char *ts = g_date_time_format(stamp, today ? "%H:%M" : "%m-%d %H:%M");
    return ts ? string(ts) : string{};
}

struct ActionBtnRefs {
    string key;
    Node *root = nullptr;
    Box *bg = nullptr;
    Label *lbl = nullptr;
    Pulse flash{};
    Tween hoverT{};
    Tween pressT{};
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
};

struct CardRefs {
    float height = kMinCardHeight;
    Box *face = nullptr;
    Box *closeBg = nullptr;
    Image *closeMuted = nullptr;
    Image *closeInk = nullptr;
    vector<ActionBtnRefs> actions;
};

CardRefs buildCard(Node &parent, Renderer &r, AppIndex &index, const Notices::Entry &n, float w, const Look &look,
                   bool historyMode, bool interactiveActionFlash, const function<void(CardHit)> &hit) {
    CardRefs refs;
    const Color fg = look.ink;
    const Color dim = look.muted;
    const float cx = kIconStripW + kContentPad;
    const float cw = max(1.f, w - kIconStripW - kCloseW - kContentPad * 2.f);

    auto *face = box(parent, look.face, kCardRadius);
    refs.face = face;
    // Icon rail sits below the content and matches settingsCard darkened 1.4x (dark) or railInk (light).
    auto *rail = box(*face, notifRailColor(look), kCardRadius);

    // Content column stacked dynamically to match LazerNotificationPopup.qml.
    float y = kContentPad;
    bool hasAnyRow = false;
    auto nextRow = [&](float extraTop = 0.f) {
        if (hasAnyRow)
            y += kContentSpacing;
        y += extraTop;
        hasAnyRow = true;
    };

    const string metaTime = historyMode ? formatMetaTime(n.timestamp) : string{};
    const bool showPinDash = historyMode && n.sticky;
    if (!n.app.empty() || !metaTime.empty() || showPinDash) {
        nextRow();
        float headerH = showPinDash ? 12.f : 0.f;
        Label *metaLbl = nullptr;
        Label *appLbl = nullptr;
        if (!metaTime.empty()) {
            metaLbl = label(*face, metaTime, 11.f, dim, FontWeight::Normal);
            metaLbl->measure(r);
            headerH = max(headerH, metaLbl->height());
        }
        if (!n.app.empty()) {
            appLbl = label(*face, n.app, 11.f, dim, FontWeight::Medium);
            appLbl->measure(r);
            headerH = max(headerH, appLbl->height());
        }
        float rightEdge = cx + cw;
        if (metaLbl) {
            metaLbl->setPosition(round(rightEdge - metaLbl->width()), round(y + (headerH - metaLbl->height()) * 0.5f));
            rightEdge -= metaLbl->width() + 6.f;
        }
        if (showPinDash) {
            place(*box(*face, look.accent, 1.5f), round(rightEdge - 8.f), round(y + (headerH - 3.f) * 0.5f), 8.f, 3.f);
            rightEdge -= 14.f;
        }
        if (appLbl) {
            appLbl->setMaxWidth(max(1.f, rightEdge - cx));
            appLbl->measure(r);
            appLbl->setPosition(round(cx), round(y + (headerH - appLbl->height()) * 0.5f));
        }
        y += headerH;
    }

    if (!n.summary.empty()) {
        nextRow();
        auto *summaryLbl = label(*face, n.summary, 14.f, fg, FontWeight::SemiBold);
        summaryLbl->setMaxWidth(cw);
        summaryLbl->setMaxLines(2);
        summaryLbl->measure(r);
        summaryLbl->setPosition(round(cx), round(y));
        y += summaryLbl->height();
    }

    if (!n.body.empty()) {
        nextRow();
        auto *bodyLbl = label(*face, n.body, 12.f, dim, FontWeight::Normal);
        bodyLbl->setMaxWidth(cw);
        bodyLbl->setMaxLines(6);
        bodyLbl->measure(r);
        bodyLbl->setPosition(round(cx), round(y));
        y += bodyLbl->height();
    }

    if (hasButtons(n)) {
        nextRow(kActionTopPad);
        float ax = cx;
        float rowY = y;
        const float rowStartX = cx;
        for (const auto &[aid, atitle] : n.actions) {
            if (aid == "default" || atitle.empty())
                continue;
            auto *probe = label(*face, atitle, 12.f, dim, FontWeight::Medium);
            probe->measure(r);
            const float bw = min(cw, max(32.f, ceil(probe->width()) + 20.f));
            face->removeChild(probe);
            if (ax > rowStartX && ax + bw > rowStartX + cw + 0.5f) {
                ax = rowStartX;
                rowY += kActionHeight + kActionGap;
            }
            auto *btnRoot = child<Node>(*face);
            place(*btnRoot, round(ax), round(rowY), bw, kActionHeight);
            btnRoot->setTransformOrigin(bw * 0.5f, kActionHeight * 0.5f);
            auto *bg = box(*btnRoot, actionRestColor(look), kActionRadius);
            place(*bg, 0.f, 0.f, bw, kActionHeight);
            auto *lbl = label(*btnRoot, atitle, 12.f, dim, FontWeight::Medium);
            lbl->setMaxWidth(max(1.f, bw - 12.f));
            alignText(r, *lbl, bw * 0.5f, kActionHeight * 0.5f, true);
            ActionBtnRefs btn;
            btn.key = aid;
            btn.root = btnRoot;
            btn.bg = bg;
            btn.lbl = lbl;
            btn.pressT.jump(1.f);
            btn.x = round(ax);
            btn.y = round(rowY);
            btn.w = bw;
            btn.h = kActionHeight;
            if (interactiveActionFlash) {
                Look flashLook = look;
                flashLook.halo = glowForSurface(look.wash, look.face, look.light, look.halo.a > 0.f);
                btn.flash.mount(*btnRoot, flashLook, kActionRadius);
                btn.flash.bleed->setZIndex(2);
                btn.flash.wash->setZIndex(2);
            }
            refs.actions.push_back(std::move(btn));
            hit({CardHit::Button, aid, round(ax), round(rowY), bw, kActionHeight});
            ax += bw + kActionGap;
        }
        y = rowY + kActionHeight;
    }

    const float h = max(kMinCardHeight, ceil(y + kContentPad));
    refs.height = h;
    place(*face, 0.f, 0.f, w, h);
    place(*rail, 0.f, 0.f, kIconStripW, h);

    // 24x24 icon centered inside the 40xh rail; fallback to bell.svg or application-x-executable.
    string iconPath = n.icon.empty() ? string{} : index.iconPath(n.icon);
    if (!n.image && !n.icon.empty() && iconPath.empty())
        iconPath = index.iconPath("application-x-executable");
    const float iconY = round((h - 24.f) * 0.5f);
    if (n.image || !iconPath.empty()) {
        auto *icon = child<Image>(*face);
        place(*icon, 8.f, iconY, 24.f, 24.f);
        if (n.image) {
            const auto &im = *n.image;
            icon->setSourceRaw(r, im.rgba.data(), im.rgba.size(), im.width, im.height, im.width * 4,
                               PixmapFormat::RGBA);
        } else {
            icon->setSourceFile(r, iconPath);
        }
    } else {
        svg(*face, r, "bell.svg", 24.f, dim)->setPosition(8.f, iconY);
    }

    // Full-height 28px close column on the right with #26000000 hover overlay.
    auto *closeBg = box(*face, hex("#26000000"), 0.f);
    closeBg->setRadii({0.f, kCardRadius, kCardRadius, 0.f});
    place(*closeBg, w - kCloseW, 0.f, kCloseW, h);
    closeBg->setOpacity(0.f);
    auto *closeMuted = svg(*face, r, "close.svg", 14.f, dim);
    closeMuted->setPosition(round(w - 21.f), round(h * 0.5f - 7.f));
    auto *closeInk = svg(*face, r, "close.svg", 14.f, fg);
    closeInk->setPosition(round(w - 21.f), round(h * 0.5f - 7.f));
    closeInk->setOpacity(0.f);
    refs.closeBg = closeBg;
    refs.closeMuted = closeMuted;
    refs.closeInk = closeInk;

    hit({CardHit::Close, {}, w - kCloseW, 0.f, kCloseW, h});
    hit({CardHit::Body, {}, 0.f, 0.f, w, h});
    return refs;
}

float randomFlingVx() {
    static thread_local mt19937 rng{random_device{}()};
    uniform_real_distribution<float> dist(0.f, 1.f);
    return -0.3f - dist(rng) * 0.5f;
}
} // namespace

float cardHeight(const Notices::Entry &n) {
    float y = kContentPad;
    bool hasAnyRow = false;
    auto nextRow = [&](float extraTop = 0.f) {
        if (hasAnyRow)
            y += kContentSpacing;
        y += extraTop;
        hasAnyRow = true;
    };
    if (!n.app.empty() || n.timestamp > 0 || n.sticky) {
        nextRow();
        y += 15.f;
    }
    if (!n.summary.empty()) {
        nextRow();
        y += 19.f;
    }
    if (!n.body.empty()) {
        nextRow();
        y += n.body.size() > 46 ? 34.f : 17.f;
    }
    if (hasButtons(n)) {
        nextRow(kActionTopPad);
        y += kActionHeight;
    }
    return max(kMinCardHeight, y + kContentPad);
}

void renderCard(Node &parent, Renderer &r, AppIndex &index, const Notices::Entry &n, float w, bool light,
                const function<void(CardHit)> &hit) {
    const Look look = resolveCardLook(light, nullopt);
    buildCard(parent, r, index, n, w, look, true, false, hit);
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
        CardRefs refs;
        RectNode *entryBleed = nullptr;
        Box *entryWash = nullptr;
        RippleNode *rippleNode = nullptr;
        vector<CardHit> hits;
        Spring reveal{.spec = springToast}, position{.spec = springCrisp};
        Spring dragSpringX{.spec = springDrag}, dragSpringY{.spec = springDrag};
        Tween fade, cardHover, closeHover;
        long long entryFlashStart = 0;
        long long flingStartUs = 0;
        long long lastFlingUs = 0;
        long long lastDragUs = 0;
        float height = kMinCardHeight;
        float x = 0.f, y = 0.f;
        float dragX = 0.f, dragY = 0.f;
        float flingStartX = 0.f, flingStartY = 0.f;
        bool springing = false;
        float vx = 0.f, vy = 0.f;
        float rawPressX = 0.f, rawPressY = 0.f;
        bool dragged = false;
        bool leaving = false;
        bool quickFade = false;
        bool flashTriggered = false;
    };
    vector<Toast> cards;
    string outputName;
    bool bottom = false, left = false, center = false;
    bool dirty = true, moving = false, reduce = reducedMotion();
    uint32_t hoveredCard = 0, pressedCard = 0;
    optional<CardHit> hoveredHit, pressedHit;
    vector<InputRect> input;

    Impl(Controls &c, ToastStack &s) : host(c), surface(s) {
        auto &pos = c.config.noticePosition;
        bottom = pos.starts_with("bottom");
        left = pos.ends_with("left");
        center = pos.ends_with("center");
    }

    Look currentLook() const { return resolveCardLook(host.light, host.hostLook); }

    float surfaceWidthTarget() const {
        return center ? (kCardWidth + kGlowInset * 2.f) : (kCardWidth + kFlingReserve + kGlowInset);
    }

    float cardRestX() const { return (!center && !left) ? kFlingReserve : kGlowInset; }

    int topTossPad() const {
        const auto &cfg = host.config;
        if (cfg.bottom)
            return 0;
        return min(cfg.height + cfg.margin + 4, 52);
    }

    int topMarginPx() const {
        const auto &cfg = host.config;
        if (cfg.bottom)
            return 4;
        return max(0, cfg.height + cfg.margin + 4 - topTossPad());
    }

    void outputMetrics(float &sw, float &sh, float &winX, float &winY) const {
        auto [ow, oh] = surface.outputExtent();
        sw = float(ow > 0 ? ow : kCardWidth);
        sh = float(oh > 0 ? oh : 720);
        const float marginSide = 4.f;
        const float surfW = surfaceWidthTarget();
        winX = center ? (sw - surfW) * 0.5f : (left ? marginSide : (sw - marginSide - surfW));
        winY = float(topMarginPx());
    }

    void triggerFling(Toast &c, bool runFling) {
        if (c.leaving)
            return;
        c.leaving = true;
        c.springing = false;
        c.quickFade = !runFling || reduce;
        c.flingStartUs = c.lastFlingUs = micros();
        c.flingStartX = c.dragX;
        c.flingStartY = c.dragY;
        if (runFling && !reduce) {
            if (c.vx > -0.3f)
                c.vx = randomFlingVx();
            c.vy = c.dragged ? min(c.vy, flingInitialVy * 0.65f) : flingInitialVy;
        }
        c.fade.target(0.f);
    }

    void sync(Renderer &r) {
        if (surface.width() <= 0.f || surface.height() <= 0.f)
            return;
        dirty = false;
        const Look look = currentLook();
        const bool glowEnabled = host.config.flashGlow && !host.suppressEffects;
        const Color flashCol = blendColor(hex("#FFFFFF"), look.accent, 0.5f);
        const Color haloCol = glowForSurface(flashCol, look.face, look.light, glowEnabled);
        float sw = 0.f, sh = 0.f, winX = 0.f, winY = 0.f;
        outputMetrics(sw, sh, winX, winY);
        const float restX = cardRestX();

        root.setSize(surface.width(), surface.height());
        vector<Toast> next;
        float y = bottom ? (surface.height() - kGlowInset) : float(topTossPad()) + kGlowInset;
        vector<pair<float, float>> newTriggers;
        for (const auto &n : host.notices->history) {
            if (!n.popup)
                continue;
            auto old = ranges::find_if(cards, [&](const auto &c) { return c.entry.id == n.id; });
            auto &t = next.emplace_back();
            const bool isNew = (old == cards.end());
            if (!isNew) {
                t = std::move(*old);
                old->node = nullptr;
                if (t.node)
                    root.removeChild(t.node);
            }
            t.leaving = false;
            t.quickFade = false;
            t.entry = n;
            t.node = child<Node>(root);
            t.node->setClipChildren(false);
            t.hits.clear();
            t.refs = buildCard(*t.node, r, host.index, n, float(kCardWidth), look, false, true,
                               [&](CardHit h) { t.hits.push_back(std::move(h)); });
            const float h = t.refs.height;
            t.height = h;
            t.node->setSize(float(kCardWidth), h);
            t.node->setTransformOrigin(float(kCardWidth) * 0.5f, h * 0.5f);

            // Entry flash (osu LoadComplete entry tier) above card content.
            t.entryBleed = child<RectNode>(*t.node);
            t.entryBleed->setHitTestVisible(false);
            t.entryBleed->setZIndex(10);
            t.entryBleed->setStyle({.fill = withAlpha(haloCol, haloCol.a * (look.light ? 1.f : 0.7f)),
                                    .radius = kCardRadius,
                                    .softness = kGlowInset * 1.25f,
                                    .outerShadow = true});
            place(*t.entryBleed, 0.f, 0.f, float(kCardWidth), h);
            t.entryBleed->setVisible(false);

            t.entryWash = box(*t.node, flashCol, kCardRadius);
            t.entryWash->setHitTestVisible(false);
            t.entryWash->setZIndex(10);
            place(*t.entryWash, 0.f, 0.f, float(kCardWidth), h);
            t.entryWash->setVisible(false);

            // Shared glow pulse painted above the entry flash wash so the sweep stays legible.
            t.rippleNode = child<RippleNode>(*t.node);
            t.rippleNode->setHitTestVisible(false);
            t.rippleNode->setZIndex(11);
            place(*t.rippleNode, -kGlowInset, -kGlowInset, float(kCardWidth) + kGlowInset * 2.f,
                  h + kGlowInset * 2.f);
            t.rippleNode->setVisible(false);

            if (bottom)
                y -= h;
            if (isNew) {
                t.position.jump(y);
                t.reveal.jump(reduce ? 1.f : 0.f);
                t.fade.jump(reduce ? 1.f : 0.f);
                t.reveal.target(1.f);
                t.fade.target(1.f);
                t.entryFlashStart = reduce ? 0 : micros();
                t.flashTriggered = true;
                if (!reduce) {
                    const float entryX = winX + restX + (left ? 0.f : float(kCardWidth));
                    const float entryY = winY + y + h * 0.5f;
                    newTriggers.emplace_back(entryX, entryY);
                }
            } else {
                t.position.target(y);
                t.reveal.target(1.f);
                t.fade.target(1.f);
            }
            if (t.refs.face)
                t.refs.face->setFill(blendColor(look.face, look.hoverFill, t.cardHover.current));
            if (t.refs.closeBg)
                t.refs.closeBg->setOpacity(t.closeHover.current);
            if (t.refs.closeMuted)
                t.refs.closeMuted->setOpacity(1.f - t.closeHover.current);
            if (t.refs.closeInk)
                t.refs.closeInk->setOpacity(t.closeHover.current);
            if (!bottom)
                y += h;
            y += bottom ? -kGap : kGap;
        }
        for (auto &old : cards) {
            if (!old.node)
                continue;
            if (!old.leaving)
                triggerFling(old, true);
            next.push_back(std::move(old));
        }
        cards = std::move(next);
        for (const auto &[ex, ey] : newTriggers)
            host.ripple.trigger("", ex, ey);
    }

    void prepare() {
        UiPhaseScope scope(UiPhase::Layout);
        reduce = reducedMotion();
        if (dirty)
            sync(surface.renderTarget().renderer());
        const Look look = currentLook();
        const Color btnRest = actionRestColor(look);
        const Color btnHover = actionHoverColor(look);
        const bool glowEnabled = host.config.flashGlow && !host.suppressEffects;
        float sw = 0.f, sh = 0.f, winX = 0.f, winY = 0.f;
        outputMetrics(sw, sh, winX, winY);
        const float restX = cardRestX();
        const long long nowUs = micros();

        vector<InputRect> regions;
        moving = false;
        for (auto &c : cards) {
            moving |= c.position.advance(reduce);
            if (c.springing) {
                const bool sx = c.dragSpringX.advance(reduce);
                const bool sy = c.dragSpringY.advance(reduce);
                c.dragX = c.dragSpringX.current;
                c.dragY = c.dragSpringY.current;
                c.springing = sx || sy;
                moving |= c.springing;
            }
            const bool isCardHovered = !c.leaving && hoveredCard == c.entry.id;
            const bool isCloseHovered =
                isCardHovered && hoveredHit && hoveredHit->kind == CardHit::Close;
            c.cardHover.target(isCardHovered ? 1.f : 0.f);
            c.closeHover.target(isCloseHovered ? 1.f : 0.f);
            moving |= c.cardHover.advance(fast, reduce);
            moving |= c.closeHover.advance(fast, reduce);
            if (c.refs.face)
                c.refs.face->setFill(blendColor(look.face, look.hoverFill, c.cardHover.current));
            if (c.refs.closeBg)
                c.refs.closeBg->setOpacity(c.closeHover.current);
            if (c.refs.closeMuted)
                c.refs.closeMuted->setOpacity(1.f - c.closeHover.current);
            if (c.refs.closeInk)
                c.refs.closeInk->setOpacity(c.closeHover.current);
            for (auto &btn : c.refs.actions) {
                const bool bh = isCardHovered && hoveredHit && hoveredHit->kind == CardHit::Button &&
                                hoveredHit->key == btn.key;
                const bool bp = !c.leaving && pressedCard == c.entry.id && pressedHit &&
                                pressedHit->kind == CardHit::Button && pressedHit->key == btn.key;
                btn.hoverT.target(bh ? 1.f : 0.f);
                btn.pressT.target((bp && !reduce) ? 0.985f : 1.f);
                moving |= btn.hoverT.advance(fast, reduce);
                moving |= btn.pressT.advance(fast, reduce);
                if (btn.bg)
                    btn.bg->setFill(blendColor(btnRest, btnHover, btn.hoverT.current));
                if (btn.lbl)
                    btn.lbl->setColor(blendColor(look.muted, look.ink, btn.hoverT.current));
                if (btn.root)
                    btn.root->setScale(btn.pressT.current);
                if (btn.flash.bleed && btn.flash.wash)
                    moving |= btn.flash.draw(0.f, 0.f, btn.w, btn.h);
            }

            if (!c.leaving) {
                moving |= c.reveal.advance(reduce);
                moving |= c.fade.advance(notificationEntryFade, reduce, Ease::OutQuint);
                const float p = c.reveal.current;
                const float slideX = (left ? -1.f : 1.f) * (center ? 0.f : float(kCardWidth)) * (1.f - p);
                const float slideY = center ? (bottom ? 24.f : -24.f) * (1.f - p) : 0.f;
                c.x = slideX + c.dragX;
                c.y = c.position.current + slideY + c.dragY;
                c.node->setScale((center && !reduce) ? max(0.01f, std::lerp(0.86f, 1.f, p)) : 1.f);
            } else {
                const float fadeDur = c.quickFade ? kQuickFadeMs : notificationFlingFade;
                moving |= c.fade.advance(fadeDur, reduce, c.quickFade ? Ease::OutQuad : Ease::InQuad);
                c.node->setScale(1.f);
                if (!c.quickFade && !reduce) {
                    const float ageMs = max(0.f, float(nowUs - c.flingStartUs) * 0.001f);
                    c.dragX = c.flingStartX + c.vx * ageMs;
                    c.dragY = c.flingStartY + flingDropY(ageMs, c.vy);
                    c.x = c.dragX;
                    c.y = c.position.current + c.dragY;
                    moving = true;
                }
            }
            const float rotDeg = min(0.f, c.dragX * 0.1f);
            c.node->setRotation(rotDeg * kPi / 180.f);
            c.node->setPosition(round(restX + c.x), round(c.y));
            c.node->setOpacity(c.fade.current);

            // Entry flash (2000ms OutQuart wash + 12px outer SDF halo).
            if (c.entryFlashStart && !reduce) {
                const float t = unit(float(nowUs - c.entryFlashStart) * 0.001f / entryFlashDuration);
                const float level = 1.f - easeOutQuart(t);
                if (level <= 0.f) {
                    c.entryFlashStart = 0;
                    if (c.entryWash)
                        c.entryWash->setVisible(false);
                    if (c.entryBleed)
                        c.entryBleed->setVisible(false);
                } else {
                    if (c.entryWash) {
                        c.entryWash->setVisible(true);
                        c.entryWash->setOpacity(level);
                    }
                    if (c.entryBleed) {
                        c.entryBleed->setVisible(glowEnabled);
                        c.entryBleed->setOpacity(min(1.f, 2.f * level));
                    }
                    moving = true;
                }
            } else {
                if (c.entryWash)
                    c.entryWash->setVisible(false);
                if (c.entryBleed)
                    c.entryBleed->setVisible(false);
            }

            // Shared screen-space ripple sliced by this card's rounded boundary.
            if (c.rippleNode) {
                const float cardScreenX = winX + restX + c.x;
                const float cardScreenY = winY + c.y;
                moving |= c.rippleNode->sync(host.ripple, outputName, cardScreenX, cardScreenY, sw, sh,
                                             kCardRadius, look.light, look.accent, nowUs, 0.78f, 0.72f,
                                             kGlowInset, kGlowInset, float(kCardWidth), c.height, kGlowInset);
            }

            if (!c.leaving)
                regions.push_back({int(round(restX + c.x)), int(round(c.y)), kCardWidth, int(round(c.height))});
        }
        erase_if(cards, [&](auto &c) {
            if (!c.leaving || c.fade.current > 0.f)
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
        const float restX = cardRestX();
        uint32_t id = 0;
        optional<CardHit> hit;
        for (auto &c : cards) {
            if (c.leaving)
                continue;
            const float lx = e.sx - (restX + c.x);
            const float ly = e.sy - c.y;
            if (e.type != P::Leave && !id) {
                for (const auto &h : c.hits) {
                    if (lx >= h.x && lx < h.x + h.w && ly >= h.y && ly < h.y + h.h) {
                        hit = h;
                        id = c.entry.id;
                        break;
                    }
                }
            }
            if (c.entry.id == pressedCard && pressedHit && pressedHit->kind == CardHit::Body) {
                if (e.type == P::Motion) {
                    float rawDx = e.sx - c.rawPressX;
                    float rawDy = e.sy - c.rawPressY;
                    if (hypot(rawDx, rawDy) > 6.f)
                        c.dragged = true;
                    const float len = hypot(rawDx, rawDy);
                    const float diminish = len <= 0.f ? 0.f : powf(len, 0.8f) / len;
                    float dx = rawDx * diminish;
                    float dy = rawDy * diminish;
                    if (dx >= 0.f)
                        dy = 0.f;
                    else
                        dy *= easeInOutQuart(min(1.f, -dx / 200.f));
                    const long long nowUs = micros();
                    const float dt = max(1.f, float(nowUs - c.lastDragUs) * 0.001f);
                    c.vx = dampValue(c.vx, (dx - c.dragX) / dt, 40.f, dt);
                    c.vy = dampValue(c.vy, (dy - c.dragY) / dt, 40.f, dt);
                    c.lastDragUs = nowUs;
                    c.dragX = dx;
                    c.dragY = dy;
                }
                if (e.type == P::Leave || (e.type == P::Button && !e.pressed)) {
                    const float rotDeg = min(0.f, c.dragX * 0.1f);
                    if (c.dragged && (rotDeg < -10.f || c.vx < -0.3f)) {
                        triggerFling(c, true);
                        host.notices->dismiss(pressedCard);
                        pressedCard = 0;
                        pressedHit.reset();
                    } else if (c.dragged && (c.dragX > 30.f || c.vx > 0.3f)) {
                        triggerFling(c, false);
                        host.notices->dismiss(pressedCard);
                        pressedCard = 0;
                        pressedHit.reset();
                    } else if (c.dragged) {
                        c.dragSpringX.jump(c.dragX);
                        c.dragSpringY.jump(c.dragY);
                        c.dragSpringX.target(0.f, springDrag, c.vx * 1000.f);
                        c.dragSpringY.target(0.f, springDrag, c.vy * 1000.f);
                        c.springing = !reduce;
                        if (reduce)
                            c.dragX = c.dragY = 0.f;
                    }
                }
            }
        }
        hoveredHit = hit;
        if (hoveredCard != id) {
            hoveredCard = id;
            host.notices->hover(id);
        }
        if (e.type == P::Leave) {
            pressedCard = 0;
            pressedHit.reset();
        } else if (e.type == P::Button) {
            if (e.pressed) {
                pressedCard = id;
                pressedHit = hit;
                for (auto &c : cards) {
                    if (c.entry.id == id && !c.leaving) {
                        c.rawPressX = e.sx;
                        c.rawPressY = e.sy;
                        c.vx = c.vy = 0.f;
                        c.lastDragUs = micros();
                        c.springing = false;
                        c.dragSpringX.jump(c.dragX);
                        c.dragSpringY.jump(c.dragY);
                        c.dragged = false;
                        break;
                    }
                }
            } else {
                if (pressedCard && id == pressedCard && pressedHit && hit && pressedHit->kind == hit->kind &&
                    pressedHit->key == hit->key) {
                    bool draggedBody = false;
                    for (auto &c : cards) {
                        if (c.entry.id == id) {
                            draggedBody = c.dragged && hit->kind == CardHit::Body;
                            if (hit->kind == CardHit::Button) {
                                for (auto &btn : c.refs.actions)
                                    if (btn.key == hit->key)
                                        btn.flash.restart(reduce);
                            }
                            break;
                        }
                    }
                    if (!draggedBody) {
                        if (e.button == BTN_LEFT) {
                            if (hit->kind == CardHit::Close || hit->kind == CardHit::Button) {
                                for (auto &c : cards)
                                    if (c.entry.id == id)
                                        triggerFling(c, true);
                            }
                            clickNotice(*host.notices, id, hit->kind, hit->key, false);
                        } else if (e.button == BTN_RIGHT) {
                            for (auto &c : cards)
                                if (c.entry.id == id)
                                    triggerFling(c, true);
                            host.notices->dismiss(id);
                        } else if (e.button == BTN_MIDDLE) {
                            host.notices->toggleSticky(id);
                        }
                    }
                }
                pressedCard = 0;
                pressedHit.reset();
            }
        }
        surface.requestUpdate();
    }
};

ToastStack::ToastStack(Controls &c, WaylandConnection &w, RenderContext &r, wl_output *targetOutput)
    : Surface(w), scene(make_unique<Impl>(c, *this)), output(targetOutput) {
    if (output) {
        if (const auto *out = w.findOutputByWl(output); out && !out->connectorName.empty())
            scene->outputName = out->connectorName;
    }
    if (scene->outputName.empty() && w.outputs().size() == 1 && !w.outputs().front().connectorName.empty())
        scene->outputName = w.outputs().front().connectorName;
    setRenderContext(&r);
    setSceneRoot(&scene->root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) { scene->prepare(); });
    setConfigureCallback([this](uint32_t, uint32_t) { refresh(); });
    setScaleChangedCallback([this](float) { refresh(); });
}

ToastStack::~ToastStack() {
    if (scene->hoveredCard)
        scene->host.notices->hover(0);
    setSceneRoot(nullptr);
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (role)
        zwlr_layer_surface_v1_destroy(role);
}

pair<int, int> ToastStack::outputExtent() const {
    if (output) {
        if (const auto *out = m_connection.findOutputByWl(output);
            out && out->logicalWidth > 0 && out->logicalHeight > 0)
            return {out->logicalWidth, out->logicalHeight};
    }
    if (!m_connection.outputs().empty()) {
        const auto &o = m_connection.outputs().front();
        if (o.logicalWidth > 0 && o.logicalHeight > 0)
            return {o.logicalWidth, o.logicalHeight};
    }
    return {int(width()), 720};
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
    const int edge = cfg.height + cfg.margin;
    const uint32_t surfW = uint32_t(scene->surfaceWidthTarget());
    zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                               (scene->center ? 0
                                                : scene->left ? ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT
                                                              : ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT));
    zwlr_layer_surface_v1_set_size(role, surfW, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(role, -1);
    zwlr_layer_surface_v1_set_margin(role, scene->topMarginPx(), 4, 4 + (cfg.bottom ? edge : 0), 4);
    setInputRegion({});
    setRunning(true);
    wl_surface_commit(m_surface);
    return true;
}

void ToastStack::refresh() {
    scene->dirty = true;
    requestUpdate();
}

void ToastStack::wakeRipple() { requestUpdate(); }

void ToastStack::pointer(const PointerEvent &e) { scene->pointer(e); }

void ToastStack::onFrameCallbackDone() {
    if (scene->moving)
        requestUpdate();
}
