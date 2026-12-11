import QtQuick
import QtQuick.Effects
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services

// Right system sidebar network page (nmtui parity): flat scrollable layout with
// live link addressing drawer, drag-reorderable collapsible sections (Wi-Fi /
// Wired / Profiles & VPN), hidden Wi-Fi form, and horizontal slide-in profile editor.
Item {
    id: root

    property var networkService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false
    property real waveProgress: 1
    property int waveDirection: 1
    property var sectionOrder: ["wifi", "wired", "profiles"]
    property alias sectionHost: sectionHost

    signal sectionOrderEdited(var nextOrder)

    // Inline Wi-Fi password & hidden network state.
    property var pendingWifiNetwork: null
    property string wifiPassword: ""
    property bool hiddenFormOpen: false
    property string hiddenSsid: ""
    property string hiddenPassword: ""

    // Horizontal drill-down profile editor state.
    property var editingProfile: null
    property var _displayEditingProfile: null
    property bool _editorSwapActive: false
    property real editorSlideProgress: 1
    property int editorSlideSign: 1
    readonly property bool editorMode: editingProfile !== null
    readonly property real editorSlideDistance: Math.max(pageHost.width, 320)

    property bool editAutoconnect: true
    property string editIp4Method: "auto"
    property string editIp4Addresses: ""
    property string editIp4Gateway: ""
    property string editIp4Dns: ""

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
    readonly property string vpnBusyUuid: root.networkService ? String(root.networkService.vpnBusyUuid || "") : ""
    readonly property bool profileSaving: root.networkService ? root.networkService.profileSaving === true : false
    readonly property string profileSaveError: root.networkService ? String(root.networkService.profileSaveError || "") : ""
    readonly property var linkDetails: root.networkService && root.networkService.linkDetails ? root.networkService.linkDetails : null
    readonly property bool linkDetailsVisible: !!(root.linkDetails
        && (root.linkDetails.ip4 !== "" || root.linkDetails.gateway !== ""
            || (root.linkDetails.dns && root.linkDetails.dns.length > 0)))

    readonly property var managedProfiles: root.networkService && root.networkService.managedProfiles
        ? root.networkService.managedProfiles : []
    readonly property var vpnProfiles: root.networkService && root.networkService.vpnProfiles
        ? root.networkService.vpnProfiles : []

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

    function openProfileEditor(profile) {
        if (!profile) return
        if (root.editorMode && root.editingProfile && root.editingProfile.uuid === profile.uuid && !root._editorSwapActive)
            return
        if (root.editorSlideProgress < 1) {
            editorSlideMotion.stop()
            root.editorSlideProgress = 1
        }
        root.editAutoconnect = profile.autoconnect !== false
        root.editIp4Method = String(profile.ip4Method || "auto").toLowerCase() === "manual" ? "manual" : "auto"
        root.editIp4Addresses = String(profile.ip4AddressesRaw || "")
        root.editIp4Gateway = String(profile.ip4Gateway || "")
        root.editIp4Dns = String(profile.ip4Dns || "")
        if (root.networkService)
            root.networkService.profileSaveError = ""
        root._displayEditingProfile = profile
        root.editorSlideSign = 1
        editorScroll.contentY = 0
        if (MotionTokens.reducedMotion) {
            root._editorSwapActive = false
            root.editingProfile = profile
            root.editorSlideProgress = 1
            return
        }
        root._editorSwapActive = true
        root.editorSlideProgress = 0
        root.editingProfile = profile
        editorSlideMotion.restart()
    }

    function closeProfileEditor() {
        if (!root.editorMode && !root._editorSwapActive)
            return
        Qt.inputMethod.reset()
        if (root.editorSlideProgress < 1) {
            editorSlideMotion.stop()
            root.editorSlideProgress = 1
        }
        if (root.editingProfile !== null)
            root._displayEditingProfile = root.editingProfile
        root.editorSlideSign = -1
        if (MotionTokens.reducedMotion) {
            root.resetEditorImmediate()
            return
        }
        root._editorSwapActive = true
        root.editorSlideProgress = 0
        root.editingProfile = null
        editorSlideMotion.restart()
    }

    function resetEditorImmediate() {
        editorSlideMotion.stop()
        if (root.editingProfile !== null)
            Qt.inputMethod.reset()
        root.editingProfile = null
        root._displayEditingProfile = null
        root._editorSwapActive = false
        root.editorSlideProgress = 1
    }

    function submitProfileEdit() {
        if (!root.editingProfile || !root.networkService || root.profileSaving)
            return
        Qt.inputMethod.reset()
        root.networkService.updateProfile(root.editingProfile.uuid, {
            autoconnect: root.editAutoconnect,
            ip4Method: root.editIp4Method,
            ip4AddressesRaw: root.editIp4Addresses,
            ip4Gateway: root.editIp4Gateway,
            ip4Dns: root.editIp4Dns
        })
    }

    function openHiddenForm() {
        root.cancelWifiPassword()
        root.hiddenFormOpen = true
        root.hiddenSsid = ""
        root.hiddenPassword = ""
        Qt.callLater(function () { hiddenSsidField.focusEditor() })
    }

    function closeHiddenForm() {
        if (root.hiddenFormOpen || root.hiddenSsid !== "" || root.hiddenPassword !== "")
            Qt.inputMethod.reset()
        root.hiddenFormOpen = false
        root.hiddenSsid = ""
        root.hiddenPassword = ""
    }

    function submitHiddenNetwork() {
        var ssid = root.hiddenSsid.trim()
        if (ssid === "" || !root.networkService)
            return
        var pwd = root.hiddenPassword
        Qt.inputMethod.reset()
        root.hiddenFormOpen = false
        root.hiddenSsid = ""
        root.hiddenPassword = ""
        root.networkService.connect(ssid, pwd, true, "")
    }

    function beginSession() {
        root.pendingWifiNetwork = null
        root.wifiPassword = ""
        root.closeHiddenForm()
        root.resetEditorImmediate()
        if (root.networkService && typeof root.networkService.refreshForOpen === "function")
            root.networkService.refreshForOpen()
    }

    function endSession() {
        root.cancelWifiPassword()
        root.closeHiddenForm()
        root.resetEditorImmediate()
    }

    function focusPrimary() {
        if (!root.interactive || !root.contentReady)
            return
        (root.editorMode ? editorScroll : mainScroll).forceActiveFocus()
    }

    function scrollToSection(key) {
        if (root.editorMode)
            root.closeProfileEditor()
        sectionHost.expandSection(key)
        var target = sectionHost.y + sectionHost.yForSection(key) - 8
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

    function wifiRowMeta(net) {
        if (!net) return ""
        var parts = []
        var signal = parseInt(net.signal, 10)
        if (isFinite(signal) && signal > 0) parts.push(signal + "%")
        var rate = net.rate !== undefined && net.rate !== null ? String(net.rate) : ""
        if (rate !== "") parts.push(rate)
        if (parts.length === 0 && root.networkService && typeof root.networkService.getSignalLabel === "function")
            return String(root.networkService.getSignalLabel(Number(net.signal) || 0) || "")
        return parts.join(" · ")
    }

    function wiredProfileMeta(profile) {
        if (!profile) return ""
        var addresses = profile.addresses ? profile.addresses : []
        if (addresses.length > 0) return addresses.join(", ")
        if (profile.methodLabel !== undefined) return Services.Tr.q(String(profile.methodLabel || ""))
        var method = String(profile.method || "").toLowerCase()
        return (method === "" || method === "auto") ? Services.Tr.q("popup.network.dhcp") : Services.Tr.q("popup.network.manual")
    }

    function profileSummaryMeta(profile) {
        if (!profile) return ""
        var kindLabel = profile.kind === "vpn"
            ? "VPN"
            : (profile.kind === "wired" ? Services.Tr.q("common.wired") : Services.Tr.q("popup.network.title"))
        var ipPart = profile.ip4Method === "manual" && profile.ip4AddressesRaw !== ""
            ? profile.ip4AddressesRaw
            : (profile.ip4Method === "manual" ? Services.Tr.q("popup.network.manual") : Services.Tr.q("popup.network.dhcp"))
        return kindLabel + " · " + ipPart
    }

    function wiredPortState(group) {
        if (root.networkService && typeof root.networkService.wiredPortState === "function") {
            try {
                var state = root.networkService.wiredPortState(group)
                // The service answers with an i18n key; localize a copy.
                if (state)
                    return { text: Services.Tr.q(String(state.text || "")), tone: state.tone, kind: state.kind || "" }
            } catch (e) {}
        }
        return { text: "", tone: "muted", kind: "" }
    }

    function wiredPortStateColor(tone) {
        if (tone === "connected") return LazerTheme.osuGreen
        if (tone === "accent") return LazerTheme.settingsAccent
        if (tone === "error") return LazerTheme.errorColor
        return LazerTheme.textMuted
    }

    function handleNetworkTap(net) {
        if (!net || !root.networkService) return
        var ssid = String(net.ssid || "")
        if (ssid === "") return
        if (net.connected) {
            root.networkService.disconnect(ssid)
            return
        }
        var needsPwd = typeof root.networkService.needsPasswordFor === "function"
            ? root.networkService.needsPasswordFor(ssid)
            : (typeof root.networkService.isSecured === "function" && root.networkService.isSecured(net.security) && !net.existing)
        if (needsPwd) {
            root.closeHiddenForm()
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
        else if (!activePage) {
            root.cancelWifiPassword()
            root.closeHiddenForm()
            root.resetEditorImmediate()
        }
    }

    Connections {
        target: root.networkService
        function onProfileSaved(uuid, ok, errorMessage) {
            if (ok && root.editingProfile && root.editingProfile.uuid === uuid)
                root.closeProfileEditor()
        }
    }

    NumberAnimation {
        id: scrollAnim
        target: mainScroll
        property: "contentY"
        duration: MotionTokens.settingsScroll
        easing.type: Easing.OutQuint
    }

    NumberAnimation {
        id: editorSlideMotion
        target: root
        property: "editorSlideProgress"
        from: 0
        to: 1
        duration: MotionTokens.reducedMotion ? 0 : MotionTokens.slow
        easing.type: Easing.OutCubic
        onFinished: {
            if (root.editorSlideProgress >= 1) {
                root._editorSwapActive = false
                if (!root.editorMode)
                    root._displayEditingProfile = null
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
            x: !root._editorSwapActive ? 0
                : (!root.editorMode
                    ? root.editorSlideSign * root.editorSlideDistance * (1 - root.editorSlideProgress)
                    : -root.editorSlideSign * root.editorSlideDistance * root.editorSlideProgress)
            y: 0
            width: pageHost.width
            height: pageHost.height
            visible: !root.editorMode || root._editorSwapActive
            opacity: !root._editorSwapActive ? (!root.editorMode ? 1 : 0)
                : (!root.editorMode ? root.editorSlideProgress : 1 - root.editorSlideProgress)
            enabled: root.interactive && !root.editorMode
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

                // Active link addressing drawer at top of scroll.
                Item {
                    id: linkDetailsDrawer
                    width: parent.width
                    readonly property real targetHeight: root.linkDetailsVisible ? linkCard.height + 10 : 0
                    height: targetHeight
                    visible: root.linkDetailsVisible || height > 0.5
                    clip: true

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                    }

                    Rectangle {
                        id: linkCard
                        width: parent.width
                        height: linkCol.implicitHeight + 20
                        radius: 6
                        color: LazerTheme.settingsCard
                        opacity: (linkDetailsDrawer.targetHeight > 0
                            ? Math.min(1, linkDetailsDrawer.height / Math.min(linkDetailsDrawer.targetHeight, 48))
                            : Math.min(1, linkDetailsDrawer.height / 48)) * Logic.staggerEase(root.waveProgress, 0)
                        transform: Translate {
                            x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 0, 20)
                            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 0, 28)
                        }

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

                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: String((root.linkDetails || {}).device || "")
                                        color: LazerTheme.textPrimary
                                        font.family: root.monoFamily
                                        font.pixelSize: Math.round(11 * root.monoScale)
                                        font.bold: true
                                    }
                                }

                                // Connected reads as the ethernet icon, not a word.
                                Item {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 14
                                    height: 14

                                    Image {
                                        id: linkConnectedSource
                                        anchors.fill: parent
                                        source: Qt.resolvedUrl("icons/ethernet.svg")
                                        fillMode: Image.PreserveAspectFit
                                        visible: false
                                    }

                                    MultiEffect {
                                        anchors.fill: linkConnectedSource
                                        source: linkConnectedSource
                                        colorization: 1
                                        colorizationColor: LazerTheme.osuGreen
                                    }
                                }
                            }

                            Rectangle { width: parent.width; height: 1; color: LazerTheme.divider; opacity: 0.7 }

                            Item {
                                width: parent.width; height: 16
                                Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; text: Services.Tr.q("popup.network.ipAddress"); color: LazerTheme.textMuted; font.pixelSize: 11 }
                                Text { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; text: String((root.linkDetails || {}).ip4 || "") || "—"; color: LazerTheme.textPrimary; font.family: root.monoFamily; font.pixelSize: Math.round(11 * root.monoScale) }
                            }
                            Item {
                                width: parent.width; height: 16
                                Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; text: Services.Tr.q("popup.network.gateway"); color: LazerTheme.textMuted; font.pixelSize: 11 }
                                Text { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; text: String((root.linkDetails || {}).gateway || "") || "—"; color: LazerTheme.textPrimary; font.family: root.monoFamily; font.pixelSize: Math.round(11 * root.monoScale) }
                            }
                            Item {
                                width: parent.width; height: 16
                                Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; text: Services.Tr.q("popup.network.dns"); color: LazerTheme.textMuted; font.pixelSize: 11 }
                                Text {
                                    anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width * 0.65; horizontalAlignment: Text.AlignRight; elide: Text.ElideLeft
                                    text: { var dns = (root.linkDetails || {}).dns; return dns && dns.length > 0 ? dns.join(", ") : "—" }
                                    color: LazerTheme.textPrimary; font.family: root.monoFamily; font.pixelSize: Math.round(11 * root.monoScale)
                                }
                            }
                        }
                    }
                }

                // Draggable collapsible sections: Wi-Fi / Wired / Profiles & VPN.
                SidebarSectionHost {
                    id: sectionHost
                    width: parent.width
                    spacing: 10
                    sectionOrder: root.sectionOrder
                    onOrderChanged: function (nextOrder) { root.sectionOrderEdited(nextOrder) }

                    // Wi-Fi section.
                    SidebarCollapsibleSection {
                        sectionKey: "wifi"
                        iconSource: Logic.sectionIconFor("network", "wifi")
                        draggable: true
                        width: sectionHost.width
                        interactive: mainScroll.enabled
                        title: Services.Tr.q("popup.network.title")
                        // Count only while on; the body's own Wi-Fi toggle
                        // already carries the off state.
                        summaryText: root.wifiEnabled ? String(root.wifiList.length) : ""
                        summaryFontFamily: root.monoFamily
                        bodySpacing: 0
                        opacity: Logic.staggerEase(root.waveProgress, 1)
                        transform: Translate {
                            x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
                        }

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

                        Item {
                            id: wifiErrorDrawer
                            width: parent.width
                            readonly property bool open: root.wifiError !== ""
                            readonly property real targetHeight: open ? wifiErrorCol.implicitHeight + 6 : 0
                            height: targetHeight
                            visible: open || height > 0.5
                            clip: true
                            Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic } }

                            Column {
                                id: wifiErrorCol
                                y: 6
                                width: parent.width
                                spacing: 6

                                Text {
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.WordWrap
                                    text: Services.Tr.q(root.wifiError)
                                    color: LazerTheme.errorColor
                                    font.pixelSize: 11
                                }

                                LazerSettingsActionButton {
                                    width: parent.width
                                    visible: root.wifiErrorIsSecret && root.wifiErrorNetworkSaved
                                    danger: true
                                    iconSource: Qt.resolvedUrl("icons/undo.svg")
                                    iconColor: LazerTheme.errorColor
                                    labelText: Services.Tr.q("popup.network.forgetAndRetry")
                                    onActivated: {
                                        if (root.networkService && root.wifiErrorSsid !== "")
                                            root.networkService.forget(root.wifiErrorSsid)
                                    }
                                }
                            }
                        }

                        Item {
                            id: wifiPasswordDrawer
                            width: parent.width
                            readonly property bool promptOpen: root.pendingWifiNetwork !== null
                            height: promptOpen ? 54 : 0
                            visible: promptOpen || height > 0.5
                            clip: true
                            Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuint } }

                            Rectangle {
                                y: 6
                                width: parent.width
                                height: 48
                                radius: 5
                                color: LazerTheme.settingsControlSurface
                                border.width: wifiPasswordInput.activeFocus ? 2 : 1
                                border.color: wifiPasswordInput.activeFocus ? LazerTheme.focusRing : LazerTheme.divider
                                Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }

                                Item {
                                    anchors.fill: parent
                                    Item {
                                        id: lockSlot
                                        anchors.left: parent.left; anchors.leftMargin: 14; anchors.verticalCenter: parent.verticalCenter
                                        width: 16; height: 16
                                        Image { id: lockImg; anchors.fill: parent; source: "icons/lock.svg"; fillMode: Image.PreserveAspectFit; visible: false }
                                        MultiEffect { anchors.fill: lockImg; source: lockImg; colorization: 1; colorizationColor: LazerTheme.settingsAccent }
                                    }
                                    OsuPasswordField {
                                        id: wifiPasswordInput
                                        anchors.left: lockSlot.right; anchors.leftMargin: 10
                                        anchors.right: pwdOkBtn.left; anchors.rightMargin: 8
                                        anchors.verticalCenter: parent.verticalCenter; height: 32
                                        text: root.wifiPassword; clip: true; caretColor: LazerTheme.textPrimary
                                        onTextChanged: root.wifiPassword = text
                                        Keys.onReturnPressed: root.submitWifiPassword()
                                        Keys.onEnterPressed: root.submitWifiPassword()
                                    }
                                    Text {
                                        anchors.left: wifiPasswordInput.left; anchors.verticalCenter: wifiPasswordInput.verticalCenter
                                        visible: root.wifiPassword === "" && !wifiPasswordInput.activeFocus
                                        text: Services.Tr.q("popup.network.password"); color: LazerTheme.textMuted; font.pixelSize: 11
                                    }
                                    LazerSettingsActionButton {
                                        id: pwdOkBtn; anchors.right: pwdCancelBtn.left; anchors.rightMargin: 2; anchors.verticalCenter: parent.verticalCenter
                                        width: 32; height: 32; enabled: root.wifiPassword !== ""
                                        iconSource: Qt.resolvedUrl("icons/check.svg"); iconSize: 16; iconColor: LazerTheme.osuGreen
                                        onActivated: root.submitWifiPassword()
                                    }
                                    LazerSettingsActionButton {
                                        id: pwdCancelBtn; anchors.right: parent.right; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter
                                        width: 32; height: 32; iconSource: Qt.resolvedUrl("icons/close.svg"); iconSize: 16; iconColor: LazerTheme.textMuted
                                        onActivated: root.cancelWifiPassword()
                                    }
                                }
                            }
                        }

                        Item {
                            id: hiddenWifiDrawer
                            width: parent.width
                            readonly property bool open: root.wifiEnabled && root.hiddenFormOpen
                            readonly property real targetHeight: open ? hiddenCard.height + 6 : 0
                            height: targetHeight
                            visible: open || height > 0.5
                            clip: true
                            Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic } }

                            Rectangle {
                                id: hiddenCard
                                y: 6
                                width: parent.width
                                height: hiddenCol.implicitHeight + 16
                                radius: 6
                                color: LazerTheme.settingsCard

                                Column {
                                    id: hiddenCol
                                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 8
                                    spacing: 6

                                    Text {
                                        width: parent.width
                                        text: Services.Tr.q("sidebar.network.hiddenSsid")
                                        color: LazerTheme.settingsNavInactive
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }

                                    LazerSettingsTextField {
                                        id: hiddenSsidField
                                        width: parent.width; requestedWidth: parent.width
                                        ringExtendsLeft: false
                                        text: root.hiddenSsid
                                        onTextCommitted: function(v) { root.hiddenSsid = v }
                                        Connections { target: hiddenSsidField.editorItem; function onTextChanged() { root.hiddenSsid = hiddenSsidField.editorItem.text } }
                                    }

                                    Text {
                                        width: parent.width
                                        text: Services.Tr.q("sidebar.network.hiddenPasswordOptional")
                                        color: LazerTheme.settingsNavInactive
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                    }

                                    Rectangle {
                                        width: parent.width; height: 38; radius: 5
                                        color: LazerTheme.settingsControlSurface
                                        border.width: hiddenPwdInput.activeFocus ? 2 : 1
                                        border.color: hiddenPwdInput.activeFocus ? LazerTheme.focusRing : LazerTheme.divider
                                        Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }

                                        OsuPasswordField {
                                            id: hiddenPwdInput
                                            anchors.left: parent.left; anchors.leftMargin: 12; anchors.right: parent.right; anchors.rightMargin: 12
                                            anchors.verticalCenter: parent.verticalCenter; height: 30
                                            text: root.hiddenPassword; clip: true; caretColor: LazerTheme.textPrimary
                                            onTextChanged: root.hiddenPassword = text
                                            Keys.onReturnPressed: root.submitHiddenNetwork()
                                            Keys.onEnterPressed: root.submitHiddenNetwork()
                                        }

                                    }

                                    Row {
                                        width: parent.width; spacing: 6
                                        LazerSettingsActionButton {
                                            width: (parent.width - 6) * 0.65
                                            enabled: root.hiddenSsid.trim() !== "" && !root.wifiConnecting
                                            iconSource: Qt.resolvedUrl("icons/ethernet.svg")
                                            labelText: Services.Tr.q("common.connect")
                                            onActivated: root.submitHiddenNetwork()
                                        }
                                        LazerSettingsActionButton {
                                            width: (parent.width - 6) * 0.35
                                            iconSource: Qt.resolvedUrl("icons/close.svg")
                                            labelText: Services.Tr.q("common.cancel")
                                            onActivated: root.closeHiddenForm()
                                        }
                                    }
                                }
                            }
                        }

                        Item {
                            id: wifiOffDrawer
                            width: parent.width
                            readonly property bool open: !root.wifiEnabled
                            height: open ? 36 : 0
                            visible: open || height > 0.5
                            clip: true
                            Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic } }

                            Text {
                                y: 6; width: parent.width; height: 30
                                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                text: Services.Tr.q("cc.network.wifiOff"); color: LazerTheme.textMuted; font.pixelSize: 12
                            }
                        }

                        Item {
                            id: wifiBodyDrawer
                            width: parent.width
                            readonly property bool open: root.wifiEnabled
                            readonly property real targetHeight: open ? wifiBodyColumn.implicitHeight + 6 : 0
                            height: targetHeight
                            visible: open || height > 0.5
                            clip: true
                            Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic } }

                            Column {
                                id: wifiBodyColumn
                                y: 6
                                width: parent.width
                                spacing: 6

                                Text {
                                    width: parent.width; height: visible ? 28 : 0
                                    visible: root.wifiList.length === 0
                                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                                    text: root.wifiScanning ? Services.Tr.q("common.scanning") : Services.Tr.q("cc.network.noNetworks")
                                    color: LazerTheme.textMuted; font.pixelSize: 12
                                }

                                Repeater {
                                    model: root.wifiEnabled ? root.wifiList : []

                                    delegate: Item {
                                        id: wifiRowWrap
                                        required property var modelData
                                        readonly property bool canForget: !!(modelData && modelData.existing === true)
                                        width: wifiBodyColumn.width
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
                                            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                                            width: 34; height: 34; danger: true
                                            iconSource: Qt.resolvedUrl("icons/close.svg"); iconSize: 14
                                            accessibleName: Services.Tr.q("sidebar.network.forget")
                                            onActivated: {
                                                if (root.networkService && wifiRowWrap.modelData)
                                                    root.networkService.forget(String(wifiRowWrap.modelData.ssid || ""))
                                            }
                                        }
                                    }
                                }

                                Row {
                                    width: parent.width
                                    spacing: 6

                                    LazerSettingsActionButton {
                                        width: (parent.width - 6) * 0.5
                                        iconSource: Qt.resolvedUrl("icons/search.svg")
                                        labelText: {
                                            if (root.wifiConnecting) return Services.Tr.q("common.connecting")
                                            if (root.wifiScanning) return Services.Tr.q("common.scanning")
                                            return Services.Tr.q("common.scanDevices")
                                        }
                                        busy: root.wifiScanning || root.wifiConnecting
                                        ringActive: root.wifiScanning && !root.wifiConnecting
                                        onActivated: {
                                            if (root.networkService && typeof root.networkService.scan === "function")
                                                root.networkService.scan()
                                        }
                                    }

                                    LazerSettingsActionButton {
                                        width: (parent.width - 6) * 0.5
                                        iconSource: Qt.resolvedUrl("icons/widget-add.svg")
                                        labelText: Services.Tr.q("sidebar.network.hiddenNetwork")
                                        onActivated: {
                                            if (root.hiddenFormOpen) root.closeHiddenForm()
                                            else root.openHiddenForm()
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Wired Ethernet section.
                    SidebarCollapsibleSection {
                        sectionKey: "wired"
                        iconSource: Logic.sectionIconFor("network", "wired")
                        draggable: true
                        width: sectionHost.width
                        interactive: mainScroll.enabled
                        title: Services.Tr.q("common.wired")
                        summaryText: String(root.wiredVisibleGroups.length)
                        summaryFontFamily: root.monoFamily
                        opacity: Logic.staggerEase(root.waveProgress, 2)
                        transform: Translate {
                            x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                        }

                        Text {
                            width: parent.width; height: visible ? 28 : 0
                            visible: root.wiredVisibleGroups.length === 0
                            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                            text: Services.Tr.q("popup.network.noCable"); color: LazerTheme.textMuted; font.pixelSize: 12
                        }

                        Repeater {
                            model: root.wiredVisibleGroups

                            delegate: Rectangle {
                                id: wiredCard
                                required property var modelData
                                width: parent.width
                                height: wiredCol.implicitHeight + 16
                                radius: 6
                                color: LazerTheme.settingsCard

                                Column {
                                    id: wiredCol
                                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 8
                                    spacing: 6

                                    Item {
                                        width: parent.width; height: 18
                                        property string stateKind: root.wiredPortState(wiredCard.modelData).kind || ""
                                        Text {
                                            anchors.left: parent.left; anchors.leftMargin: 4; anchors.verticalCenter: parent.verticalCenter
                                            text: String(wiredCard.modelData.device || "") !== ""
                                                ? String(wiredCard.modelData.device)
                                                : Services.Tr.q("popup.network.otherProfiles")
                                            color: LazerTheme.textPrimary; font.family: root.monoFamily
                                            font.pixelSize: Math.round(11 * root.monoScale); font.bold: true
                                        }
                                        Text {
                                            anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
                                            visible: parent.stateKind !== "connected" && parent.stateKind !== "noCable"
                                            text: root.wiredPortState(wiredCard.modelData).text
                                            color: root.wiredPortStateColor(root.wiredPortState(wiredCard.modelData).tone)
                                            font.pixelSize: 10
                                        }
                                        // Connected reads as the ethernet icon, not a word.
                                        Item {
                                            anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
                                            width: 14; height: 14
                                            visible: parent.stateKind === "connected"

                                            Image {
                                                id: wiredConnectedSource
                                                anchors.fill: parent
                                                source: Qt.resolvedUrl("icons/ethernet.svg")
                                                fillMode: Image.PreserveAspectFit
                                                visible: false
                                            }

                                            MultiEffect {
                                                anchors.fill: wiredConnectedSource
                                                source: wiredConnectedSource
                                                colorization: 1
                                                colorizationColor: LazerTheme.osuGreen
                                            }
                                        }
                                        // No cable reads as the plug-off icon, not a word.
                                        Item {
                                            anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
                                            width: 14; height: 14
                                            visible: parent.stateKind === "noCable"

                                            Image {
                                                id: wiredNoCableSource
                                                anchors.fill: parent
                                                source: Qt.resolvedUrl("icons/plug-off.svg")
                                                fillMode: Image.PreserveAspectFit
                                                visible: false
                                            }

                                            MultiEffect {
                                                anchors.fill: wiredNoCableSource
                                                source: wiredNoCableSource
                                                colorization: 1
                                                colorizationColor: LazerTheme.textMuted
                                            }
                                        }
                                    }

                                    Repeater {
                                        model: wiredCard.modelData.profiles || []

                                        delegate: LazerSelectableRow {
                                            id: wiredProfileRow
                                            required property var modelData
                                            readonly property string uuid: String(wiredProfileRow.modelData.uuid || "")
                                            readonly property bool busy: root.wiredActivating === uuid || root.wiredDeactivating === uuid
                                            width: wiredCol.width; height: 38; enabled: !busy
                                            selected: wiredProfileRow.modelData.active === true
                                            labelText: String(wiredProfileRow.modelData.name || "") + "  " + root.wiredProfileMeta(wiredProfileRow.modelData)
                                            stateText: {
                                                if (root.wiredActivating === uuid) return Services.Tr.q("common.connecting")
                                                if (root.wiredDeactivating === uuid) return Services.Tr.q("popup.network.disconnecting")
                                                return ""
                                            }
                                            stateIconSource: (wiredProfileRow.selected && !wiredProfileRow.busy)
                                                ? Qt.resolvedUrl("icons/unplug.svg") : ""
                                            stateIconColor: LazerTheme.osuGreen
                                            stateColor: wiredProfileRow.busy ? LazerTheme.settingsAccent : LazerTheme.textMuted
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

                    // Profiles & VPN section.
                    SidebarCollapsibleSection {
                        sectionKey: "profiles"
                        iconSource: Logic.sectionIconFor("network", "profiles")
                        draggable: true
                        width: sectionHost.width
                        interactive: mainScroll.enabled
                        title: Services.Tr.q("sidebar.network.profiles")
                        summaryText: String(root.managedProfiles.length)
                        summaryFontFamily: root.monoFamily
                        opacity: Logic.staggerEase(root.waveProgress, 3)
                        transform: Translate {
                            x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3, 20)
                            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3, 28)
                        }

                        Text {
                            width: parent.width
                            visible: root.vpnProfiles.length > 0
                            text: Services.Tr.q("sidebar.network.vpn")
                            color: LazerTheme.textMuted
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                        }

                        Repeater {
                            model: root.vpnProfiles

                            delegate: LazerSelectableRow {
                                id: vpnRow
                                required property var modelData
                                readonly property bool busy: root.vpnBusyUuid === String(vpnRow.modelData.uuid || "")
                                width: parent.width
                                height: 40
                                enabled: !busy
                                selected: vpnRow.modelData.active === true
                                labelText: String(vpnRow.modelData.name || "")
                                stateText: busy ? Services.Tr.q("common.connecting") : ""
                                stateIconSource: (vpnRow.modelData.active && !busy)
                                    ? Qt.resolvedUrl("icons/unplug.svg") : ""
                                stateIconColor: LazerTheme.osuGreen
                                stateColor: busy ? LazerTheme.settingsAccent : LazerTheme.textMuted
                                onActivated: {
                                    if (root.networkService)
                                        root.networkService.toggleVpnProfile(vpnRow.modelData.uuid)
                                }
                            }
                        }

                        Text {
                            width: parent.width; height: visible ? 28 : 0
                            visible: root.managedProfiles.length === 0
                            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                            text: Services.Tr.q("sidebar.network.noProfiles"); color: LazerTheme.textMuted; font.pixelSize: 12
                        }

                        Repeater {
                            model: root.managedProfiles

                            delegate: Item {
                                id: savedWrap
                                required property var modelData
                                width: parent.width
                                height: 40

                                LazerSelectableRow {
                                    width: parent.width - 40
                                    height: parent.height
                                    selected: savedWrap.modelData.active === true
                                    labelText: String(savedWrap.modelData.name || "")
                                    stateText: root.profileSummaryMeta(savedWrap.modelData)
                                    stateFontFamily: root.monoFamily
                                    stateColor: savedWrap.modelData.active ? LazerTheme.osuGreen : LazerTheme.textMuted
                                    onActivated: root.openProfileEditor(savedWrap.modelData)
                                }

                                LazerSettingsActionButton {
                                    anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                                    width: 34; height: 34; danger: true
                                    iconSource: Qt.resolvedUrl("icons/close.svg"); iconSize: 14
                                    accessibleName: Services.Tr.q("sidebar.network.deleteProfile")
                                    onActivated: {
                                        if (root.networkService)
                                            root.networkService.deleteProfileByUuid(savedWrap.modelData.uuid)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Inline horizontal drill-down profile editor drawer.
        Flickable {
            id: editorScroll
            x: !root._editorSwapActive ? 0
                : (root.editorMode
                    ? root.editorSlideSign * root.editorSlideDistance * (1 - root.editorSlideProgress)
                    : -root.editorSlideSign * root.editorSlideDistance * root.editorSlideProgress)
            y: 0
            width: pageHost.width
            height: pageHost.height
            visible: root.editorMode || root._editorSwapActive
            opacity: !root._editorSwapActive ? (root.editorMode ? 1 : 0)
                : (root.editorMode ? root.editorSlideProgress : 1 - root.editorSlideProgress)
            enabled: root.interactive && root.editorMode
            contentWidth: width
            contentHeight: editorCol.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            readonly property var activeProfile: root.editingProfile || root._displayEditingProfile

            Column {
                id: editorCol
                x: 12
                y: 12
                width: editorScroll.width - 24
                spacing: 6

                Item {
                    width: parent.width
                    height: 30

                    Rectangle {
                        anchors.fill: parent; radius: 4
                        color: editorBackHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }

                    Item {
                        x: 8; anchors.verticalCenter: parent.verticalCenter; width: 12; height: 12
                        Image { id: editorBackImg; anchors.fill: parent; source: "icons/chevron-left.svg"; fillMode: Image.PreserveAspectFit; visible: false }
                        MultiEffect {
                            anchors.fill: editorBackImg; source: editorBackImg; colorization: 1
                            colorizationColor: editorBackHover.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                            Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
                        }
                    }

                    Text {
                        x: 26; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 34
                        text: editorScroll.activeProfile ? String(editorScroll.activeProfile.name || "") : Services.Tr.q("sidebar.network.editProfile")
                        color: editorBackHover.hovered ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                        font.pixelSize: 12; font.weight: Font.DemiBold; elide: Text.ElideRight
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }

                    ClickFlash { id: editorBackFlash; anchors.fill: parent; radius: 4; surfaceColor: LazerTheme.settingsSection }
                    HoverHandler { id: editorBackHover; enabled: editorScroll.enabled }
                    TapHandler { enabled: editorScroll.enabled; onTapped: { editorBackFlash.restart(); root.closeProfileEditor() } }
                }

                LazerSettingsRow {
                    width: parent.width
                    labelText: Services.Tr.q("sidebar.network.autoconnect")
                    currentValue: root.editAutoconnect
                    LazerSettingsToggle { checked: root.editAutoconnect; onToggled: function(next) { root.editAutoconnect = next } }
                }

                Rectangle {
                    width: parent.width; height: 44; radius: 6; color: LazerTheme.settingsCard
                    Text { anchors.left: parent.left; anchors.leftMargin: 12; anchors.verticalCenter: parent.verticalCenter; text: Services.Tr.q("sidebar.network.ipv4Method"); color: LazerTheme.textPrimary; font.pixelSize: 12 }
                    Row {
                        anchors.right: parent.right; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter; spacing: 4
                        Repeater {
                            model: [
                                { key: "auto", label: Services.Tr.q("popup.network.dhcp") },
                                { key: "manual", label: Services.Tr.q("popup.network.manual") }
                            ]
                            delegate: Rectangle {
                                id: methodChip
                                required property var modelData
                                readonly property bool selected: root.editIp4Method === methodChip.modelData.key
                                width: Math.max(54, methodLabel.implicitWidth + 16); height: 28; radius: 4
                                color: methodChip.selected ? LazerTheme.settingsSelected : (methodHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.settingsTrack)
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                Text { id: methodLabel; anchors.centerIn: parent; text: methodChip.modelData.label; color: methodChip.selected ? LazerTheme.textPrimary : LazerTheme.textMuted; font.pixelSize: 11; font.bold: methodChip.selected }
                                ClickFlash { id: methodFlash; anchors.fill: parent; radius: 4; surfaceColor: LazerTheme.settingsCard }
                                HoverHandler { id: methodHover; enabled: editorScroll.enabled }
                                TapHandler { enabled: editorScroll.enabled; onTapped: { methodFlash.restart(); root.editIp4Method = methodChip.modelData.key } }
                            }
                        }
                    }
                }

                Item {
                    id: manualIpDrawer
                    width: parent.width
                    readonly property bool open: root.editIp4Method === "manual"
                    readonly property real targetHeight: open ? manualIpCol.implicitHeight : 0
                    height: targetHeight; visible: open || height > 0.5; clip: true
                    Behavior on height { enabled: !MotionTokens.reducedMotion; NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic } }

                    Column {
                        id: manualIpCol
                        width: parent.width; spacing: 6
                        LazerSettingsRow {
                            width: parent.width; labelText: Services.Tr.q("popup.network.ipAddress")
                            LazerSettingsTextField {
                                id: editIpField; text: root.editIp4Addresses; placeholderText: Services.Tr.q("sidebar.network.addressPlaceholder")
                                onTextCommitted: function(v) { root.editIp4Addresses = v }
                                Connections { target: editIpField.editorItem; function onTextChanged() { root.editIp4Addresses = editIpField.editorItem.text } }
                            }
                        }
                        LazerSettingsRow {
                            width: parent.width; labelText: Services.Tr.q("popup.network.gateway")
                            LazerSettingsTextField {
                                id: editGwField; text: root.editIp4Gateway; placeholderText: Services.Tr.q("sidebar.network.gatewayPlaceholder")
                                onTextCommitted: function(v) { root.editIp4Gateway = v }
                                Connections { target: editGwField.editorItem; function onTextChanged() { root.editIp4Gateway = editGwField.editorItem.text } }
                            }
                        }
                    }
                }

                LazerSettingsRow {
                    width: parent.width; labelText: Services.Tr.q("popup.network.dns")
                    LazerSettingsTextField {
                        id: editDnsField; text: root.editIp4Dns; placeholderText: Services.Tr.q("sidebar.network.dnsPlaceholder")
                        onTextCommitted: function(v) { root.editIp4Dns = v }
                        Connections { target: editDnsField.editorItem; function onTextChanged() { root.editIp4Dns = editDnsField.editorItem.text } }
                    }
                }

                Text {
                    width: parent.width; visible: root.profileSaveError !== ""; height: visible ? implicitHeight + 4 : 0
                    horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                    text: Services.Tr.q(root.profileSaveError); color: LazerTheme.errorColor; font.pixelSize: 11
                }

                LazerSettingsActionButton {
                    width: parent.width
                    enabled: !root.profileSaving && (root.editIp4Method !== "manual" || root.editIp4Addresses.trim() !== "")
                    busy: root.profileSaving
                    iconSource: Qt.resolvedUrl("icons/check.svg")
                    labelText: root.profileSaving ? Services.Tr.q("sidebar.network.saving") : Services.Tr.q("sidebar.network.save")
                    onActivated: root.submitProfileEdit()
                }

                LazerSettingsActionButton {
                    width: parent.width; danger: true
                    enabled: !root.profileSaving && editorScroll.activeProfile !== null
                    iconSource: Qt.resolvedUrl("icons/close.svg")
                    iconColor: LazerTheme.errorColor
                    labelText: Services.Tr.q("sidebar.network.deleteProfile")
                    onActivated: {
                        if (root.networkService && editorScroll.activeProfile)
                            root.networkService.deleteProfileByUuid(editorScroll.activeProfile.uuid)
                        root.closeProfileEditor()
                    }
                }
            }
        }
    }
}
