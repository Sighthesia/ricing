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

// Multi-layer screen-space shockwave shader (single premultiplied-alpha GLES2 pass):
//   1. Wide asymmetric atmospheric halo around the crest.
//   2. Very wide slow-launch ring band that progressively narrows and accelerates.
//   3. Birth flash tint: whole wave & glow flash bright white-highlight at trigger,
//      cooling into the normal accent color; razor flash crest leads the sweep.
//   4. Fixed-duration edge afterglow on every edge (top, bottom, left, right &
//      rounded card rims) computed in wall-clock ms independent of ring speed.
constexpr char kFragmentShader[] = R"(
precision highp float;
uniform vec2 u_host_origin;
uniform vec2 u_node_size;
uniform vec4 u_host_rect; // xy=bar/card origin inside node quad, zw=bar/card size
uniform float u_out_bleed; // outward glow spillover past host edge (0 = clipped)
uniform float u_corner_radius;
uniform vec3 u_shoulders; // x=rLeft, y=rRight, z=bottom (0=top bar, 1=bottom bar)
uniform vec4 u_ring_color;
uniform vec4 u_glow_color;
uniform vec4 u_flash_color;
uniform vec4 u_params; // x=seedR, y=invCurve, z=intensity, w=edgeStrength
uniform int u_ring_count;
uniform vec4 u_rings[10];     // xy=origin, z=outerR, w=stroke
uniform vec4 u_ring_meta[10]; // x=elapsedMs, y=travelR, z=progress, w=durationMs
uniform float u_aa;
uniform float u_opacity;
varying vec2 v_local;

const float kEdgeTailMs = 950.0;

void compositeOver(inout vec3 accRgb, inout float accA, vec3 rgb, float a) {
    a = clamp(a, 0.0, 1.0);
    vec3 p = rgb * a;
    accRgb = p + accRgb * (1.0 - a);
    accA = a + accA * (1.0 - a);
}

float unionAlpha(float a, float b) {
    return a + b - a * b;
}

// Exact signed distance and closest point on the bar's free-edge contour
// (straight bar edge + left/right concave quarter-circle shoulders) in normalized
// coordinates where bar body is [0, W] x [0, H] and shoulders hang into y > H.
float barFreeEdgeQuery(vec2 np, float W, float H, float rL, float rR, out vec2 qFree) {
    float maxR = max(rL, rR);
    if (maxR <= 0.001) {
        qFree = vec2(clamp(np.x, 0.0, W), H);
        return np.y - H;
    }
    if (rL > 0.001 && np.x <= rL && np.y <= H + rL) {
        vec2 c = vec2(rL, H + rL);
        vec2 v = np - c;
        float len = length(v);
        qFree = len > 0.0001 ? (c + v * (rL / len)) : (c + vec2(-0.70710678, -0.70710678) * rL);
        return rL - len;
    }
    if (rR > 0.001 && np.x >= W - rR && np.y <= H + rR) {
        vec2 c = vec2(W - rR, H + rR);
        vec2 v = np - c;
        float len = length(v);
        qFree = len > 0.0001 ? (c + v * (rR / len)) : (c + vec2(0.70710678, -0.70710678) * rR);
        return rR - len;
    }
    if (np.y <= H) {
        qFree = vec2(clamp(np.x, rL, W - rR), H);
        return np.y - H;
    }
    vec2 qMid = vec2(clamp(np.x, rL, W - rR), H);
    float bestD = length(np - qMid);
    qFree = qMid;
    if (rL > 0.001) {
        vec2 qL = vec2(0.0, H + rL);
        float dL = length(np - qL);
        if (dL < bestD) {
            bestD = dL;
            qFree = qL;
        }
    }
    if (rR > 0.001) {
        vec2 qR = vec2(W, H + rR);
        float dR = length(np - qR);
        if (dR < bestD) {
            bestD = dR;
            qFree = qR;
        }
    }
    return bestD;
}

