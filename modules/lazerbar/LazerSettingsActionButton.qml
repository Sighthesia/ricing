import QtQuick
import QtQuick.Effects

// Momentary commands as settings cards: the LazerSettingsRow surface with
// a centered label or glyph, so an action reads as a button while a
// setting reads as a row. Full-width hosts take the 40px button tier;
// smaller hosts set their own height and the radius follows at a quarter
// of it. The flash, press and disabled language is the settings panel's own.
Item {
    id: root

    property string labelText: ""
    // Blocks activation and drives the loading ring by default.
    property bool busy: false
    // Defaults to `busy`; split it out when a state must block the tap
    // without showing the ring (e.g. connecting vs scanning).
    property bool ringActive: root.busy
    property bool danger: false
    // Glyph-only chips leave `labelText` empty and set the icon instead;
    // hosts with both get the glyph at the label's left shoulder.
    property string iconSource: ""
    property int iconSize: 14
    property color iconColor: LazerTheme.textPrimary
    property real iconOpacity: 1
    property int labelPixelSize: 11
    property string accessibleName: ""
    // ClickFlash reach; -1 keeps the shared default.
    property real glowSpread: -1
    // Passive by default: the popup host's hover bridge is also a
    // HoverHandler, and a blocking handler here makes the host read the
    // pointer as gone the moment it enters the button.
    property bool hoverBlocking: false
    signal activated()

    // Row-tier buttons clamp to the settings card radius; chips scale down.
    readonly property real cardRadius: Math.max(4, Math.min(6, root.height * 0.25))
    readonly property bool hovered: hoverHandler.hovered
    readonly property bool pressed: tapHandler.pressed
    readonly property Item labelTextItem: labelItem
    readonly property Item ringItem: ring
    readonly property bool flashActive: flash.flashActive
    readonly property Item flashOverlayItem: flash.flashOverlayItem
    readonly property Animation flashAnimationItem: flash.flashAnimationItem

    implicitWidth: 244
    implicitHeight: 40
    width: implicitWidth
    height: implicitHeight
    opacity: root.enabled ? 1 : LazerTheme.settingsDisabledAlpha
    scale: tapHandler.pressed ? MotionTokens.pressScale : 1
    Behavior on scale {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
    }
    activeFocusOnTab: root.enabled && !root.busy
    Accessible.role: Accessible.Button
    Accessible.name: root.accessibleName !== "" ? root.accessibleName : root.labelText

    onEnabledChanged: {
        if (!root.enabled && activeFocus)
            focus = false
    }

    onBusyChanged: {
        if (root.busy && activeFocus)
            focus = false
    }

    function activate() {
        if (!root.enabled || root.busy)
            return
        root.forceActiveFocus()
        flash.restart()
        root.activated()
    }

    Keys.onSpacePressed: event => { activate(); event.accepted = true }
    Keys.onReturnPressed: event => { activate(); event.accepted = true }

    // Keep the settings card under the label, lifting on hover. While the
    // ring is running the card takes the selected fill instead, so a scan
    // (or any busy action) reads as highlighted, not just re-labelled.
    Rectangle {
        id: card
        anchors.fill: parent
        radius: root.cardRadius
        color: root.ringActive ? LazerTheme.settingsSelected
            : hoverHandler.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Carry the settings row's hover edge so the button and the row above
    // it light up the same way. Keyboard focus rides this same layer: hover
    // keeps the accent edge, a Tab-focused button (no pointer involved)
    // takes the shared focusRing colour instead of being invisible - the
    // same token the password fields and the row default button use.
    Rectangle {
        id: cardHighlight
        z: 2
        anchors.fill: parent
        radius: card.radius
        color: "transparent"
        border.width: (hoverHandler.hovered || root.activeFocus) ? 1.5 : 0
        border.color: root.danger ? LazerTheme.errorColor
            : (root.activeFocus ? LazerTheme.focusRing : LazerTheme.settingsAccent)
        enabled: false
        Behavior on border.width { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Center the icon+label group as one piece; the ring anchors to its
    // left edge so the text never shifts when a scan starts.
    Text {
        id: labelItem
        anchors.verticalCenter: parent.verticalCenter
        x: (root.width - (root.iconSource !== "" && root.labelText !== ""
                    ? root.iconSize + 6 + implicitWidth : implicitWidth)) / 2
            + (root.iconSource !== "" && root.labelText !== "" ? root.iconSize + 6 : 0)
        visible: root.labelText !== ""
        text: root.labelText
        color: root.danger ? LazerTheme.errorColor : LazerTheme.textPrimary
        font.pixelSize: root.labelPixelSize
        font.bold: true
    }

    // Glyph source stays hidden; the effect beside it carries the paint,
    // tinted to the caller's state color.
    Image {
        id: glyphSource
        z: 1
        width: root.iconSize
        height: root.iconSize
        anchors.verticalCenter: parent.verticalCenter
        x: root.labelText !== "" ? labelItem.x - 6 - width : (root.width - width) / 2
        source: root.iconSource
        fillMode: Image.PreserveAspectFit
        visible: false
    }

    // Recolor the glyph to the host's state color.
    MultiEffect {
        z: 1
        anchors.fill: glyphSource
        source: glyphSource
        colorization: 1
        colorizationColor: root.iconColor
        opacity: root.ringActive ? 0 : root.iconOpacity
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Report the running state at the content's shoulder.
    LazerLoadingRing {
        id: ring
        z: 1
        width: 16
        height: 16
        anchors.verticalCenter: parent.verticalCenter
        x: root.iconSource !== ""
            ? glyphSource.x + (glyphSource.width - width) / 2
            : labelItem.x - 6 - width
        active: root.ringActive
        running: active
    }

    // Confirm an accepted press without changing the button's bounds.
    ClickFlash {
        id: flash
        z: 3
        anchors.fill: card
        radius: card.radius
        surfaceColor: LazerTheme.settingsCard
        glowSpread: root.glowSpread >= 0 ? root.glowSpread : LazerTheme.glowReach
    }

    // Own hover and taps locally so a host card never steals them.
    HoverHandler {
        id: hoverHandler
        enabled: root.enabled
        blocking: root.hoverBlocking
    }
    TapHandler {
        id: tapHandler
        enabled: root.enabled && !root.busy
        gesturePolicy: TapHandler.ReleaseWithinBounds
        onTapped: root.activate()
    }
}
