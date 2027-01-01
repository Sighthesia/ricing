#include "screen_corners.h"
#include "style.h"
#include "render/backend/render_backend.h"
#include "render/backend/render_extension.h"
#include "render/core/shader_program.h"
#include "render/scene/node.h"

#include <GLES2/gl2.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <stdexcept>

using namespace std;
using namespace lazer;

namespace {

constexpr char kQuadVertexShader[] = R"(
precision highp float;
attribute vec2 a_position;
uniform vec2 u_surface_size;
uniform vec2 u_quad_size;
uniform mat3 u_transform;
varying vec2 v_local;

void main() {
    vec2 local = a_position * u_quad_size;
    vec3 pixel = u_transform * vec3(local, 1.0);
    v_local = local;
    vec2 normalized = pixel.xy / u_surface_size;
    gl_Position = vec4(normalized.x * 2.0 - 1.0, 1.0 - normalized.y * 2.0, 0.0, 1.0);
}
)";

constexpr char kCornerWedgeFragmentShader[] = R"(
precision highp float;
uniform vec2 u_quad_size;
uniform float u_radius;
uniform vec2 u_corner; // x: 0=left 1=right, y: 0=top 1=bottom
uniform vec4 u_color;
uniform float u_pixel_width;
uniform float u_opacity;
varying vec2 v_local;

void main() {
    float r = u_radius;
    if (r <= 0.0) {
        discard;
    }
    float cx = u_corner.x < 0.5 ? v_local.x : (u_quad_size.x - v_local.x);
    float cy = u_corner.y < 0.5 ? v_local.y : (u_quad_size.y - v_local.y);
    if (cx >= r || cy >= r) {
        discard;
    }
    float dist = length(vec2(cx - r, cy - r));
    float sdf = r - dist;
    float cov = clamp(0.5 - sdf / max(u_pixel_width, 0.001), 0.0, 1.0);
    if (cov <= 0.001) {
        discard;
    }
    float a = u_color.a * cov * u_opacity;
    gl_FragColor = vec4(u_color.rgb * a, a);
}
)";

// Unified bar body + left/right concave shoulder SDF.
// Normalized coordinates place the bar body in [0, W] x [0, H] with concave
// quarter-circle shoulders hanging into y > H at both ends.
constexpr char kBarFillFragmentShader[] = R"(
precision highp float;
uniform vec2 u_quad_size;
uniform float u_bar_height;
uniform vec3 u_shoulders; // x=rLeft, y=rRight, z=bottom (0=top bar, 1=bottom bar)
uniform vec4 u_color;
uniform float u_pixel_width;
uniform float u_opacity;
varying vec2 v_local;

float barFreeEdgeSdf(vec2 p, float W, float H, float rL, float rR) {
    float maxR = max(rL, rR);
    if (maxR <= 0.001) {
        return p.y - H;
    }
    if (rL > 0.001 && p.x <= rL && p.y <= H + rL) {
        return rL - length(p - vec2(rL, H + rL));
    }
    if (rR > 0.001 && p.x >= W - rR && p.y <= H + rR) {
        return rR - length(p - vec2(W - rR, H + rR));
    }
    if (p.y <= H) {
        return p.y - H;
    }
    float d = length(p - vec2(clamp(p.x, rL, W - rR), H));
    if (rL > 0.001) {
        d = min(d, length(p - vec2(0.0, H + rL)));
    }
    if (rR > 0.001) {
        d = min(d, length(p - vec2(W, H + rR)));
    }
    return d;
}

void main() {
    float W = u_quad_size.x;
    float H = u_bar_height;
    float pw = max(u_pixel_width, 0.001);
    float rL = clamp(u_shoulders.x, 0.0, min(H, W * 0.5));
    float rR = clamp(u_shoulders.y, 0.0, min(H, W * 0.5));
    vec2 p = u_shoulders.z < 0.5 ? v_local : vec2(v_local.x, u_quad_size.y - v_local.y);
    if (p.y < 0.0 || p.y > H + max(rL, rR) + pw) {
        discard;
    }
    float d = barFreeEdgeSdf(p, W, H, rL, rR);
    float cov = clamp(0.5 - d / pw, 0.0, 1.0);
    if (cov <= 0.001) {
        discard;
    }
    float a = u_color.a * cov * u_opacity;
    gl_FragColor = vec4(u_color.rgb * a, a);
}
)";

constexpr array<GLfloat, 12> kUnitQuadVertices = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
                                                  0.f, 1.f, 1.f, 0.f, 1.f, 1.f};