void edgeContribution(float edgeDist, float dEdge, float outerR, float seedR, float travelR,
                      float invCurve, float elapsedMs, float durationMs, float aa,
                      float maxGlowDist, float rimSpan, float bleedSpan,
                      float rimWeight, float bleedWeight,
                      inout float accGlow, inout float accFlash) {
    if (edgeDist > maxGlowDist) {
        return;
    }
    float span = max(travelR - seedR, 1.0);
    float rawNorm = (dEdge - seedR) / span;
    if (rawNorm > 1.02) {
        return;
    }
    // Gate arrival in spatial pixels (never negative wall-clock ms), so accelerating
    // waves never ignite an edge before the crest physically reaches it.
    float overshoot = outerR - dEdge;
    if (elapsedMs < durationMs && overshoot < -aa) {
        return;
    }
    float hitT = pow(clamp(rawNorm, 0.0001, 1.0), invCurve);
    float hitAgeMs = max(0.0, elapsedMs - hitT * durationMs);
    if (hitAgeMs > kEdgeTailMs) {
        return;
    }
    float arrival = elapsedMs < durationMs ? smoothstep(-aa, 3.0, overshoot) : 1.0;
    float tailFade = 1.0 - smoothstep(kEdgeTailMs * 0.54, kEdgeTailMs, hitAgeMs);
    float linger = exp(-hitAgeMs / 460.0) * tailFade;
    float spark = exp(-pow(max(hitAgeMs / 95.0, 0.0001), 1.35)) * arrival;

    float rim = exp(-edgeDist / rimSpan);
    float bleed = exp(-edgeDist / bleedSpan);
    float g = (rimWeight * rim + bleedWeight * bleed) * linger * arrival;
    float f = ((rimWeight + 0.14) * rim + (bleedWeight * 0.72) * bleed) * spark;
    accGlow = unionAlpha(accGlow, clamp(g, 0.0, 1.0));
    accFlash = unionAlpha(accFlash, clamp(f, 0.0, 1.0));
}

