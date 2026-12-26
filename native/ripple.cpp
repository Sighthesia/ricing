#include "ripple.h"
#include "style.h"
#include "render/backend/render_backend.h"
#include "render/backend/render_extension.h"
#include "render/core/shader_program.h"

#include <GLES2/gl2.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

using namespace std;
using namespace lazer;

namespace {

constexpr char kVertexShader[] = R"(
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

// Exact match to Quickshell's RippleGlow.qml + RippleGlowLogic.js:
// linear radial bleed peaking on the leading edge (BLEED=0.22, BLEED_ALPHA=0.13)
// composited beneath a fully opaque inner-bordered ring (width 14..26px).
// All layers share the same RGB, so Porter-Duff source-over reduces to alpha
// accumulation and premultiplied output matches Noctalia's GL blend state.
constexpr char kFragmentShader[] = R"(
precision highp float;
uniform vec2 u_host_origin;
uniform vec2 u_node_size;
uniform float u_corner_radius;
uniform vec4 u_ring_color;
uniform int u_ring_count;
uniform vec4 u_rings[10];
uniform float u_aa;
uniform float u_opacity;
varying vec2 v_local;

const float kBleed = 0.22;
const float kBleedAlpha = 0.13;

void main() {
    float clipCov = 1.0;
    if (u_corner_radius > 0.0) {
        vec2 halfSize = u_node_size * 0.5;
        float r = min(u_corner_radius, min(halfSize.x, halfSize.y));
        vec2 q = abs(v_local - halfSize) - (halfSize - vec2(r));
        float sdf = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
        clipCov = 1.0 - smoothstep(-u_aa, u_aa, sdf);
        if (clipCov <= 0.0005) {
            discard;
        }
    }

    vec2 screenPos = u_host_origin + v_local;
    float accA = 0.0;
    for (int i = 0; i < 10; ++i) {
        if (i >= u_ring_count) {
            break;
        }
        vec4 ring = u_rings[i];
        float d = ring.z;
        float outerR = d * 0.5;
        float stroke = ring.w;
        float dist = length(screenPos - ring.xy);

        float bleedR = max(outerR * kBleed, 0.001);
        float bleedA = kBleedAlpha * clamp(1.0 - abs(dist - outerR) / bleedR, 0.0, 1.0);
        accA = bleedA + accA * (1.0 - bleedA);

        float innerR = max(0.0, outerR - stroke);
        float outerCov = 1.0 - smoothstep(outerR - u_aa, outerR + u_aa, dist);
        float innerCov = innerR > 0.0 ? smoothstep(innerR - u_aa, innerR + u_aa, dist) : 1.0;
        float ringA = outerCov * innerCov;
        accA = ringA + accA * (1.0 - ringA);
    }

    float a = accA * clipCov * u_opacity * u_ring_color.a;
    if (a <= 0.0005) {
        discard;
    }
    gl_FragColor = vec4(u_ring_color.rgb * a, a);
}
)";

class RippleProgram final : public RenderExtension {
  public:
    void ensureInitialized();
    void destroy() override;
    void abandon() noexcept override;
    void draw(const CustomDrawContext &context, const array<RipplePulseService::Sample, RipplePulseService::kMaxRings> &rings,
              int count, float hostOriginX, float hostOriginY, float cornerRadius, Color color) const;

  private:
    ShaderProgram m_program;
    bool m_failed = false;
    GLint m_position = -1;
    GLint m_surfaceSize = -1;
    GLint m_quadSize = -1;
    GLint m_transform = -1;
    GLint m_hostOrigin = -1;
    GLint m_nodeSize = -1;
    GLint m_cornerRadius = -1;
    GLint m_ringColor = -1;
    GLint m_ringCount = -1;
    GLint m_rings = -1;
    GLint m_aa = -1;
    GLint m_opacity = -1;
};

void RippleProgram::ensureInitialized() {
    if (m_program.isValid() || m_failed)
        return;
    try {
        m_program.create(kVertexShader, kFragmentShader);
        m_position = glGetAttribLocation(m_program.id(), "a_position");
        m_surfaceSize = glGetUniformLocation(m_program.id(), "u_surface_size");
        m_quadSize = glGetUniformLocation(m_program.id(), "u_quad_size");
        m_transform = glGetUniformLocation(m_program.id(), "u_transform");
        m_hostOrigin = glGetUniformLocation(m_program.id(), "u_host_origin");
        m_nodeSize = glGetUniformLocation(m_program.id(), "u_node_size");
        m_cornerRadius = glGetUniformLocation(m_program.id(), "u_corner_radius");
        m_ringColor = glGetUniformLocation(m_program.id(), "u_ring_color");
        m_ringCount = glGetUniformLocation(m_program.id(), "u_ring_count");
        m_rings = glGetUniformLocation(m_program.id(), "u_rings");
        m_aa = glGetUniformLocation(m_program.id(), "u_aa");
        m_opacity = glGetUniformLocation(m_program.id(), "u_opacity");
        if (m_position < 0 || m_surfaceSize < 0 || m_quadSize < 0 || m_transform < 0 || m_hostOrigin < 0 ||
            m_nodeSize < 0 || m_cornerRadius < 0 || m_ringColor < 0 || m_ringCount < 0 || m_rings < 0 ||
            m_aa < 0 || m_opacity < 0)
            throw runtime_error("missing ripple shader location");
    } catch (const exception &error) {
        fprintf(stderr, "mono_us=%lld event=ripple_shader_failed reason=%s\n", micros(), error.what());
        m_program.destroy();
        m_failed = true;
        destroy();
    }
}

