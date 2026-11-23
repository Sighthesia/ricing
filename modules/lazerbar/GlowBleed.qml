import QtQuick
import "GlowBleedSvg.js" as Glow

// The light a flash throws outside its own surface.
//
// The field has to depend on one thing only: the distance to the host boundary.
// A rounded rectangle decomposes into eight pieces that share that field — four
// bands between the corner arcs, each a linear gradient along its edge normal,
// and four corner patches, each a radial gradient about an arc centre. Every
// junction evaluates the same distance from both sides, so nothing steps.
//
// The previous version spread four bands across the whole bloom box instead.
// Along an edge it was right, but a band has to end somewhere, and where it
// ended the light simply stopped: a bright plus with square corners. Measured
// against the ideal field over a 60x100 surface that version deviated by 0.93
// with a 0.97 step between neighbouring pixels; this one deviates by 0.000 and
// steps by 1/spread, which is the gradient's own slope.
//
// Bands are Rectangles with a linear gradient. Corners are not: Qt's RadialGradient
// is documented as incompatible with Rectangle ("that only supports Gradient")
// and would silently paint as a linear ramp, so each patch is an SVG rasterised
// by QPainter instead — see GlowBleedSvg.js. Flat gradient paints throughout:
// inline GLSL in ShaderEffect and MultiEffect's blur passes are both broken on
// this Qt (same finding as RippleGlowLogic.js), and a stack of fading strokes
// reads as concentric rings instead of as light leaving an edge.
Item {
    id: root

    // Halo tone; a scheme-aware token, since white light on a white card shows
    // nothing.
    property color glowColor: LazerTheme.flashGlow
    // How far the light reaches outside the host, in pixels. `spread` is the
    // reach on both axes; a host that is a thin bar can reach further along its
    // short axis than across its length, and a host boxed in by a clipping
    // parent can reach further on the axis that has room.
    property real spread: LazerTheme.glowReach
    property real spreadX: root.spread
    property real spreadY: root.spread
    // Alpha on the host's boundary. The host's layer opacity multiplies it
    // again, so a fading flash takes its halo down with it. Never fold a scheme
    // correction into this number: anything above 1 would clip the ramp flat at
    // its inner end, so the correction belongs on the layer's opacity.
    property real edgeAlpha: 0.6
    // The host surface's corner radius. It decides where a band hands over to a
    // corner patch, and it is also how far a patch reaches inside the host's
    // box, so the light fills the notch a rounded corner leaves instead of
    // stopping on a square edge.
    property real surfaceRadius: 0
    // Edges to light. A bar-shaped host that only wants light at its sides turns
    // the top and bottom off; a band then runs all the way to the host's own end
    // rather than stopping at an arc that is not being drawn.
    property bool bleedLeft: true
    property bool bleedRight: true
    property bool bleedTop: true
    property bool bleedBottom: true

    // Never takes input: the light sits outside the control that owns it.
    enabled: false

    // A radius cannot exceed half a side, and the bands are the host's straight
    // part, so both derive from this one clamp.
    readonly property real arc: Glow.clampArc(root.surfaceRadius, root.width, root.height)
    readonly property real bandTop: root.bleedTop ? root.arc : 0
    readonly property real bandBottom: root.bleedBottom ? root.height - root.arc : root.height
    readonly property real bandHeight: Math.max(0, root.bandBottom - root.bandTop)
    // Corner patch size: the reach on each axis plus the arc it wraps.
    readonly property real patchWidth: root.spreadX + root.arc
    readonly property real patchHeight: root.spreadY + root.arc
    // How far the light continues under the host's own edge. The host's border
    // pixel is a blend of the host and whatever is behind it, and if the light
    // stops exactly on the geometric edge that pixel blends with the untouched
    // background instead - a dark hairline tracing every edge it should be
    // lighting. How much of that pixel the light may take is the scheme's
    // question and lives on the token, which is where the measurements for both
    // answers are written down.
    readonly property real overlap: LazerTheme.glowOverlap
    // Where the ramp ends once the overlap is added: beyond it the edge alpha
    // holds, so the extra pixel does not stretch the falloff.
    readonly property real bandStopX: root.spreadX / Math.max(0.001, root.spreadX + root.overlap)
    readonly property real bandStopY: root.spreadY / Math.max(0.001, root.spreadY + root.overlap)

    // Straight edge: alpha depends only on the distance to that edge.
    Rectangle {
        visible: root.bleedTop && root.width - 2 * root.arc > 0 && root.spreadY > 0
        x: root.arc
        y: -root.spreadY
        width: Math.max(0, root.width - 2 * root.arc)
        height: root.spreadY + root.overlap

        gradient: Gradient {
            GradientStop { position: 0; color: LazerTheme.shade(root.glowColor, 0) }
            GradientStop { position: root.bandStopY; color: LazerTheme.shade(root.glowColor, root.edgeAlpha) }
            GradientStop { position: 1; color: LazerTheme.shade(root.glowColor, root.edgeAlpha) }
        }
    }

    Rectangle {
        visible: root.bleedBottom && root.width - 2 * root.arc > 0 && root.spreadY > 0
        x: root.arc
        y: root.height - root.overlap
        width: Math.max(0, root.width - 2 * root.arc)
        height: root.spreadY + root.overlap

        gradient: Gradient {
            GradientStop { position: 0; color: LazerTheme.shade(root.glowColor, root.edgeAlpha) }
            GradientStop { position: 1 - root.bandStopY; color: LazerTheme.shade(root.glowColor, root.edgeAlpha) }
            GradientStop { position: 1; color: LazerTheme.shade(root.glowColor, 0) }
        }
    }

    Rectangle {
        visible: root.bleedLeft && root.bandHeight > 0 && root.spreadX > 0
        x: -root.spreadX
        y: root.bandTop
        width: root.spreadX + root.overlap
        height: root.bandHeight

        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: LazerTheme.shade(root.glowColor, 0) }
            GradientStop { position: root.bandStopX; color: LazerTheme.shade(root.glowColor, root.edgeAlpha) }
            GradientStop { position: 1; color: LazerTheme.shade(root.glowColor, root.edgeAlpha) }
        }
    }

    Rectangle {
        visible: root.bleedRight && root.bandHeight > 0 && root.spreadX > 0
        x: root.width - root.overlap
        y: root.bandTop
        width: root.spreadX + root.overlap
        height: root.bandHeight

        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: LazerTheme.shade(root.glowColor, root.edgeAlpha) }
            GradientStop { position: 1 - root.bandStopX; color: LazerTheme.shade(root.glowColor, root.edgeAlpha) }
            GradientStop { position: 1; color: LazerTheme.shade(root.glowColor, 0) }
        }
    }

    // Corner: radial about the arc, so it meets both neighbouring bands at the
    // same value and wraps the light around the corner instead of cutting it.
    // One patch per corner; the anchor of each lives in GlowBleedSvg.js.
    //
    // Written as four static Images rather than one Repeater: a Repeater delegate
    // never reaches the screen inside WlSessionLockSurface, so the lock screen's
    // halos would lose all four corners and read as bands that stop short. Every
    // host shares this component, so what it is built from has to be static.
    //
    // A patch sits over the host's corner, so it starts one arc inside the box
    // and reaches the reach of that axis beyond it.
    //
    // Rasterise synchronously: the halo is already on screen when a flash starts,
    // so a deferred decode would leave a frame of missing corners. The source is
    // generated, so a cache entry only ever holds a superseded size or colour.
    //
    // A halo that is not painting holds no decoded patch. The spectrum mounts one
    // of these per bar and only the few under the beat front are ever lit, so an
    // always-decoded patch would be paid for 48 times over to draw nothing.
    // Clearing the source releases the texture, and a transparent tone (the
    // master glow switch) has nothing to draw.
    Image {
        id: patchTopLeft

        readonly property int corner: 0

        visible: root.bleedLeft && root.bleedTop && root.spreadX > 0 && root.spreadY > 0
        x: -root.spreadX
        y: -root.spreadY
        width: root.patchWidth
        height: root.patchHeight
        asynchronous: false
        cache: false
        sourceSize.width: Math.max(1, Math.round(width))
        sourceSize.height: Math.max(1, Math.round(height))
        source: (root.visible && root.opacity > 0.001 && root.glowColor.a > 0)
            ? "data:image/svg+xml;utf8," + encodeURIComponent(Glow.cornerSvg(width, height,
                                                root.arc, root.glowColor, root.edgeAlpha,
                                                corner, root.overlap))
            : ""
    }

    Image {
        id: patchTopRight

        readonly property int corner: 1

        visible: root.bleedRight && root.bleedTop && root.spreadX > 0 && root.spreadY > 0
        x: root.width - root.arc
        y: -root.spreadY
        width: root.patchWidth
        height: root.patchHeight
        asynchronous: false
        cache: false
        sourceSize.width: Math.max(1, Math.round(width))
        sourceSize.height: Math.max(1, Math.round(height))
        source: (root.visible && root.opacity > 0.001 && root.glowColor.a > 0)
            ? "data:image/svg+xml;utf8," + encodeURIComponent(Glow.cornerSvg(width, height,
                                                root.arc, root.glowColor, root.edgeAlpha,
                                                corner, root.overlap))
            : ""
    }

    Image {
        id: patchBottomRight

        readonly property int corner: 2

        visible: root.bleedRight && root.bleedBottom && root.spreadX > 0 && root.spreadY > 0
        x: root.width - root.arc
        y: root.height - root.arc
        width: root.patchWidth
        height: root.patchHeight
        asynchronous: false
        cache: false
        sourceSize.width: Math.max(1, Math.round(width))
        sourceSize.height: Math.max(1, Math.round(height))
        source: (root.visible && root.opacity > 0.001 && root.glowColor.a > 0)
            ? "data:image/svg+xml;utf8," + encodeURIComponent(Glow.cornerSvg(width, height,
                                                root.arc, root.glowColor, root.edgeAlpha,
                                                corner, root.overlap))
            : ""
    }

    Image {
        id: patchBottomLeft

        readonly property int corner: 3

        visible: root.bleedLeft && root.bleedBottom && root.spreadX > 0 && root.spreadY > 0
        x: -root.spreadX
        y: root.height - root.arc
        width: root.patchWidth
        height: root.patchHeight
        asynchronous: false
        cache: false
        sourceSize.width: Math.max(1, Math.round(width))
        sourceSize.height: Math.max(1, Math.round(height))
        source: (root.visible && root.opacity > 0.001 && root.glowColor.a > 0)
            ? "data:image/svg+xml;utf8," + encodeURIComponent(Glow.cornerSvg(width, height,
                                                root.arc, root.glowColor, root.edgeAlpha,
                                                corner, root.overlap))
            : ""
    }
}
