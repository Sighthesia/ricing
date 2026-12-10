import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services

// Right system sidebar Bluetooth page: chromeless view under pinned panel header,
// with adapter drawers, Paired / Nearby sliding tabs, and stagger-wave entrance.
Item {
    id: root

    property var bluetoothService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false
    property real waveProgress: 1
    property int waveDirection: 1

    property string activeTab: "paired"
    property string _outgoingTab: ""
    property bool _tabSwapActive: false
    property real tabSlideProgress: 1
    property int tabSlideSign: 1
    readonly property real tabSlideDistance: Math.max(tabViewport.width, 320)

    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale
    readonly property bool available: root.bluetoothService ? root.bluetoothService.bluetoothAvailable === true : false
    readonly property bool enabled: root.bluetoothService ? root.bluetoothService.enabled === true : false
    readonly property bool blocked: root.bluetoothService ? root.bluetoothService.blocked === true : false
    readonly property bool discoverable: root.bluetoothService ? root.bluetoothService.discoverable === true : false
    readonly property bool scanning: root.bluetoothService ? root.bluetoothService.scanningActive === true : false
    readonly property bool adapterReady: root.available && !root.blocked && root.enabled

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

    readonly property int activeTabIndex: tabIndexOf(activeTab)
    readonly property var tabModel: [
        { key: "paired", label: Services.Tr.q("sidebar.bluetooth.pairedDevices"), count: root.adapterReady ? root.pairedDevices.length : 0 },
        { key: "nearby", label: Services.Tr.q("sidebar.bluetooth.nearbyDevices"), count: root.adapterReady ? root.nearbyDevices.length : 0 }
    ]

    function tabIndexOf(key) {
        return key === "nearby" ? 1 : 0
    }

    function tabVisible(key) {
        return root.activeTab === key || root._outgoingTab === key
    }

    function tabX(key) {
        if (!root._tabSwapActive)
            return 0
        if (root.activeTab === key)
            return root.tabSlideSign * root.tabSlideDistance * (1 - root.tabSlideProgress)
        if (root._outgoingTab === key)
            return -root.tabSlideSign * root.tabSlideDistance * root.tabSlideProgress
        return 0
    }

    function tabOpacity(key) {
        if (!root._tabSwapActive)
            return root.activeTab === key ? 1 : 0
        if (root.activeTab === key)
            return root.tabSlideProgress
        if (root._outgoingTab === key)
            return 1 - root.tabSlideProgress
        return 0
    }

    function switchTab(nextKey) {
        if (nextKey === root.activeTab && root._outgoingTab === "")
            return
        if (root.tabSlideProgress < 1) {
            tabSlideMotion.stop()
            root.tabSlideProgress = 1
        }
        root.tabSlideSign = root.tabIndexOf(nextKey) >= root.tabIndexOf(root.activeTab) ? 1 : -1
        if (MotionTokens.reducedMotion) {
            root._tabSwapActive = false
            root._outgoingTab = ""
            root.activeTab = nextKey
            root.tabSlideProgress = 1
            return
        }
        root._tabSwapActive = true
        root.tabSlideProgress = 0
        root._outgoingTab = root.activeTab
        root.activeTab = nextKey
        tabSlideMotion.restart()
    }

    function beginSession() {
        tabSlideMotion.stop()
        root._outgoingTab = ""
        root._tabSwapActive = false
        root.tabSlideProgress = 1
    }

    function endSession() {
        tabSlideMotion.stop()
        root._outgoingTab = ""
        root._tabSwapActive = false
        root.tabSlideProgress = 1
    }

    function focusPrimary() {
        if (!root.interactive || !root.contentReady)
            return
        if (root.activeTab === "nearby")
            nearbyScroll.forceActiveFocus()
        else
            pairedScroll.forceActiveFocus()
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

    // Single clock driving horizontal Paired <-> Nearby transitions.
    NumberAnimation {
        id: tabSlideMotion
        target: root
        property: "tabSlideProgress"
        from: 0
        to: 1
        duration: MotionTokens.reducedMotion ? 0 : MotionTokens.slow
        easing.type: Easing.OutCubic
        onFinished: {
            if (root.tabSlideProgress >= 1) {
                root._outgoingTab = ""
                root._tabSwapActive = false
            }
        }
    }

    // Segmented Paired / Nearby tab strip over the pinned rail backing.
    Item {
        id: tabBand
        z: 2
        width: root.width
        height: 34
        opacity: Logic.staggerEase(root.waveProgress, 0)
        transform: Translate {
            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 0, 14)
        }
        readonly property real tabWidth: width / 2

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
                        root.switchTab(btTab.modelData.key)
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

    // Main section host over the pinned section backing.
    Item {
        id: section
        anchors.top: tabBand.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right

        // Pinned adapter power row with smooth discoverable and status drawers.
        Column {
            id: adapterHeader
            anchors.top: parent.top
            anchors.topMargin: 12
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 12
            anchors.rightMargin: 12
            spacing: 0

            Item {
                width: parent.width
                height: btPowerRow.height
                opacity: Logic.staggerEase(root.waveProgress, 1)
                transform: Translate {
                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
                }

                LazerSettingsRow {
                    id: btPowerRow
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
            }

            // Smoothly unfolding discoverable toggle when Bluetooth is powered on.
            Item {
                id: discoverableDrawer
                width: parent.width
                readonly property bool open: root.adapterReady
                readonly property real targetHeight: open ? discoverableRow.implicitHeight + 6 : 0
                height: targetHeight
                visible: open || height > 0.5
                clip: true

                Behavior on height {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                }

                LazerSettingsRow {
                    id: discoverableRow
                    y: 6
                    width: parent.width
                    labelText: Services.Tr.q("sidebar.bluetooth.discoverable")
                    currentValue: root.discoverable
                    opacity: (discoverableDrawer.targetHeight > 0
                        ? Math.min(1, discoverableDrawer.height / Math.min(discoverableDrawer.targetHeight, 44))
                        : Math.min(1, discoverableDrawer.height / 44)) * Logic.staggerEase(root.waveProgress, 2)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                    }

                    LazerSettingsToggle {
                        checked: root.discoverable
                        onToggled: function(next) {
                            if (root.bluetoothService)
                                root.bluetoothService.setDiscoverable(next)
                        }
                    }
                }
            }

            // Smoothly unfolding status notice when adapter is off, blocked, or missing.
            Item {
                id: statusNoticeDrawer
                width: parent.width
                readonly property bool open: !root.adapterReady
                height: open ? 38 : 0
                visible: open || height > 0.5
                clip: true

                Behavior on height {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                }

                Text {
                    y: 6
                    width: parent.width
                    height: 32
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: !root.available ? Services.Tr.q("cc.bluetooth.noAdapterLong")
                        : (root.blocked ? Services.Tr.q("cc.bluetooth.blocked") : Services.Tr.q("cc.bluetooth.off"))
                    color: LazerTheme.textMuted
                    font.pixelSize: 12
                    opacity: Math.min(1, statusNoticeDrawer.height / 28)
                }
            }
        }

        // Clipped horizontal slide host for Paired and Nearby device tabs.
        Item {
            id: tabViewport
            anchors.top: adapterHeader.bottom
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            clip: true

            // Paired devices tab with smooth power-toggle list drawer.
            Flickable {
                id: pairedScroll
                x: root.tabX("paired")
                y: 0
                width: tabViewport.width
                height: tabViewport.height
                visible: root.tabVisible("paired")
                opacity: root.tabOpacity("paired")
                enabled: root.interactive && root.activeTab === "paired" && root.adapterReady
                contentWidth: width
                contentHeight: pairedDrawer.height + 16
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: enabled && contentHeight > height

                Item {
                    id: pairedDrawer
                    x: 12
                    y: 0
                    width: pairedScroll.width - 24
                    readonly property real targetHeight: root.adapterReady ? pairedColumn.implicitHeight + 8 : 0
                    height: targetHeight
                    visible: root.adapterReady || height > 0.5
                    clip: true

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                    }

                    Column {
                        id: pairedColumn
                        y: 8
                        width: parent.width
                        spacing: 6
                        opacity: pairedDrawer.targetHeight > 0
                            ? Math.min(1, pairedDrawer.height / Math.min(pairedDrawer.targetHeight, 48))
                            : Math.min(1, pairedDrawer.height / 48)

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
                            model: root.adapterReady ? root.pairedDevices : []

                            delegate: Item {
                                id: pairedWrap
                                required property var modelData
                                required property int index
                                width: pairedColumn.width
                                height: 40
                                opacity: Logic.staggerEase(root.waveProgress, 3 + pairedWrap.index)
                                transform: Translate {
                                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3 + pairedWrap.index, 20)
                                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3 + pairedWrap.index, 28)
                                }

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

                        LazerSettingsActionButton {
                            id: pairedScanBtn
                            width: parent.width
                            readonly property int waveSlot: 3 + Math.min(3, root.pairedDevices.length)
                            opacity: Logic.staggerEase(root.waveProgress, pairedScanBtn.waveSlot)
                            transform: Translate {
                                x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, pairedScanBtn.waveSlot, 20)
                                y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, pairedScanBtn.waveSlot, 28)
                            }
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

            // Nearby unpaired devices tab with smooth power-toggle list drawer.
            Flickable {
                id: nearbyScroll
                x: root.tabX("nearby")
                y: 0
                width: tabViewport.width
                height: tabViewport.height
                visible: root.tabVisible("nearby")
                opacity: root.tabOpacity("nearby")
                enabled: root.interactive && root.activeTab === "nearby" && root.adapterReady
                contentWidth: width
                contentHeight: nearbyDrawer.height + 16
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: enabled && contentHeight > height

                Item {
                    id: nearbyDrawer
                    x: 12
                    y: 0
                    width: nearbyScroll.width - 24
                    readonly property real targetHeight: root.adapterReady ? nearbyColumn.implicitHeight + 8 : 0
                    height: targetHeight
                    visible: root.adapterReady || height > 0.5
                    clip: true

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                    }

                    Column {
                        id: nearbyColumn
                        y: 8
                        width: parent.width
                        spacing: 6
                        opacity: nearbyDrawer.targetHeight > 0
                            ? Math.min(1, nearbyDrawer.height / Math.min(nearbyDrawer.targetHeight, 48))
                            : Math.min(1, nearbyDrawer.height / 48)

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
                            model: root.adapterReady ? root.nearbyDevices : []

                            delegate: Item {
                                id: nearbyWrap
                                required property var modelData
                                required property int index
                                width: nearbyColumn.width
                                height: 40
                                opacity: Logic.staggerEase(root.waveProgress, 3 + nearbyWrap.index)
                                transform: Translate {
                                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3 + nearbyWrap.index, 20)
                                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3 + nearbyWrap.index, 28)
                                }

                                LazerSelectableRow {
                                    anchors.fill: parent
                                    selected: false
                                    labelText: root.deviceName(nearbyWrap.modelData)
                                    stateText: root.deviceStateLabel(nearbyWrap.modelData)
                                    stateFontFamily: root.monoFamily
                                    stateColor: LazerTheme.textMuted
                                    onActivated: root.handleDeviceTap(nearbyWrap.modelData)
                                }
                            }
                        }

                        LazerSettingsActionButton {
                            id: nearbyScanBtn
                            width: parent.width
                            readonly property int waveSlot: 3 + Math.min(3, root.nearbyDevices.length)
                            opacity: Logic.staggerEase(root.waveProgress, nearbyScanBtn.waveSlot)
                            transform: Translate {
                                x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, nearbyScanBtn.waveSlot, 20)
                                y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, nearbyScanBtn.waveSlot, 28)
                            }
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
    }
}
