#pragma once
#include "feedback.h"
#include <linux/input-event-codes.h>

namespace lazer {
// Both curtains use the same origin and screen-height travel.
constexpr float angles[] = {13, -7, 4, -2}, rest[] = {-930, -560, -390, -220};
inline void placeBand(Box &band, int k, float w, float h, float wave, bool reduce) {
    const bool right = k % 2;
    place(band, right ? -w / 2 : 0, reduce ? rest[k] : std::lerp(h, rest[k], wave), w * 1.5f, h * 1.5f);
    band.setTransformOrigin(right ? w * 1.5f : 0, 0);
    band.setOpacity(reduce ? wave : 1);
}

// Mounted on the same layer surface as the editor, above the launcher. Keep
// copies of display data, never pointers into a replaceable catalog snapshot.
class Confirmation {
    Node *layer = nullptr, *content = nullptr;
    Box *dim{}, *bands[4]{}, *body{}, *tile{}, *caps[2]{};
    Label *name{}, *message{}, *keys[2]{}, *captions[2]{};
    Image *icon{};
    Tween hover;
    Pulse flash;
    AppIndex::CoverStyle style;
    long long started = 0;
    std::string token, id, path;
    int labelIndex = 0;
    bool armed = false, down = false, busy = false, failed = false;
    float bodyAt = 0, waveAt = 0, dimAt = 0, bodyNow = 0, waveNow = 0, dimNow = 0;
    float cx = 0, cy = 0;

    // MotionTokens.outSoft: invert x(t) of the cubic (0.22,1,0.36,1).
    static float backdrop(float x) {
        if (x >= 1 || x <= 0)
            return unit(x);
        float t = x;
        for (int i = 0; i < 5; ++i) {
            float delta = t * (.66f + t * (-.24f + .58f * t)) - x;
            t = unit(t - delta / (.66f + t * (-.48f + 1.74f * t)));
        }
        return 1 - (1 - t) * (1 - t) * (1 - t);
    }

    Color color(size_t i) const {
        const auto &c = style.colors[i];
        return rgba(c[0], c[1], c[2], c[3]);
    }
    void mount(Node &parent, const Look &look) {
        layer = child<Node>(parent);
        dim = box(*layer, hex("#000000"));
        for (int k = 0; k < 4; ++k) {
            bands[k] = box(*layer, look.curtains[k]);
            bands[k]->setRotation(angles[k] * std::numbers::pi_v<float> / 180);
        }
        body = box(*layer, look.surface);
        content = child<Node>(*body);
        tile = box(*content, color(0), 40);
        icon = child<Image>(*tile);
        place(*icon, 32, 32, 96, 96);
        icon->setForegroundTint(fixedColorSpec(look.logoTint));
        flash.mount(*tile, look, 40);
        name = label(*content, "", 24, look.ink, FontWeight::Bold);
        message = label(*content, "", 14, look.muted);
        for (int k = 0; k < 2; ++k) {
            caps[k] = box(*body, color(2), 4);
            keys[k] = label(*caps[k], k ? "Esc" : "Enter", 11, look.ink, FontWeight::SemiBold);
            captions[k] = label(*body, "", 12, look.muted);
        }
    }
    void ask() {
        token = id + ":" + std::to_string(micros());
        if (standalone)
            return;
        printf("question:%s\n", token.c_str());
        fflush(stdout);
    }

