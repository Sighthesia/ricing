import QtQuick

// Expose a keyboard and pointer friendly 44x20 settings capsule.
Item {
    id: root

    property bool checked: false
    property bool enabled: true
    property bool rowEnabled: true
    property real availableWidth: Infinity
    property real requestedWidth: implicitWidth
    property string accessibleName: ""
    property bool fillWidth: false
    readonly property string rowPresentation: "inline"
    signal toggled(bool checked)

    readonly property bool pressed: tapHandler.pressed
    // Pointer-acquired focus must not paint the keyboard ring; Tab focus does.
    property bool pointerFocus: false
    readonly property bool focusVisible: activeFocus && !pointerFocus
    readonly property bool hovered: hoverHandler.hovered
    readonly property bool effectiveEnabled: enabled && rowEnabled
    readonly property real effectiveAvailableWidth: isFinite(Number(availableWidth)) ? Math.max(0, Number(availableWidth)) : Infinity
    readonly property Item nubItem: capsule
    readonly property bool nubMorphEnabled: false
    readonly property bool flashActive: flash.flashActive
    readonly property Item flashOverlayItem: flash.flashOverlayItem
    readonly property Animation flashAnimationItem: flash.flashAnimationItem

    implicitWidth: 44
    implicitHeight: 20
    width: Math.min(Math.max(0, isFinite(Number(requestedWidth)) ? Number(requestedWidth) : implicitWidth), effectiveAvailableWidth)
    height: implicitHeight
    Behavior on width { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint } }
    opacity: effectiveEnabled ? 1 : MotionTokens.disabledOpacity
    activeFocusOnTab: effectiveEnabled
    Accessible.role: Accessible.CheckBox
    Accessible.name: accessibleName

    onEffectiveEnabledChanged: {
        if (!effectiveEnabled && activeFocus)
            focus = false
    }

    // Clearing focus also clears the pointer origin, so the next Tab entrance
    // gets the keyboard ring again.
    onActiveFocusChanged: {
        if (!activeFocus)
            pointerFocus = false
    }

    function activate() {
        if (!root.effectiveEnabled)
            return
        root.forceActiveFocus()
        root.toggled(!root.checked)
        root.restartFlash()
    }

    function restartFlash() {
        if (root.effectiveEnabled)
            flash.restart()
    }

    Keys.onSpacePressed: event => { root.pointerFocus = false; activate(); event.accepted = true }
    Keys.onReturnPressed: event => { root.pointerFocus = false; activate(); event.accepted = true }

    // Paint the full capsule as the state indicator.
    Rectangle {
        id: capsule
        anchors.fill: parent
        radius: 10
        color: root.checked ? LazerTheme.settingsAccent : LazerTheme.settingsToggleOff
        border.width: 1.5
        // Off is a filled capsule of its own, so the edge is the hover signal;
        // hover and checked share the accent, as lazer's SwitchButton does.
        // Alpha-zero accent rather than "transparent" keeps the color animation
        // from sweeping through transparent black.
        border.color: root.checked || root.hovered
                      ? LazerTheme.settingsAccent
                      : LazerTheme.shade(LazerTheme.settingsAccent, 0)
        scale: root.pressed ? MotionTokens.pressScale : 1

        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }
        Behavior on scale { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint } }
    }

    // Confirm an accepted toggle without changing the capsule's input boundary.
    ClickFlash {
        id: flash
        z: 1
        anchors.fill: capsule
        radius: capsule.radius
    }

    // Keyboard focus ring, kept outside the capsule so its hit box and metrics
    // never change.
    Rectangle {
        z: 2
        anchors.fill: parent
        anchors.margins: -3
        radius: capsule.radius + 3
        color: "transparent"
        border.width: 1.5
        border.color: LazerTheme.focusRing
        visible: root.effectiveEnabled && root.focusVisible
        opacity: visible ? 1 : 0
        enabled: false
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
    }

    // Keep hover state local to the capsule so the parent row can observe it
    // without changing the toggle's input boundary.
    HoverHandler {
        id: hoverHandler
        enabled: root.effectiveEnabled
    }
    TapHandler {
        id: tapHandler
        enabled: root.effectiveEnabled
        onTapped: {
            root.pointerFocus = true
            root.activate()
        }
    }
}