void RippleProgram::destroy() {
    m_program.destroy();
    m_position = m_surfaceSize = m_quadSize = m_transform = -1;
    m_hostOrigin = m_nodeSize = m_cornerRadius = m_ringColor = -1;
    m_ringCount = m_rings = m_aa = m_opacity = -1;
}

void RippleProgram::abandon() noexcept { m_program.abandon(); }

void RippleProgram::draw(
    const CustomDrawContext &context,
    const array<RipplePulseService::Sample, RipplePulseService::kMaxRings> &rings,
    int count, float hostOriginX, float hostOriginY, float cornerRadius, Color color) const {
    if (!m_program.isValid() || count <= 0 || context.width <= 0.f || context.height <= 0.f ||
        context.surfaceWidth <= 0.f || context.surfaceHeight <= 0.f || context.opacity <= 0.f)
        return;

    static constexpr array<GLfloat, 12> vertices = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
                                                    0.f, 1.f, 1.f, 0.f, 1.f, 1.f};
    array<GLfloat, RipplePulseService::kMaxRings * 4> packed{};
    const int n = min(count, RipplePulseService::kMaxRings);
    for (int i = 0; i < n; ++i) {
        packed[size_t(i) * 4 + 0] = rings[size_t(i)].originX;
        packed[size_t(i) * 4 + 1] = rings[size_t(i)].originY;
        packed[size_t(i) * 4 + 2] = rings[size_t(i)].diameter;
        packed[size_t(i) * 4 + 3] = rings[size_t(i)].stroke;
    }
    const float aa = 0.5f / max(min(context.pixelScaleX, context.pixelScaleY), 0.01f);

    glUseProgram(m_program.id());
    glUniform2f(m_surfaceSize, context.surfaceWidth, context.surfaceHeight);
    glUniform2f(m_quadSize, context.width, context.height);
    glUniformMatrix3fv(m_transform, 1, GL_FALSE, context.transform.m.data());
    glUniform2f(m_hostOrigin, hostOriginX, hostOriginY);
    glUniform2f(m_nodeSize, context.width, context.height);
    glUniform1f(m_cornerRadius, max(0.f, cornerRadius));
    glUniform4f(m_ringColor, color.r, color.g, color.b, color.a);
    glUniform1i(m_ringCount, n);
    glUniform4fv(m_rings, RipplePulseService::kMaxRings, packed.data());
    glUniform1f(m_aa, aa);
    glUniform1f(m_opacity, context.opacity);

    const auto attr = static_cast<GLuint>(m_position);
    glVertexAttribPointer(attr, 2, GL_FLOAT, GL_FALSE, 0, vertices.data());
    glEnableVertexAttribArray(attr);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(attr);
}

} // namespace

bool RipplePulseService::matchesOutput(const Ring &ring, string_view outputName) {
    return ring.outputName.empty() || ring.outputName == outputName;
}

float RipplePulseService::coverRadius(float originX, float originY, float width, float height) {
    const float w = max(0.f, width);
    const float h = max(0.f, height);
    if (w <= 0.f || h <= 0.f)
        return 0.f;
    const float x = clamp(originX, 0.f, w);
    const float y = clamp(originY, 0.f, h);
    const float farX = max(x, w - x);
    const float farY = max(y, h - y);
    return sqrtf(farX * farX + farY * farY);
}

float RipplePulseService::travelRadius(float cover, float stroke) {
    return cover + max(0.f, stroke) * 0.5f;
}

float RipplePulseService::ringDiameter(float progress, float travelRadiusValue, float seedDiameter) {
    const float seed = max(0.f, seedDiameter);
    const float maxD = max(seed, 2.f * max(0.f, travelRadiusValue));
    const float t = clamp(progress, 0.f, 1.f);
    return seed + (maxD - seed) * powf(t, kRadiusCurve);
}

float RipplePulseService::ringWidth(float diameter) {
    return clamp(14.f + max(0.f, diameter) * 0.004f, 14.f, kMaxRingStroke);
}

Color RipplePulseService::ringColor(bool light, Color accent) {
    return light ? accent : blendColor(accent, hex("#FFFFFF"), 0.72f);
}

