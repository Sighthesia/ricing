import QtQuick
import "../lazerbar"

// Hover-reactive sharp pill surface shared by every bar widget.
Item {
    id: root

    property bool hoverable: true
    property color hoverColor: LazerTheme.hoverFill
    readonly property bool hovered: visible && enabled && hoverable && hoverHandler.hovered
    signal clicked
    signal rightClicked
    signal middleClicked

    // Published for hosts and probes that want to read the wash.
    readonly property bool flashActive: pillFlash.flashActive
    readonly property Item flashOverlayItem: pillFlash.flashOverlayItem
    readonly property Animation flashAnimationItem: pillFlash.flashAnimationItem

    // Confirm an accepted activation. Every bar widget is built on this
    // surface, so the wash lives here once instead of in each of them.
    function restartFlash() {
        pillFlash.restart()
    }

    // Opt-in hover intent publication for two-layer popup.
    property bool hoverIntentEnabled: false
    signal popupRequested(var intent)
    signal popupCloseRequested()
    signal popupAnchorUpdate(var intent)

    // Where the bar window sits on its output. The layout injects it because
    // `mapToGlobal` is per-window: a bar on a second monitor, or a floating bar
    // inset by its margin, would otherwise publish window-local coordinates as
    // if they were screen ones, and the shared ring would start in the wrong
    // place on every other surface.
    property real glowScreenX: 0
    property real glowScreenY: 0

    // This widget's centre in screen coordinates, which is where the shell's
    // glow ring starts.
    //
    // A function, not a binding: `mapToGlobal` is a call, so a binding over it
    // would not depend on this item's *position* at all and would keep the
    // value it happened to compute on the first evaluation — usually before
    // the layout settled, i.e. the middle of the bar, forever. Reading it at
    // trigger time is the only way to be sure.
    function barGlowOrigin() {
        try {
            var point = root.mapToGlobal(root.width / 2, root.height / 2)
            if (isFinite(point.x) && isFinite(point.y))
                return { x: root.glowScreenX + Number(point.x),
                         y: root.glowScreenY + Number(point.y) }
        } catch (e) {}
        return null
    }

    implicitHeight: LazerTheme.barWidgetHeight
    // Inset hover/flash surface by 2px top/bottom (matching Workspaces) and its
    // horizontal shear overhang so the parallelogram stays unclipped without
    // forcing wide horizontal padding on compact widgets.
    readonly property real slantSurfaceHeight: Math.max(16, height - 4)
    readonly property real slantInset: Math.ceil(Math.abs(LazerTheme.barSlantShear) * slantSurfaceHeight / 2)

    // Paint the slanted interactive surface without rounding the pill body.
    Rectangle {
        id: hoverSurface
        x: root.slantInset
        y: 2
        width: Math.max(0, parent.width - root.slantInset * 2)
        height: root.slantSurfaceHeight
        visible: width > 0.5
        radius: 0
        antialiasing: true
        // Base on the wash itself at zero alpha, not the literal `transparent`:
        // that literal is transparent BLACK, so a colour animation from it passes
        // through a grey tint on its way to a light-scheme wash.
        color: root.hovered ? root.hoverColor : LazerTheme.shade(root.hoverColor, 0)
        transform: Matrix4x4 {
            matrix: Qt.matrix4x4(
                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * hoverSurface.height / 2,
                0, 1, 0, 0,
                0, 0, 1, 0,
                0, 0, 0, 1)
        }

        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Click wash over the pill surface, under the widget's own content so a
    // glyph or a readout is never tinted by it.
    ClickFlash {
        id: pillFlash
        z: 1
        x: root.slantInset
        y: 2
        width: Math.max(0, parent.width - root.slantInset * 2)
        height: root.slantSurfaceHeight
        visible: width > 0.5
        radius: 0
        transform: Matrix4x4 {
            matrix: Qt.matrix4x4(
                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * pillFlash.height / 2,
                0, 1, 0, 0,
                0, 0, 1, 0,
                0, 0, 0, 1)
        }
    }

    HoverHandler {
        id: hoverHandler
        objectName: "pillHoverHandler"
        enabled: root.hoverable
        // The bar keeps a `barWidgetGutter` (3px) strip above and below every
        // pill: still visually the bar, but outside the pill, so moving into it
        // dropped the hover and retracted the open popup. Extend the hover area
        // to the bar's own edge (3px up, 3px down; half the 6px widget spacing
        // sideways, which makes a sweep between two pills continuous too).
        margin: LazerTheme.barWidgetGutter
    }

    // Left click is the primary activation path for every pill.
    TapHandler {
        objectName: "pillPrimaryTapHandler"
        acceptedButtons: Qt.LeftButton
        gesturePolicy: TapHandler.ReleaseWithinBounds
        onTapped: {
            root.restartFlash()
            root.clicked()
        }
    }

    // Side buttons stay opt-in: pills without listeners simply ignore them.
    TapHandler {
        acceptedButtons: Qt.RightButton | Qt.MiddleButton
        gesturePolicy: TapHandler.ReleaseWithinBounds
        onTapped: (eventPoint, button) => {
            root.restartFlash()
            if (button === Qt.RightButton) root.rightClicked()
            else root.middleClicked()
        }
    }
}