void main() {
    vec2 hostSize = (u_host_rect.z > 0.0 && u_host_rect.w > 0.0) ? u_host_rect.zw : u_node_size;
    vec2 p = v_local - u_host_rect.xy;
    float outBleed = max(u_out_bleed, 0.0);

    float inCov = 1.0;
    float outEnv = 0.0;
    float cardSdf = -1000.0;
    bool isRounded = u_corner_radius > 0.0;
    bool isBottom = u_shoulders.z > 0.5;
    float rL = 0.0;
    float rR = 0.0;
    vec2 np = p;
    vec2 qFree = vec2(0.0);
    float dFree = 0.0;
    if (isRounded) {
        vec2 halfSize = hostSize * 0.5;
        float r = min(u_corner_radius, min(halfSize.x, halfSize.y));
        vec2 q = abs(p - halfSize) - (halfSize - vec2(r));
        cardSdf = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
        inCov = 1.0 - smoothstep(-u_aa, u_aa, cardSdf);
        if (cardSdf > 0.0) {
            if (outBleed <= 0.0 || cardSdf >= outBleed) {
                discard;
            }
            outEnv = 1.0 - smoothstep(outBleed * 0.35, outBleed, cardSdf);
        }
    } else {
        // Keep horizontal clip tight and never spill past the screen-attached bar edge.
        if (p.x < -u_aa || p.x > hostSize.x + u_aa) {
            discard;
        }
        rL = clamp(u_shoulders.x, 0.0, min(hostSize.y, hostSize.x * 0.5));
        rR = clamp(u_shoulders.y, 0.0, min(hostSize.y, hostSize.x * 0.5));
        np = isBottom ? vec2(p.x, hostSize.y - p.y) : p;
        if (np.y < -u_aa) {
            discard;
        }
        dFree = barFreeEdgeQuery(np, hostSize.x, hostSize.y, rL, rR, qFree);
        float barSdf = max(-np.y, dFree);
        inCov = 1.0 - smoothstep(-u_aa, u_aa, barSdf);
        if (dFree > 0.0) {
            if (outBleed <= 0.0 || dFree >= outBleed) {
                discard;
            }
            outEnv = 1.0 - smoothstep(outBleed * 0.35, outBleed, dFree);
        }
    }
    if (inCov <= 0.0005 && outEnv <= 0.0005) {
        discard;
    }

    float seedR = u_params.x;
    float invCurve = u_params.y;
    float intensity = u_params.z;
    float edgeStrength = u_params.w;
    float glowScale = 0.44 * intensity;
    float bodyScale = 0.72 * intensity;
    float flashScale = 0.92 * intensity;
    float edgeGlowScale = 0.78 * edgeStrength;
    float edgeFlashScale = 0.88 * edgeStrength;

    vec2 screenPos = u_host_origin + p;
    vec3 accRgb = vec3(0.0);
    float accA = 0.0;

    for (int i = 0; i < 10; ++i) {
        if (i >= u_ring_count) {
            break;
        }
        vec4 ring = u_rings[i];
        vec4 meta = u_ring_meta[i];
        vec2 origin = ring.xy;
        float outerR = ring.z;
        float stroke = ring.w;
        float elapsedMs = meta.x;
        float travelR = meta.y;
        float progress = meta.z;
        float durationMs = max(meta.w, 1.0);
        float dist = length(screenPos - origin);

        if (elapsedMs < durationMs && inCov > 0.0005) {
            // Hold the opening flash brightly through launch (0..0.14) so it clears widget icons
            // and reaches the bar from toast cards, then smoothly cool into normal accent by 0.46.
            float birthFlash = pow(max(1.0 - smoothstep(0.14, 0.46, progress), 0.0001), 1.35);
            float birthBoost = 1.0 + 0.45 * birthFlash;

            // Use the same incandescent white highlight flash in both dark and light modes
            // at spawn, then smoothly cool the ring, glow, AND leading crest into theme accent.
            vec3 hotRing = vec3(1.0);
            vec3 hotGlow = mix(u_flash_color.rgb, vec3(1.0), 0.72);
            vec3 crestRgb = mix(u_ring_color.rgb, vec3(1.0), birthFlash);

            vec3 liveRingRgb = mix(u_ring_color.rgb, hotRing, birthFlash * 0.95);
            vec3 liveGlowRgb = mix(u_glow_color.rgb, hotGlow, birthFlash * 0.90);

            // Keep wave crisp all the way to the accelerating far edge exit.
            float lifeFade = 1.0 - smoothstep(0.86, 1.0, progress);
            float bodyFade = mix(1.0, 0.68, pow(max(progress, 0.0001), 1.2)) * lifeFade;

            // 1. Wide asymmetric atmospheric glow around the leading crest.
            float fwdSpread = clamp(outerR * 0.15 + stroke * 0.85, 68.0, 210.0);
            float backSpread = clamp(outerR * 0.24 + stroke * 1.65, 130.0, 360.0);
            float delta = dist - outerR;
            float normD = delta >= 0.0 ? (delta / fwdSpread) : (-delta / backSpread);
            float glowShape = normD < 1.0 ? pow(max(1.0 - normD, 0.0001), delta >= 0.0 ? 2.1 : 1.85) : 0.0;
            float haloA = glowShape * glowScale * mix(1.0, 0.72, progress) * birthBoost * lifeFade * inCov;
            if (haloA > 0.001) {
                compositeOver(accRgb, accA, liveGlowRgb, haloA * u_glow_color.a);
            }

            // 2. Very wide -> narrow tapered ring band (sharp leading edge, silky wake).
            float outerCov = 1.0 - smoothstep(outerR - u_aa, outerR + u_aa, dist);
            float innerR = outerR - stroke;
            float bandU = clamp((outerR - dist) / max(stroke, 1.0), 0.0, 1.0);
            float innerCov = innerR > 0.0 ? smoothstep(innerR - u_aa, innerR + u_aa, dist) : 1.0;
            float wakeProfile = pow(max(1.0 - bandU, 0.0001), 1.45);
            float bodyA = outerCov * innerCov * wakeProfile * bodyScale * bodyFade * birthBoost * inCov;
            if (bodyA > 0.001) {
                compositeOver(accRgb, accA, liveRingRgb, bodyA * u_ring_color.a);
            }

            // 3. Spawn flash highlight crest + tight forward bloom + wide spawn flash burst;
            // once birthFlash cools, only a crisp accent-colored leading edge remains.
            float crestW = mix(17.0, 4.5, progress);
            float backDist = max(outerR - dist, 0.0);
            float crest = outerCov * exp(-pow(max(backDist / crestW, 0.0001), 1.55)) * mix(0.32, 1.0, birthFlash);
            float fwdRim = exp(-abs(delta) / (crestW * 0.85)) * 0.50 * birthFlash;
            float burst = birthFlash * exp(-dist / mix(250.0, 110.0, progress)) * 0.95;
            float flashA = clamp(crest + fwdRim + burst, 0.0, 1.0) * flashScale * bodyFade * (1.0 + 0.18 * birthFlash) * inCov;
            if (flashA > 0.001) {
                compositeOver(accRgb, accA, crestRgb, flashA * u_flash_color.a);
            }
        }

        // 4. Fixed-duration bidirectional edge afterglow across ALL edges (inward + outward bleed).
        if (edgeStrength > 0.001) {
            float eGlow = 0.0;
            float eFlash = 0.0;
            float sideMask = 1.0;
            if (isRounded) {
                float eDist = abs(cardSdf);
                vec2 closestP = clamp(p, vec2(0.0), hostSize);
                float dBorder = length(u_host_origin + closestP - origin);
                if (cardSdf <= 0.0) {
                    edgeContribution(eDist, dist, outerR, seedR, travelR, invCurve, elapsedMs, durationMs, u_aa,
                                     36.0, 4.0, 16.0, 0.78, 0.46, eGlow, eFlash);
                } else {
                    edgeContribution(eDist, dBorder, outerR, seedR, travelR, invCurve, elapsedMs, durationMs, u_aa,
                                     outBleed, 4.5, 10.0, 0.82, 0.50, eGlow, eFlash);
                    sideMask = outEnv * 0.92;
                }
            } else if (dFree <= 0.0) {
                float dAttached = max(0.0, np.y);
                float dFreeIn = max(0.0, -dFree);
                float dLeft = max(0.0, p.x);
                float dRight = max(0.0, hostSize.x - p.x);
                vec2 attachedPt = isBottom ? vec2(p.x, hostSize.y) : vec2(p.x, 0.0);
                vec2 freePt = isBottom ? vec2(qFree.x, hostSize.y - qFree.y) : qFree;
                edgeContribution(dAttached, length(u_host_origin + attachedPt - origin),
                                 outerR, seedR, travelR, invCurve, elapsedMs, durationMs, u_aa,
                                 36.0, 4.2, 18.0, 0.78, 0.48, eGlow, eFlash);
                edgeContribution(dFreeIn, length(u_host_origin + freePt - origin),
                                 outerR, seedR, travelR, invCurve, elapsedMs, durationMs, u_aa,
                                 36.0, 4.2, 18.0, 0.78, 0.48, eGlow, eFlash);
                // Wider reach on left/right ends so glow clearly pours past bar end accent rules.
                edgeContribution(dLeft, length(u_host_origin + vec2(0.0, p.y) - origin),
                                 outerR, seedR, travelR, invCurve, elapsedMs, durationMs, u_aa,
                                 72.0, 6.0, 28.0, 0.86, 0.54, eGlow, eFlash);
                edgeContribution(dRight, length(u_host_origin + vec2(hostSize.x, p.y) - origin),
                                 outerR, seedR, travelR, invCurve, elapsedMs, durationMs, u_aa,
                                 72.0, 6.0, 28.0, 0.86, 0.54, eGlow, eFlash);
            } else {
                // Volumetric outward glow spilling off the crossed free edge & concave shoulders.
                vec2 freePt = isBottom ? vec2(qFree.x, hostSize.y - qFree.y) : qFree;
                float dFreeEdge = length(u_host_origin + freePt - origin);
                edgeContribution(dFree, dFreeEdge, outerR, seedR, travelR, invCurve, elapsedMs, durationMs, u_aa,
                                 outBleed, 4.6, 15.0, 0.80, 0.52, eGlow, eFlash);
                sideMask = outEnv * 0.92;
            }
            if (eGlow > 0.001) {
                compositeOver(accRgb, accA, u_glow_color.rgb, eGlow * sideMask * edgeGlowScale * u_glow_color.a);
            }
            if (eFlash > 0.001) {
                float eBirth = pow(max(1.0 - smoothstep(0.14, 0.46, progress), 0.0001), 1.35);
                vec3 edgeSparkRgb = mix(u_ring_color.rgb, u_flash_color.rgb, eBirth);
                float edgeSparkA = eFlash * sideMask * edgeFlashScale * mix(0.45, 1.0, eBirth) * u_flash_color.a;
                compositeOver(accRgb, accA, edgeSparkRgb, edgeSparkA);
            }
        }
    }

    float finalA = accA * u_opacity;
    if (finalA <= 0.0005) {
        discard;
    }
    gl_FragColor = vec4(accRgb * u_opacity, finalA);
}
)";

