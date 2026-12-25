import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services
import "../../services/battery/BatteryLogic.js" as BatteryLogic

// Right system sidebar battery page: flat scrollable layout with collapsible
// sections for live telemetry, UPower health metrics, SVG charge history curve,
// and power options (lid sleep).
Item {
    id: root

    property var batteryService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false
    property real waveProgress: 1
    property int waveDirection: 1
    property var sectionOrder: ["health", "history", "power"]
    property alias sectionHost: sectionHost

    signal sectionOrderEdited(var nextOrder)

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

    readonly property var spanOptions: [
        { seconds: 21600, label: Services.Tr.q("sidebar.battery.span6h") },
        { seconds: 86400, label: Services.Tr.q("sidebar.battery.span24h") },
        { seconds: 604800, label: Services.Tr.q("sidebar.battery.span7d") }
    ]

    function spanLabelFor(sec) {
        if (sec <= 21600) return Services.Tr.q("sidebar.battery.span6h")
        if (sec >= 604800) return Services.Tr.q("sidebar.battery.span7d")
        return Services.Tr.q("sidebar.battery.span24h")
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
        if (root.activePage && root.batteryService && typeof root.batteryService.refreshDetails === "function")
            root.batteryService.refreshDetails()
    }

    function endSession() {}

    function focusPrimary() {
        if (root.interactive && root.contentReady)
            scrollView.forceActiveFocus()
    }

    function scrollToSection(key) {
        sectionHost.expandSection(key)
        var target = sectionHost.y + sectionHost.yForSection(key) - 8
        var maxY = Math.max(0, scrollView.contentHeight - scrollView.height)
        var clamped = Math.max(0, Math.min(maxY, target))
        if (MotionTokens.reducedMotion) {
            scrollView.contentY = clamped
            return
        }
        scrollAnim.stop()
        scrollAnim.to = clamped
        scrollAnim.restart()
    }

    function collapseSection(key) {
        sectionHost.collapseSection(key)
    }

    NumberAnimation {
        id: scrollAnim
        target: scrollView
        property: "contentY"
        duration: MotionTokens.settingsScroll
        easing.type: Easing.OutQuint
    }

    onActivePageChanged: {
        if (activePage && root.batteryService && typeof root.batteryService.refreshDetails === "function")
            root.batteryService.refreshDetails()
    }

    // Flat scrollable body starting directly below the pinned title band.
    Flickable {
        id: scrollView
        anchors.fill: parent
        contentWidth: width
        contentHeight: mainCol.implicitHeight + 24
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        interactive: root.interactive && contentHeight > height

        readonly property var stats: root.historyMinMax()

        Column {
            id: mainCol
            x: 12
            y: 12
            width: scrollView.width - 24
            spacing: 10

            // Live charge & power rate hero card.
            Rectangle {
                width: parent.width
                height: heroCol.implicitHeight + 22
                radius: 6
                color: LazerTheme.settingsCard
                opacity: Logic.staggerEase(root.waveProgress, 0)
                transform: Translate {
                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 0, 20)
                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 0, 28)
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

            // Draggable & collapsible section stack.
            SidebarSectionHost {
                id: sectionHost
                width: parent.width
                spacing: 10
                sectionOrder: root.sectionOrder
                onOrderChanged: function (nextOrder) { root.sectionOrderEdited(nextOrder) }

                // Collapsible Section 1: Battery Health & Hardware Diagnostics.
                SidebarCollapsibleSection {
                    sectionKey: "health"
                    iconSource: Logic.sectionIconFor("battery", "health")
                    draggable: true
                    width: sectionHost.width
                    visible: root.available
                    interactive: root.interactive
                    title: Services.Tr.q("sidebar.battery.health")
                    // No right readout: the health percentage is a value row
                    // inside the card now, labelling its own bar.
                    opacity: Logic.staggerEase(root.waveProgress, 1)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
                    }

                Rectangle {
                    width: parent.width
                    height: healthCol.implicitHeight + 20
                    radius: 6
                    color: LazerTheme.settingsCard
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                    Column {
                        id: healthCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 7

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

                        Item {
                            width: parent.width
                            height: 16
                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("sidebar.battery.health")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.healthPct > 0 ? root.healthPct.toFixed(1) + "%" : "—"
                                color: root.healthColor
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
            }

            // Collapsible Section 2: Charge History Curve (6h / 24h / 7d).
            SidebarCollapsibleSection {
                sectionKey: "history"
                iconSource: Logic.sectionIconFor("battery", "history")
                draggable: true
                width: sectionHost.width
                visible: root.available
                interactive: root.interactive
                title: Services.Tr.q("sidebar.battery.chargeHistory")
                // No right readout: the span selector below already marks
                // the current span.
                opacity: Logic.staggerEase(root.waveProgress, 2)
                transform: Translate {
                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                }

                // Time-span segmented buttons (6h / 24h / 7d). Split the row's
                // own width so the three buttons plus gaps end flush with the
                // chart card below, which shares the same parent width.
                Row {
                    id: spanRow
                    width: parent.width
                    spacing: 6

                    Repeater {
                        model: root.spanOptions

                        delegate: Rectangle {
                            id: spanBtn
                            required property var modelData
                            readonly property bool selected: root.historySpan === spanBtn.modelData.seconds
                            width: (spanRow.width - 2 * spanRow.spacing) / 3
                            height: 28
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

                            HoverHandler { id: spanHover; enabled: root.interactive }
                            TapHandler {
                                enabled: root.interactive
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

                            Row {
                                anchors.left: parent.left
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

                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                visible: root.historyPoints.length > 0
                                text: Services.Tr.n("sidebar.battery.samples", root.historyPoints.length)
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(10 * root.monoScale)
                            }
                        }

                        Item {
                            width: parent.width
                            height: 148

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

                        Item {
                            width: parent.width - 32
                            x: 32
                            height: 14
                            visible: root.historyPoints.length >= 2

                            Text {
                                anchors.left: parent.left
                                text: BatteryLogic.formatHistoryTime(scrollView.stats.firstTs, root.historySpan)
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(9 * root.monoScale)
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: BatteryLogic.formatHistoryTime(scrollView.stats.midTs, root.historySpan)
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(9 * root.monoScale)
                            }
                            Text {
                                anchors.right: parent.right
                                text: BatteryLogic.formatHistoryTime(scrollView.stats.lastTs, root.historySpan)
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(9 * root.monoScale)
                            }
                        }

                        Item {
                            width: parent.width
                            height: 16
                            visible: root.historyPoints.length > 0

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("sidebar.battery.minMax", {
                                    min: scrollView.stats.min,
                                    max: scrollView.stats.max
                                })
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
                    iconSource: Qt.resolvedUrl("icons/undo.svg")
                    labelText: Services.Tr.q("sidebar.battery.refresh")
                    onActivated: {
                        if (root.batteryService && typeof root.batteryService.refreshDetails === "function")
                            root.batteryService.refreshDetails()
                    }
                }
            }

            // Collapsible Section 3: Power Options (Lid close sleep).
            SidebarCollapsibleSection {
                sectionKey: "power"
                iconSource: Logic.sectionIconFor("battery", "power")
                draggable: true
                width: sectionHost.width
                interactive: root.interactive
                title: Services.Tr.q("sidebar.battery.powerOptions")
                opacity: Logic.staggerEase(root.waveProgress, 3)
                transform: Translate {
                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3, 20)
                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3, 28)
                }

                // Same two-line lid row as the battery hover menu, shared
                // component so the wording and hierarchy cannot drift.
                LidPolicyRow {
                    width: parent.width
                }

                // Visual power-saving (reduced motion) policy + battery effects toggle.
                Rectangle {
                    width: parent.width
                    height: powerSaveCol.implicitHeight + 20
                    radius: 6
                    color: LazerTheme.settingsCard
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                    Column {
                        id: powerSaveCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 8

                        readonly property string currentMode: Services.SettingsService && Services.SettingsService.appearance
                            ? String(Services.SettingsService.appearance.reducedMotionMode || "off") : "off"

                        Item {
                            width: parent.width
                            height: 16

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("sidebar.battery.powerSaveMode")
                                color: LazerTheme.textPrimary
                                font.pixelSize: 12
                            }

                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: {
                                    if (powerSaveCol.currentMode === "on")
                                        return Services.Tr.q("sidebar.battery.powerSaveOn")
                                    if (powerSaveCol.currentMode === "auto")
                                        return MotionTokens.reducedMotion
                                            ? Services.Tr.q("sidebar.battery.powerSaveActive")
                                            : Services.Tr.q("sidebar.battery.powerSaveStandby")
                                    return Services.Tr.q("sidebar.battery.powerSaveOff")
                                }
                                color: MotionTokens.reducedMotion ? LazerTheme.accentColor : LazerTheme.textMuted
                                font.pixelSize: 10
                                font.weight: Font.DemiBold
                            }
                        }

                        Row {
                            id: powerSaveRow
                            width: parent.width
                            spacing: 6

                            Repeater {
                                model: [
                                    { value: "off", label: Services.Tr.q("sidebar.battery.powerSaveOff") },
                                    { value: "auto", label: Services.Tr.q("sidebar.battery.powerSaveAuto") },
                                    { value: "on", label: Services.Tr.q("sidebar.battery.powerSaveOn") }
                                ]

                                delegate: Rectangle {
                                    id: rmBtn
                                    required property var modelData
                                    readonly property bool selected: powerSaveCol.currentMode === rmBtn.modelData.value
                                    width: (powerSaveRow.width - 2 * powerSaveRow.spacing) / 3
                                    height: 26
                                    radius: 4
                                    color: rmBtn.selected
                                        ? LazerTheme.settingsSelected
                                        : (rmHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.settingsTrack)
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                                    Text {
                                        anchors.centerIn: parent
                                        text: rmBtn.modelData.label
                                        color: rmBtn.selected || rmHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
                                        font.pixelSize: 11
                                        font.bold: rmBtn.selected
                                    }

                                    ClickFlash {
                                        id: rmFlash
                                        anchors.fill: parent
                                        radius: 4
                                        surfaceColor: LazerTheme.settingsCard
                                    }

                                    HoverHandler { id: rmHover; enabled: root.interactive }
                                    TapHandler {
                                        enabled: root.interactive
                                        onTapped: {
                                            rmFlash.restart()
                                            Services.SettingsService.appearance.reducedMotionMode = rmBtn.modelData.value
                                            Services.SettingsService.save()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Suppress blur/glow/spectrum while on battery without overwriting AC preferences.
                Rectangle {
                    width: parent.width
                    height: 48
                    radius: 6
                    color: effectsHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    HoverHandler { id: effectsHover; blocking: false }

                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(0, parent.width - 12 - 12 - effectsToggle.width - 12)
                        spacing: 1

                        Text {
                            width: parent.width
                            text: Services.Tr.q("sidebar.battery.reduceEffectsOnBattery")
                            color: LazerTheme.textPrimary
                            font.pixelSize: 12
                            elide: Text.ElideRight
                            maximumLineCount: 1
                        }

                        Text {
                            width: parent.width
                            text: Services.Tr.q("sidebar.battery.reduceEffectsOnBattery.description")
                            color: LazerTheme.textMuted
                            font.pixelSize: 10
                            elide: Text.ElideRight
                            maximumLineCount: 1
                        }
                    }

                    LazerSettingsToggle {
                        id: effectsToggle
                        anchors.right: parent.right
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        checked: Services.SettingsService.power.reduceEffectsOnBattery === true
                        accessibleName: Services.Tr.q("sidebar.battery.reduceEffectsOnBattery")
                        onToggled: function(value) {
                            Services.SettingsService.power.reduceEffectsOnBattery = value === true
                            Services.SettingsService.save()
                        }
                    }
                }

                // System power-profiles-daemon switch (independent of AC state).
                Rectangle {
                    width: parent.width
                    height: profileCol.implicitHeight + 20
                    radius: 6
                    visible: Services.BatteryService.powerProfileAvailable
                    color: LazerTheme.settingsCard
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                    Column {
                        id: profileCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 8

                        readonly property string currentProfile: Services.BatteryService.powerProfile

                        Item {
                            width: parent.width
                            height: 16

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Services.Tr.q("sidebar.battery.systemPowerProfile")
                                color: LazerTheme.textPrimary
                                font.pixelSize: 12
                            }

                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: profileCol.currentProfile === "power-saver"
                                    ? Services.Tr.q("sidebar.battery.profileSaver")
                                    : (profileCol.currentProfile === "performance"
                                        ? Services.Tr.q("sidebar.battery.profilePerformance")
                                        : Services.Tr.q("sidebar.battery.profileBalanced"))
                                color: profileCol.currentProfile === "power-saver"
                                    ? LazerTheme.accentColor : LazerTheme.textMuted
                                font.pixelSize: 10
                                font.weight: Font.DemiBold
                            }
                        }

                        Row {
                            id: profileRow
                            width: parent.width
                            spacing: 6

                            Repeater {
                                model: [
                                    { value: "power-saver", label: Services.Tr.q("sidebar.battery.profileSaver") },
                                    { value: "balanced", label: Services.Tr.q("sidebar.battery.profileBalanced") },
                                    { value: "performance", label: Services.Tr.q("sidebar.battery.profilePerformance") }
                                ]

                                delegate: Rectangle {
                                    id: profBtn
                                    required property var modelData
                                    readonly property bool selected: profileCol.currentProfile === profBtn.modelData.value
                                    width: (profileRow.width - 2 * profileRow.spacing) / 3
                                    height: 26
                                    radius: 4
                                    color: profBtn.selected
                                        ? LazerTheme.settingsSelected
                                        : (profHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.settingsTrack)
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                                    Text {
                                        anchors.centerIn: parent
                                        text: profBtn.modelData.label
                                        color: profBtn.selected || profHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
                                        font.pixelSize: 11
                                        font.bold: profBtn.selected
                                    }

                                    ClickFlash {
                                        id: profFlash
                                        anchors.fill: parent
                                        radius: 4
                                        surfaceColor: LazerTheme.settingsCard
                                    }

                                    HoverHandler { id: profHover; enabled: root.interactive }
                                    TapHandler {
                                        enabled: root.interactive
                                        onTapped: {
                                            profFlash.restart()
                                            Services.BatteryService.setPowerProfile(profBtn.modelData.value)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Smart charge limiting, battery protection through UPower.
                ChargeLimitRow {
                    width: parent.width
                    enabled: !Services.BatteryService.chargeScheduleEnabled
                }

                // Custom ceiling: firmware thresholds are fixed on this
                // class of hardware, so the ceiling is emulated by toggling
                // the firmware limit at the crossing points (BatteryService).
                LazerSettingsRow {
                    width: parent.width
                    visible: Services.BatteryService.chargeThresholdSupported
                    readonly property bool blockedByManual: Services.BatteryService.chargeThresholdEnabled
                        && Services.BatteryService.chargeLimitPercent <= 0
                        && !Services.BatteryService.chargeScheduleEnabled
                    enabled: !blockedByManual
                    footerText: blockedByManual
                        ? Services.Tr.q("sidebar.battery.customChargeLimitBlocked") : ""
                    labelText: Services.BatteryService.chargeLimitPercent > 0
                        ? Services.Tr.q("sidebar.battery.chargeLimitValue", { "limit": Services.BatteryService.chargeLimitPercent })
                        : Services.Tr.q("sidebar.battery.customChargeLimit")
                    currentValue: Services.BatteryService.chargeLimitPercent

                    LazerSettingsSlider {
                        from: 60
                        to: 100
                        stepSize: 5
                        suffix: "%"
                        value: Services.BatteryService.chargeLimitPercent > 0
                            ? Services.BatteryService.chargeLimitPercent : 100
                        onValueModified: function(next) {
                            Services.BatteryService.setChargeLimitPercent(Math.round(next))
                        }
                    }
                }

                LazerSettingsActionButton {
                    width: parent.width
                    visible: Services.BatteryService.chargeLimitPercent > 0
                    iconSource: Qt.resolvedUrl("icons/undo.svg")
                    labelText: Services.Tr.q("sidebar.battery.customChargeLimitOff")
                    onActivated: Services.BatteryService.setChargeLimitPercent(0)
                }

                // Scheduled smart charging window toggle.
                Rectangle {
                    width: parent.width
                    height: 48
                    radius: 6
                    visible: Services.BatteryService.chargeThresholdSupported
                    color: schedHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    HoverHandler { id: schedHover; blocking: false }

                    readonly property bool sameEdge: Services.BatteryService.chargeScheduleStart === Services.BatteryService.chargeScheduleEnd
                    readonly property string subtitleText: {
                        var svc = Services.BatteryService
                        if (!svc.chargeScheduleEnabled)
                            return Services.Tr.q("sidebar.battery.chargeScheduleHint")
                        if (sameEdge)
                            return Services.Tr.q("sidebar.battery.chargeScheduleSameEdge")
                        if (svc.chargeScheduleInWindow)
                            return Services.Tr.q("sidebar.battery.chargeScheduleInWindow", {
                                start: svc.chargeScheduleStart,
                                end: svc.chargeScheduleEnd
                            })
                        return Services.Tr.q("sidebar.battery.chargeScheduleOutside", {
                            start: svc.chargeScheduleStart,
                            end: svc.chargeScheduleEnd
                        })
                    }

                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(0, parent.width - 12 - 12 - schedToggle.width - 12)
                        spacing: 1

                        Text {
                            width: parent.width
                            text: Services.Tr.q("sidebar.battery.chargeSchedule")
                            color: LazerTheme.textPrimary
                            font.pixelSize: 12
                            elide: Text.ElideRight
                            maximumLineCount: 1
                        }

                        Text {
                            width: parent.width
                            text: parent.parent.subtitleText
                            color: LazerTheme.textMuted
                            font.pixelSize: 10
                            elide: Text.ElideRight
                            maximumLineCount: 1
                        }
                    }

                    LazerSettingsToggle {
                        id: schedToggle
                        anchors.right: parent.right
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        checked: Services.BatteryService.chargeScheduleEnabled
                        accessibleName: Services.Tr.q("sidebar.battery.chargeSchedule")
                        onToggled: function(value) {
                            Services.BatteryService.setChargeSchedule(
                                value === true,
                                Services.BatteryService.chargeScheduleStart,
                                Services.BatteryService.chargeScheduleEnd)
                        }
                    }
                }

                // Scheduled smart charging start/end window picker.
                Rectangle {
                    width: parent.width
                    height: schedPickRow.implicitHeight + 20
                    radius: 6
                    visible: Services.BatteryService.chargeThresholdSupported && Services.BatteryService.chargeScheduleEnabled
                    color: LazerTheme.settingsCard

                    Row {
                        id: schedPickRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 10

                        Repeater {
                            model: [
                                { key: "start", label: Services.Tr.q("sidebar.battery.chargeScheduleStart"), val: Services.BatteryService.chargeScheduleStart },
                                { key: "end", label: Services.Tr.q("sidebar.battery.chargeScheduleEnd"), val: Services.BatteryService.chargeScheduleEnd }
                            ]

                            delegate: Column {
                                id: schedCol
                                required property var modelData
                                width: (schedPickRow.width - schedPickRow.spacing) / 2
                                spacing: 6

                                Text {
                                    text: schedCol.modelData.label
                                    color: LazerTheme.textMuted
                                    font.pixelSize: 10
                                }

                                LazerSettingsTextField {
                                    width: parent.width
                                    text: schedCol.modelData.val
                                    placeholderText: schedCol.modelData.key === "start" ? "22:00" : "07:00"
                                    onTextCommitted: function(committed) {
                                        var svc = Services.BatteryService
                                        var s = schedCol.modelData.key === "start"
                                            ? BatteryLogic.normalizeScheduleTime(committed, svc.chargeScheduleStart)
                                            : svc.chargeScheduleStart
                                        var e = schedCol.modelData.key === "end"
                                            ? BatteryLogic.normalizeScheduleTime(committed, svc.chargeScheduleEnd)
                                            : svc.chargeScheduleEnd
                                        svc.setChargeSchedule(svc.chargeScheduleEnabled, s, e)
                                    }
                                }

                                Row {
                                    id: stepRow
                                    width: parent.width
                                    spacing: 4

                                    Repeater {
                                        model: [
                                            { delta: -30, label: "-30m" },
                                            { delta: 30, label: "+30m" }
                                        ]

                                        delegate: Rectangle {
                                            id: stepBtn
                                            required property var modelData
                                            width: (stepRow.width - stepRow.spacing) / 2
                                            height: 22
                                            radius: 4
                                            color: stepHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.settingsTrack
                                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                                            Text {
                                                anchors.centerIn: parent
                                                text: stepBtn.modelData.label
                                                color: stepHover.hovered ? LazerTheme.textPrimary : LazerTheme.textMuted
                                                font.family: root.monoFamily
                                                font.pixelSize: Math.round(10 * root.monoScale)
                                                font.weight: Font.DemiBold
                                            }

                                            ClickFlash {
                                                id: stepFlash
                                                anchors.fill: parent
                                                radius: 4
                                                surfaceColor: LazerTheme.settingsCard
                                            }

                                            HoverHandler { id: stepHover; enabled: root.interactive }
                                            TapHandler {
                                                enabled: root.interactive
                                                onTapped: {
                                                    stepFlash.restart()
                                                    var svc = Services.BatteryService
                                                    var s = schedCol.modelData.key === "start"
                                                        ? BatteryLogic.stepScheduleTime(svc.chargeScheduleStart, stepBtn.modelData.delta)
                                                        : svc.chargeScheduleStart
                                                    var e = schedCol.modelData.key === "end"
                                                        ? BatteryLogic.stepScheduleTime(svc.chargeScheduleEnd, stepBtn.modelData.delta)
                                                        : svc.chargeScheduleEnd
                                                    svc.setChargeSchedule(svc.chargeScheduleEnabled, s, e)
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
        }
    }
}
