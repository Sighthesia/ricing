import QtQuick
import QtQuick.Effects

// Represent one keyboard-accessible settings category in the sidebar rail.
Item {
    id: root

    property string label: ""
    property string badgeText: ""
    property color flashSurface: "transparent"
    property string iconSource: ""
    property bool selected: false
    property bool interactive: true
    property bool expanded: true
    property real expansionProgress: expanded ? 1 : 0
    property real appearOpacity: 1
    property Item sharedSelectionIndicator: null
    property string category: "appearance"
    signal activated
    signal moveRequested(int direction)
    readonly property real badgeProgress: Math.max(0, Math.min(root.expansionProgress, (root.width - 96) / 40))
    readonly property bool flashActive: flash.flashActive
    readonly property Item flashOverlayItem: flash.flashOverlayItem
    readonly property Animation flashAnimationItem: flash.flashAnimationItem

    implicitWidth: 184
    implicitHeight: 46
    enabled: root.interactive
    activeFocusOnTab: root.interactive
    opacity: root.appearOpacity
    Accessible.role: Accessible.ListItem
    Accessible.name: root.badgeText === "" ? root.label : root.label + " " + root.badgeText

    // Paint the category surface without owning the shared indicator. The
    // selected fill uses this same rectangle as hover, so selection and
    // hover can never describe two different shapes (the rail contract).
    Rectangle {
        anchors.fill: parent
        anchors.margins: 2
        radius: 10
        color: root.selected ? LazerTheme.settingsSelected
            : hoverHandler.hovered ? LazerTheme.settingsRowHover
            : root.badgeText !== "" ? LazerTheme.shade(LazerTheme.settingsRowHover, 0) : "transparent"
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Hover feedback on the selected row too: the base surface stays at
    // full selected strength, this accent wash deepens it under the
    // pointer. The neutral hover wash is far too faint over the saturated
    // selected fill on the light scheme (8% alpha), so it cannot do this.
    Rectangle {
        anchors.fill: parent
        anchors.margins: 2
        radius: 10
        color: LazerTheme.settingsAccent
        opacity: root.selected && hoverHandler.hovered ? 0.25 : 0
        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
    }

    // Confirm category activation without changing the navigation item's bounds.
    ClickFlash {
        id: flash
        z: 1
        anchors.fill: parent
        anchors.margins: 2
        radius: 10
        surfaceColor: root.flashSurface
    }

    readonly property Item selectionIndicatorItem: root.sharedSelectionIndicator || selectionIndicator
    readonly property alias labelItem: labelText

    // Show the category icon at osu's left margin, centered when contracted.
    Image {
        id: iconImage
        visible: root.iconSource.length > 0
        x: 15 + 10 * root.expansionProgress
        anchors.verticalCenter: parent.verticalCenter
        width: 20
        height: 20
        source: root.iconSource
        fillMode: Image.PreserveAspectFit
        scale: tapHandler.pressed ? MotionTokens.pressScale : 1
        Behavior on scale { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.fast } }
    }

    // Colorize the monochrome icon with the active or muted text tone.
    MultiEffect {
        anchors.fill: iconImage
        source: iconImage
        visible: iconImage.visible
        colorization: 1
        colorizationColor: root.selected ? LazerTheme.settingsAccent
            : (hoverHandler.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive)

        Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Keep category text visible only while the sidebar is expanded, fading
    // with the collapse transition instead of hard-cutting.
    Text {
        id: labelText
        visible: root.expansionProgress > 0.01 || opacity > 0
        opacity: root.expansionProgress
        x: 60
        anchors.verticalCenter: parent.verticalCenter
        text: root.label
        width: Math.max(0, root.width - x - 12 - (root.badgeText === "" ? 0 : (badge.implicitWidth + 6) * root.badgeProgress))
        elide: Text.ElideRight
        color: root.selected ? LazerTheme.textPrimary : (hoverHandler.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive)
        font.pixelSize: 14
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Right-align optional counts without changing the settings label layout.
    Text {
        id: badge
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        visible: root.badgeText !== "" && opacity > 0
        opacity: root.badgeProgress
        text: root.badgeText
        color: root.selected ? LazerTheme.textPrimary : LazerTheme.textMuted
        font.pixelSize: 11
        font.weight: Font.DemiBold
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Show an accent pill only for the selected category.
    Rectangle {
        id: selectionIndicator
        visible: false
        x: 4 + 5 * root.expansionProgress
        anchors.verticalCenter: parent.verticalCenter
        width: 4
        height: root.selected ? 24 : 0
        radius: 2
        color: LazerTheme.settingsAccent
        opacity: root.selected ? 1 : 0

        Behavior on height {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.settingsSidebarCollapse; easing.type: Easing.OutElastic; easing.amplitude: 1; easing.period: 0.5 }
        }
        Behavior on opacity {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.settingsSidebarFade; easing.type: Easing.OutQuint }
        }
    }

    // Capture pointer hover and activation without a competing visual parent.
    HoverHandler { id: hoverHandler; enabled: root.interactive }
    TapHandler {
        id: tapHandler
        enabled: root.interactive
        onTapped: root.activate()
    }

    function restartFlash() {
        flash.restart()
    }

    function activate() {
        if (!root.interactive)
            return
        root.forceActiveFocus()
        root.restartFlash()
        root.activated()
    }


    Keys.onPressed: event => {
        if (!root.interactive)
            return
        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) {
            root.activate()
            event.accepted = true
        } else if (event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
            root.moveRequested(event.key === Qt.Key_Down ? 1 : -1)
            event.accepted = true
        }
    }
}