class CornerWedgeProgram final : public RenderExtension {
  public:
    void ensureInitialized() {
        if (m_program.isValid() || m_failed)
            return;
        try {
            m_program.create(kQuadVertexShader, kCornerWedgeFragmentShader);
            m_position = glGetAttribLocation(m_program.id(), "a_position");
            m_surfaceSize = glGetUniformLocation(m_program.id(), "u_surface_size");
            m_quadSize = glGetUniformLocation(m_program.id(), "u_quad_size");
            m_transform = glGetUniformLocation(m_program.id(), "u_transform");
            m_radius = glGetUniformLocation(m_program.id(), "u_radius");
            m_corner = glGetUniformLocation(m_program.id(), "u_corner");
            m_color = glGetUniformLocation(m_program.id(), "u_color");
            m_pixelWidth = glGetUniformLocation(m_program.id(), "u_pixel_width");
            m_opacity = glGetUniformLocation(m_program.id(), "u_opacity");
            if (m_position < 0 || m_surfaceSize < 0 || m_quadSize < 0 || m_transform < 0 || m_radius < 0 ||
                m_corner < 0 || m_color < 0 || m_pixelWidth < 0 || m_opacity < 0)
                throw runtime_error("missing corner wedge shader location");
        } catch (const exception &error) {
            fprintf(stderr, "mono_us=%lld event=corner_wedge_shader_failed reason=%s\n", micros(), error.what());
            m_program.destroy();
            m_failed = true;
            destroy();
        }
    }

    void destroy() override {
        m_program.destroy();
        m_position = m_surfaceSize = m_quadSize = m_transform = -1;
        m_radius = m_corner = m_color = m_pixelWidth = m_opacity = -1;
    }

    void abandon() noexcept override { m_program.abandon(); }

    void draw(const CustomDrawContext &context, float radius, bool left, bool top, Color color) const {
        if (!m_program.isValid() || radius <= 0.f || context.width <= 0.f || context.height <= 0.f ||
            context.surfaceWidth <= 0.f || context.surfaceHeight <= 0.f || context.opacity <= 0.f || color.a <= 0.f)
            return;
        const float pixelWidth = 1.f / max(min(context.pixelScaleX, context.pixelScaleY), 0.01f);
        glUseProgram(m_program.id());
        glUniform2f(m_surfaceSize, context.surfaceWidth, context.surfaceHeight);
        glUniform2f(m_quadSize, context.width, context.height);
        glUniformMatrix3fv(m_transform, 1, GL_FALSE, context.transform.m.data());
        glUniform1f(m_radius, radius);
        glUniform2f(m_corner, left ? 0.f : 1.f, top ? 0.f : 1.f);
        glUniform4f(m_color, color.r, color.g, color.b, color.a);
        glUniform1f(m_pixelWidth, pixelWidth);
        glUniform1f(m_opacity, context.opacity);

        const auto attr = static_cast<GLuint>(m_position);
        glVertexAttribPointer(attr, 2, GL_FLOAT, GL_FALSE, 0, kUnitQuadVertices.data());
        glEnableVertexAttribArray(attr);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDisableVertexAttribArray(attr);
    }

  private:
    ShaderProgram m_program;
    bool m_failed = false;
    GLint m_position = -1;
    GLint m_surfaceSize = -1;
    GLint m_quadSize = -1;
    GLint m_transform = -1;
    GLint m_radius = -1;
    GLint m_corner = -1;
    GLint m_color = -1;
    GLint m_pixelWidth = -1;
    GLint m_opacity = -1;
};

class BarFillProgram final : public RenderExtension {
  public:
    void ensureInitialized() {
        if (m_program.isValid() || m_failed)
            return;
        try {
            m_program.create(kQuadVertexShader, kBarFillFragmentShader);
            m_position = glGetAttribLocation(m_program.id(), "a_position");
            m_surfaceSize = glGetUniformLocation(m_program.id(), "u_surface_size");
            m_quadSize = glGetUniformLocation(m_program.id(), "u_quad_size");
            m_transform = glGetUniformLocation(m_program.id(), "u_transform");
            m_barHeight = glGetUniformLocation(m_program.id(), "u_bar_height");
            m_shoulders = glGetUniformLocation(m_program.id(), "u_shoulders");
            m_color = glGetUniformLocation(m_program.id(), "u_color");
            m_pixelWidth = glGetUniformLocation(m_program.id(), "u_pixel_width");
            m_opacity = glGetUniformLocation(m_program.id(), "u_opacity");
            if (m_position < 0 || m_surfaceSize < 0 || m_quadSize < 0 || m_transform < 0 || m_barHeight < 0 ||
                m_shoulders < 0 || m_color < 0 || m_pixelWidth < 0 || m_opacity < 0)
                throw runtime_error("missing bar fill shader location");
        } catch (const exception &error) {
            fprintf(stderr, "mono_us=%lld event=bar_fill_shader_failed reason=%s\n", micros(), error.what());
            m_program.destroy();
            m_failed = true;
            destroy();
        }
    }