  public:
    bool active = false, closing = false;
    bool standalone = false;
    // Same input debounce as the host bridge: the opening key repeat must not
    // confirm a destructive action before the question has been read.
    static constexpr float armingDelayMs = 250.f;
    std::function<void(const std::string &)> onStandaloneConfirm;
    std::string currentToken() const { return token; }
    bool open(Node &root, const Look &look, const AppIndex::CoverStyle &config, const App &app, bool standaloneMode = false,
              std::function<void(const std::string &)> onConfirm = {}) {
        if (!config.enabled)
            return false;
        labelIndex = app.id == "cmd-logout" ? 3 : app.id == "cmd-reboot" ? 5 : app.id == "cmd-shutdown" ? 7 : 0;
        if (!labelIndex)
            return false;
        standalone = standaloneMode;
        onStandaloneConfirm = std::move(onConfirm);
        style = config;
        if (!layer)
            mount(root, look);
        id = app.id;
        path = app.icon;
        name->setText(style.labels[labelIndex]);
        tile->setBorder(color(1), 1);
        for (int k = 0; k < 2; ++k) {
            captions[k]->setText(style.labels[k]);
            caps[k]->setFill(color(2));
            caps[k]->setBorder(color(1), 1);
        }
        active = true;
        closing = armed = down = busy = failed = false;
        bodyNow = dimNow = waveNow = 0;
        hover.jump(0);
        flash.cancel();
        layer->setVisible(true);
        started = micros();
        ask();
        trace("cover_open");
        return true;
    }
    void close(bool immediately = false) {
        if (!active)
            return;
        if (!closing) {
            closing = true;
            armed = down = false;
            if (!standalone) {
                puts("withdraw");
                fflush(stdout);
            }
            started = micros();
            bodyAt = bodyNow;
            waveAt = waveNow;
            dimAt = dimNow;
            trace("cover_close");
        }
        if (immediately) {
            active = false;
            layer->setVisible(false);
        }
    }
    void reply(const std::string &line) {
        if (!active || closing || line.substr(line.find(':') + 1) != token)
            return;
        if (line.starts_with("armed:")) {
            armed = !busy;
            trace("cover_armed");
        } else if (busy && line.starts_with("refused:")) {
            busy = false;
            failed = true;
            trace("cover_refused");
            if (standalone) {
                armed = false;
                started = micros();
            } else {
                ask(); // Retry needs another timed, single-use host grant.
            }
        } else if (busy && line.starts_with("completed:")) {
            trace("cover_completed");
            close();
        }
    }
    void confirm(bool reduce) {
        if (!armed || closing || busy || bodyNow < .7f)
            return;
        armed = failed = down = false;
        busy = true;
        flash.restart(reduce);
        trace("cover_answer");
        if (standalone) {
            if (onStandaloneConfirm)
                onStandaloneConfirm(id);
            else {
                busy = false;
                failed = true;
                armed = false;
                started = micros();
            }
            return;
        }
        printf("confirmed:%s\n", token.c_str());
        fflush(stdout);
    }
    void pointer(const PointerEvent &e, bool reduce) {
        using P = PointerEvent::Type;
        if (closing)
            return;
        const bool hit = e.type != P::Leave && std::abs(e.sx - cx) <= 160 && std::abs(e.sy - cy) <= 160;
        hover.target(hit && !busy ? 1 : 0);
        if (!hit)
            down = false;
        if (e.type == P::Button && e.button == BTN_LEFT) {
            if (e.pressed)
                down = hit && armed && bodyNow >= .7f;
            else if (down)
                confirm(reduce);
        }
    }

    bool draw(Renderer &r, const Look &look, float w, float h) {
        const float age = elapsed(started);
        if (standalone && !armed && !busy && !closing && age >= armingDelayMs) {
            armed = true;
            trace("cover_armed");
        }
        const float t = unit(age / (look.reduce ? fast : closing ? leave : enter));
        const float s = unit(age / (look.reduce ? fast : closing ? leave : backdropEnter));
        bodyNow = closing ? bodyAt * (1 - t * t) : ease(t);
        waveNow = closing ? waveAt * std::cos(s * std::numbers::pi_v<float> / 2) : s * (2 - s);
        dimNow = closing ? dimAt * (1 - backdrop(age / fast)) : backdrop(age / (look.reduce ? fast : 120));
        if (closing && t >= 1) {
            close(true);
            return false;
        }
        place(*layer, 0, 0, w, h);
        place(*dim, 0, 0, w, h);
        dim->setOpacity(.55f * dimNow);
        for (int k = 0; k < 4; ++k)
            placeBand(*bands[k], k, w, h, waveNow, look.reduce);
        place(*body, 0, look.reduce ? 0 : 2 * h * (1 - bodyNow), w, h);
        body->setOpacity(look.reduce ? bodyNow : 1);
        const float reveal = unit((bodyNow - .7f) / .3f);
        place(*content, 0, look.reduce ? 0 : 8 * (1 - reveal), w, h);
        content->setOpacity(reveal);
        bool moving = hover.advance(fast, look.reduce);
        cx = w / 2;
        const float center = h / 2 - 42;
        cy = center + body->y() + content->y();
        place(*tile, cx - 80, center - 80, 160, 160);
        tile->setFill(lerpColor(color(0), look.hoverFill, hover.current));
        tile->setOpacity(busy ? .45f : 1);
        // Zero uses the SVG's 24px intrinsic raster, even in a 96px frame.
        if (icon->sourcePath() != path)
            icon->setSourceFile(r, path, {.targetSize = 96});
        moving |= flash.draw(0, 0, 160, 160);
        alignText(r, *name, cx, center + 108, true);
        message->setColor(failed ? color(3) : look.muted);
        message->setText(failed ? style.labels[2] : busy ? style.labels[labelIndex + 1] : "");
        alignText(r, *message, cx, center + 154, true);
        float total = 20, widths[2];
        for (int k = 0; k < 2; ++k) {
            keys[k]->measure(r);
            captions[k]->measure(r);
            widths[k] = std::max(26.f, keys[k]->width() + 14);
            total += widths[k] + 6 + captions[k]->width();
        }
        float x = std::round((w - total) / 2);
        for (int k = 0; k < 2; ++k) {
            place(*caps[k], x, h - 54, widths[k], 22);
            caps[k]->setOpacity(reveal);
            alignText(r, *keys[k], widths[k] / 2, 11, true);
            captions[k]->setOpacity(reveal);
            alignText(r, *captions[k], x + widths[k] + 6, h - 43);
            x += widths[k] + 26 + captions[k]->width();
        }
        return moving || t < 1;
    }
};
} // namespace lazer
