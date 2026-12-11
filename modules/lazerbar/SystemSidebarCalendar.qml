import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services
import "../../services/calendar/CalendarLogic.js" as CalLogic

// Right system sidebar calendar & world-clock page: interactive month calendar
// with Chinese lunar dates and statutory holidays, persistent local agenda with
// inline add drawer, and DST-aware multi-timezone world clocks.
Item {
    id: root

    property var calendarService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false
    property real waveProgress: 1
    property int waveDirection: 1

    property string activeTab: "calendar"
    property string _outgoingTab: ""
    property bool _tabSwapActive: false
    property real tabSlideProgress: 1
    property int tabSlideSign: 1
    readonly property real tabSlideDistance: Math.max(tabViewport.width, 320)

    readonly property date now: root.calendarService ? root.calendarService.now : new Date()
    readonly property bool isZh: String(Services.Tr.qtLocaleName || "").indexOf("zh") === 0
    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale

    property int viewYear: root.now.getFullYear()
    property int viewMonth: root.now.getMonth() + 1
    property string selectedDateKey: CalLogic.dateKeyFor(
        root.now.getFullYear(), root.now.getMonth() + 1, root.now.getDate())

    property bool addEventOpen: false
    property string newEventTitle: ""
    property string newEventTime: ""
    property bool addZoneOpen: false

    readonly property string todayKey: CalLogic.dateKeyFor(
        root.now.getFullYear(), root.now.getMonth() + 1, root.now.getDate())

    readonly property var monthCells: CalLogic.buildMonthGrid(
        root.viewYear, root.viewMonth, root.todayKey, root.isZh)

    readonly property var selectedCell: {
        var cells = root.monthCells
        for (var i = 0; i < cells.length; i++) {
            if (cells[i].dateKey === root.selectedDateKey)
                return cells[i]
        }
        var parts = String(root.selectedDateKey || "").split("-")
        if (parts.length === 3) {
            var y = parseInt(parts[0], 10)
            var m = parseInt(parts[1], 10)
            var d = parseInt(parts[2], 10)
            var lunar = CalLogic.solarToLunar(y, m, d)
            var hol = CalLogic.holidayForDate(y, m, d, root.isZh)
            return {
                year: y, month: m, day: d, dateKey: root.selectedDateKey,
                lunarFull: lunar ? lunar.fullLabel : "",
                holidayName: hol ? hol.name : "",
                isStatutory: !!(hol && hol.statutory)
            }
        }
        return null
    }

    readonly property var selectedEvents: {
        var rev = root.calendarService ? root.calendarService.eventsRevision : 0
        void rev
        return root.calendarService ? root.calendarService.eventsForDate(root.selectedDateKey) : []
    }

    readonly property var worldClockZones: {
        var rev = root.calendarService ? root.calendarService.clocksRevision : 0
        void rev
        return root.calendarService && root.calendarService.worldClockZones
            ? root.calendarService.worldClockZones : []
    }

    readonly property var availablePresets: {
        var used = root.worldClockZones
        var out = []
        for (var i = 0; i < CalLogic.WORLD_CLOCK_PRESETS.length; i++) {
            var p = CalLogic.WORLD_CLOCK_PRESETS[i]
            if (used.indexOf(p.tz) === -1)
                out.push(p)
        }
        return out
    }

    readonly property int activeTabIndex: activeTab === "clocks" ? 1 : 0
    readonly property var tabModel: [
        { key: "calendar", label: Services.Tr.q("sidebar.calendar.tabCalendar") },
        { key: "clocks", label: Services.Tr.q("sidebar.calendar.tabClocks"), count: root.worldClockZones.length }
    ]

    readonly property var weekdayLabels: root.isZh
        ? ["一", "二", "三", "四", "五", "六", "日"]
        : ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]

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
        if (nextKey !== "calendar")
            root.closeAddEvent()
        if (nextKey !== "clocks")
            root.addZoneOpen = false
        root.tabSlideSign = nextKey === "clocks" ? 1 : -1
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

    function stepMonth(delta) {
        var d = new Date(root.viewYear, root.viewMonth - 1 + delta, 1)
        root.viewYear = d.getFullYear()
        root.viewMonth = d.getMonth() + 1
    }

    function jumpToToday() {
        var d = root.now
        root.viewYear = d.getFullYear()
        root.viewMonth = d.getMonth() + 1
        root.selectedDateKey = root.todayKey
    }

    function selectCell(cell) {
        if (!cell) return
        root.selectedDateKey = cell.dateKey
        if (!cell.inMonth) {
            root.viewYear = cell.year
            root.viewMonth = cell.month
        }
    }

    function openAddEvent() {
        root.addEventOpen = true
        root.newEventTitle = ""
        root.newEventTime = ""
        Qt.callLater(function () { eventTitleField.focusEditor() })
    }

    function closeAddEvent() {
        if (root.addEventOpen || root.newEventTitle !== "" || root.newEventTime !== "")
            Qt.inputMethod.reset()
        root.addEventOpen = false
        root.newEventTitle = ""
        root.newEventTime = ""
    }

    function submitEvent() {
        var title = root.newEventTitle.trim()
        if (title === "" || !root.calendarService)
            return
        var timeVal = root.newEventTime.trim()
        Qt.inputMethod.reset()
        root.calendarService.addEvent(root.selectedDateKey, title, timeVal)
        root.addEventOpen = false
        root.newEventTitle = ""
        root.newEventTime = ""
    }

    function dayDeltaLabel(delta) {
        if (delta < 0) return Services.Tr.q("sidebar.calendar.yesterday")
        if (delta > 0) return Services.Tr.q("sidebar.calendar.tomorrow")
        return Services.Tr.q("sidebar.calendar.today")
    }

    function localUtcLabel() {
        var offMin = -root.now.getTimezoneOffset()
        var h = offMin / 60
        var sign = h >= 0 ? "+" : ""
        return "UTC" + sign + (Number.isInteger(h) ? h : h.toFixed(1))
    }

    function beginSession() {
        tabSlideMotion.stop()
        root._outgoingTab = ""
        root._tabSwapActive = false
        root.tabSlideProgress = 1
        root.closeAddEvent()
        root.addZoneOpen = false
        if (root.calendarService && typeof root.calendarService.refreshTimezoneOffsets === "function")
            root.calendarService.refreshTimezoneOffsets()
    }

    function endSession() {
        tabSlideMotion.stop()
        root._outgoingTab = ""
        root._tabSwapActive = false
        root.tabSlideProgress = 1
        root.closeAddEvent()
        root.addZoneOpen = false
    }

    function focusPrimary() {
        if (!root.interactive || !root.contentReady)
            return
        if (root.activeTab === "clocks")
            clocksScroll.forceActiveFocus()
        else
            calendarScroll.forceActiveFocus()
    }

    onActivePageChanged: {
        if (!activePage) {
            root.closeAddEvent()
            root.addZoneOpen = false
        }
    }

    // Single clock driving Calendar <-> World Clocks horizontal tab slide.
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

    // Segmented Calendar / World Clocks tab strip over the pinned rail backing.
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
                id: calTab
                required property int index
                required property var modelData
                readonly property bool selected: root.activeTab === calTab.modelData.key
                x: calTab.index * tabBand.tabWidth
                width: tabBand.tabWidth
                height: tabBand.height

                Rectangle {
                    anchors.fill: parent
                    radius: 0
                    color: tabHover.hovered && !calTab.selected
                        ? LazerTheme.settingsRowHover
                        : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                Row {
                    anchors.centerIn: parent
                    spacing: 4

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: calTab.modelData.label
                        color: calTab.selected || tabHover.hovered
                            ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                        font.pixelSize: 11
                        font.bold: calTab.selected
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }

                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        visible: (calTab.modelData.count || 0) > 0
                        text: String(calTab.modelData.count || 0)
                        color: calTab.selected ? LazerTheme.accentColor : LazerTheme.textMuted
                        font.family: root.monoFamily
                        font.pixelSize: Math.round(10 * root.monoScale)
                        font.bold: calTab.selected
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
                        root.switchTab(calTab.modelData.key)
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

    // Clipped horizontal slide host for Calendar and World Clocks tabs.
    Item {
        id: tabViewport
        anchors.top: tabBand.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        clip: true

        // Calendar & Agenda tab.
        Flickable {
            id: calendarScroll
            x: root.tabX("calendar")
            y: 0
            width: tabViewport.width
            height: tabViewport.height
            visible: root.tabVisible("calendar")
            opacity: root.tabOpacity("calendar")
            enabled: root.interactive && root.activeTab === "calendar"
            contentWidth: width
            contentHeight: calendarCol.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            Column {
                id: calendarCol
                x: 12
                y: 12
                width: calendarScroll.width - 24
                spacing: 8

                // Month calendar card (header + weekday strip + 6x7 interactive grid).
                Rectangle {
                    width: parent.width
                    height: monthCol.implicitHeight + 18
                    radius: 6
                    color: LazerTheme.settingsCard
                    opacity: Logic.staggerEase(root.waveProgress, 1)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
                    }
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                    Column {
                        id: monthCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 9
                        spacing: 6

                        // Month navigation header.
                        Item {
                            width: parent.width
                            height: 28

                            LazerSettingsActionButton {
                                id: prevMonthBtn
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                width: 28
                                height: 28
                                iconSource: Qt.resolvedUrl("icons/chevron-left.svg")
                                iconSize: 13
                                onActivated: root.stepMonth(-1)
                            }

                            Text {
                                anchors.centerIn: parent
                                text: root.isZh
                                    ? (root.viewYear + "年" + root.viewMonth + "月")
                                    : (root.viewYear + "-" + CalLogic.pad2(root.viewMonth))
                                color: LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(13 * root.monoScale)
                                font.bold: true
                            }

                            LazerSettingsActionButton {
                                anchors.right: nextMonthBtn.left
                                anchors.rightMargin: 4
                                anchors.verticalCenter: parent.verticalCenter
                                width: 44
                                height: 24
                                labelText: Services.Tr.q("sidebar.calendar.today")
                                onActivated: root.jumpToToday()
                            }

                            LazerSettingsActionButton {
                                id: nextMonthBtn
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 28
                                height: 28
                                iconSource: Qt.resolvedUrl("icons/chevron-right.svg")
                                iconSize: 13
                                onActivated: root.stepMonth(1)
                            }
                        }

                        // Weekday labels (Mon .. Sun).
                        Row {
                            width: parent.width
                            spacing: 0

                            Repeater {
                                model: root.weekdayLabels

                                delegate: Text {
                                    required property string modelData
                                    required property int index
                                    width: monthCol.width / 7
                                    height: 18
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    text: modelData
                                    color: index >= 5 ? LazerTheme.accentColor : LazerTheme.textMuted
                                    font.pixelSize: 10
                                    font.weight: Font.DemiBold
                                }
                            }
                        }

                        // 6x7 day cells with lunar / holiday sub-labels and event dots.
                        Grid {
                            width: parent.width
                            columns: 7
                            spacing: 2

                            Repeater {
                                model: root.monthCells

                                delegate: Rectangle {
                                    id: dayCell
                                    required property var modelData
                                    readonly property bool selected: root.selectedDateKey === dayCell.modelData.dateKey
                                    readonly property bool hasEvent: {
                                        var rev = root.calendarService ? root.calendarService.eventsRevision : 0
                                        void rev
                                        return root.calendarService
                                            ? root.calendarService.hasEventsOnDate(dayCell.modelData.dateKey)
                                            : false
                                    }
                                    width: Math.floor((monthCol.width - 12) / 7)
                                    height: 40
                                    radius: 4
                                    color: dayCell.selected
                                        ? LazerTheme.settingsSelected
                                        : (dayCell.modelData.isToday
                                            ? LazerTheme.settingsTrack
                                            : (dayHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.shade(LazerTheme.settingsRowHover, 0)))
                                    border.width: dayCell.modelData.isToday ? 1 : 0
                                    border.color: LazerTheme.accentColor
                                    opacity: dayCell.modelData.inMonth ? 1 : 0.38
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                                    Column {
                                        anchors.centerIn: parent
                                        spacing: 1

                                        Text {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            text: String(dayCell.modelData.day)
                                            color: dayCell.selected
                                                ? LazerTheme.textPrimary
                                                : (dayCell.modelData.isToday
                                                    ? LazerTheme.accentColor
                                                    : (dayCell.modelData.isWeekend ? LazerTheme.textPrimary : LazerTheme.textPrimary))
                                            font.family: root.monoFamily
                                            font.pixelSize: Math.round(11 * root.monoScale)
                                            font.bold: dayCell.selected || dayCell.modelData.isToday
                                        }

                                        Text {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            width: dayCell.width - 4
                                            horizontalAlignment: Text.AlignHCenter
                                            elide: Text.ElideRight
                                            text: dayCell.modelData.holidayName !== ""
                                                ? dayCell.modelData.holidayName
                                                : (root.isZh ? dayCell.modelData.lunarShort : "")
                                            color: dayCell.modelData.isStatutory
                                                ? LazerTheme.accentColor
                                                : (dayCell.modelData.holidayName !== "" ? LazerTheme.barPowerAccent : LazerTheme.textMuted)
                                            font.pixelSize: 8
                                            font.bold: dayCell.modelData.isStatutory
                                        }
                                    }

                                    // Small accent dot marking dates with scheduled events.
                                    Rectangle {
                                        anchors.top: parent.top
                                        anchors.topMargin: 3
                                        anchors.right: parent.right
                                        anchors.rightMargin: 3
                                        width: 4
                                        height: 4
                                        radius: 2
                                        color: LazerTheme.osuGreen
                                        visible: dayCell.hasEvent
                                    }

                                    ClickFlash {
                                        id: dayFlash
                                        anchors.fill: parent
                                        radius: 4
                                        surfaceColor: LazerTheme.settingsCard
                                    }

                                    HoverHandler { id: dayHover; enabled: calendarScroll.enabled }
                                    TapHandler {
                                        enabled: calendarScroll.enabled
                                        onTapped: {
                                            dayFlash.restart()
                                            root.selectCell(dayCell.modelData)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Selected day summary (solar date, lunar date, holiday badge).
                Rectangle {
                    width: parent.width
                    height: selDayCol.implicitHeight + 18
                    radius: 6
                    color: LazerTheme.settingsCard
                    opacity: Logic.staggerEase(root.waveProgress, 2)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                    }

                    Column {
                        id: selDayCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 9
                        spacing: 4

                        Item {
                            width: parent.width
                            height: 18

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.selectedDateKey
                                color: LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(12 * root.monoScale)
                                font.bold: true
                            }

                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                visible: root.selectedCell && root.selectedCell.lunarFull !== ""
                                text: root.selectedCell ? (Services.Tr.q("sidebar.calendar.lunarPrefix") + root.selectedCell.lunarFull) : ""
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }
                        }

                        Item {
                            width: parent.width
                            height: visible ? 18 : 0
                            visible: !!(root.selectedCell && root.selectedCell.holidayName !== "")

                            Rectangle {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                width: holBadgeText.implicitWidth + 12
                                height: 18
                                radius: 3
                                color: root.selectedCell && root.selectedCell.isStatutory
                                    ? LazerTheme.accentColor : LazerTheme.barPowerAccent

                                Text {
                                    id: holBadgeText
                                    anchors.centerIn: parent
                                    text: root.selectedCell ? root.selectedCell.holidayName : ""
                                    color: LazerTheme.textPrimary
                                    font.pixelSize: 10
                                    font.bold: true
                                }
                            }
                        }
                    }
                }

                // Agenda header + Add Event button.
                Item {
                    width: parent.width
                    height: 26
                    opacity: Logic.staggerEase(root.waveProgress, 3)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3, 28)
                    }

                    Text {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        text: Services.Tr.q("sidebar.calendar.agenda")
                        color: LazerTheme.textMuted
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                    }

                    LazerSettingsActionButton {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: 84
                        height: 26
                        labelText: Services.Tr.q("sidebar.calendar.addEvent")
                        onActivated: {
                            if (root.addEventOpen) root.closeAddEvent()
                            else root.openAddEvent()
                        }
                    }
                }

                // Smoothly unfolding Add Event drawer.
                Item {
                    id: addEventDrawer
                    width: parent.width
                    readonly property real targetHeight: root.addEventOpen ? addEventCard.height : 0
                    height: targetHeight
                    visible: root.addEventOpen || height > 0.5
                    clip: true

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                    }

                    Rectangle {
                        id: addEventCard
                        width: parent.width
                        height: addEventCol.implicitHeight + 16
                        radius: 6
                        color: LazerTheme.settingsCard

                        Column {
                            id: addEventCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 8
                            spacing: 6

                            LazerSettingsTextField {
                                id: eventTitleField
                                width: parent.width
                                requestedWidth: parent.width
                                text: root.newEventTitle
                                placeholderText: Services.Tr.q("sidebar.calendar.eventTitlePlaceholder")
                                onTextCommitted: function(v) { root.newEventTitle = v }
                                Connections {
                                    target: eventTitleField.editorItem
                                    function onTextChanged() { root.newEventTitle = eventTitleField.editorItem.text }
                                }
                            }

                            LazerSettingsTextField {
                                id: eventTimeField
                                width: parent.width
                                requestedWidth: parent.width
                                text: root.newEventTime
                                placeholderText: Services.Tr.q("sidebar.calendar.eventTimePlaceholder")
                                onTextCommitted: function(v) { root.newEventTime = v }
                                Connections {
                                    target: eventTimeField.editorItem
                                    function onTextChanged() { root.newEventTime = eventTimeField.editorItem.text }
                                }
                            }

                            Row {
                                width: parent.width
                                spacing: 6

                                LazerSettingsActionButton {
                                    width: (parent.width - 6) * 0.65
                                    enabled: root.newEventTitle.trim() !== ""
                                    labelText: Services.Tr.q("sidebar.calendar.saveEvent")
                                    onActivated: root.submitEvent()
                                }

                                LazerSettingsActionButton {
                                    width: (parent.width - 6) * 0.35
                                    labelText: Services.Tr.q("common.cancel")
                                    onActivated: root.closeAddEvent()
                                }
                            }
                        }
                    }
                }

                // Selected day agenda list.
                Text {
                    width: parent.width
                    height: visible ? 28 : 0
                    visible: root.selectedEvents.length === 0
                    opacity: Logic.staggerEase(root.waveProgress, 4)
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: Services.Tr.q("sidebar.calendar.noEvents")
                    color: LazerTheme.textMuted
                    font.pixelSize: 12
                }

                Repeater {
                    model: root.selectedEvents

                    delegate: Item {
                        id: evWrap
                        required property var modelData
                        required property int index
                        width: calendarCol.width
                        height: 40
                        opacity: Logic.staggerEase(root.waveProgress, 4 + evWrap.index)
                        transform: Translate {
                            x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 4 + evWrap.index, 20)
                            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 4 + evWrap.index, 28)
                        }

                        LazerSelectableRow {
                            width: evWrap.modelData.readOnly ? parent.width : parent.width - 40
                            height: parent.height
                            selected: evWrap.modelData.done === true
                            labelText: String(evWrap.modelData.title || "")
                            stateText: String(evWrap.modelData.time || "")
                            stateFontFamily: root.monoFamily
                            stateColor: evWrap.modelData.done ? LazerTheme.osuGreen : LazerTheme.textMuted
                            onActivated: {
                                if (!evWrap.modelData.readOnly && root.calendarService)
                                    root.calendarService.toggleEventDone(evWrap.modelData.id)
                            }
                        }

                        LazerSettingsActionButton {
                            visible: !evWrap.modelData.readOnly
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: 34
                            height: 34
                            danger: true
                            iconSource: Qt.resolvedUrl("icons/close.svg")
                            iconSize: 14
                            accessibleName: Services.Tr.q("sidebar.calendar.deleteEvent")
                            onActivated: {
                                if (root.calendarService)
                                    root.calendarService.removeEvent(evWrap.modelData.id)
                            }
                        }
                    }
                }
            }
        }

        // World Clocks tab: local hero clock + live multi-timezone cards + preset picker.
        Flickable {
            id: clocksScroll
            x: root.tabX("clocks")
            y: 0
            width: tabViewport.width
            height: tabViewport.height
            visible: root.tabVisible("clocks")
            opacity: root.tabOpacity("clocks")
            enabled: root.interactive && root.activeTab === "clocks"
            contentWidth: width
            contentHeight: clocksCol.implicitHeight + 24
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: enabled && contentHeight > height

            Column {
                id: clocksCol
                x: 12
                y: 12
                width: clocksScroll.width - 24
                spacing: 8

                // Local clock hero card.
                Rectangle {
                    width: parent.width
                    height: localClockCol.implicitHeight + 22
                    radius: 6
                    color: LazerTheme.settingsCard
                    opacity: Logic.staggerEase(root.waveProgress, 1)
                    transform: Translate {
                        x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                        y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
                    }

                    Column {
                        id: localClockCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 11
                        spacing: 4

                        Item {
                            width: parent.width
                            height: 28

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Qt.formatTime(root.now, "HH:mm:ss")
                                color: LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(24 * root.monoScale)
                                font.bold: true
                            }

                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.localUtcLabel()
                                color: LazerTheme.accentColor
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(11 * root.monoScale)
                                font.bold: true
                            }
                        }

                        Text {
                            text: root.now.toLocaleString(Qt.locale(Services.Tr.qtLocaleName), "yyyy-MM-dd dddd")
                            color: LazerTheme.textMuted
                            font.pixelSize: 11
                        }
                    }
                }

                // World clocks list.
                Repeater {
                    model: root.worldClockZones

                    delegate: Rectangle {
                        id: tzCard
                        required property string modelData
                        required property int index
                        readonly property var info: root.calendarService
                            ? root.calendarService.worldClockEntry(tzCard.modelData, root.now, root.isZh)
                            : ({ label: tzCard.modelData, timeText: "--:--", dayDelta: 0, diffLabel: "", utcLabel: "" })
                        width: clocksCol.width
                        height: 54
                        radius: 6
                        color: tzHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
                        opacity: Logic.staggerEase(root.waveProgress, 2 + tzCard.index)
                        transform: Translate {
                            x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2 + tzCard.index, 20)
                            y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2 + tzCard.index, 28)
                        }
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                        HoverHandler { id: tzHover }

                        Column {
                            anchors.left: parent.left
                            anchors.leftMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 2

                            Text {
                                text: tzCard.info.label
                                color: LazerTheme.textPrimary
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                            }

                            Text {
                                text: root.dayDeltaLabel(tzCard.info.dayDelta)
                                    + (tzCard.info.diffLabel !== "" ? (" · " + tzCard.info.diffLabel) : "")
                                    + (tzCard.info.utcLabel !== "" ? (" · " + tzCard.info.utcLabel) : "")
                                color: LazerTheme.textMuted
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(10 * root.monoScale)
                            }
                        }

                        Text {
                            anchors.right: tzRemoveBtn.left
                            anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: tzCard.info.timeText
                            color: LazerTheme.textPrimary
                            font.family: root.monoFamily
                            font.pixelSize: Math.round(18 * root.monoScale)
                            font.bold: true
                        }

                        LazerSettingsActionButton {
                            id: tzRemoveBtn
                            anchors.right: parent.right
                            anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            width: 28
                            height: 28
                            danger: true
                            iconSource: Qt.resolvedUrl("icons/close.svg")
                            iconSize: 13
                            accessibleName: Services.Tr.q("sidebar.calendar.removeZone")
                            onActivated: {
                                if (root.calendarService)
                                    root.calendarService.removeWorldClock(tzCard.modelData)
                            }
                        }
                    }
                }

                // Add timezone toggle button + smoothly unfolding preset picker.
                LazerSettingsActionButton {
                    width: parent.width
                    visible: root.availablePresets.length > 0
                    labelText: Services.Tr.q("sidebar.calendar.addZone")
                    opacity: Logic.staggerEase(root.waveProgress, 2 + Math.min(4, root.worldClockZones.length))
                    onActivated: root.addZoneOpen = !root.addZoneOpen
                }

                Item {
                    id: addZoneDrawer
                    width: parent.width
                    readonly property bool open: root.addZoneOpen && root.availablePresets.length > 0
                    readonly property real targetHeight: open ? zonePresetCol.implicitHeight : 0
                    height: targetHeight
                    visible: open || height > 0.5
                    clip: true

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                    }

                    Column {
                        id: zonePresetCol
                        width: parent.width
                        spacing: 4

                        Repeater {
                            model: root.availablePresets

                            delegate: LazerSelectableRow {
                                id: presetRow
                                required property var modelData
                                width: zonePresetCol.width
                                height: 36
                                selected: false
                                labelText: root.isZh ? presetRow.modelData.zh : presetRow.modelData.en
                                stateText: presetRow.modelData.tz
                                stateFontFamily: root.monoFamily
                                stateColor: LazerTheme.textMuted
                                onActivated: {
                                    if (root.calendarService)
                                        root.calendarService.addWorldClock(presetRow.modelData.tz)
                                    root.addZoneOpen = false
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
