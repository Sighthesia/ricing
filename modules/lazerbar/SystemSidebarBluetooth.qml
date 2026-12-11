import QtQuick
import QtQuick.Effects
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services

// Right system sidebar Bluetooth page (blueman-applet parity): flat scrollable
// layout with adapter controls, drag-reorderable collapsible Paired / Nearby
// sections, and horizontal slide-in Device Detail drawer with audio profiles.
Item {
    id: root

    property var bluetoothService: null
    property var volumeService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false
    property real waveProgress: 1
    property int waveDirection: 1
    property var sectionOrder: ["paired", "nearby"]
    property alias sectionHost: sectionHost

    signal sectionOrderEdited(var nextOrder)

    // Horizontal drill-down device detail drawer state.
    property var detailDevice: null
    property var _displayDetailDevice: null
    property bool _detailSwapActive: false
    property real detailSlideProgress: 1
    property int detailSlideSign: 1
    readonly property bool detailMode: detailDevice !== null
    readonly property real detailSlideDistance: Math.max(pageHost.width, 320)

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
            if (d && (d.connected || d.paired || d.trusted || d.blocked))
                out.push(d)
        }
        return out
    }

    readonly property var nearbyDevices: {
        var out = []
        for (var i = 0; i < root.allDevices.length; i++) {
            var d = root.allDevices[i]
            if (d && !d.connected && !d.paired && !d.trusted && !d.blocked)
                out.push(d)
        }
        return out
    }

    readonly property var activeDetailDevice: root.detailDevice || root._displayDetailDevice
    readonly property var matchedAudioCard: {
        var dev = root.activeDetailDevice
        if (!dev || !root.volumeService || !root.volumeService.cards)
            return null
        var mac = root.normalizeMac(dev.address)
        if (mac === "")
            return null
        var cards = root.volumeService.cards
        for (var i = 0; i < cards.length; i++) {
            var c = cards[i]
            if (!c || !c.isBluetooth) continue
            if (root.normalizeMac(c.btAddress) === mac) return c
            if (String(c.name || "").toUpperCase().indexOf(mac.replace(/:/g, "_")) !== -1) return c
        }
        return null
    }

    function normalizeMac(raw) {
        return String(raw == null ? "" : raw).trim().toUpperCase().replace(/_/g, ":")
    }

    function openDeviceDetail(device) {
        if (!device) return
        if (root.volumeService && typeof root.volumeService.refreshStreamRoutes === "function")
            root.volumeService.refreshStreamRoutes()
        if (root.detailMode && root.detailDevice === device && !root._detailSwapActive)
            return
        if (root.detailSlideProgress < 1) {
            detailSlideMotion.stop()
            root.detailSlideProgress = 1
        }
        root._displayDetailDevice = device
        root.detailSlideSign = 1
        detailScroll.contentY = 0
        if (MotionTokens.reducedMotion) {
            root._detailSwapActive = false
            root.detailDevice = device
            root.detailSlideProgress = 1
            return
        }
        root._detailSwapActive = true
        root.detailSlideProgress = 0
        root.detailDevice = device
        detailSlideMotion.restart()
    }

    function closeDeviceDetail() {
        if (!root.detailMode && !root._detailSwapActive)
            return
        Qt.inputMethod.reset()
        if (root.detailSlideProgress < 1) {
            detailSlideMotion.stop()
            root.detailSlideProgress = 1
        }
        if (root.detailDevice !== null)
            root._displayDetailDevice = root.detailDevice
        root.detailSlideSign = -1
        if (MotionTokens.reducedMotion) {
            root.resetDetailImmediate()
            return
        }
        root._detailSwapActive = true
        root.detailSlideProgress = 0
        root.detailDevice = null
        detailSlideMotion.restart()
    }

    function resetDetailImmediate() {
        detailSlideMotion.stop()
        if (root.detailDevice !== null)
            Qt.inputMethod.reset()
        root.detailDevice = null
        root._displayDetailDevice = null
        root._detailSwapActive = false
        root.detailSlideProgress = 1
    }

    function beginSession() { root.resetDetailImmediate() }
    function endSession() { root.resetDetailImmediate() }

    function focusPrimary() {
        if (!root.interactive || !root.contentReady)
            return
        (root.detailMode ? detailScroll : mainScroll).forceActiveFocus()
    }

    function scrollToSection(key) {
        if (root.detailMode)
            root.closeDeviceDetail()
        sectionHost.expandSection(key)
        var target = btBodyDrawer.y + sectionHost.yForSection(key) - 8
        var maxY = Math.max(0, mainScroll.contentHeight - mainScroll.height)
        var clamped = Math.max(0, Math.min(maxY, target))
        if (MotionTokens.reducedMotion) {
            mainScroll.contentY = clamped
            return
        }
        scrollAnim.stop()
        scrollAnim.to = clamped
        scrollAnim.restart()
    }

    function collapseSection(key) {
        sectionHost.collapseSection(key)
    }

    function deviceName(device) {
        if (!device) return Services.Tr.q("popup.bluetooth.unknownDevice")
        var name = String(device.name || device.deviceName || device.address || "").trim()
        return name !== "" ? name : Services.Tr.q("popup.bluetooth.unknownDevice")
    }

    function deviceStateLabel(device) {
        if (!device) return ""
        if (device.blocked) return Services.Tr.q("sidebar.bluetooth.blockedState")
        if (root.bluetoothService && typeof root.bluetoothService.isDeviceBusy === "function"
                && root.bluetoothService.isDeviceBusy(device))
            return Services.Tr.q("common.connecting")
        var parts = []
        if (device.connected) {
            var batt = root.bluetoothService && typeof root.bluetoothService.deviceBatteryPercent === "function"
                ? root.bluetoothService.deviceBatteryPercent(device) : -1
            if (batt >= 0) parts.push(batt + "%")
            var sig = root.bluetoothService && typeof root.bluetoothService.signalPercentFor === "function"
                ? root.bluetoothService.signalPercentFor(device) : null
            if (sig !== null && sig !== undefined) parts.push(sig + "%")
            // No connected word: the row's trailing check already says it.
            return parts.join(" · ")
        }
        if (device.paired || device.trusted) return Services.Tr.q("popup.bluetooth.paired")
        var nearbySig = root.bluetoothService && typeof root.bluetoothService.signalPercentFor === "function"
            ? root.bluetoothService.signalPercentFor(device) : null
        return nearbySig !== null && nearbySig !== undefined
            ? nearbySig + "%" : Services.Tr.q("cc.bluetooth.pair")
    }

    function devicePrimaryActionLabel(device) {
        if (!device) return ""
        if (root.bluetoothService && typeof root.bluetoothService.isDeviceBusy === "function"
                && root.bluetoothService.isDeviceBusy(device))
            return Services.Tr.q("common.connecting")
        if (device.connected) return Services.Tr.q("common.disconnect")
        if (device.paired || device.trusted) return Services.Tr.q("common.connect")
        return Services.Tr.q("cc.bluetooth.pair")
    }

    function audioProfileLabel(profile) {
        if (!profile) return ""
        if (profile.isOff || profile.name === "off") return Services.Tr.q("sidebar.audio.profileOff")
        return String(profile.description || profile.name || "")
    }

    function handleDeviceTap(device) {
        if (!device || !root.bluetoothService || device.blocked) return
        if (typeof root.bluetoothService.isDeviceBusy === "function" && root.bluetoothService.isDeviceBusy(device))
            return
        if (device.connected) root.bluetoothService.disconnectDevice(device)
        else if (device.paired || device.trusted) root.bluetoothService.connectDeviceWithTrust(device)
        else root.bluetoothService.pairDevice(device)
    }

    onActivePageChanged: {
        if (!activePage)
            root.resetDetailImmediate()
    }

    NumberAnimation {
        id: scrollAnim
        target: mainScroll
        property: "contentY"
        duration: MotionTokens.settingsScroll
        easing.type: Easing.OutQuint
    }

    NumberAnimation {
        id: detailSlideMotion
        target: root
        property: "detailSlideProgress"
        from: 0
        to: 1
        duration: MotionTokens.reducedMotion ? 0 : MotionTokens.slow
        easing.type: Easing.OutCubic
        onFinished: {
            if (root.detailSlideProgress >= 1) {
                root._detailSwapActive = false
                if (!root.detailMode)
                    root._displayDetailDevice = null
            }
        }
    }

    Item {
        id: pageHost
        anchors.fill: parent
        clip: true

        // Primary flat scrollable page.
        Flickable {
            id: mainScroll
            x: !root._detailSwapActive ? 0
                : (!root.detailMode
                    ? root.detailSlideSign * root.detailSlideDistance * (1 - root.detailSlideProgress)
                    : -root.detailSlideSign * root.detailSlideDistance * root.detailSlideProgress)
            y: 0
            width: pageHost.width
            height: pageHost.height
            visible: !root.detailMode || root._detailSwapActive
            opacity: !root._detailSwapActive ? (!root.detailMode ? 1 : 0)
                : (!root.detailMode ? root.detailSlideProgress : 1 - root.detailSlideProgress)
            enabled: root.interactive && !root.detailMode
            contentWidth: width
            contentHeight: mainCol.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            Column {
                id: mainCol
                x: 12
                y: 12
                width: mainScroll.width - 24
                spacing: 0

                Item {
                    width: parent.width
                    height: btPowerRow.height
                    opacity: Logic.staggerEase(root.waveProgress, 0)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 0, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 0, 28)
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

                Item {
                    id: discoverableDrawer
                    width: parent.width
                    readonly property bool open: root.adapterReady
                    readonly property real targetHeight: open ? discoverableRow.implicitHeight + 6 : 0
                    height: targetHeight
                    visible: open || height > 0.5
                    clip: true
                    Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic } }

                    // Opacity lives on this plain wrapper, not the row: the
                    // row's own opacity Behavior would lag the wave reset.
                    Item {
                        y: 6
                        width: parent.width
                        height: discoverableRow.implicitHeight
                        opacity: (discoverableDrawer.targetHeight > 0
                            ? Math.min(1, discoverableDrawer.height / Math.min(discoverableDrawer.targetHeight, 44))
                            : Math.min(1, discoverableDrawer.height / 44)) * Logic.staggerEase(root.waveProgress, 1)

                        LazerSettingsRow {
                            id: discoverableRow
                            width: parent.width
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
                    }
                }

                Item {
                    id: statusNoticeDrawer
                    width: parent.width
                    readonly property bool open: !root.adapterReady
                    height: open ? 38 : 0
                    visible: open || height > 0.5
                    clip: true
                    Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic } }

                    Text {
                        y: 6; width: parent.width; height: 32
                        horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                        text: !root.available ? Services.Tr.q("cc.bluetooth.noAdapterLong")
                            : (root.blocked ? Services.Tr.q("cc.bluetooth.blocked") : Services.Tr.q("cc.bluetooth.off"))
                        color: LazerTheme.textMuted; font.pixelSize: 12
                    }
                }

                // Smoothly expanding/collapsing device sections & scan button when powered on.
                Item {
                    id: btBodyDrawer
                    width: parent.width
                    readonly property real targetHeight: root.adapterReady ? (sectionHost.implicitHeight + scanBtn.height + 20) : 0
                    height: targetHeight
                    visible: root.adapterReady || height > 0.5
                    clip: true
                    Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic } }

                    SidebarSectionHost {
                        id: sectionHost
                        y: 10
                        width: parent.width
                        spacing: 10
                        sectionOrder: root.sectionOrder
                        onOrderChanged: function (nextOrder) { root.sectionOrderEdited(nextOrder) }

                        // Paired devices section.
                        SidebarCollapsibleSection {
                            sectionKey: "paired"
                            iconSource: Logic.sectionIconFor("bluetooth", "paired")
                            draggable: true
                            width: sectionHost.width
                            interactive: mainScroll.enabled && root.adapterReady
                            title: Services.Tr.q("sidebar.bluetooth.pairedDevices")
                            summaryText: String(root.pairedDevices.length)
                            summaryFontFamily: root.monoFamily
                            opacity: Logic.staggerEase(root.waveProgress, 2)
                            transform: Translate {
                                x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                                y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                            }

                            Text {
                                width: parent.width; height: visible ? 28 : 0
                                visible: root.pairedDevices.length === 0
                                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                text: Services.Tr.q("popup.bluetooth.noDevices"); color: LazerTheme.textMuted; font.pixelSize: 12
                            }

                            Repeater {
                                model: root.adapterReady ? root.pairedDevices : []

                                delegate: Item {
                                    id: pairedWrap
                                    required property var modelData
                                    width: parent.width
                                    height: 40

                                    LazerSelectableRow {
                                        width: parent.width - 40
                                        height: parent.height
                                        selected: !!(pairedWrap.modelData && pairedWrap.modelData.connected)
                                        labelText: root.deviceName(pairedWrap.modelData)
                                        stateText: root.deviceStateLabel(pairedWrap.modelData)
                                        stateFontFamily: root.monoFamily
                                        stateColor: pairedWrap.modelData && pairedWrap.modelData.blocked
                                            ? LazerTheme.errorColor
                                            : (pairedWrap.modelData && pairedWrap.modelData.connected
                                                ? LazerTheme.settingsAccent : LazerTheme.textMuted)
                                        onActivated: root.handleDeviceTap(pairedWrap.modelData)
                                    }

                                    LazerSettingsActionButton {
                                        anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                                        width: 34; height: 34
                                        iconSource: Qt.resolvedUrl("icons/chevron-right.svg"); iconSize: 14
                                        accessibleName: Services.Tr.q("sidebar.bluetooth.details")
                                        onActivated: root.openDeviceDetail(pairedWrap.modelData)
                                    }
                                }
                            }
                        }

                        // Nearby devices section.
                        SidebarCollapsibleSection {
                            sectionKey: "nearby"
                            iconSource: Logic.sectionIconFor("bluetooth", "nearby")
                            draggable: true
                            width: sectionHost.width
                            interactive: mainScroll.enabled && root.adapterReady
                            title: Services.Tr.q("sidebar.bluetooth.nearbyDevices")
                            summaryText: String(root.nearbyDevices.length)
                            summaryFontFamily: root.monoFamily
                            opacity: Logic.staggerEase(root.waveProgress, 3)
                            transform: Translate {
                                x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3, 20)
                                y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3, 28)
                            }

                            Text {
                                width: parent.width; height: visible ? 28 : 0
                                visible: root.nearbyDevices.length === 0
                                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                text: root.scanning ? Services.Tr.q("common.scanning") : Services.Tr.q("popup.bluetooth.noDevices")
                                color: LazerTheme.textMuted; font.pixelSize: 12
                            }

                            Repeater {
                                model: root.adapterReady ? root.nearbyDevices : []

                                delegate: Item {
                                    id: nearbyWrap
                                    required property var modelData
                                    width: parent.width
                                    height: 40

                                    LazerSelectableRow {
                                        width: parent.width - 40
                                        height: parent.height
                                        selected: false
                                        labelText: root.deviceName(nearbyWrap.modelData)
                                        stateText: root.deviceStateLabel(nearbyWrap.modelData)
                                        stateFontFamily: root.monoFamily
                                        stateColor: LazerTheme.textMuted
                                        onActivated: root.handleDeviceTap(nearbyWrap.modelData)
                                    }

                                    LazerSettingsActionButton {
                                        anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                                        width: 34; height: 34
                                        iconSource: Qt.resolvedUrl("icons/chevron-right.svg"); iconSize: 14
                                        accessibleName: Services.Tr.q("sidebar.bluetooth.details")
                                        onActivated: root.openDeviceDetail(nearbyWrap.modelData)
                                    }
                                }
                            }
                        }
                    }

                    LazerSettingsActionButton {
                        id: scanBtn
                        y: sectionHost.y + sectionHost.implicitHeight + 10
                        width: parent.width
                        iconSource: Qt.resolvedUrl("icons/search.svg")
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

        // Horizontal slide-in Device Detail drawer.
        Flickable {
            id: detailScroll
            x: !root._detailSwapActive ? 0
                : (root.detailMode
                    ? root.detailSlideSign * root.detailSlideDistance * (1 - root.detailSlideProgress)
                    : -root.detailSlideSign * root.detailSlideDistance * root.detailSlideProgress)
            y: 0
            width: pageHost.width
            height: pageHost.height
            visible: root.detailMode || root._detailSwapActive
            opacity: !root._detailSwapActive ? (root.detailMode ? 1 : 0)
                : (root.detailMode ? root.detailSlideProgress : 1 - root.detailSlideProgress)
            enabled: root.interactive && root.detailMode
            contentWidth: width
            contentHeight: detailCol.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            readonly property var dev: root.activeDetailDevice
            readonly property int battPct: dev && root.bluetoothService && typeof root.bluetoothService.deviceBatteryPercent === "function"
                ? root.bluetoothService.deviceBatteryPercent(dev) : -1
            readonly property var sigPct: dev && root.bluetoothService && typeof root.bluetoothService.signalPercentFor === "function"
                ? root.bluetoothService.signalPercentFor(dev) : null

            Column {
                id: detailCol
                x: 12
                y: 12
                width: detailScroll.width - 24
                spacing: 6

                Item {
                    width: parent.width; height: 30
                    Rectangle {
                        anchors.fill: parent; radius: 4
                        color: detailBackHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }
                    Item {
                        x: 8; anchors.verticalCenter: parent.verticalCenter; width: 12; height: 12
                        Image { id: detailBackImg; anchors.fill: parent; source: "icons/chevron-left.svg"; fillMode: Image.PreserveAspectFit; visible: false }
                        MultiEffect {
                            anchors.fill: detailBackImg; source: detailBackImg; colorization: 1
                            colorizationColor: detailBackHover.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                            Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
                        }
                    }
                    Text {
                        x: 26; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 34
                        text: detailScroll.dev ? root.deviceName(detailScroll.dev) : Services.Tr.q("sidebar.bluetooth.details")
                        color: detailBackHover.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                        font.pixelSize: 12; font.weight: Font.DemiBold; elide: Text.ElideRight
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }
                    ClickFlash { id: detailBackFlash; anchors.fill: parent; radius: 4; surfaceColor: LazerTheme.settingsSection }
                    HoverHandler { id: detailBackHover; enabled: detailScroll.enabled }
                    TapHandler { enabled: detailScroll.enabled; onTapped: { detailBackFlash.restart(); root.closeDeviceDetail() } }
                }

                Rectangle {
                    width: parent.width; height: infoCol.implicitHeight + 20; radius: 6; color: LazerTheme.settingsCard
                    Column {
                        id: infoCol
                        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 10; spacing: 6
                        Item {
                            width: parent.width; height: 16
                            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; text: Services.Tr.q("sidebar.bluetooth.macAddress"); color: LazerTheme.textMuted; font.pixelSize: 11 }
                            Text { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; text: detailScroll.dev && detailScroll.dev.address ? String(detailScroll.dev.address) : "—"; color: LazerTheme.textPrimary; font.family: root.monoFamily; font.pixelSize: Math.round(11 * root.monoScale) }
                        }
                        Item {
                            width: parent.width; height: 16
                            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; text: Services.Tr.q("sidebar.bluetooth.status"); color: LazerTheme.textMuted; font.pixelSize: 11 }
                            Text { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; text: root.deviceStateLabel(detailScroll.dev); color: detailScroll.dev && detailScroll.dev.blocked ? LazerTheme.errorColor : (detailScroll.dev && detailScroll.dev.connected ? LazerTheme.osuGreen : LazerTheme.textPrimary); font.pixelSize: 11; font.weight: Font.DemiBold }
                        }
                        Item {
                            width: parent.width; height: visible ? 16 : 0; visible: detailScroll.battPct >= 0
                            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; text: Services.Tr.q("sidebar.bluetooth.battery"); color: LazerTheme.textMuted; font.pixelSize: 11 }
                            Text { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; text: detailScroll.battPct + "%"; color: LazerTheme.textPrimary; font.family: root.monoFamily; font.pixelSize: Math.round(11 * root.monoScale) }
                        }
                        Item {
                            width: parent.width; height: visible ? 16 : 0; visible: detailScroll.sigPct !== null && detailScroll.sigPct !== undefined
                            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; text: Services.Tr.q("sidebar.bluetooth.signal"); color: LazerTheme.textMuted; font.pixelSize: 11 }
                            Text { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; text: String(detailScroll.sigPct) + "%"; color: LazerTheme.textPrimary; font.family: root.monoFamily; font.pixelSize: Math.round(11 * root.monoScale) }
                        }
                    }
                }

                LazerSettingsActionButton {
                    width: parent.width
                    enabled: detailScroll.dev !== null && !detailScroll.dev.blocked
                    iconSource: detailScroll.dev === null ? ""
                        : (detailScroll.dev.connected ? Qt.resolvedUrl("icons/unplug.svg")
                            : ((detailScroll.dev.paired || detailScroll.dev.trusted)
                                ? Qt.resolvedUrl("icons/ethernet.svg") : Qt.resolvedUrl("icons/search.svg")))
                    labelText: root.devicePrimaryActionLabel(detailScroll.dev)
                    busy: !!(detailScroll.dev && root.bluetoothService
                        && typeof root.bluetoothService.isDeviceBusy === "function"
                        && root.bluetoothService.isDeviceBusy(detailScroll.dev))
                    onActivated: root.handleDeviceTap(detailScroll.dev)
                }

                LazerSettingsRow {
                    width: parent.width; labelText: Services.Tr.q("sidebar.bluetooth.alias")
                    LazerSettingsTextField {
                        text: detailScroll.dev ? root.deviceName(detailScroll.dev) : ""
                        placeholderText: Services.Tr.q("sidebar.bluetooth.aliasPlaceholder")
                        onTextCommitted: function(next) { if (root.bluetoothService && detailScroll.dev) root.bluetoothService.setDeviceAlias(detailScroll.dev, next) }
                    }
                }

                LazerSettingsRow {
                    width: parent.width; labelText: Services.Tr.q("sidebar.bluetooth.trusted")
                    currentValue: !!(detailScroll.dev && detailScroll.dev.trusted)
                    LazerSettingsToggle { checked: !!(detailScroll.dev && detailScroll.dev.trusted); onToggled: function(next) { if (root.bluetoothService && detailScroll.dev) root.bluetoothService.setDeviceTrusted(detailScroll.dev, next) } }
                }

                LazerSettingsRow {
                    width: parent.width; labelText: Services.Tr.q("sidebar.bluetooth.blocked")
                    currentValue: !!(detailScroll.dev && detailScroll.dev.blocked)
                    LazerSettingsToggle { checked: !!(detailScroll.dev && detailScroll.dev.blocked); onToggled: function(next) { if (root.bluetoothService && detailScroll.dev) root.bluetoothService.setDeviceBlocked(detailScroll.dev, next) } }
                }

                Item {
                    width: parent.width
                    readonly property bool open: root.matchedAudioCard !== null && root.matchedAudioCard.profiles && root.matchedAudioCard.profiles.length > 0
                    readonly property real targetHeight: open ? audioProfileCard.height : 0
                    height: targetHeight; visible: open || height > 0.5; clip: true
                    Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic } }

                    Rectangle {
                        id: audioProfileCard
                        width: parent.width; height: audioProfileCol.implicitHeight + 16; radius: 6; color: LazerTheme.settingsCard
                        Column {
                            id: audioProfileCol
                            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 8; spacing: 6
                            Text { width: parent.width; text: Services.Tr.q("sidebar.bluetooth.audioProfile"); color: LazerTheme.textMuted; font.pixelSize: 11; font.weight: Font.DemiBold }
                            Repeater {
                                model: root.matchedAudioCard ? root.matchedAudioCard.profiles : []
                                delegate: LazerSelectableRow {
                                    id: btProfRow; required property var modelData
                                    width: audioProfileCol.width; height: 36
                                    selected: root.matchedAudioCard && root.matchedAudioCard.activeProfile === btProfRow.modelData.name
                                    labelText: root.audioProfileLabel(btProfRow.modelData)
                                    onActivated: { if (root.volumeService && root.matchedAudioCard) root.volumeService.setCardProfile(root.matchedAudioCard.name, btProfRow.modelData.name) }
                                }
                            }
                        }
                    }
                }

                LazerSettingsActionButton {
                    width: parent.width; visible: !!(detailScroll.dev && (detailScroll.dev.paired || detailScroll.dev.trusted))
                    danger: true; iconSource: Qt.resolvedUrl("icons/close.svg"); iconColor: LazerTheme.errorColor
                    labelText: Services.Tr.q("sidebar.bluetooth.remove")
                    onActivated: {
                        if (root.bluetoothService && detailScroll.dev) root.bluetoothService.forgetDevice(detailScroll.dev)
                        root.closeDeviceDetail()
                    }
                }
            }
        }
    }
}