    void destroy() override {
        m_program.destroy();
        m_position = m_surfaceSize = m_quadSize = m_transform = -1;
        m_barHeight = m_shoulders = m_color = m_pixelWidth = m_opacity = -1;
    }

    void abandon() noexcept override { m_program.abandon(); }

    void draw(const CustomDrawContext &context, float barHeight, float leftR, float rightR, bool bottom,
              Color color) const {
        if (!m_program.isValid() || barHeight <= 0.f || context.width <= 0.f || context.height <= 0.f ||
            context.surfaceWidth <= 0.f || context.surfaceHeight <= 0.f || context.opacity <= 0.f || color.a <= 0.f)
            return;
        const float pixelWidth = 1.f / max(min(context.pixelScaleX, context.pixelScaleY), 0.01f);
        glUseProgram(m_program.id());
        glUniform2f(m_surfaceSize, context.surfaceWidth, context.surfaceHeight);
        glUniform2f(m_quadSize, context.width, context.height);
        glUniformMatrix3fv(m_transform, 1, GL_FALSE, context.transform.m.data());
        glUniform1f(m_barHeight, barHeight);
        glUniform3f(m_shoulders, max(0.f, leftR), max(0.f, rightR), bottom ? 1.f : 0.f);
        glUniform4f(m_color, color.r, color.g, color.b, color.a);
        glUniform1f(m_pixelWidth, pixelWidth);
        glUniform1f(m_opacity, context.opacity);

        const auto attr = static_cast<GLuint>(m_position);
        glVertexAttribPointer(attr, 2, GL_FLOAT, GL_FALSE, 0, kUnitQuadVertices.data());
        glEnableVertexAttribArray(attr);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDisableVertexAttribArray(attr);
    }

  private:
    ShaderProgram m_program;
    bool m_failed = false;
    GLint m_position = -1;
    GLint m_surfaceSize = -1;
    GLint m_quadSize = -1;
    GLint m_transform = -1;
    GLint m_barHeight = -1;
    GLint m_shoulders = -1;
    GLint m_color = -1;
    GLint m_pixelWidth = -1;
    GLint m_opacity = -1;
};

constexpr int kCornerBoxMax = 64;

const char *cornerTag(uint8_t bit) {
    switch (bit) {
    case ScreenCorners::kTopLeft:
        return "tl";
    case ScreenCorners::kTopRight:
        return "tr";
    case ScreenCorners::kBottomRight:
        return "br";
    case ScreenCorners::kBottomLeft:
        return "bl";
    default:
        return "unknown";
    }
}

uint32_t anchorForCorner(uint8_t bit) {
    switch (bit) {
    case ScreenCorners::kTopLeft:
        return ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
    case ScreenCorners::kTopRight:
        return ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
    case ScreenCorners::kBottomRight:
        return ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
    case ScreenCorners::kBottomLeft:
    default:
        return ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
    }
}

bool cornerIsLeft(uint8_t bit) {
    return bit == ScreenCorners::kTopLeft || bit == ScreenCorners::kBottomLeft;
}

bool cornerIsTop(uint8_t bit) {
    return bit == ScreenCorners::kTopLeft || bit == ScreenCorners::kTopRight;
}

} // namespace

void CornerWedgeNode::setParams(float radius, bool left, bool top, Color color) {
    const float nextR = max(0.f, radius);
    if (radius_ == nextR && left_ == left && top_ == top && color_ == color)
        return;
    radius_ = nextR;
    left_ = left;
    top_ = top;
    color_ = color;
    setVisible(radius_ > 0.f && color_.a > 0.f);
    markPaintDirty();
}

void CornerWedgeNode::draw(RenderBackend &backend, const CustomDrawContext &context) const {
    if (radius_ <= 0.f || color_.a <= 0.f)
        return;
    auto &program = backend.extension<CornerWedgeProgram>();
    program.ensureInitialized();
    program.draw(context, radius_, left_, top_, color_);
}

