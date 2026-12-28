#pragma once
#include "feedback.h"
#include "ui/controls/input.h"

namespace lazer {
// OsuTextCaret.qml and OsuTextField.qml. Keep Noctalia's real cursor stops,
// selection, scrolling and IME coordinates independent of the painted caret.
class EditorFeedback {
    static constexpr float size = 14, inset = 12, glideMs = 60, fadeMs = 200, beatMs = 300;
    Box *caret = nullptr;
    Node *flyout = nullptr;
    Timer beat;
    Tween position, visibility;
    bool focused = false, reduced = false, composing = false;
    long long phase = 0;
    std::string previous;
    float previousX = inset;
    size_t sliceStart = 0, sliceLength = 0;
    struct Drop {
        Label *text;
        long long start;
        float y;
    };
    std::vector<Drop> drops;

    void pulse() {
        const float t = std::fmod(elapsed(phase), beatMs) / beatMs;
        const float level = reduced || !focused ? 1 : .55f + .15f * std::cos(std::numbers::pi_v<float> * t);
        caret->setOpacity(visibility.current * level);
    }

    void focus(bool active) {
        focused = active;
        visibility.target(active);
        phase = micros();
        beat.stop();
        // A settled beat is paint-only: never relayout the list for a blink.
        if (active && !reduced)
            beat.startRepeating(std::chrono::milliseconds(25), [this] { pulse(); });
    }

    // Diff committed text at UTF-8 boundaries. Shape the deleted run as a
    // unit so ligatures and combining marks fall on the same clock.
    void detach(Renderer &r, std::string_view next, Color ink) {
        auto old = std::string_view(previous);
        size_t start = 0;
        while (start < std::min(old.size(), next.size()) && old[start] == next[start])
            ++start;
        if (start == old.size())
            return;
        auto continuation = [](char c) { return (c & 0xc0) == 0x80; };
        while (start && continuation(old[start]))
            --start;
        size_t end = old.size(), tail = next.size();
        while (end > start && tail > start && old[end - 1] == next[tail - 1]) {
            --end;
            --tail;
        }
        while (end < old.size() && continuation(old[end]))
            ++end;
        // Never rasterize an entire large paste for a one-line animation.
        start = std::max(start, sliceStart);
        end = std::min(end, sliceStart + sliceLength);
        if (end <= start)
            return;
        std::vector<float> edges;
        r.measureTextCursorStops(old.substr(sliceStart, sliceLength), size,
                                 {start - sliceStart, end - sliceStart}, edges);
        if (edges.size() != 2)
            return;
        float x = previousX + std::min(edges[0], edges[1]) - inset;
        if (x >= flyout->width() || previousX + std::max(edges[0], edges[1]) <= inset)
            return;
        auto text = label(*flyout, old.substr(start, end - start), size, ink);
        text->measure(r);
        float y = std::round((40 - text->height()) / 2);
        text->setPosition(x, y);
        drops.push_back({text, micros(), y});
    }

  public:
    void mount(Input &editor, Node &parent, const Look &look) {
        reduced = look.reduce;
        editor.setHorizontalPadding(inset - 3); // Input already adds a 3px inner inset.
        editor.useExternalCaret(look.logoTint);
        editor.setOnFocusGain([this] { focus(true); });
        editor.setOnFocusLoss([this] { focus(false); });
        flyout = child<Node>(parent);
        flyout->setClipChildren(true);
        flyout->setHitTestVisible(false);
        flyout->setZIndex(1);
        caret = box(*flyout, look.ink, 1);
        caret->setHitTestVisible(false);
        caret->setOpacity(0);
    }

    void recolor(Input &editor, const Look &look) {
        reduced = look.reduce;
        editor.useExternalCaret(look.logoTint);
        if (caret)
            caret->setFill(look.ink);
    }

    // Host-side clears (Escape, reopen, source switch) are not edits.
    void reset() {
        previous.clear();
        composing = false;
        position.jump(0);
        for (auto &drop : drops)
            flyout->removeChild(drop.text);
        drops.clear();
    }

    bool draw(Renderer &r, Input &editor, Color ink) {
        place(*flyout, editor.x() + inset, editor.y(), editor.width() - 2 * inset, editor.height() * 1.5f);
        if (!reduced && !composing && !editor.composing() && focused && previous != editor.value())
            detach(r, editor.value(), ink);
        composing = editor.composing();
        previous = editor.value();
        previousX = editor.textLeft();
        sliceStart = editor.textStart();
        sliceLength = editor.textLength();
        std::erase_if(drops, [&](Drop &drop) {
            float t = unit(elapsed(drop.start) / fadeMs);
            if (t >= 1) {
                flyout->removeChild(drop.text);
                return true;
            }
            drop.text->setPosition(drop.text->x(), drop.y + drop.text->height() * t * t);
            drop.text->setOpacity(1 - t);
            return false;
        });

        position.target(editor.caretLeft() - inset);
        for (auto *leg : {&position, &visibility}) {
            if (leg->current == leg->to)
                continue;
            float t = reduced ? 1 : unit(elapsed(leg->start) / (leg == &position ? glideMs : fadeMs));
            if (leg == &position || focused)
                t = t * (2 - t);
            leg->current = std::lerp(leg->from, leg->to, t);
        }
        place(*caret, position.current, (editor.height() - 18) / 2, 3, 18);
        pulse();
        return !drops.empty() || position.current != position.to || visibility.current != visibility.to;
    }
};
} // namespace lazer
