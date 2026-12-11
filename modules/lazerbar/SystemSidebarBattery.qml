import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services
import "../../services/battery/BatteryLogic.js" as BatteryLogic

// Right system sidebar battery page: live telemetry, UPower battery health
// metrics (capacity, cycles, Wh, voltage, model), lid-sleep toggle, and
// 6h / 24h / 7d SVG charge history curve.
Item {
    id: root

    property var batteryService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false
    property real waveProgress: 1
    property int waveDirection: 1

    property string activeTab: "overview"
    property string _outgoingTab: ""
    property bool _tabSwapActive: false
    property real tabSlideProgress: 1
    property int tabSlideSign: 1
    readonly property real tabSlideDistance: Math.max(tabViewport.width, 320)

    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale

    readonly property bool available: root.batteryService ? root.batteryService.available === true : false
    readonly property bool ready: root.batteryService ? root.batteryService.ready === true : false
    readonly property int percentage: root.batteryService ? Number(root.batteryService.percentage) || 0 : 0
    readonly property bool charging: root.batteryService ? root.batteryService.charging === true : false
    readonly property bool full: root.batteryService ? root.batteryService.full === true : false
    readonly property bool pluggedIn: root.batteryService ? root.batteryService.pluggedIn === true : false
    readonly property bool low: root.batteryService ? root.batteryService.low === true : false
    readonly property bool critical: root.batteryService ? root.batteryService.critical === true : false
    readonly property real chargeRate: root.batteryService ? Number(root.batteryService.chargeRate) || 0 : 0
    readonly property real dischargeRate: root.batteryService ? Number(root.batteryService.dischargeRate) || 0 : 0
    readonly property real timeToEmpty: root.batteryService ? Number(root.batteryService.timeToEmpty) || 0 : 0
    readonly property real timeToFull: root.batteryService ? Number(root.batteryService.timeToFull) || 0 : 0

    readonly property var healthInfo: root.batteryService && root.batteryService.healthInfo
        ? root.batteryService.healthInfo : ({})
    readonly property real healthPct: Math.max(0, Math.min(100, Number(healthInfo.capacity) || 0))
    readonly property color healthColor: healthPct >= 80
        ? LazerTheme.osuGreen
        : (healthPct >= 60 ? LazerTheme.barPowerAccent : LazerTheme.errorColor)

    readonly property color levelColor: (root.charging || root.pluggedIn)
        ? LazerTheme.barPowerAccent
        : ((root.low || root.critical) ? LazerTheme.errorColor : LazerTheme.accentColor)

    readonly property var historyPoints: root.batteryService && root.batteryService.historyPoints
        ? root.batteryService.historyPoints : []
    readonly property int historySpan: root.batteryService ? Number(root.batteryService.historySpanSeconds) || 86400 : 86400
    readonly property bool historyLoading: root.batteryService ? root.batteryService.historyLoading === true : false

    readonly property int activeTabIndex: activeTab === "history" ? 1 : 0
    readonly property var tabModel: [
        { key: "overview", label: Services.Tr.q("sidebar.battery.overview") },
        { key: "history", label: Services.Tr.q("sidebar.battery.history") }
    ]

    readonly property var spanOptions: [
        { seconds: 21600, label: Services.Tr.q("sidebar.battery.span6h") },
        { seconds: 86400, label: Services.Tr.q("sidebar.battery.span24h") },
        { seconds: 604800, label: Services.Tr.q("sidebar.battery.span7d") }
    ]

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
        root.tabSlideSign = nextKey === "history" ? 1 : -1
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

    function formatDuration(seconds) {
        var s = Math.round(Number(seconds) || 0)
        if (s <= 0)
            return ""
        var h = Math.floor(s / 3600)
        var m = Math.floor((s % 3600) / 60)
        if (h > 0)
            return h + "h " + m + "m"
        return m + "m"
    }

    function stateText() {
        if (!root.available)
            return Services.Tr.q("widget.battery.none")
        if (!root.ready)
            return Services.Tr.q("common.unknown")
        if (root.charging)
            return Services.Tr.q("widget.battery.charging")
        if (root.full)
            return Services.Tr.q("widget.battery.full")
        if (root.pluggedIn)
            return Services.Tr.q("widget.battery.plugged")
        if (root.critical)
            return Services.Tr.q("widget.battery.critical")
        if (root.low)
            return Services.Tr.q("widget.battery.low")
        return Services.Tr.q("sidebar.battery.discharging")
    }

    function historyMinMax() {
        var pts = root.historyPoints
        if (!pts || pts.length === 0)
            return { min: -1, max: -1, firstTs: 0, midTs: 0, lastTs: 0 }
        var lo = 100
        var hi = 0
        for (var i = 0; i < pts.length; i++) {
            var v = pts[i].value
            if (v < lo) lo = v
            if (v > hi) hi = v
        }
        var firstTs = pts[0].ts
        var lastTs = pts[pts.length - 1].ts
        return {
            min: Math.round(lo),
            max: Math.round(hi),
            firstTs: firstTs,
            midTs: Math.round((firstTs + lastTs) / 2),
            lastTs: lastTs
        }
    }

    function beginSession() {
        tabSlideMotion.stop()
        root._outgoingTab = ""
        root._tabSwapActive = false
        root.tabSlideProgress = 1
        if (root.activePage && root.batteryService && typeof root.batteryService.refreshDetails === "function")
            root.batteryService.refreshDetails()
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
        if (root.activeTab === "history")
            historyScroll.forceActiveFocus()
        else
            overviewScroll.forceActiveFocus()
    }

    onActivePageChanged: {
        if (activePage && root.batteryService && typeof root.batteryService.refreshDetails === "function")
            root.batteryService.refreshDetails()
    }

    // Single clock driving Overview <-> History horizontal tab slide.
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

    // Segmented Overview / History tab strip over the pinned rail backing.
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
                id: batTab
                required property int index
                required property var modelData
                readonly property bool selected: root.activeTab === batTab.modelData.key
                x: batTab.index * tabBand.tabWidth
                width: tabBand.tabWidth
                height: tabBand.height

                Rectangle {
                    anchors.fill: parent
                    radius: 0
                    color: tabHover.hovered && !batTab.selected
                        ? LazerTheme.settingsRowHover
                        : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                Text {
                    anchors.centerIn: parent
                    text: batTab.modelData.label
                    color: batTab.selected || tabHover.hovered
                        ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                    font.pixelSize: 11
                    font.bold: batTab.selected
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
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
                        root.switchTab(batTab.modelData.key)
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

    // Clipped horizontal slide host for Overview and History tabs.
    Item {
        id: tabViewport
        anchors.top: tabBand.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        clip: true

        // Overview tab: live charge card, battery health metrics card, and lid toggle.
        Flickable {
            id: overviewScroll
            x: root.tabX("overview")
            y: 0
            width: tabViewport.width
            height: tabViewport.height
            visible: root.tabVisible("overview")
            opacity: root.tabOpacity("overview")
            enabled: root.interactive && root.activeTab === "overview"
            contentWidth: width
            contentHeight: overviewCol.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            Column {
                id: overviewCol
                x: 12
                y: 12
                width: overviewScroll.width - 24
                spacing: 8

                // Live charge & power rate hero card.
                Rectangle {
                    width: parent.width
                    height: heroCol.implicitHeight + 22
                    radius: 6
                    color: LazerTheme.settingsCard
                    opacity: Logic.staggerEase(root.waveProgress, 1)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
                    }
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                    Column {
                        id: heroCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 11
                        spacing: 8

                        Item {
                            width: parent.width
                            height: 28

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.ready ? (root.percentage + "%") : "--%"
                                color: LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(24 * root.monoScale)
                                font.bold: true
                            }

                            Column {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 1

                                Text {
                                    anchors.right: parent.right
                                    text: root.stateText()
                                    color: root.levelColor
                                    font.pixelSize: 11
                                    font.weight: Font.DemiBold
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                Text {
                                    anchors.right: parent.right
                                    readonly property string dur: root.charging
                                        ? root.formatDuration(root.timeToFull)
                                        : root.formatDuration(root.timeToEmpty)
                                    readonly property real watts: root.charging ? root.chargeRate : root.dischargeRate
                                    visible: dur !== "" || watts > 0.05
                                    text: {
                                        var parts = []
                                        if (watts > 0.05)
                                            parts.push((root.charging ? "+" : "-") + watts.toFixed(1) + " W")
                                        if (dur !== "")
                                            parts.push(dur)
                                        return parts.join(" · ")
                                    }
                                    color: LazerTheme.textMuted
                                    font.family: root.monoFamily
                                    font.pixelSize: Math.round(10 * root.monoScale)
                                }
                            }
                        }

                        // Level bar using theme track token.
                        Rectangle {
                            width: parent.width
                            height: 6
                            radius: 3
                            color: LazerTheme.settingsTrack
                            clip: true

                            Rectangle {
                                width: parent.width * Math.max(0, Math.min(1, root.percentage / 100))
                                height: parent.height
                                radius: 3
                                color: root.levelColor
                                Behavior on width {
                                    enabled: !MotionTokens.reducedMotion
                                    NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuint }
                                }
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }
                        }
                    }
                }

                // Battery health & hardware diagnostics card.
                Rectangle {
                    width: parent.width
                    height: healthCol.implicitHeight + 22
                    visible: root.available
                    radius: 6
                    color: LazerTheme.settingsCard
                    opacity: Logic.staggerEase(root.waveProgress, 2)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                    }
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                    Column {
                        id: healthCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 11
                        spacing: 7

                        Item {
                            width: parent.width
                            height: 18

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("sidebar.battery.health")
                                color: LazerTheme.textPrimary
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                            }

                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.healthPct > 0 ? root.healthPct.toFixed(1) + "%" : "—"
                                color: root.healthPct > 0 ? root.healthColor : LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(12 * root.monoScale)
                                font.bold: true
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }
                        }

                        // Health capacity bar.
                        Rectangle {
                            width: parent.width
                            height: 5
                            radius: 2.5
                            color: LazerTheme.settingsTrack
                            clip: true

                            Rectangle {
                                width: parent.width * Math.max(0, Math.min(1, root.healthPct / 100))
                                height: parent.height
                                radius: 2.5
                                color: root.healthColor
                                Behavior on width {
                                    enabled: !MotionTokens.reducedMotion
                                    NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuint }
                                }
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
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
                                text: Services.Tr.q("sidebar.battery.fullVsDesign")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: (Number(root.healthInfo.energyFull) > 0 && Number(root.healthInfo.energyFullDesign) > 0)
                                    ? Number(root.healthInfo.energyFull).toFixed(1) + " / " + Number(root.healthInfo.energyFullDesign).toFixed(1) + " Wh"
                                    : "—"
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
                                text: Services.Tr.q("sidebar.battery.cycles")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Number(root.healthInfo.cycles) >= 0 ? String(root.healthInfo.cycles) : "—"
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
                                text: Services.Tr.q("sidebar.battery.voltage")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Number(root.healthInfo.voltage) > 0
                                    ? Number(root.healthInfo.voltage).toFixed(2) + " V"
                                        + (Number(root.healthInfo.voltageMinDesign) > 0
                                            ? " (" + Number(root.healthInfo.voltageMinDesign).toFixed(2) + " V)" : "")
                                    : "—"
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
                                text: Services.Tr.q("sidebar.battery.model")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width * 0.65
                                horizontalAlignment: Text.AlignRight
                                elide: Text.ElideRight
                                text: {
                                    var v = String(root.healthInfo.vendor || "").trim()
                                    var m = String(root.healthInfo.model || "").trim()
                                    var joined = (v + " " + m).trim()
                                    return joined !== "" ? joined : "—"
                                }
                                color: LazerTheme.textPrimary
                                font.pixelSize: 11
                            }
                        }

                        Item {
                            width: parent.width
                            height: 16
                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("sidebar.battery.technology")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: String(root.healthInfo.technology || "") || "—"
                                color: LazerTheme.textPrimary
                                font.pixelSize: 11
                            }
                        }
                    }
                }

                // Lid close sleep toggle matching the battery hover popup.
                Item {
                    width: parent.width
                    height: lidRow.height
                    opacity: Logic.staggerEase(root.waveProgress, 3)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3, 28)
                    }

                    LazerSettingsRow {
                        id: lidRow
                        width: parent.width
                        labelText: Services.Tr.q("popup.battery.lidSleep")
                        currentValue: Services.LidService.enabled

                        LazerSettingsToggle {
                            checked: Services.LidService.enabled
                            onToggled: function(value) { Services.LidService.setEnabled(value) }
                        }
                    }
                }
            }
        }

        // History tab: 6h / 24h / 7d charge curve rendered via crisp vector SVG.
        Flickable {
            id: historyScroll
            x: root.tabX("history")
            y: 0
            width: tabViewport.width
            height: tabViewport.height
            visible: root.tabVisible("history")
            opacity: root.tabOpacity("history")
            enabled: root.interactive && root.activeTab === "history"
            contentWidth: width
            contentHeight: historyCol.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            readonly property var stats: root.historyMinMax()

            Column {
                id: historyCol
                x: 12
                y: 12
                width: historyScroll.width - 24
                spacing: 8

                // Time-span segmented buttons (6h / 24h / 7d).
                Row {
                    width: parent.width
                    spacing: 6
                    opacity: Logic.staggerEase(root.waveProgress, 1)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
                    }

                    Repeater {
                        model: root.spanOptions

                        delegate: Rectangle {
                            id: spanBtn
                            required property var modelData
                            readonly property bool selected: root.historySpan === spanBtn.modelData.seconds
                            width: (historyCol.width - 12) / 3
                            height: 30
                            radius: 4
                            color: spanBtn.selected
                                ? LazerTheme.settingsSelected
                                : (spanHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.settingsCard)
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                            Text {
                                anchors.centerIn: parent
                                text: spanBtn.modelData.label
                                color: spanBtn.selected || spanHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(11 * root.monoScale)
                                font.bold: spanBtn.selected
                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }

                            ClickFlash {
                                id: spanFlash
                                anchors.fill: parent
                                radius: 4
                                surfaceColor: LazerTheme.settingsSection
                            }

                            HoverHandler { id: spanHover; enabled: historyScroll.enabled }
                            TapHandler {
                                enabled: historyScroll.enabled
                                onTapped: {
                                    spanFlash.restart()
                                    if (root.batteryService)
                                        root.batteryService.setHistorySpan(spanBtn.modelData.seconds)
                                }
                            }
                        }
                    }
                }

                // Vector SVG charge history chart card.
                Rectangle {
                    width: parent.width
                    height: chartCol.implicitHeight + 20
                    radius: 6
                    color: LazerTheme.settingsCard
                    opacity: Logic.staggerEase(root.waveProgress, 2)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                    }

                    Column {
                        id: chartCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 6

                        Item {
                            width: parent.width
                            height: 16

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("sidebar.battery.chargeHistory")
                                color: LazerTheme.textPrimary
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                            }

                            Row {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 10

                                Row {
                                    spacing: 4
                                    Rectangle {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 8
                                        height: 3
                                        radius: 1.5
                                        color: LazerTheme.barPowerAccent
                                    }
                                    Text {
                                        text: Services.Tr.q("widget.battery.charging")
                                        color: LazerTheme.textMuted
                                        font.pixelSize: 10
                                    }
                                }

                                Row {
                                    spacing: 4
                                    Rectangle {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 8
                                        height: 3
                                        radius: 1.5
                                        color: LazerTheme.accentColor
                                    }
                                    Text {
                                        text: Services.Tr.q("sidebar.battery.discharging")
                                        color: LazerTheme.textMuted
                                        font.pixelSize: 10
                                    }
                                }
                            }
                        }

                        // Chart area: Y-axis labels + crisp SVG curve image.
                        Item {
                            width: parent.width
                            height: 154

                            Column {
                                id: yAxis
                                anchors.left: parent.left
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                width: 32

                                Text {
                                    width: parent.width
                                    height: parent.height / 3
                                    verticalAlignment: Text.AlignTop
                                    text: "100%"
                                    color: LazerTheme.textMuted
                                    font.family: root.monoFamily
                                    font.pixelSize: Math.round(9 * root.monoScale)
                                }
                                Text {
                                    width: parent.width
                                    height: parent.height / 3
                                    verticalAlignment: Text.AlignVCenter
                                    text: "50%"
                                    color: LazerTheme.textMuted
                                    font.family: root.monoFamily
                                    font.pixelSize: Math.round(9 * root.monoScale)
                                }
                                Text {
                                    width: parent.width
                                    height: parent.height / 3
                                    verticalAlignment: Text.AlignBottom
                                    text: "0%"
                                    color: LazerTheme.textMuted
                                    font.family: root.monoFamily
                                    font.pixelSize: Math.round(9 * root.monoScale)
                                }
                            }

                            Image {
                                id: chartImage
                                anchors.left: yAxis.right
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                asynchronous: false
                                smooth: true
                                visible: root.historyPoints.length > 0
                                source: root.historyPoints.length > 0
                                    ? BatteryLogic.buildHistorySvg(
                                        root.historyPoints,
                                        Math.max(180, width),
                                        Math.max(100, height),
                                        {
                                            gridColor: String(LazerTheme.divider),
                                            dischargeColor: String(LazerTheme.accentColor),
                                            chargeColor: String(LazerTheme.barPowerAccent)
                                        })
                                    : ""
                            }

                            Text {
                                anchors.left: yAxis.right
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                horizontalAlignment: Text.AlignHCenter
                                visible: root.historyPoints.length === 0
                                text: root.historyLoading
                                    ? Services.Tr.q("sidebar.battery.loadingHistory")
                                    : Services.Tr.q("sidebar.battery.noHistory")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                        }

                        // X-axis time markers.
                        Item {
                            width: parent.width - 32
                            x: 32
                            height: 14
                            visible: root.historyPoints.length >= 2

                            Text {
                                anchors.left: parent.left
                                text: BatteryLogic.formatHistoryTime(historyScroll.stats.firstTs, root.historySpan)
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(9 * root.monoScale)
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: BatteryLogic.formatHistoryTime(historyScroll.stats.midTs, root.historySpan)
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(9 * root.monoScale)
                            }
                            Text {
                                anchors.right: parent.right
                                text: BatteryLogic.formatHistoryTime(historyScroll.stats.lastTs, root.historySpan)
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(9 * root.monoScale)
                            }
                        }

                        // Min / Max / Sample count footer.
                        Item {
                            width: parent.width
                            height: 18
                            visible: root.historyPoints.length > 0

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("sidebar.battery.minMax", {
                                    min: historyScroll.stats.min,
                                    max: historyScroll.stats.max
                                })
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(10 * root.monoScale)
                            }

                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.n("sidebar.battery.samples", root.historyPoints.length)
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(10 * root.monoScale)
                            }
                        }
                    }
                }

                LazerSettingsActionButton {
                    width: parent.width
                    busy: root.historyLoading
                    labelText: Services.Tr.q("sidebar.battery.refresh")
                    opacity: Logic.staggerEase(root.waveProgress, 3)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3, 28)
                    }
                    onActivated: {
                        if (root.batteryService && typeof root.batteryService.refreshDetails === "function")
                            root.batteryService.refreshDetails()
                    }
                }
            }
        }
    }
}
