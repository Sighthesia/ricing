import QtQuick
import "../../services" as Services

// Right system sidebar Bluetooth page: adapter power/discoverable/scan controls,
// paired and nearby device lists with connect, disconnect, pair, and remove actions.
Item {
    id: root

    property var bluetoothService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false

    property string activeTab: "paired"

    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale
    readonly property bool available: root.bluetoothService ? root.bluetoothService.bluetoothAvailable === true : false
    readonly property bool enabled: root.bluetoothService ? root.bluetoothService.enabled === true : false
    readonly property bool blocked: root.bluetoothService ? root.bluetoothService.blocked === true : false
    readonly property bool discoverable: root.bluetoothService ? root.bluetoothService.discoverable === true : false
    readonly property bool scanning: root.bluetoothService ? root.bluetoothService.scanningActive === true : false

    readonly property var allDevices: {
        if (!root.bluetoothService || !root.bluetoothService.devices)
            return []
        var raw = root.bluetoothService.devices.values ? root.bluetoothService.devices.values : root.bluetoothService.devices
        if (!raw || raw.length === undefined)
            return []
        var list = []
        for (var i = 0; i < raw.length; i++) {
            if (raw[i])
                list.push(raw[i])
        }
        if (typeof root.bluetoothService.sortDevices === "function")
            return root.bluetoothService.sortDevices(list)
        return list
    }

    readonly property var pairedDevices: {
        var out = []
        for (var i = 0; i < root.allDevices.length; i++) {
            var d = root.allDevices[i]
            if (d && (d.connected || d.paired || d.trusted))
                out.push(d)
        }
        return out
    }

    readonly property var nearbyDevices: {
        var out = []
        for (var i = 0; i < root.allDevices.length; i++) {
            var d = root.allDevices[i]
            if (d && !d.connected && !d.paired && !d.trusted)
                out.push(d)
        }
        return out
    }

    readonly property int connectedCount: {
        var list = root.bluetoothService && root.bluetoothService.connectedDevices ? root.bluetoothService.connectedDevices : []
        return list.length || 0
    }

    readonly property int activeTabIndex: activeTab === "nearby" ? 1 : 0
    readonly property var tabModel: [
        { key: "paired", label: Services.Tr.q("sidebar.bluetooth.pairedDevices"), count: root.enabled ? root.pairedDevices.length : 0 },
        { key: "nearby", label: Services.Tr.q("sidebar.bluetooth.nearbyDevices"), count: root.enabled ? root.nearbyDevices.length : 0 }
    ]

    function beginSession() {}
    function endSession() {}
    function focusPrimary() {
        if (root.interactive && root.contentReady)
            scrollView.forceActiveFocus()
    }

    function deviceName(device) {
        if (!device)
            return Services.Tr.q("popup.bluetooth.unknownDevice")
        var name = String(device.name || device.deviceName || device.address || "").trim()
        return name !== "" ? name : Services.Tr.q("popup.bluetooth.unknownDevice")
    }

    function deviceStateLabel(device) {
        if (!device)
            return ""
        if (root.bluetoothService && typeof root.bluetoothService.isDeviceBusy === "function"
                && root.bluetoothService.isDeviceBusy(device))
            return Services.Tr.q("common.connecting")
        var parts = []
        if (device.connected) {
            var batt = root.bluetoothService && typeof root.bluetoothService.deviceBatteryPercent === "function"
                ? root.bluetoothService.deviceBatteryPercent(device) : -1
            if (batt >= 0)
                parts.push(batt + "%")
            var sig = root.bluetoothService && typeof root.bluetoothService.signalPercentFor === "function"
                ? root.bluetoothService.signalPercentFor(device) : null
            if (sig !== null && sig !== undefined)
                parts.push(sig + "%")
            if (parts.length === 0)
                parts.push(Services.Tr.q("common.connected"))
            return parts.join(" · ")
        }
        if (device.paired || device.trusted)
            return Services.Tr.q("popup.bluetooth.paired")
        var nearbySig = root.bluetoothService && typeof root.bluetoothService.signalPercentFor === "function"
            ? root.bluetoothService.signalPercentFor(device) : null
        return nearbySig !== null && nearbySig !== undefined
            ? nearbySig + "%" : Services.Tr.q("cc.bluetooth.pair")
    }

    function handleDeviceTap(device) {
        if (!device || !root.bluetoothService)
            return
        if (typeof root.bluetoothService.isDeviceBusy === "function" && root.bluetoothService.isDeviceBusy(device))
            return
        if (device.connected)
            root.bluetoothService.disconnectDevice(device)
        else if (device.paired || device.trusted)
            root.bluetoothService.connectDeviceWithTrust(device)
        else
            root.bluetoothService.pairDevice(device)
    }

    // Full-height panel backing matching the settings surface.
    Rectangle {
        anchors.fill: parent
        color: LazerTheme.settingsPanel
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Square-edged title band with live connection count.
    Rectangle {
        id: titleBand
        z: 2
        width: root.width
        height: 52
        color: LazerTheme.settingsRail
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Text {
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.right: statusReadout.left
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: Services.Tr.q("widget.bluetooth")
            color: LazerTheme.textPrimary
            font.pixelSize: 16
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        Text {
            id: statusReadout
            anchors.right: parent.right
            anchors.rightMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            text: !root.available ? Services.Tr.q("cc.bluetooth.noAdapter")
                : (!root.enabled ? Services.Tr.q("common.off")
                    : (root.connectedCount > 0
                        ? Services.Tr.n("cc.bluetooth.connectedCount", root.connectedCount)
                        : Services.Tr.q("common.on")))
            color: root.connectedCount > 0 ? LazerTheme.accentColor : LazerTheme.textMuted
            font.pixelSize: 12
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }
    }

    // Segmented Paired / Nearby tab strip.
    Rectangle {
        id: tabBand
        z: 2
        anchors.top: titleBand.bottom
        width: root.width
        height: 34
        color: LazerTheme.settingsRail
        readonly property real tabWidth: width / 2
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: LazerTheme.divider
            opacity: 0.7
        }

        Repeater {
            model: root.tabModel

            delegate: Item {
                id: btTab
                required property int index
                required property var modelData
                readonly property bool selected: root.activeTab === btTab.modelData.key
                x: btTab.index * tabBand.tabWidth
                width: tabBand.tabWidth
                height: tabBand.height

                Rectangle {
                    anchors.fill: parent
                    radius: 0
                    color: tabHover.hovered && !btTab.selected
                        ? LazerTheme.settingsRowHover
                        : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                Row {
                    anchors.centerIn: parent
                    spacing: 4

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: btTab.modelData.label
                        color: btTab.selected || tabHover.hovered
                            ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                        font.pixelSize: 11
                        font.bold: btTab.selected
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        visible: btTab.modelData.count > 0
                        text: String(btTab.modelData.count)
                        color: btTab.selected ? LazerTheme.accentColor : LazerTheme.textMuted
                        font.family: root.monoFamily
                        font.pixelSize: Math.round(10 * root.monoScale)
                        font.bold: btTab.selected
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }
                }

                ClickFlash {
                    id: tabFlash
                    anchors.fill: parent
                    radius: 0
                    surfaceColor: LazerTheme.settingsRail
                }

                HoverHandler { id: tabHover; enabled: root.interactive }
                TapHandler {
                    enabled: root.interactive
                    onTapped: {
                        tabFlash.restart()
                        root.activeTab = btTab.modelData.key
                        scrollView.contentY = 0
                    }
                }
            }
        }

        Rectangle {
            y: tabBand.height - height
            x: root.activeTabIndex * tabBand.tabWidth + 12
            width: Math.max(16, tabBand.tabWidth - 24)
            height: LazerTheme.barIndicatorHeight
            radius: LazerTheme.barIndicatorRadius
            color: LazerTheme.accentColor
            Behavior on x {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
            }
        }
    }

    // Main scrollable section surface.
    Rectangle {
        id: section
        anchors.top: tabBand.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        color: LazerTheme.settingsSection
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Flickable {
            id: scrollView
            anchors.fill: parent
            anchors.margins: 12
            contentWidth: width
            contentHeight: activeColumn.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: root.interactive && contentHeight > height

            Column {
                id: activeColumn
                width: scrollView.width
                spacing: 8

                // Adapter power and discoverable toggles.
                LazerSettingsRow {
                    width: parent.width
                    enabled: root.available && !root.blocked
                    labelText: Services.Tr.q("widget.bluetooth")
                    currentValue: root.enabled

                    LazerSettingsToggle {
                        checked: root.enabled
                        enabled: root.available && !root.blocked
                        onToggled: function(next) {
                            if (root.bluetoothService)
                                root.bluetoothService.setBluetoothEnabled(next)
                        }
                    }
                }

                LazerSettingsRow {
                    width: parent.width
                    visible: root.available && root.enabled
                    height: visible ? implicitHeight : 0
                    labelText: Services.Tr.q("sidebar.bluetooth.discoverable")
                    currentValue: root.discoverable

                    LazerSettingsToggle {
                        checked: root.discoverable
                        onToggled: function(next) {
                            if (root.bluetoothService)
                                root.bluetoothService.setDiscoverable(next)
                        }
                    }
                }

                Text {
                    width: parent.width
                    height: visible ? 32 : 0
                    visible: !root.available || root.blocked || !root.enabled
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: !root.available ? Services.Tr.q("cc.bluetooth.noAdapterLong")
                        : (root.blocked ? Services.Tr.q("cc.bluetooth.blocked") : Services.Tr.q("cc.bluetooth.off"))
                    color: LazerTheme.textMuted
                    font.pixelSize: 12
                }

                // Paired devices list with remove action.
                Column {
                    width: parent.width
                    spacing: 6
                    visible: root.available && root.enabled && root.activeTab === "paired"

                    Text {
                        width: parent.width
                        height: visible ? 32 : 0
                        visible: root.pairedDevices.length === 0
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: Services.Tr.q("popup.bluetooth.noDevices")
                        color: LazerTheme.textMuted
                        font.pixelSize: 12
                    }

                    Repeater {
                        model: root.enabled ? root.pairedDevices : []

                        delegate: Item {
                            id: pairedWrap
                            required property var modelData
                            width: activeColumn.width
                            height: 40

                            LazerSelectableRow {
                                width: parent.width - 40
                                height: parent.height
                                selected: !!(pairedWrap.modelData && pairedWrap.modelData.connected)
                                labelText: root.deviceName(pairedWrap.modelData)
                                stateText: root.deviceStateLabel(pairedWrap.modelData)
                                stateFontFamily: root.monoFamily
                                stateColor: pairedWrap.modelData && pairedWrap.modelData.connected
                                    ? LazerTheme.settingsAccent : LazerTheme.textMuted
                                onActivated: root.handleDeviceTap(pairedWrap.modelData)
                            }

                            LazerSettingsActionButton {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 34
                                height: 34
                                danger: true
                                iconSource: Qt.resolvedUrl("icons/close.svg")
                                iconSize: 14
                                accessibleName: Services.Tr.q("sidebar.bluetooth.remove")
                                onActivated: {
                                    if (root.bluetoothService && pairedWrap.modelData)
                                        root.bluetoothService.forgetDevice(pairedWrap.modelData)
                                }
                            }
                        }
                    }
                }

                // Nearby unpaired devices and scan trigger.
                Column {
                    width: parent.width
                    spacing: 6
                    visible: root.available && root.enabled && root.activeTab === "nearby"

                    Text {
                        width: parent.width
                        height: visible ? 32 : 0
                        visible: root.nearbyDevices.length === 0
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: root.scanning ? Services.Tr.q("common.scanning") : Services.Tr.q("popup.bluetooth.noDevices")
                        color: LazerTheme.textMuted
                        font.pixelSize: 12
                    }

                    Repeater {
                        model: root.enabled ? root.nearbyDevices : []

                        delegate: LazerSelectableRow {
                            id: nearbyRow
                            required property var modelData
                            width: activeColumn.width
                            height: 40
                            selected: false
                            labelText: root.deviceName(nearbyRow.modelData)
                            stateText: root.deviceStateLabel(nearbyRow.modelData)
                            stateFontFamily: root.monoFamily
                            stateColor: LazerTheme.textMuted
                            onActivated: root.handleDeviceTap(nearbyRow.modelData)
                        }
                    }
                }

                LazerSettingsActionButton {
                    width: parent.width
                    visible: root.available && root.enabled
                    labelText: root.scanning ? Services.Tr.q("common.scanning") : Services.Tr.q("cc.bluetooth.scanForDevices")
                    busy: root.scanning
                    onActivated: {
                        if (root.bluetoothService && typeof root.bluetoothService.startScan === "function")
                            root.bluetoothService.startScan()
                    }
                }
            }
        }
    }
}