void BarFillNode::setParams(float barHeight, float leftRadius, float rightRadius, bool bottom, Color color) {
    const float nextH = max(0.f, barHeight);
    const float nextL = max(0.f, leftRadius);
    const float nextR = max(0.f, rightRadius);
    if (barHeight_ == nextH && fabsf(leftRadius_ - nextL) < 0.001f && fabsf(rightRadius_ - nextR) < 0.001f &&
        bottom_ == bottom && color_ == color)
        return;
    barHeight_ = nextH;
    leftRadius_ = nextL;
    rightRadius_ = nextR;
    bottom_ = bottom;
    color_ = color;
    markPaintDirty();
}

void BarFillNode::draw(RenderBackend &backend, const CustomDrawContext &context) const {
    if (barHeight_ <= 0.f || color_.a <= 0.f)
        return;
    auto &program = backend.extension<BarFillProgram>();
    program.ensureInitialized();
    program.draw(context, barHeight_, leftRadius_, rightRadius_, bottom_, color_);
}

class ScreenCorners::CornerSurface final : public Surface {
  public:
    CornerSurface(WaylandConnection &wayland, RenderContext &renderer, wl_output *output, string outputName,
                  uint8_t cornerBit, int radius)
        : Surface(wayland), output_(output), outputName_(std::move(outputName)), cornerBit_(cornerBit),
          radius_(max(0, radius)) {
        setRenderContext(&renderer);
        root_.setClipChildren(false);
        root_.setHitTestVisible(false);
        auto w = make_unique<CornerWedgeNode>();
        w->setHitTestVisible(false);
        wedge_ = w.get();
        root_.addChild(std::move(w));
        setSceneRoot(&root_);
        setHoldFirstFrameForPendingContent(false);
        setPrepareFrameCallback([this](bool, bool) { syncScene(); });
        setConfigureCallback([this](uint32_t w, uint32_t h) {
            root_.setSize(float(w), float(h));
            if (wedge_)
                place(*wedge_, 0.f, 0.f, float(w), float(h));
            setInputRegion({});
            syncScene();
            requestUpdate();
        });
        setScaleChangedCallback([this](float) {
            syncScene();
            requestUpdate();
        });
    }

    ~CornerSurface() override {
        setSceneRoot(nullptr);
        if (m_surface)
            m_connection.unregisterSurface(m_surface);
        if (role_)
            zwlr_layer_surface_v1_destroy(role_);
    }

    bool initialize() override {
        if (!createWlSurface())
            return false;
        role_ = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output_,
                                                      ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
                                                      "afloat-native-screen-corners");
        if (!role_)
            return false;
        static const zwlr_layer_surface_v1_listener listener{
            [](void *data, zwlr_layer_surface_v1 *role, uint32_t serial, uint32_t w, uint32_t h) {
                zwlr_layer_surface_v1_ack_configure(role, serial);
                static_cast<CornerSurface *>(data)->onConfigure(w, h);
            },
            [](void *data, zwlr_layer_surface_v1 *) { static_cast<CornerSurface *>(data)->finished_ = true; }};
        zwlr_layer_surface_v1_add_listener(role_, &listener, this);
        const int box = boxExtent();
        zwlr_layer_surface_v1_set_size(role_, uint32_t(box), uint32_t(box));
        zwlr_layer_surface_v1_set_anchor(role_, anchorForCorner(cornerBit_));
        zwlr_layer_surface_v1_set_exclusive_zone(role_, -1);
        zwlr_layer_surface_v1_set_keyboard_interactivity(role_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        zwlr_layer_surface_v1_set_margin(role_, 0, 0, 0, 0);
        setInputRegion({});
        setRunning(true);
        wl_surface_commit(m_surface);
        return true;
    }

    void setRadius(int nextRadius) {
        const int clamped = max(0, nextRadius);
        if (radius_ == clamped)
            return;
        radius_ = clamped;
        const int desiredBox = boxExtent();
        if (role_ && m_surface && (int(width()) < desiredBox || int(height()) < desiredBox)) {
            zwlr_layer_surface_v1_set_size(role_, uint32_t(desiredBox), uint32_t(desiredBox));
            wl_surface_commit(m_surface);
        }
        syncScene();
        requestUpdate();
    }

    void setOutputName(string next) {
        if (!next.empty())
            outputName_ = std::move(next);
    }

    wl_output *targetOutput() const { return output_; }
    const string &outputName() const { return outputName_; }
    uint8_t cornerBit() const { return cornerBit_; }
    bool finished() const { return finished_; }

  private:
    pair<int, int> outputExtent() const {
        if (output_) {
            if (const auto *out = m_connection.findOutputByWl(output_)) {
                const int w = out->logicalWidth > 0 ? out->logicalWidth : int(round(out->effectiveLogicalWidth()));
                const int h = out->logicalHeight > 0 ? out->logicalHeight : int(round(out->effectiveLogicalHeight()));
                if (w > 0 && h > 0)
                    return {w, h};
            }
        }
        return {1920, 1080};
    }