class RippleProgram final : public RenderExtension {
  public:
    void ensureInitialized();
    void destroy() override;
    void abandon() noexcept override;
    void draw(const CustomDrawContext &context,
              const array<RipplePulseService::Sample, RipplePulseService::kMaxRings> &rings, int count,
              float hostOriginX, float hostOriginY, float hostRectX, float hostRectY, float hostRectW, float hostRectH,
              float outBleed, float cornerRadius, float shoulderLeft, float shoulderRight, bool shoulderBottom,
              float intensity, float edgeStrength, const RipplePulseService::Palette &palette) const;

  private:
    ShaderProgram m_program;
    bool m_failed = false;
    GLint m_position = -1;
    GLint m_surfaceSize = -1;
    GLint m_quadSize = -1;
    GLint m_transform = -1;
    GLint m_hostOrigin = -1;
    GLint m_nodeSize = -1;
    GLint m_hostRect = -1;
    GLint m_outBleed = -1;
    GLint m_cornerRadius = -1;
    GLint m_shoulders = -1;
    GLint m_ringColor = -1;
    GLint m_glowColor = -1;
    GLint m_flashColor = -1;
    GLint m_params = -1;
    GLint m_ringCount = -1;
    GLint m_rings = -1;
    GLint m_ringMeta = -1;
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
        m_hostRect = glGetUniformLocation(m_program.id(), "u_host_rect");
        m_outBleed = glGetUniformLocation(m_program.id(), "u_out_bleed");
        m_cornerRadius = glGetUniformLocation(m_program.id(), "u_corner_radius");
        m_shoulders = glGetUniformLocation(m_program.id(), "u_shoulders");
        m_ringColor = glGetUniformLocation(m_program.id(), "u_ring_color");
        m_glowColor = glGetUniformLocation(m_program.id(), "u_glow_color");
        m_flashColor = glGetUniformLocation(m_program.id(), "u_flash_color");
        m_params = glGetUniformLocation(m_program.id(), "u_params");
        m_ringCount = glGetUniformLocation(m_program.id(), "u_ring_count");
        m_rings = glGetUniformLocation(m_program.id(), "u_rings");
        m_ringMeta = glGetUniformLocation(m_program.id(), "u_ring_meta");
        m_aa = glGetUniformLocation(m_program.id(), "u_aa");
        m_opacity = glGetUniformLocation(m_program.id(), "u_opacity");
        if (m_position < 0 || m_surfaceSize < 0 || m_quadSize < 0 || m_transform < 0 || m_hostOrigin < 0 ||
            m_nodeSize < 0 || m_hostRect < 0 || m_outBleed < 0 || m_cornerRadius < 0 || m_shoulders < 0 ||
            m_ringColor < 0 || m_glowColor < 0 || m_flashColor < 0 || m_params < 0 || m_ringCount < 0 ||
            m_rings < 0 || m_ringMeta < 0 || m_aa < 0 || m_opacity < 0)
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
    m_hostOrigin = m_nodeSize = m_hostRect = m_outBleed = m_cornerRadius = m_shoulders = -1;
    m_ringColor = m_glowColor = m_flashColor = m_params = -1;
    m_ringCount = m_rings = m_ringMeta = m_aa = m_opacity = -1;
}

