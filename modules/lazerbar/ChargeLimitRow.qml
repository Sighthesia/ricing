import QtQuick
import "../../services" as Services

// Smart charge limiting switch, companion to LidPolicyRow in the sidebar
// power section: same card, radius, hover edge and capsule, two text lines
// because the setting's name and its effect are different facts. Shown only
// where UPower reports charge thresholds; on firmware-managed machines
// (settings bit 4) the firmware picks the ceiling itself.
Rectangle {
    id: root

    objectName: "batteryChargeLimitRow"
    visible: Services.BatteryService.chargeThresholdSupported
    width: parent.width
    height: 48
    radius: 6
    color: chargeLimitHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
    opacity: Services.BatteryService.chargeThresholdSupported ? 1 : MotionTokens.disabledOpacity
    border.width: chargeLimitHover.hovered && Services.BatteryService.chargeThresholdSupported ? 1.5 : 0
    border.color: LazerTheme.settingsAccent

    readonly property string subtitleText: {
        var svc = Services.BatteryService
        if ((svc.chargeThresholdSettingsSupported & 4) !== 0)
            return Services.Tr.q("sidebar.battery.smartChargeFirmware")
        if (svc.chargeEndThreshold > 0)
            return Services.Tr.q("sidebar.battery.chargeLimitValue", { "limit": svc.chargeEndThreshold })
        return Services.Tr.q("sidebar.battery.chargeLimitHint")
    }

    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    Behavior on border.width { NumberAnimation { duration: MotionTokens.fast } }
    Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }
    HoverHandler { id: chargeLimitHover; blocking: false }

    Column {
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, parent.width - 12 - 12 - chargeLimitToggle.width - 12)
        spacing: 1

        Text {
            width: parent.width
            text: Services.Tr.q("sidebar.battery.smartCharge")
            color: LazerTheme.textPrimary
            font.pixelSize: 12
            elide: Text.ElideRight
            maximumLineCount: 1
        }

        Text {
            width: parent.width
            text: root.subtitleText
            color: LazerTheme.textMuted
            font.pixelSize: 10
            elide: Text.ElideRight
            maximumLineCount: 1
        }
    }

    LazerSettingsToggle {
        id: chargeLimitToggle
        objectName: "batteryChargeLimitToggle"
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        checked: Services.BatteryService.chargeThresholdEnabled
        enabled: Services.BatteryService.chargeThresholdSupported
        accessibleName: Services.Tr.q("sidebar.battery.smartCharge")
        onToggled: function(value) { Services.BatteryService.setChargeThresholdEnabled(value) }
    }
}
