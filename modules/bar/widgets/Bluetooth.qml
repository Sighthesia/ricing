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
    readonly property bool deviceBatteryLow: root.deviceBatteryAvailable && root.deviceBatteryLevel <= 0.2
    // Fill of the first bar: the connected link's own strength, mapped from
    // -100..-40 dBm. BlueZ usually has no RSSI for a classic-audio link, and then
    // the bar stays the adapter's power state - full when on, empty when off.
    readonly property real signalFraction: {
        if (!root.adapterEnabled)
            return 0
        const dBm = Services.BluetoothService.connectedRssi
        if (dBm >= 0)
            return 1
        return Math.max(0, Math.min(1, (dBm + 100) / 60))
    }
    // Signal reading in percent, or -1 when BlueZ has no RSSI to report.
    readonly property int signalPercent: {
        const percent = Services.BluetoothService.signalPercentFor(Services.BluetoothService.signalDevice)
        return percent === null ? -1 : percent
    }
    // The first line always says something about the device named below it, so
    // the pair keeps its two-line shape: the charge it reports, else how well the
    // link is carrying, else how many devices are on the link - a classic-audio
    // link reports no RSSI at all, and a bare count still balances the name.
    readonly property string primaryText: root.deviceBatteryAvailable
        ? root.deviceBatteryPercent + "%"
        : (root.signalPercent >= 0 ? root.signalPercent + "%"
            : (root.connectedCount > 0 ? String(root.connectedCount) : ""))
    // The accent is spent only on a reading that measures something (the link's
    // signal); the fallback - the adapter's state, or how many devices are on the
    // link - is a plain statement and reads in the bar's primary text.
    readonly property color primaryInk: root.deviceBatteryAvailable
        ? (root.deviceBatteryLow ? LazerTheme.errorColor : LazerTheme.barPowerAccent)
        : (root.signalPercent >= 0 ? LazerTheme.accentColor : LazerTheme.textPrimary)
    // Last discrete step that already flashed; -1 until first paint.
    property int _lastFlashStep: -1
    readonly property string firstDeviceName: {
        if (!root.connectedDevices || root.connectedDevices.length === 0) return ""
        var dev = root.connectedDevices[0]
        if (!dev) return ""
        return dev.name || dev.deviceName || dev.address || ""
    }
    // The second text line names the device the charge above it belongs to, so
    // two connected peripherals cannot cross their readings.
    readonly property string deviceLabel: {
        var dev = Services.BluetoothService.primaryBatteryDevice
        if (dev)
            return String(dev.name || dev.deviceName || dev.address || "")
        return root.firstDeviceName
    }

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    onClicked: NotificationCenterBridge.requestOpen(root.screenName, root, "bluetooth")
    onMiddleClicked: {
        if (root.available) Services.BluetoothService.setBluetoothEnabled(!root.adapterEnabled)
    }

    // 10, not 14: every content-sized pill in the bar keeps 5px either side of
    // its content, so this widget's glyph sits on the same axis as the battery's.
    implicitWidth: Math.max(40, LazerTheme.barWidgetHeight, contentRow.implicitWidth + 10)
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
                summaryText = root.deviceLabel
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
                screenName: root.screenName,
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

    // Flash the signal bar once per on/off switch, mirroring slider ticks.
    onAdapterEnabledChanged: root._notePowerStep()

    function _notePowerStep() {
        var step = root.adapterEnabled ? 1 : 0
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

    // Compact icon, the link's signal bar, and - only when the device reports
    // charge - its battery bar with the percentage beside it.
    Row {
        id: contentRow

        anchors.centerIn: parent
        spacing: 5

        BarIcon {
            id: bluetoothIcon

            anchors.verticalCenter: parent.verticalCenter
            width: LazerTheme.barGlyphSize
            height: LazerTheme.barGlyphSize
            source: Qt.resolvedUrl("../icons/bluetooth.svg")
            opacity: !root.available ? 0.3 : (root.adapterEnabled ? 0.92 : 0.42)

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }

        // First slanted bar: the link's signal strength.
        Rectangle {
            id: signalTrack

            anchors.verticalCenter: parent.verticalCenter
            width: 2.5
            height: 20
            radius: 1.25
            antialiasing: true
            color: LazerTheme.shade(LazerTheme.barIcon, 0.16)
            clip: false
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * signalTrack.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Rectangle {
                id: signalFill
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: parent.height * root.signalFraction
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
                followItem: signalFill
                radius: 1.25
                glowSpread: 7
                surfaceColor: LazerTheme.barSurface
                color: LazerTheme.barTickWash
                washPeak: LazerTheme.barTickPeak

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        // Connected device's own charge: the slanted bar, then its percentage.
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
                color: root.deviceBatteryLow ? LazerTheme.errorColor : LazerTheme.barPowerAccent

                Behavior on height {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuad }
                }
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        // Two lines to the right of the bars: the charge that device reports,
        // then the link reporting it. The charge line carries the battery bar's
        // own colour; the name stays the bar's subtitle tone.
        Column {
            id: deviceText

            anchors.verticalCenter: parent.verticalCenter
            spacing: 1
            opacity: root.adapterEnabled ? 1 : 0
            visible: opacity > 0.01
                && (root.deviceLabel !== "" || root.deviceBatteryAvailable)

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

            Text {
                id: primaryLine

                text: root.primaryText
                color: root.primaryInk
                font.family: Services.SettingsService.monoFontFamily
                font.pixelSize: Math.round(11 * Services.SettingsService.monoFontScale)
                font.bold: true

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            // A name past the width cap scrolls like the current-window title
            // rather than being cut short; reduced motion falls back to eliding.
            MarqueeLabel {
                text: root.deviceLabel
                // Never narrower than the reading above it.
                maxWidth: Math.max(46, primaryLine.implicitWidth)
                textColor: LazerTheme.barSubtitle
                // Same persistent subtitle outline every other bar sub-line
                // wears; without it this line rendered a step dimmer than the
                // battery and the clock beside it.
                textStyle: Text.Outline
                textStyleColor: LazerTheme.barSubtitleOutline
                fontFamily: Services.SettingsService.monoFontFamily
                pixelSize: Math.round(10 * Services.SettingsService.monoFontScale)
            }
        }
    }

    // Connected devices read as a sharp accent square, never a rounded badge.
    Rectangle {
        anchors.top: parent.top
        anchors.topMargin: 5
        anchors.right: parent.right
        anchors.rightMargin: 4
        width: 5
        height: 5
        radius: 0
        color: LazerTheme.accentColor
        visible: root.adapterEnabled && root.connectedCount > 0

        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }
}