void RippleProgram::abandon() noexcept { m_program.abandon(); }

void RippleProgram::draw(const CustomDrawContext &context,
                         const array<RipplePulseService::Sample, RipplePulseService::kMaxRings> &rings, int count,
                         float hostOriginX, float hostOriginY, float hostRectX, float hostRectY, float hostRectW,
                         float hostRectH, float outBleed, float cornerRadius, float shoulderLeft, float shoulderRight,
                         bool shoulderBottom, float intensity, float edgeStrength,
                         const RipplePulseService::Palette &palette) const {
    if (!m_program.isValid() || count <= 0 || context.width <= 0.f || context.height <= 0.f ||
        context.surfaceWidth <= 0.f || context.surfaceHeight <= 0.f || context.opacity <= 0.f)
        return;

    static constexpr array<GLfloat, 12> vertices = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
                                                    0.f, 1.f, 1.f, 0.f, 1.f, 1.f};
    array<GLfloat, RipplePulseService::kMaxRings * 4> packed{};
    array<GLfloat, RipplePulseService::kMaxRings * 4> meta{};
    const int n = min(count, RipplePulseService::kMaxRings);
    for (int i = 0; i < n; ++i) {
        const auto &s = rings[size_t(i)];
        packed[size_t(i) * 4 + 0] = s.originX;
        packed[size_t(i) * 4 + 1] = s.originY;
        packed[size_t(i) * 4 + 2] = s.outerRadius;
        packed[size_t(i) * 4 + 3] = s.stroke;
        meta[size_t(i) * 4 + 0] = s.elapsedMs;
        meta[size_t(i) * 4 + 1] = s.travelRadius;
        meta[size_t(i) * 4 + 2] = s.progress;
        meta[size_t(i) * 4 + 3] = s.durationMs;
    }
    const float aa = 0.5f / max(min(context.pixelScaleX, context.pixelScaleY), 0.01f);

    glUseProgram(m_program.id());
    glUniform2f(m_surfaceSize, context.surfaceWidth, context.surfaceHeight);
    glUniform2f(m_quadSize, context.width, context.height);
    glUniformMatrix3fv(m_transform, 1, GL_FALSE, context.transform.m.data());
    glUniform2f(m_hostOrigin, hostOriginX, hostOriginY);
    glUniform2f(m_nodeSize, context.width, context.height);
    glUniform4f(m_hostRect, hostRectX, hostRectY, hostRectW, hostRectH);
    glUniform1f(m_outBleed, max(0.f, outBleed));
    glUniform1f(m_cornerRadius, max(0.f, cornerRadius));
    glUniform3f(m_shoulders, max(0.f, shoulderLeft), max(0.f, shoulderRight), shoulderBottom ? 1.f : 0.f);
    glUniform4f(m_ringColor, palette.ring.r, palette.ring.g, palette.ring.b, palette.ring.a);
    glUniform4f(m_glowColor, palette.glow.r, palette.glow.g, palette.glow.b, palette.glow.a);
    glUniform4f(m_flashColor, palette.flash.r, palette.flash.g, palette.flash.b, palette.flash.a);
    glUniform4f(m_params, RipplePulseService::kSeedDiameter * 0.5f, 1.f / RipplePulseService::kRadiusCurve,
                max(0.f, intensity), max(0.f, edgeStrength));
    glUniform1i(m_ringCount, n);
    glUniform4fv(m_rings, RipplePulseService::kMaxRings, packed.data());
    glUniform4fv(m_ringMeta, RipplePulseService::kMaxRings, meta.data());
    glUniform1f(m_aa, aa);
    glUniform1f(m_opacity, context.opacity);

    const auto attr = static_cast<GLuint>(m_position);
    glVertexAttribPointer(attr, 2, GL_FLOAT, GL_FALSE, 0, vertices.data());
    glEnableVertexAttribArray(attr);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(attr);
}

} // namespace

