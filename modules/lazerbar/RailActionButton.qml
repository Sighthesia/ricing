import QtQuick
import QtQuick.Effects

// The one rail action button: a full-width 40px slot carrying a compact hover
// surface, a click-flash overlay and a centered 20px icon. Used by the settings
// rail's back and collapse actions and by the launcher rail's collapse action.
//
// WHY THIS EXISTS: the launcher rail grew its own copy of this button and the
// two drifted apart in every dimension at once - 26px against 40px, inset 10px
// against full width, radius 4 against 12, a 16px icon against 20px. Two hand
// copies of one control is the defect; sharing the component is the fix, so the
// next adjustment lands on both rails or on neither.
//
// The activation area stays full width while the visual surface is inset, which
// is the settings panel's contract: pointer target and painted highlight are
// deliberately not the same rectangle.
Item {
    id: root

    // --- Host contract ----------------------------------------------------

    property string iconSource: ""
    property string accessibleName: ""
    property string labelText: ""
    property bool active: false
    // Opt-in running state (a scan in flight): selected surface plus the
    // glyph swapped for the spinning loading ring, the same language as
    // LazerSettingsActionButton's busy ring. Kept separate from `active`,
    // which is a persistent state (DND on) and must never spin.
    property bool busy: false
    property color flashSurface: "transparent"
    // Rail expansion clock (0 contracted .. 1 expanded), supplied by hosts
    // that know it. The label (and the icon's travel) must ride THIS clock,
    // the same one nav item labels fade on: deriving progress from width
    // alone hit zero at 130px, so during contraction these buttons paled
    // out well ahead of every menu item beside them. -1 keeps the legacy
    // width-derived clock for hosts that don't supply it.
    property real expansionProgress: -1
    readonly property real labelProgress: labelText === "" ? 0
        : root.expansionProgress >= 0 ? Math.max(0, Math.min(1, root.expansionProgress))
        : Math.max(0, Math.min(1, (width - 130) / 30))
    // False disables pointer, keyboard and the click flash together.
    property bool interactive: true
    // Corner radius of the painted surface and of the flash that fills it.
    property int surfaceRadius: 12
    // Side inset of the painted surface. The slot itself stays full width, so
    // the pointer target is unchanged; only the painted highlight moves in.
    // The default lines the surface up with the rail's own nav column, which
    // sits at x=10 with a further 2px inside each entry - without it the
    // collapse and close highlights ran to both edges of the rail while every
    // category highlight floated 12px in, reading as two different alignments.
    property int surfaceInset: 12

    signal activated

    // --- Visual subtree, exposed for probes and tests ---------------------

    readonly property alias surfaceItem: actionSurface
    readonly property alias iconItem: actionIcon
    readonly property bool flashActive: flash.flashActive
    readonly property Item flashOverlayItem: flash.flashOverlayItem
    readonly property Animation flashAnimationItem: flash.flashAnimationItem

    enabled: root.interactive
    activeFocusOnTab: root.interactive
    Accessible.role: Accessible.Button
    Accessible.name: root.accessibleName || root.labelText

    scale: actionPress.pressed ? MotionTokens.pressScale : 1
    Behavior on scale { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.fast } }

    // Hover and flash both live on ONE surface rectangle, so the highlight and
    // the click confirmation can never describe two different shapes.
    Rectangle {
        id: actionSurface
        anchors.fill: parent
        anchors.leftMargin: root.surfaceInset
        anchors.rightMargin: root.surfaceInset
        radius: root.surfaceRadius
        color: (root.active || root.busy) ? LazerTheme.settingsSelected
            : actionHover.hovered ? LazerTheme.settingsRowHover
            : root.flashSurface.a > 0 ? LazerTheme.shade(LazerTheme.settingsRowHover, 0) : "transparent"
        border.width: 0
        border.color: "transparent"
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Keep hover feedback legible over the persistent active tint.
    Rectangle {
        anchors.fill: actionSurface
        radius: actionSurface.radius
        color: LazerTheme.settingsRowHover
        visible: opacity > 0
        opacity: (root.active || root.busy) && actionHover.hovered ? 0.3 : 0
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
    }

    // Confirm the action without changing its input boundary.
    ClickFlash {
        id: flash
        z: 1
        anchors.fill: actionSurface
        radius: actionSurface.radius
        surfaceColor: root.flashSurface
    }

    // Keep icon-only actions centered; make room for the label as the rail opens.
    // The expanded landing spot is in rail-root coordinates: every host mounts
    // this button full width (x=0) while the nav column sits at x=10, and a
    // nav item's icon lands at 10 + 15 + 10 = 35 expanded - so 35 here, not
    // the nav item's own relative 25, or labelled actions (Scan, Clear, DND)
    // sit 10px left of every menu icon.
    Image {
        id: actionIcon
        anchors.centerIn: actionSurface
        anchors.horizontalCenterOffset: (35 - (root.width - width) / 2) * root.labelProgress
        width: 20
        height: 20
        source: root.iconSource
        fillMode: Image.PreserveAspectFit
        // The source must fade too: the MultiEffect below only paints OVER
        // this image, so hiding the effect alone left the raw glyph visible
        // under the spinning ring - two icons in one slot while scanning.
        opacity: root.busy ? 0 : 1
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
    }
    // Tint the glyph against the rail, retaining accent for the active state.
    // While busy the glyph fades out and the ring below takes its exact slot.
    MultiEffect {
        anchors.fill: actionIcon
        source: actionIcon
        visible: actionIcon.visible
        opacity: root.busy ? 0 : 1
        colorization: 1
        colorizationColor: root.active ? LazerTheme.settingsAccent
            : actionHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
    }

    // The running state's mark: the shared loading ring in the glyph's slot,
    // on the same centre-and-offset geometry so the label never shifts.
    LazerLoadingRing {
        anchors.centerIn: actionSurface
        anchors.horizontalCenterOffset: (35 - (root.width - width) / 2) * root.labelProgress
        width: 20
        height: 20
        active: root.busy
        running: root.busy
    }

    // Optional action copy fades on the same geometry clock as the icon.
    // x=70 is the nav label's rail-root landing spot (column 10 + item-relative 60).
    Text {
        x: 70
        width: Math.max(0, root.width - x - root.surfaceInset)
        anchors.verticalCenter: parent.verticalCenter
        visible: opacity > 0
        opacity: root.labelProgress
        text: root.labelText
        elide: Text.ElideRight
        color: actionHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
        font.pixelSize: 14
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Keep the input target wider than the painted highlight.
    HoverHandler { id: actionHover; enabled: root.interactive }
    TapHandler {
        id: actionPress
        enabled: root.interactive
        onTapped: root.activate()
    }
    Keys.onPressed: event => {
        if (!root.interactive)
            return
        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) {
            root.activate()
            event.accepted = true
        }
    }

    // No flash when it cannot be seen: reduced motion parks the overlay at zero
    // rather than leaving it wherever the last click reached.
    function restartFlash() {
        if (root.interactive)
            flash.restart()
    }

    function activate() {
        if (!root.interactive)
            return
        root.forceActiveFocus()
        root.restartFlash()
        root.activated()
    }
}
