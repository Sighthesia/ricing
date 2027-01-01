#pragma once
#include "clip_taxonomy.h"
#include "feedback.h"
#include "render/core/texture_manager.h"
#include "ui/controls/selectable_label.h"

namespace launcher {
// LauncherPage.previewPane: hover borrows the preview, not activation.
// Only the current subject owns a texture. The footer is outside the scroller.
class ClipPreview {
    Box *surface = nullptr, *backdrop = nullptr, *footer = nullptr;
    Node *viewport = nullptr;
    Label *caption = nullptr;
    SelectableLabel *text = nullptr;
    Image *image = nullptr;
    std::string subject, painted;
    bool ready = false;
    float limit = 0, laidOut = 0;
    lazer::Tween scroll, reveal;

  public:
    void mount(Node &parent, const lazer::Look &look) {
        using namespace lazer;
        surface = box(parent, look.face, 6);
        surface->setClipChildren(true);
        surface->setVisible(false);
        viewport = child<Node>(*surface);
        viewport->setClipChildren(true);
        backdrop = box(*viewport, look.hoverFill, 4);
        image = child<Image>(*backdrop);
        image->setFit(ImageFit::Contain);
        text = child<SelectableLabel>(*viewport);
        text->label().setFontSize(12);
        text->label().setColor(look.ink);
        text->label().setMaxLines(0);
        footer = box(*surface, look.railInk, 6);
        caption = label(*footer, "", 11, look.muted);
    }

    void recolor(const lazer::Look &look) {
        if (!surface)
            return;
        surface->setFill(look.face);
        backdrop->setFill(look.hoverFill);
        text->label().setColor(look.ink);
        footer->setFill(look.railInk);
        caption->setColor(look.muted);
    }

    bool contains(float x, float y) const { return surface->visible() && surface->containsScenePoint(x, y); }
    bool selectable(float x, float y) const {
        return contains(x, y) && viewport->containsScenePoint(x, y) && text->visible() && text->containsScenePoint(x, y);
    }
    bool focused() const { return text->focused(); }
    void wheel(float delta) { scroll.target(std::clamp(scroll.to + delta, 0.f, limit)); }
    void retry(Sources &sources) {
        if (!subject.empty() && subject == sources.preview.id && !sources.preview.error.empty()) {
            ready = false;
            sources.requestPreview(subject);
        }
    }
    bool copy(Sources &sources) {
        auto selection = text->selectedText();
        if (!focused() || selection.empty())
            return false;
        sources.copyText(std::string(selection));
        return true;
    }

    void layout(float x, float y, float w, float h) {
        using namespace lazer;
        place(*surface, x, y, w, h);
        place(*viewport, 10, 10, w - 20, h - 47);
        place(*backdrop, 0, 0, viewport->width(), viewport->height());
        place(*image, 0, 0, viewport->width(), viewport->height());
        place(*footer, 0, h - 27, w, 27);
        caption->setMaxWidth(viewport->width());
        laidOut = 0;
    }

    bool draw(Renderer &r, Sources &sources, const App *row, bool reduced) {
        using namespace lazer;
        if (!row && subject.empty())
            return false;
        bool changed = !row || subject != row->id || sources.preview.id != row->id;
        if (changed) {
            subject = row ? row->id : std::string{};
            sources.requestPreview(subject);
            surface->setVisible(row != nullptr);
            text->clearSelection();
            text->setText("");
            painted.clear();
            scroll.jump(0);
            reveal.jump(0);
            limit = laidOut = 0;
            image->clear(r);
            backdrop->setVisible(false);
            ready = false;
        }
        if (!row)
            return false;
        auto &data = sources.preview;
        const bool resolved = !data.loading && data.id == subject;
        if (changed || (!ready && resolved)) {
            ready = resolved;
            bool picture = ready && !data.rgba.empty() &&
                           image->setSourceRaw(r, data.rgba.data(), data.rgba.size(), data.rasterWidth,
                                               data.rasterHeight, data.rasterWidth * 4, PixmapFormat::RGBA, true);
            backdrop->setVisible(picture);
            text->setVisible(!picture);
            if (picture) {
                // The Image now owns its copy (including context recovery).
                std::vector<uint8_t>().swap(data.rgba);
                std::string meta = (row->clipCurrent ? "当前  ·  " : "") +
                                   std::to_string(data.width) + " × " + std::to_string(data.height);
                if (const auto ts = formatClipTime(row->clipTimeMs); !ts.empty())
                    meta += "  ·  " + ts;
                caption->setText(meta);
            } else {
                painted = ready && data.error.empty() ? data.text : row->title;
                text->setText(painted, false);
                std::string meta = row->clipCurrent ? "当前  ·  " : "";
                if (!ready)
                    meta += row->comment;
                else if (!data.error.empty())
                    meta += data.error + "  ·  F5 重试";
                else if (data.rgba.empty()) {
                    meta += "text/plain  ·  " + std::to_string(g_utf8_strlen(painted.c_str(), -1)) + " 字符";
                    if (const auto ts = formatClipTime(row->clipTimeMs); !ts.empty())
                        meta += "  ·  " + ts;
                } else
                    meta += "图像预览不可用";
                caption->setText(meta);
            }
            laidOut = 0;
            reveal.target(1);
        }
        const float width = viewport->width();
        if (width > 0 && laidOut != width) {
            alignText(r, *caption, 10, 13.5f);
            if (text->visible()) {
                text->label().setMaxWidth(width);
                text->label().measure(r);
                float height = text->label().height();
                text->arrange(r, {.width = width, .height = height});
                limit = std::max(0.f, height - viewport->height());
                scroll.jump(std::clamp(scroll.current, 0.f, limit));
            }
            laidOut = width;
        }
        bool moving = scroll.advance(scrollMs, reduced);
        moving |= reveal.advance(fast, reduced);
        text->setTranslate(0, -scroll.current);
        viewport->setOpacity(reveal.current);
        return moving;
    }
};
} // namespace launcher
