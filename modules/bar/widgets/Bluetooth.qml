import QtQuick
import ".."
import "../../lazerbar"
import "../../../services" as Services

// Square bluetooth: click toggles adapter power, diamond marks connected devices.
BarPill {
    id: root

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""

    readonly property bool available: Services.BluetoothService.bluetoothAvailable
    readonly property bool adapterEnabled: Services.BluetoothService.enabled
    readonly property var connectedDevices: Services.BluetoothService.connectedDevices
    readonly property int connectedCount: root.connectedDevices ? root.connectedDevices.length : 0
    readonly property bool deviceBatteryAvailable: root.adapterEnabled && Services.BluetoothService.deviceBatteryAvailable
    readonly property real deviceBatteryLevel: Services.BluetoothService.deviceBatteryLevel
    readonly property int deviceBatteryPercent: Math.round(root.deviceBatteryLevel * 100)
    // Fill fraction of the power bar below the icon; full when on, empty when off.
    readonly property real fillFraction: root.adapterEnabled ? 1 : 0
    // Last discrete step that already flashed; -1 until first paint.
    property int _lastFlashStep: -1
    readonly property string firstDeviceName: {
        if (!root.connectedDevices || root.connectedDevices.length === 0) return ""
        var dev = root.connectedDevices[0]
        if (!dev) return ""
        return dev.name || dev.deviceName || dev.address || ""
    }

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    onClicked: {
        if (root.available) Services.BluetoothService.setBluetoothEnabled(!root.adapterEnabled)
    }

    implicitWidth: Math.max(40, LazerTheme.barWidgetHeight, contentRow.implicitWidth + 14)
    implicitHeight: LazerTheme.barWidgetHeight

    Behavior on implicitWidth {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
    }

    // Build hover intent payload for the two-layer popup.
    function buildHoverIntent() {
        var centerX = 0
        try { centerX = root.mapToGlobal(root.width / 2, root.height / 2).x } catch (e) {
            try { centerX = root.mapToItem(null, root.width / 2, 0).x } catch (e2) { centerX = 0 }
        }
        if (!isFinite(centerX)) centerX = 0
        var summaryText = Services.Tr.q("widget.bluetooth.noAdapter")
        if (root.available) {
            if (!root.adapterEnabled) summaryText = Services.Tr.q("common.off")
            else if (root.connectedCount > 0) {
                summaryText = root.firstDeviceName
                if (root.deviceBatteryAvailable) summaryText += " · " + root.deviceBatteryPercent + "%"
                if (root.connectedCount > 1) summaryText += " +" + (root.connectedCount - 1)
            } else summaryText = Services.Tr.q("widget.bluetooth.noDevices")
        }
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            screenName: root.screenName,
            title: Services.Tr.q("widget.bluetooth"),
            iconSource: Qt.resolvedUrl("../icons/bluetooth.svg"),
            tintIcon: true,
            summary: summaryText,
            actionKind: "bluetooth",
            anchorX: centerX,
            payload: {
                bluetoothService: Services.BluetoothService
            }
        }
    }

    onHoveredChanged: {
        if (hovered) popupRequested(buildHoverIntent())
        else popupCloseRequested()
    }

    // Update anchor while the bar layout moves.
    onXChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())
    onWidthChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())

    // Flash the power bar once per on/off switch, mirroring slider ticks.
    onFillFractionChanged: root._noteLiveStep()

    function _noteLiveStep() {
        var step = Math.round(root.fillFraction * 100)
        if (root._lastFlashStep < 0) {
            root._lastFlashStep = step
            return
        }
        if (step === root._lastFlashStep)
            return
        root._lastFlashStep = step
        if (!MotionTokens.reducedMotion) {
            levelFlash.restart()
            // The bar plays the shell's glow pulse for the same discrete step
            // the level bar flashes for, starting under this control.
            const origin = root.barGlowOrigin()
            if (origin)
                Services.RipplePulseService.trigger(root.screenName, origin.x, origin.y)
        }
    }

    // Compact icon paired with dual 14-degree slanted bars: adapter power and
    // live connected-headset battery (reveals only when a device reports charge).
    Row {
        id: contentRow

        anchors.centerIn: parent
        spacing: 5

        BarIcon {
            id: bluetoothIcon

            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(14, LazerTheme.barStrokeGlyphSize - 5)
            height: Math.max(14, LazerTheme.barStrokeGlyphSize - 5)
            source: Qt.resolvedUrl("../icons/bluetooth.svg")
            opacity: !root.available ? 0.3 : (root.adapterEnabled ? 0.92 : 0.42)

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }

        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: root.deviceBatteryAvailable ? 3 : 0

            Behavior on spacing {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
            }

            // Primary slanted bar: adapter power state.
            Rectangle {
                id: bluetoothTrack

                anchors.verticalCenter: parent.verticalCenter
                width: 2.5
                height: 20
                radius: 1.25
                antialiasing: true
                color: LazerTheme.shade(LazerTheme.barIcon, 0.16)
                clip: false
                transform: Matrix4x4 {
                    matrix: Qt.matrix4x4(
                        1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * bluetoothTrack.height / 2,
                        0, 1, 0, 0,
                        0, 0, 1, 0,
                        0, 0, 0, 1)
                }

                Rectangle {
                    id: bluetoothFill
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: root.adapterEnabled ? parent.height : 0
                    radius: 1.25
                    color: LazerTheme.accentColor

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuad }
                    }
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                // Tick wash follows the travelled fill; non-interactive visual layer.
                ClickFlash {
                    id: levelFlash
                    followItem: bluetoothFill
                    radius: 1.25
                    glowSpread: 7
                    surfaceColor: LazerTheme.barSurface
                    color: LazerTheme.barTickWash
                    washPeak: LazerTheme.barTickPeak

                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }
            }

            // Secondary slanted bar: connected headset/peripheral battery level.
            Rectangle {
                id: deviceBatteryTrack

                anchors.verticalCenter: parent.verticalCenter
                width: root.deviceBatteryAvailable ? 2.5 : 0
                height: 20
                radius: 1.25
                antialiasing: true
                opacity: root.deviceBatteryAvailable ? 1 : 0
                visible: width > 0.1 || opacity > 0.01
                color: LazerTheme.shade(LazerTheme.barIcon, 0.16)
                clip: false
                transform: Matrix4x4 {
                    matrix: Qt.matrix4x4(
                        1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * deviceBatteryTrack.height / 2,
                        0, 1, 0, 0,
                        0, 0, 1, 0,
                        0, 0, 0, 1)
                }

                Behavior on width {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
                }
                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

                Rectangle {
                    id: deviceBatteryFill
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: parent.height * root.deviceBatteryLevel
                    radius: 1.25
                    color: root.deviceBatteryLevel <= 0.20 ? LazerTheme.osuPink : LazerTheme.barPowerAccent

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuad }
                    }
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }
            }
        }
    }

    // Connected devices read as a sharp accent diamond, never a rounded badge.
    Rectangle {
        anchors.top: parent.top
        anchors.topMargin: 5
        anchors.right: parent.right
        anchors.rightMargin: 4
        width: 5
        height: 5
        radius: 0
        rotation: 45
        color: LazerTheme.accentColor
        visible: root.adapterEnabled && root.connectedCount > 0

        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }
}
