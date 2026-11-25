import QtQuick

// The shell's one click-flash: a non-interactive wash that fades out over
// `MotionTokens.clickFlashDuration` to confirm an accepted activation.
//
// It is a Rectangle on purpose. Every call site already anchors a flash layer
// over its own surface, and the anchors, radius and colour are the only things
// that differ between them - so this keeps that shape (anchor it like the layer
// it replaces) and owns the part that must not differ: the timing, the easing,
// the reduced-motion behaviour, and the "start from full opacity, not from
// wherever it currently is" restart.
//
// Restart semantics matter: `NumberAnimation.restart()` assigns `from`
// synchronously, so `flashActive` reads true on the click frame. A test never
// has to sample mid-decay, and a second click during a fade restarts the wash
// instead of stacking a second one.
Rectangle {
    id: root

    // Callers that paint their wash over a lifted surface pass
    // `LazerTheme.textPrimary`; the rest leave the default, which follows the
    // scheme: a light surface takes the theme colour so the blink reads as colour
    // instead of as the control dimming.
    color: LazerTheme.clickFlashWash
    // A wash that confirms a discrete value change follows the part of the
    // control that carries it (a slider's travelled fill), not the whole
    // control. Those callers leave `followItem` set and keep their own
    // geometry; every other caller anchors this layer itself.
    property Item followItem: null
    opacity: 0
    // Never takes input: the layer sits above the control it confirms.
    enabled: false

    // Follow the carrier's travelled geometry when one was given. Written as
    // anchors rather than x/y/width/height so a caller that does NOT pass a
    // carrier keeps its own anchoring untouched - assigning those four
    // properties here would silently override `anchors.fill` on every other
    // instance.
    anchors.fill: followItem
    visible: followItem === null || followItem.visible

    // The wash and its light are two tiers of one event. A click confirms a press
    // and gets out of the way; an entry (a card landing, an unlock accepted) is
    // the event itself and holds. The defaults are the click tier, so every
    // existing host is unchanged; a host that wants the entry tier passes these.
    property real washPeak: MotionTokens.clickFlashOpacity
    property int flashDuration: MotionTokens.clickFlashDuration
    property int flashEasing: MotionTokens.clickFlashEasing
    property real haloPeak: LazerTheme.glowPeakClick

    // Halo around the wash: light leaving the host surface, so a click still
    // reads on a control too small or too dark to show the wash itself.
    property bool glow: true
    // The surface this flash lands on, when the host knows it. A bar widget's
    // light lands on the bar's tinted field, not on paper, and a halo that ignores
    // that reads as a white ring floating over it.
    property color surfaceColor: "transparent"
    // Derived from this layer's own tint, so the light and the wash it belongs to
    // can never be two different colours.
    property color glowColor: LazerTheme.glowFor(root.color, root.surfaceColor)
    property real glowSpread: 8
    // Where this layer's halo is painted, when the host's own parent cannot show
    // it. A halo lives OUTSIDE its host's box, so it needs a parent that is not
    // clipped to the host's own extent - normally `root.parent`, the layer above
    // the control. A host boxed in by a clip that matches its own size has no such
    // outside: the popup's identity rail is exactly as tall as the band that clips
    // it, so its halo was cut away on all four sides however the wash was painted.
    // Such a host passes the layer that IS outside that clip - the popup's overlay -
    // and the light is drawn there, in that layer's coordinates, while the wash
    // stays in the host.
    //
    // null keeps the sibling contract exactly as every other host has it.
    property Item haloHost: null

    // Bumped when a wash starts and once per painted frame; see `haloOrigin`.
    property int _haloFrame: 0
    // Where the halo's top-left lands, in `haloHost` coordinates. Not a plain
    // binding on this layer's x/y, because the hosted halo is not this layer's
    // sibling and the band between them can be transformed. `mapToItem` is a
    // function call and therefore not something a binding can track, so the origin
    // is re-read on `_haloFrame` - once when a wash starts, then once per frame the
    // halo paints, since the popup's own reveal glide moves the rail further than a
    // soft glow can hide.
    readonly property point haloOrigin: {
        root._haloFrame
        if (root.haloHost === null || root.parent === null)
            return Qt.point(0, 0)
        return root.mapToItem(root.haloHost, 0, 0)
    }
    // Follows this layer's own radius, so a caller that set one gets a halo that
    // wraps its corners without having to pass the radius a second time.
    property real glowRadius: root.radius

    // True while a wash is visible, including the frame it was started on.
    readonly property bool flashActive: flashAnimation.running || root.opacity > 0
    // Published for hosts that forward the seam to a test.
    readonly property Item flashOverlayItem: root
    readonly property Animation flashAnimationItem: flashAnimation

    // Play the wash from full strength. Reduced motion lands on the end state
    // instead of travelling, and a disabled host never flashes at all.
    function restart() {
        if (MotionTokens.reducedMotion) {
            cancel()
            return
        }
        // The frame the wash starts on must already show the light where the host
        // is, not where it was when the last wash ran.
        root._haloFrame = (root._haloFrame + 1) % 256
        flashAnimation.restart()
        haloAnimation.restart()
    }

    // Scales this layer's own clocks. Only a host with a debug slow-motion control
    // passes anything but 1, and it has to pass it here as well or the one flash on
    // that surface would run at normal speed under a slowed panel.
    property real durationScale: 1

    // Stop the wash without waiting for it to fade.
    function cancel() {
        flashAnimation.stop()
        haloAnimation.stop()
        root.opacity = 0
        halo.opacity = 0
    }

    // The wash's own halo. It is a sibling of this layer rather than a child on
    // purpose: a child would inherit the wash's peak opacity and be held to a
    // fraction of the contrast a halo needs, so it would only ever read as a
    // slightly darker edge (measured: a 9% dip on a light surface). Laid over the
    // same rectangle and faded on the same clock, it reaches its own peak while
    // the wash reaches its own.
    GlowBleed {
        id: halo

        // A sibling of this layer, or - for a host that has no unclipped parent to
        // be a sibling of - a child of the layer the host supplied instead.
        parent: root.haloHost !== null ? root.haloHost : root.parent
        x: root.haloHost !== null ? root.haloOrigin.x : root.x
        y: root.haloHost !== null ? root.haloOrigin.y : root.y
        width: root.width
        height: root.height
        // Above its siblings, so the corner patches wrap this control's own
        // rounded corners instead of disappearing under a neighbour.
        z: root.z + 1
        visible: root.glow && root.parent !== null && haloAnimation.running
        glowColor: root.glowColor
        spread: root.glowSpread
        surfaceRadius: root.glowRadius
        edgeAlpha: LazerTheme.flashGlowEdge

        // Same restart, duration and easing as the wash, so the two can never
        // drift apart: both are driven from the one `restart()` call.
        NumberAnimation on opacity {
            id: haloAnimation

            from: root.haloPeak
            to: 0
            duration: root.flashDuration * root.durationScale
            easing.type: root.flashEasing
            running: false
        }
    }

    // Keeps a hosted halo on its host while the halo paints: the map above is a
    // function, so nothing in it re-evaluates when the band or the container it
    // sits in moves. Unhosted halos need none of this - their x/y already follow
    // the wash.
    FrameAnimation {
        running: root.haloHost !== null && haloAnimation.running
        onTriggered: root._haloFrame = (root._haloFrame + 1) % 256
    }

    NumberAnimation {
        id: flashAnimation

        target: root
        property: "opacity"
        from: root.washPeak
        to: 0
        duration: root.flashDuration * root.durationScale
        easing.type: root.flashEasing
        running: false
    }

    // A user who turns reduced motion on mid-fade must not be left with a wash
    // that keeps decaying on a curve they asked not to see.
    Connections {
        target: MotionTokens
        function onReducedMotionChanged() {
            if (MotionTokens.reducedMotion)
                root.cancel()
        }
    }
}