void RipplePulseService::prune(long long nowUs) {
    erase_if(rings, [&](const Ring &r) {
        return r.durationMs <= 0.f || (nowUs - r.startedAtUs) >= (long long)(r.durationMs * 1000.f);
    });
}

bool RipplePulseService::active(long long nowUs) const {
    return ranges::any_of(rings, [&](const Ring &r) {
        return r.durationMs > 0.f && (nowUs - r.startedAtUs) < (long long)(r.durationMs * 1000.f);
    });
}

bool RipplePulseService::activeFor(string_view outputName, long long nowUs) const {
    return ranges::any_of(rings, [&](const Ring &r) {
        return matchesOutput(r, outputName) && r.durationMs > 0.f &&
               (nowUs - r.startedAtUs) < (long long)(r.durationMs * 1000.f);
    });
}

bool RipplePulseService::trigger(string_view outputName, float originX, float originY) {
    if (!enabled || suppressEffects || startupMuted || reducedMotion())
        return false;
    if (!isfinite(originX) || !isfinite(originY))
        return false;
    const long long nowUs = micros();
    prune(nowUs);
    rings.push_back({string(outputName), originX, originY, nowUs, durationMs > 0.f ? durationMs : glowSweep});
    while (rings.size() > size_t(kMaxRings))
        rings.erase(rings.begin());
    if (onChanged)
        onChanged();
    return true;
}

void RipplePulseService::clear() {
    if (rings.empty())
        return;
    rings.clear();
    if (onChanged)
        onChanged();
}

void RipplePulseService::setEnabled(bool nextEnabled) {
    enabled = nextEnabled;
    if (!enabled)
        clear();
}

void RipplePulseService::setSuppressEffects(bool suppressed) {
    suppressEffects = suppressed;
    if (suppressEffects)
        clear();
}

void RipplePulseService::setStartupMuted(bool muted) { startupMuted = muted; }

int RipplePulseService::collect(string_view outputName, float screenWidth, float screenHeight, long long nowUs,
                                array<Sample, kMaxRings> &out) const {
    if (!enabled || suppressEffects || reducedMotion() || screenWidth <= 0.f || screenHeight <= 0.f)
        return 0;
    int count = 0;
    for (const auto &ring : rings) {
        if (count >= kMaxRings)
            break;
        if (!matchesOutput(ring, outputName) || ring.durationMs <= 0.f)
            continue;
        const float elapsedMs = float(nowUs - ring.startedAtUs) * 0.001f;
        if (elapsedMs >= ring.durationMs)
            continue;
        const float progress = clamp(elapsedMs / ring.durationMs, 0.f, 1.f);
        const float cover = coverRadius(ring.originX, ring.originY, screenWidth, screenHeight);
        const float travel = travelRadius(cover, kMaxRingStroke);
        const float diameter = ringDiameter(progress, travel, kSeedDiameter);
        const float stroke = ringWidth(diameter);
        out[size_t(count++)] = {ring.originX, ring.originY, diameter, stroke};
    }
    return count;
}

bool RippleNode::sync(const RipplePulseService &service, string_view outputName, float ox, float oy,
                      float screenWidth, float screenHeight, float radius, bool light, Color accent, long long nowUs) {
    array<RipplePulseService::Sample, RipplePulseService::kMaxRings> next{};
    const int n = service.collect(outputName, screenWidth, screenHeight, nowUs, next);
    const Color nextColor = RipplePulseService::ringColor(light, accent);
    bool changed = n != ringCount || ox != hostOriginX || oy != hostOriginY || radius != cornerRadius ||
                   !(nextColor == color);
    if (!changed) {
        for (int i = 0; i < n; ++i) {
            if (next[size_t(i)].originX != samples[size_t(i)].originX ||
                next[size_t(i)].originY != samples[size_t(i)].originY ||
                next[size_t(i)].diameter != samples[size_t(i)].diameter ||
                next[size_t(i)].stroke != samples[size_t(i)].stroke) {
                changed = true;
                break;
            }
        }
    }
    if (changed) {
        samples = next;
        ringCount = n;
        hostOriginX = ox;
        hostOriginY = oy;
        cornerRadius = radius;
        color = nextColor;
        markPaintDirty();
    }
    setVisible(ringCount > 0);
    return ringCount > 0;
}

void RippleNode::clear() {
    if (ringCount == 0 && !visible())
        return;
    ringCount = 0;
    setVisible(false);
    markPaintDirty();
}

void RippleNode::draw(RenderBackend &backend, const CustomDrawContext &context) const {
    if (ringCount <= 0)
        return;
    auto &program = backend.extension<RippleProgram>();
    program.ensureInitialized();
    program.draw(context, samples, ringCount, hostOriginX, hostOriginY, cornerRadius, color);
}
