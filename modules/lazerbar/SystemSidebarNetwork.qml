import QtQuick
import QtQuick.Effects
import "../../services" as Services

// Right system sidebar network page: live link addressing, Wi-Fi management
// (power, scan, connect, password entry, disconnect, forget), and wired profiles.
Item {
    id: root

    property var networkService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false

    property string activeTab: "wifi"
    property var pendingWifiNetwork: null
    property string wifiPassword: ""

    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale
    readonly property bool wifiEnabled: root.networkService ? root.networkService.wifiEnabled === true : false
    readonly property bool wifiScanning: root.networkService ? root.networkService.scanningActive === true : false
    readonly property bool wifiConnecting: root.networkService ? root.networkService.connecting === true : false
    readonly property string wifiConnectingTo: root.networkService ? String(root.networkService.connectingTo || "") : ""
    readonly property string wifiError: root.networkService ? String(root.networkService.lastError || "") : ""
    readonly property string wifiErrorSsid: root.networkService ? String(root.networkService.lastErrorSsid || "") : ""
    readonly property bool wifiErrorIsSecret: root.wifiError !== "" && root.networkService
        && typeof root.networkService.isCredentialFailure === "function"
        && root.networkService.isCredentialFailure(root.wifiError) === true
    readonly property bool wifiErrorNetworkSaved: root.wifiErrorSsid !== "" && root.networkService
        && root.networkService.savedProfiles
        && root.networkService.savedProfiles[root.wifiErrorSsid] !== undefined
    readonly property string wiredActivating: root.networkService ? String(root.networkService.wiredActivating || "") : ""
    readonly property string wiredDeactivating: root.networkService ? String(root.networkService.wiredDeactivating || "") : ""
    readonly property var linkDetails: root.networkService && root.networkService.linkDetails ? root.networkService.linkDetails : null
    readonly property bool linkDetailsVisible: !!(root.linkDetails
        && (root.linkDetails.ip4 !== "" || root.linkDetails.gateway !== ""
            || (root.linkDetails.dns && root.linkDetails.dns.length > 0)))

    readonly property var wiredVisibleGroups: {
        var result = []
        var groups = root.networkService && root.networkService.wiredGroups ? root.networkService.wiredGroups : []
        for (var i = 0; i < groups.length; i++) {
            var g = groups[i]
            if (g && (g.device !== "" || (g.profiles && g.profiles.length > 0)))
                result.push(g)
        }
        return result
    }

    readonly property var wifiList: {
        if (!root.networkService || !root.networkService.networks)
            return []
        var vals = Object.values(root.networkService.networks)
        if (!vals || vals.length === 0)
            return []
        vals.sort(function (a, b) {
            var ac = a && a.connected ? 1 : 0
            var bc = b && b.connected ? 1 : 0
            if (ac !== bc) return bc - ac
            var as = a && a.existing ? 1 : 0
            var bs = b && b.existing ? 1 : 0
            if (as !== bs) return bs - as
            return (Number(b && b.signal) || 0) - (Number(a && a.signal) || 0)
        })
        return vals
    }

    readonly property int activeTabIndex: activeTab === "wired" ? 1 : 0
    readonly property var tabModel: [
        { key: "wifi", label: Services.Tr.q("popup.network.title"), count: root.wifiEnabled ? root.wifiList.length : 0 },
        { key: "wired", label: Services.Tr.q("common.wired"), count: root.wiredVisibleGroups.length }
    ]

    function beginSession() {
        root.pendingWifiNetwork = null
        root.wifiPassword = ""
        if (root.networkService && typeof root.networkService.refreshForOpen === "function")
            root.networkService.refreshForOpen()
    }

    function endSession() {
        root.cancelWifiPassword()
    }

    function focusPrimary() {
        if (root.interactive && root.contentReady)
            scrollView.forceActiveFocus()
    }

    function wifiRowMeta(net) {
        if (!net)
            return ""
        var parts = []
        var signal = parseInt(net.signal, 10)
        if (isFinite(signal) && signal > 0)
            parts.push(signal + "%")
        var rate = net.rate !== undefined && net.rate !== null ? String(net.rate) : ""
        if (rate !== "")
            parts.push(rate)
        if (parts.length === 0 && root.networkService && typeof root.networkService.getSignalLabel === "function")
            return String(root.networkService.getSignalLabel(Number(net.signal) || 0) || "")
        return parts.join(" · ")
    }

    function wiredProfileMeta(profile) {
        if (!profile)
            return ""
        var addresses = profile.addresses ? profile.addresses : []
        if (addresses.length > 0)
            return addresses.join(", ")
        if (profile.methodLabel !== undefined)
            return Services.Tr.q(String(profile.methodLabel || ""))
        var method = String(profile.method || "").toLowerCase()
        if (method === "" || method === "auto")
            return Services.Tr.q("popup.network.dhcp")
        return Services.Tr.q("popup.network.manual")
    }

    function wiredPortState(group) {
        if (root.networkService && typeof root.networkService.wiredPortState === "function")
            return root.networkService.wiredPortState(group)
        return { text: "", tone: "muted" }
    }

    function wiredPortStateColor(tone) {
        if (tone === "connected") return LazerTheme.osuGreen
        if (tone === "accent") return LazerTheme.settingsAccent
        if (tone === "error") return LazerTheme.errorColor
        return LazerTheme.textMuted
    }

    function handleNetworkTap(net) {
        if (!net || !root.networkService)
            return
        var ssid = String(net.ssid || "")
        if (ssid === "")
            return
        if (net.connected) {
            root.networkService.disconnect(ssid)
            return
        }
        var needsPwd = typeof root.networkService.needsPasswordFor === "function"
            ? root.networkService.needsPasswordFor(ssid)
            : (typeof root.networkService.isSecured === "function" && root.networkService.isSecured(net.security) && !net.existing)
        if (needsPwd) {
            root.pendingWifiNetwork = net
            root.wifiPassword = ""
            Qt.callLater(function () { wifiPasswordInput.forceActiveFocus() })
            return
        }
        root.pendingWifiNetwork = null
        root.wifiPassword = ""
        root.networkService.connect(ssid, "", false, String(net.security || ""))
    }

    function submitWifiPassword() {
        if (!root.pendingWifiNetwork || !root.networkService || root.wifiPassword === "")
            return
        var target = root.pendingWifiNetwork
        var pwd = root.wifiPassword
        Qt.inputMethod.reset()
        root.pendingWifiNetwork = null
        root.wifiPassword = ""
        root.networkService.connect(String(target.ssid || ""), pwd, false, String(target.security || ""))
    }

    function cancelWifiPassword() {
        if (root.pendingWifiNetwork !== null || root.wifiPassword !== "")
            Qt.inputMethod.reset()
        root.pendingWifiNetwork = null
        root.wifiPassword = ""
    }

    onActivePageChanged: {
        if (activePage && root.networkService && typeof root.networkService.refreshForOpen === "function")
            root.networkService.refreshForOpen()
        else if (!activePage)
            root.cancelWifiPassword()
    }

    // Full-height panel backing matching the settings surface.
    Rectangle {
        anchors.fill: parent
        color: LazerTheme.settingsPanel
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Square-edged title band with live connection summary.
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
            text: Services.Tr.q("widget.network")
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
            width: Math.min(implicitWidth, 180)
            horizontalAlignment: Text.AlignRight
            text: root.networkService && typeof root.networkService.getStatusText === "function"
                ? root.networkService.getStatusText() : ""
            color: LazerTheme.textMuted
            font.pixelSize: 12
            elide: Text.ElideRight
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }
    }

    // Segmented Wi-Fi / Wired tab strip.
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
                id: netTab
                required property int index
                required property var modelData
                readonly property bool selected: root.activeTab === netTab.modelData.key
                x: netTab.index * tabBand.tabWidth
                width: tabBand.tabWidth
                height: tabBand.height

                Rectangle {
                    anchors.fill: parent
                    radius: 0
                    color: tabHover.hovered && !netTab.selected
                        ? LazerTheme.settingsRowHover
                        : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                Row {
                    anchors.centerIn: parent
                    spacing: 4

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: netTab.modelData.label
                        color: netTab.selected || tabHover.hovered
                            ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                        font.pixelSize: 11
                        font.bold: netTab.selected
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        visible: netTab.modelData.count > 0
                        text: String(netTab.modelData.count)
                        color: netTab.selected ? LazerTheme.accentColor : LazerTheme.textMuted
                        font.family: root.monoFamily
                        font.pixelSize: Math.round(10 * root.monoScale)
                        font.bold: netTab.selected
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
                        root.activeTab = netTab.modelData.key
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
                spacing: 10

                // Active link addressing card (IP / Gateway / DNS).
                Rectangle {
                    width: parent.width
                    height: visible ? linkCol.implicitHeight + 20 : 0
                    visible: root.linkDetailsVisible
                    radius: 6
                    color: LazerTheme.settingsCard

                    Column {
                        id: linkCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 6

                        Item {
                            width: parent.width
                            height: 16

                            Row {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 6

                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 3
                                    height: 10
                                    radius: 1.5
                                    color: LazerTheme.osuGreen
                                }

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: String((root.linkDetails || {}).device || "")
                                    color: LazerTheme.textPrimary
                                    font.family: root.monoFamily
                                    font.pixelSize: Math.round(11 * root.monoScale)
                                    font.bold: true
                                }
                            }

                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("common.connected")
                                color: LazerTheme.osuGreen
                                font.pixelSize: 10
                                font.weight: Font.DemiBold
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: 1
                            color: LazerTheme.divider
                            opacity: 0.7
                        }

                        Item {
                            width: parent.width
                            height: 16
                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("popup.network.ipAddress")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: String((root.linkDetails || {}).ip4 || "") || "—"
                                color: LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(11 * root.monoScale)
                            }
                        }

                        Item {
                            width: parent.width
                            height: 16
                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("popup.network.gateway")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: String((root.linkDetails || {}).gateway || "") || "—"
                                color: LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(11 * root.monoScale)
                            }
                        }

                        Item {
                            width: parent.width
                            height: 16
                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("popup.network.dns")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width * 0.65
                                horizontalAlignment: Text.AlignRight
                                elide: Text.ElideLeft
                                text: {
                                    var dns = (root.linkDetails || {}).dns
                                    return dns && dns.length > 0 ? dns.join(", ") : "—"
                                }
                                color: LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(11 * root.monoScale)
                            }
                        }
                    }
                }

                // Wi-Fi controls, credential entry, and network list.
                Column {
                    width: parent.width
                    spacing: 6
                    visible: root.activeTab === "wifi"

                    LazerSettingsRow {
                        width: parent.width
                        labelText: Services.Tr.q("popup.network.title")
                        currentValue: root.wifiEnabled

                        LazerSettingsToggle {
                            checked: root.wifiEnabled
                            onToggled: function(next) {
                                if (root.networkService)
                                    root.networkService.setWifiEnabled(next)
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        visible: root.wifiError !== ""
                        height: visible ? implicitHeight + 6 : 0
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        wrapMode: Text.WordWrap
                        text: Services.Tr.q(root.wifiError)
                        color: LazerTheme.errorColor
                        font.pixelSize: 11
                    }

                    LazerSettingsActionButton {
                        width: parent.width
                        visible: root.wifiError !== "" && root.wifiErrorIsSecret && root.wifiErrorNetworkSaved
                        danger: true
                        labelText: Services.Tr.q("popup.network.forgetAndRetry")
                        onActivated: {
                            if (root.networkService && root.wifiErrorSsid !== "")
                                root.networkService.forget(root.wifiErrorSsid)
                        }
                    }

                    // Inline password prompt for secured networks.
                    Rectangle {
                        id: wifiPasswordPanel
                        width: parent.width
                        readonly property bool promptOpen: root.pendingWifiNetwork !== null
                        height: promptOpen ? 48 : 0
                        visible: promptOpen || height > 0.5
                        radius: 5
                        color: LazerTheme.settingsControlSurface
                        border.width: wifiPasswordInput.activeFocus ? 2 : 1
                        border.color: wifiPasswordInput.activeFocus ? LazerTheme.focusRing : LazerTheme.divider
                        clip: true

                        Behavior on height {
                            enabled: !MotionTokens.reducedMotion
                            NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuint }
                        }
                        Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }

                        Item {
                            anchors.fill: parent

                            Item {
                                id: lockSlot
                                anchors.left: parent.left
                                anchors.leftMargin: 14
                                anchors.verticalCenter: parent.verticalCenter
                                width: 16
                                height: 16

                                Image {
                                    id: lockImg
                                    anchors.fill: parent
                                    source: "icons/lock.svg"
                                    fillMode: Image.PreserveAspectFit
                                    visible: false
                                }
                                MultiEffect {
                                    anchors.fill: lockImg
                                    source: lockImg
                                    colorization: 1
                                    colorizationColor: LazerTheme.settingsAccent
                                }
                            }

                            OsuPasswordField {
                                id: wifiPasswordInput
                                anchors.left: lockSlot.right
                                anchors.leftMargin: 10
                                anchors.right: pwdOkBtn.left
                                anchors.rightMargin: 8
                                anchors.verticalCenter: parent.verticalCenter
                                height: 32
                                text: root.wifiPassword
                                clip: true
                                caretColor: LazerTheme.textPrimary
                                onTextChanged: root.wifiPassword = text
                                Keys.onReturnPressed: root.submitWifiPassword()
                                Keys.onEnterPressed: root.submitWifiPassword()
                            }

                            Text {
                                anchors.left: wifiPasswordInput.left
                                anchors.verticalCenter: wifiPasswordInput.verticalCenter
                                visible: root.wifiPassword === "" && !wifiPasswordInput.activeFocus
                                text: Services.Tr.q("popup.network.password")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }

                            LazerSettingsActionButton {
                                id: pwdOkBtn
                                anchors.right: pwdCancelBtn.left
                                anchors.rightMargin: 2
                                anchors.verticalCenter: parent.verticalCenter
                                width: 32
                                height: 32
                                enabled: root.wifiPassword !== ""
                                iconSource: Qt.resolvedUrl("icons/check.svg")
                                iconSize: 16
                                iconColor: LazerTheme.osuGreen
                                onActivated: root.submitWifiPassword()
                            }

                            LazerSettingsActionButton {
                                id: pwdCancelBtn
                                anchors.right: parent.right
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                width: 32
                                height: 32
                                iconSource: Qt.resolvedUrl("icons/close.svg")
                                iconSize: 16
                                iconColor: LazerTheme.textMuted
                                onActivated: root.cancelWifiPassword()
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        height: visible ? 32 : 0
                        visible: !root.wifiEnabled || root.wifiList.length === 0
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: !root.wifiEnabled
                            ? Services.Tr.q("cc.network.wifiOff")
                            : (root.wifiScanning ? Services.Tr.q("common.scanning") : Services.Tr.q("cc.network.noNetworks"))
                        color: LazerTheme.textMuted
                        font.pixelSize: 12
                    }

                    Repeater {
                        model: root.wifiEnabled ? root.wifiList : []

                        delegate: Item {
                            id: wifiRowWrap
                            required property var modelData
                            readonly property bool canForget: !!(modelData && modelData.existing === true)
                            width: activeColumn.width
                            height: 40

                            LazerSelectableRow {
                                width: wifiRowWrap.canForget ? parent.width - 40 : parent.width
                                height: parent.height
                                selected: !!(wifiRowWrap.modelData && wifiRowWrap.modelData.connected)
                                labelText: wifiRowWrap.modelData ? String(wifiRowWrap.modelData.ssid || "") : ""
                                stateText: {
                                    var data = wifiRowWrap.modelData
                                    if (!data) return ""
                                    if (root.wifiConnecting && root.wifiConnectingTo === String(data.ssid || ""))
                                        return Services.Tr.q("common.connecting")
                                    return root.wifiRowMeta(data)
                                }
                                stateFontFamily: root.monoFamily
                                stateColor: wifiRowWrap.modelData && wifiRowWrap.modelData.connected
                                    ? LazerTheme.osuGreen
                                    : (root.wifiConnecting && root.wifiConnectingTo === String((wifiRowWrap.modelData || {}).ssid || "")
                                        ? LazerTheme.settingsAccent : LazerTheme.textMuted)
                                onActivated: root.handleNetworkTap(wifiRowWrap.modelData)
                            }

                            LazerSettingsActionButton {
                                visible: wifiRowWrap.canForget
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 34
                                height: 34
                                danger: true
                                iconSource: Qt.resolvedUrl("icons/close.svg")
                                iconSize: 14
                                accessibleName: Services.Tr.q("sidebar.network.forget")
                                onActivated: {
                                    if (root.networkService && wifiRowWrap.modelData)
                                        root.networkService.forget(String(wifiRowWrap.modelData.ssid || ""))
                                }
                            }
                        }
                    }

                    LazerSettingsActionButton {
                        width: parent.width
                        visible: root.wifiEnabled
                        labelText: {
                            if (root.wifiConnecting) return Services.Tr.q("common.connecting")
                            if (root.wifiScanning) return Services.Tr.q("common.scanning")
                            return Services.Tr.q("popup.rescan")
                        }
                        busy: root.wifiScanning || root.wifiConnecting
                        ringActive: root.wifiScanning && !root.wifiConnecting
                        onActivated: {
                            if (root.networkService && typeof root.networkService.scan === "function")
                                root.networkService.scan()
                        }
                    }
                }

                // Wired interface groups and saved profiles.
                Column {
                    width: parent.width
                    spacing: 8
                    visible: root.activeTab === "wired"

                    Text {
                        width: parent.width
                        height: visible ? 32 : 0
                        visible: root.wiredVisibleGroups.length === 0
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: Services.Tr.q("popup.network.noCable")
                        color: LazerTheme.textMuted
                        font.pixelSize: 12
                    }

                    Repeater {
                        model: root.wiredVisibleGroups

                        delegate: Rectangle {
                            id: wiredCard
                            required property var modelData
                            width: activeColumn.width
                            height: wiredCol.implicitHeight + 16
                            radius: 6
                            color: LazerTheme.settingsCard

                            Column {
                                id: wiredCol
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 8
                                spacing: 6

                                Item {
                                    width: parent.width
                                    height: 18

                                    Text {
                                        anchors.left: parent.left
                                        anchors.leftMargin: 4
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: String(wiredCard.modelData.device || "") !== ""
                                            ? String(wiredCard.modelData.device)
                                            : Services.Tr.q("popup.network.otherProfiles")
                                        color: LazerTheme.textPrimary
                                        font.family: root.monoFamily
                                        font.pixelSize: Math.round(11 * root.monoScale)
                                        font.bold: true
                                    }

                                    Text {
                                        anchors.right: parent.right
                                        anchors.rightMargin: 4
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: root.wiredPortState(wiredCard.modelData).text
                                        color: root.wiredPortStateColor(root.wiredPortState(wiredCard.modelData).tone)
                                        font.pixelSize: 10
                                    }
                                }

                                Repeater {
                                    model: wiredCard.modelData.profiles || []

                                    delegate: LazerSelectableRow {
                                        id: wiredProfileRow
                                        required property var modelData
                                        readonly property string uuid: String(wiredProfileRow.modelData.uuid || "")
                                        readonly property bool busy: root.wiredActivating === uuid || root.wiredDeactivating === uuid
                                        width: wiredCol.width
                                        height: 38
                                        enabled: !busy
                                        selected: wiredProfileRow.modelData.active === true
                                        labelText: String(wiredProfileRow.modelData.name || "")
                                            + "  " + root.wiredProfileMeta(wiredProfileRow.modelData)
                                        stateText: {
                                            if (root.wiredActivating === uuid) return Services.Tr.q("common.connecting")
                                            if (root.wiredDeactivating === uuid) return Services.Tr.q("popup.network.disconnecting")
                                            return wiredProfileRow.selected ? Services.Tr.q("common.disconnect") : Services.Tr.q("common.connect")
                                        }
                                        stateColor: wiredProfileRow.busy ? LazerTheme.settingsAccent
                                            : (wiredProfileRow.selected ? LazerTheme.osuGreen : LazerTheme.textMuted)
                                        onActivated: {
                                            if (root.networkService && wiredProfileRow.uuid !== "")
                                                root.networkService.toggleWiredProfile(wiredProfileRow.uuid)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