    int boxExtent() const {
        const auto [sw, sh] = outputExtent();
        const int halfMin = max(1, min(sw, sh) / 2);
        return clamp(max(kCornerBoxMax, radius_), 1, halfMin);
    }

    void syncScene() {
        if (!wedge_)
            return;
        const auto [sw, sh] = outputExtent();
        float limit = float(min(sw, sh)) * 0.5f;
        if (width() > 0 && height() > 0)
            limit = min(limit, float(min(width(), height())));
        const float effR = clamp(float(radius_), 0.f, limit);
        wedge_->setParams(effR, cornerIsLeft(cornerBit_), cornerIsTop(cornerBit_), hex("#000000"));
        requestRedraw();
    }

    zwlr_layer_surface_v1 *role_ = nullptr;
    wl_output *output_ = nullptr;
    string outputName_;
    uint8_t cornerBit_ = 0;
    int radius_ = 16;
    bool finished_ = false;
    Node root_;
    CornerWedgeNode *wedge_ = nullptr;
};

uint8_t ScreenCorners::ownCornerMask(const ScreenCornersConfig &cfg) {
    if (cfg.radius <= 0)
        return 0;
    if (!cfg.barActive || cfg.barFloating)
        return kAllCorners;
    return cfg.barBottom ? (kTopLeft | kTopRight) : (kBottomLeft | kBottomRight);
}

ScreenCorners::ScreenCorners(WaylandConnection &wayland, RenderContext &renderer)
    : wayland_(wayland), renderer_(renderer) {}

ScreenCorners::~ScreenCorners() { clear(); }

void ScreenCorners::setConfig(const ScreenCornersConfig &next) {
    if (config_ == next)
        return;
    config_ = next;
    syncOutputs();
}

void ScreenCorners::syncOutputs() {
    const uint8_t desiredMask = ownCornerMask(config_);
    // Drop finished surfaces, removed outputs, or corners no longer owned here.
    for (auto it = surfaces_.begin(); it != surfaces_.end();) {
        const auto *s = it->get();
        const bool outputAlive =
            ranges::any_of(wayland_.outputs(), [&](const WaylandOutput &o) { return o.output == s->targetOutput(); });
        if (s->finished() || !outputAlive || (desiredMask & s->cornerBit()) == 0) {
            trace("screen_corner_removed", "output=%s corner=%s", s->outputName().c_str(), cornerTag(s->cornerBit()));
            it = surfaces_.erase(it);
        } else {
            ++it;
        }
    }
    if (desiredMask == 0)
        return;

    static constexpr uint8_t kCorners[4] = {kTopLeft, kTopRight, kBottomRight, kBottomLeft};
    for (const auto &wo : wayland_.outputs()) {
        if (!wo.output)
            continue;
        for (uint8_t bit : kCorners) {
            if ((desiredMask & bit) == 0)
                continue;
            auto it = ranges::find_if(surfaces_, [&](const unique_ptr<CornerSurface> &s) {
                return s->targetOutput() == wo.output && s->cornerBit() == bit;
            });
            if (it != surfaces_.end()) {
                (*it)->setOutputName(wo.connectorName);
                (*it)->setRadius(config_.radius);
                continue;
            }
            auto created = make_unique<CornerSurface>(wayland_, renderer_, wo.output, wo.connectorName, bit,
                                                      config_.radius);
            if (!created->initialize()) {
                trace("screen_corner_failed", "output=%s corner=%s", wo.connectorName.c_str(), cornerTag(bit));
                continue;
            }
            trace("screen_corner_added", "output=%s corner=%s radius=%d", wo.connectorName.c_str(), cornerTag(bit),
                  config_.radius);
            surfaces_.push_back(std::move(created));
        }
    }
}

void ScreenCorners::removeOutput(wl_output *output) {
    if (!output)
        return;
    for (auto it = surfaces_.begin(); it != surfaces_.end();) {
        if ((*it)->targetOutput() == output) {
            trace("screen_corner_removed", "output=%s corner=%s reason=output_removed", (*it)->outputName().c_str(),
                  cornerTag((*it)->cornerBit()));
            it = surfaces_.erase(it);
        } else {
            ++it;
        }
    }
}

bool ScreenCorners::hasFinished() const {
    return ranges::any_of(surfaces_, [](const unique_ptr<CornerSurface> &s) { return s->finished(); });
}

void ScreenCorners::clear() { surfaces_.clear(); }
