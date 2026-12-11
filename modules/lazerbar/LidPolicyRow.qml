import QtQuick
import "../../services" as Services

// Lid policy switch, shared by the battery hover menu and the sidebar power
// section so both speak the same two lines with the same words. Two lines,
// because the switch's promise and its price are different facts - the
// system stays awake, and only the screen goes dark. Not a
// LazerSettingsRow for that reason, but the same card, radius, hover edge
// and capsule, so it still reads as a setting.
Rectangle {
    id: root

    objectName: "batteryLidRow"
    width: parent.width
    height: 48
    radius: 6
    color: lidRowHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
    opacity: Services.LidService.available ? 1 : MotionTokens.disabledOpacity
    border.width: lidRowHover.hovered && Services.LidService.available ? 1.5 : 0
    border.color: LazerTheme.settingsAccent

    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    Behavior on border.width { NumberAnimation { duration: MotionTokens.fast } }
    Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }
    HoverHandler { id: lidRowHover; blocking: false }

    Column {
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, parent.width - 12 - 12 - lidToggle.width - 12)
        spacing: 1

        Text {
            id: lidRowTitle
            width: parent.width
            text: Services.Tr.q("popup.battery.keepAwake")
            color: LazerTheme.textPrimary
            font.pixelSize: 12
            elide: Text.ElideRight
            maximumLineCount: 1
        }

        Text {
            width: parent.width
            text: Services.Tr.q("popup.battery.lidScreenOff")
            color: LazerTheme.textMuted
            font.pixelSize: 10
            elide: Text.ElideRight
            maximumLineCount: 1
        }
    }

    LazerSettingsToggle {
        id: lidToggle
        objectName: "batteryLidToggle"
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        checked: Services.LidService.enabled
        enabled: Services.LidService.available
        accessibleName: Services.Tr.q("popup.battery.keepAwake")
        onToggled: function(value) { Services.LidService.setEnabled(value) }
    }
}