float RipplePulseService::totalLifeMs(float ringDurationMs) {
    return ringDurationMs + kEdgeTailMs;
}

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

float RipplePulseService::travelRadius(float cover, float /*stroke*/) {
    return cover + kMinStroke * 0.5f + 24.f;
}

float RipplePulseService::ringDiameter(float progress, float travelRadiusValue, float seedDiameter) {
    const float seed = max(0.f, seedDiameter);
    const float maxD = max(seed, 2.f * max(0.f, travelRadiusValue));
    const float t = clamp(progress, 0.f, 1.f);
    return seed + (maxD - seed) * powf(t, kRadiusCurve);
}

float RipplePulseService::ringWidth(float progress) {
    const float t = clamp(progress, 0.f, 1.f);
    return kMinStroke + (kPeakStroke - kMinStroke) * powf(1.f - t, 1.55f);
}

Color RipplePulseService::ringColor(bool light, Color accent) {
    return paletteFor(light, accent).ring;
}

RipplePulseService::Palette RipplePulseService::paletteFor(bool light, Color accent) {
    if (light) {
        return {
            .ring = accent,
            .glow = blendColor(accent, hex("#000000"), 0.08f),
            .flash = blendColor(accent, hex("#FFFFFF"), 0.88f),
        };
    }
    return {
        .ring = blendColor(accent, hex("#FFFFFF"), 0.28f),
        .glow = accent,
        .flash = blendColor(accent, hex("#FFFFFF"), 0.88f),
    };
}

