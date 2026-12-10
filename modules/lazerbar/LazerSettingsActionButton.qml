import QtQuick

// Momentary commands (rescan, clear, forget-and-retry) as settings cards:
// the LazerSettingsRow surface with a centered button label, so an action
// reads as a button while a setting reads as a row. Height follows
// osu!lazer's button tier (40px); the flash, press and disabled language
// is the settings panel's own.
Item {
    id: root

    property string labelText: ""
    // Blocks activation and drives the loading ring by default.
    property bool busy: false
    // Defaults to `busy`; split it out when a state must block the tap
    // without showing the ring (e.g. connecting vs scanning).
    property bool ringActive: root.busy
    property bool danger: false
    signal activated()

    readonly property real cardRadius: 6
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
    opacity: root.enabled ? 1 : MotionTokens.disabledOpacity
    scale: tapHandler.pressed ? MotionTokens.pressScale : 1
    Behavior on scale {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
    }
    activeFocusOnTab: root.enabled && !root.busy
    Accessible.role: Accessible.Button
    Accessible.name: root.labelText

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

    // Keep the settings card under the label, lifting on hover.
    Rectangle {
        id: card
        anchors.fill: parent
        radius: root.cardRadius
        color: hoverHandler.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Carry the settings row's hover edge so the button and the row above
    // it light up the same way.
    Rectangle {
        id: cardHighlight
        z: 2
        anchors.fill: parent
        radius: card.radius
        color: "transparent"
        border.width: hoverHandler.hovered ? 1.5 : 0
        border.color: root.danger ? LazerTheme.errorColor : LazerTheme.settingsAccent
        enabled: false
        Behavior on border.width { NumberAnimation { duration: MotionTokens.fast } }
        Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Center the label itself; the ring anchors to its left edge so the
    // text never shifts when a scan starts.
    Text {
        id: labelItem
        anchors.centerIn: parent
        text: root.labelText
        color: root.danger ? LazerTheme.errorColor : LazerTheme.textPrimary
        font.pixelSize: 11
        font.bold: true
    }

    // Report the running state at the label's shoulder.
    LazerLoadingRing {
        id: ring
        z: 1
        width: 16
        height: 16
        anchors.verticalCenter: parent.verticalCenter
        x: labelItem.x - 6 - width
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
    }

    // Own hover and taps locally so a host card never steals them.
    HoverHandler {
        id: hoverHandler
        enabled: root.enabled
    }
    TapHandler {
        id: tapHandler
        enabled: root.enabled && !root.busy
        gesturePolicy: TapHandler.ReleaseWithinBounds
        onTapped: root.activate()
    }
}