void RipplePulseService::prune(long long nowUs) {
    erase_if(rings, [&](const Ring &r) {
        return r.durationMs <= 0.f || (nowUs - r.startedAtUs) >= (long long)(totalLifeMs(r.durationMs) * 1000.f);
    });
}

bool RipplePulseService::active(long long nowUs) const {
    return ranges::any_of(rings, [&](const Ring &r) {
        return r.durationMs > 0.f && (nowUs - r.startedAtUs) < (long long)(totalLifeMs(r.durationMs) * 1000.f);
    });
}

bool RipplePulseService::activeFor(string_view outputName, long long nowUs) const {
    return ranges::any_of(rings, [&](const Ring &r) {
        return matchesOutput(r, outputName) && r.durationMs > 0.f &&
               (nowUs - r.startedAtUs) < (long long)(totalLifeMs(r.durationMs) * 1000.f);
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
        const float elapsedMs = max(0.f, float(nowUs - ring.startedAtUs) * 0.001f);
        if (elapsedMs >= totalLifeMs(ring.durationMs))
            continue;
        const float progress = clamp(elapsedMs / ring.durationMs, 0.f, 1.f);
        const float cover = coverRadius(ring.originX, ring.originY, screenWidth, screenHeight);
        const float travel = travelRadius(cover, kPeakStroke);
        const float outerR = ringDiameter(progress, travel, kSeedDiameter) * 0.5f;
        const float stroke = ringWidth(progress);
        out[size_t(count++)] = {ring.originX, ring.originY, outerR, stroke, elapsedMs, travel, progress,
                                ring.durationMs};
    }
    return count;
}

bool RippleNode::sync(const RipplePulseService &service, string_view outputName, float ox, float oy,
                      float screenWidth, float screenHeight, float radius, bool nextLight, Color accent,
                      long long nowUs, float nextIntensity, float nextEdgeStrength,
                      float rx, float ry, float rw, float rh, float nextOutBleed,
                      float nextShoulderLeft, float nextShoulderRight, bool nextShoulderBottom) {
    array<RipplePulseService::Sample, RipplePulseService::kMaxRings> next{};
    const int n = service.collect(outputName, screenWidth, screenHeight, nowUs, next);
    const auto nextPalette = RipplePulseService::paletteFor(nextLight, accent);
    bool changed = n != ringCount || ox != hostOriginX || oy != hostOriginY || radius != cornerRadius ||
                   nextLight != light || nextIntensity != intensity || nextEdgeStrength != edgeStrength ||
                   rx != hostRectX || ry != hostRectY || rw != hostRectW || rh != hostRectH ||
                   nextOutBleed != outBleed || fabsf(nextShoulderLeft - shoulderLeft) > 0.001f ||
                   fabsf(nextShoulderRight - shoulderRight) > 0.001f || nextShoulderBottom != shoulderBottom ||
                   !(nextPalette.ring == palette.ring) || !(nextPalette.glow == palette.glow) ||
                   !(nextPalette.flash == palette.flash);
    if (!changed) {
        for (int i = 0; i < n; ++i) {
            const auto &a = next[size_t(i)];
            const auto &b = samples[size_t(i)];
            if (a.originX != b.originX || a.originY != b.originY || a.outerRadius != b.outerRadius ||
                a.stroke != b.stroke || a.elapsedMs != b.elapsedMs || a.travelRadius != b.travelRadius ||
                a.progress != b.progress || a.durationMs != b.durationMs) {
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
        light = nextLight;
        intensity = nextIntensity;
        edgeStrength = nextEdgeStrength;
        hostRectX = rx;
        hostRectY = ry;
        hostRectW = rw;
        hostRectH = rh;
        outBleed = nextOutBleed;
        shoulderLeft = nextShoulderLeft;
        shoulderRight = nextShoulderRight;
        shoulderBottom = nextShoulderBottom;
        palette = nextPalette;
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
    program.draw(context, samples, ringCount, hostOriginX, hostOriginY, hostRectX, hostRectY, hostRectW, hostRectH,
                 outBleed, cornerRadius, shoulderLeft, shoulderRight, shoulderBottom, intensity, edgeStrength, palette);
}
