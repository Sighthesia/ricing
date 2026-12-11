import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services
import "../../services/calendar/CalendarLogic.js" as CalLogic

// Right system sidebar calendar & world-clock page: flat scrollable layout
// with collapsible sections for Month Calendar, Daily Agenda, and World Clocks.
Item {
    id: root

    property var calendarService: null
    property bool interactive: false
    property bool contentReady: false
    property bool activePage: false
    property real waveProgress: 1
    property int waveDirection: 1
    property var sectionOrder: ["calendar", "agenda", "clocks", "ticktick"]
    property alias sectionHost: sectionHost

    signal sectionOrderEdited(var nextOrder)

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
    property string ticktickNewUrl: ""
    property string editingEventId: ""
    property string editDateKey: ""
    property string editHourText: "09"
    property string editMinuteText: "00"
    property string editSecondText: "00"
    property bool snoozeEditPending: false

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

    readonly property var ticktickUrls: {
        var rev = root.calendarService ? root.calendarService.ticktickRevision : 0
        void rev
        return root.calendarService && root.calendarService.ticktickUrls
            ? root.calendarService.ticktickUrls : []
    }

    readonly property bool ticktickUrlValid: /^https?:\/\//i.test(root.ticktickNewUrl.trim())

    // One-line sync status: unconfigured, in flight, failed (with or without
    // stale rows to show), or the last successful import's count and time.
    readonly property string ticktickStatusText: {
        if (!root.calendarService || root.ticktickUrls.length === 0)
            return Services.Tr.q("sidebar.calendar.ticktickNotConfigured")
        if (root.calendarService.ticktickLoading)
            return Services.Tr.q("sidebar.calendar.ticktickLoading")
        var error = root.calendarService.ticktickLastError || ""
        var count = root.calendarService.ticktickEvents ? root.calendarService.ticktickEvents.length : 0
        if (error !== "")
            return Services.Tr.q(count > 0 ? "sidebar.calendar.ticktickFailed" : "sidebar.calendar.ticktickFailedEmpty", { error: error })
        if (root.calendarService.ticktickUpdatedAt > 0)
            return Services.Tr.q("sidebar.calendar.ticktickStatus", {
                count: count,
                time: Qt.formatTime(new Date(root.calendarService.ticktickUpdatedAt), "HH:mm")
            })
        return Services.Tr.q("sidebar.calendar.ticktickNotConfigured")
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

    readonly property var weekdayLabels: root.isZh
        ? ["一", "二", "三", "四", "五", "六", "日"]
        : ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]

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

    function openTimeEdit(eventId) {
        root.editingEventId = String(eventId || "")
        root.editDateKey = ""
        // All-day events open at 09:00:00 — a sane first reminder time,
        // never a past-due midnight.
        var h = 9, mi = 0, s = 0
        var events = root.selectedEvents
        for (var i = 0; i < events.length; i++) {
            if (events[i] && String(events[i].id || "") === root.editingEventId) {
                root.editDateKey = String(events[i].dateKey || "")
                var parts = String(events[i].time || "").split(":")
                if (parts.length >= 2) {
                    h = parseInt(parts[0], 10) || 0
                    mi = parseInt(parts[1], 10) || 0
                    s = parts.length > 2 ? (parseInt(parts[2], 10) || 0) : 0
                }
            }
        }
        root.editHourText = CalLogic.pad2(h)
        root.editMinuteText = CalLogic.pad2(mi)
        root.editSecondText = CalLogic.pad2(s)
        Qt.callLater(function () { root.focusEditFieldFor(root.editingEventId) })
    }

    function closeTimeEdit() {
        if (root.editingEventId !== "") {
            if (root.snoozeEditPending && root.calendarService
                    && typeof root.calendarService.cancelSnooze === "function")
                root.calendarService.cancelSnooze(root.editingEventId)
            Qt.inputMethod.reset()
        }
        root.editingEventId = ""
        root.editDateKey = ""
        root.editHourText = "09"
        root.editMinuteText = "00"
        root.editSecondText = "00"
        root.snoozeEditPending = false
    }

    function editTimeValid() {
        var h = parseInt(root.editHourText, 10), mi = parseInt(root.editMinuteText, 10), s = parseInt(root.editSecondText, 10)
        return !isNaN(h) && !isNaN(mi) && !isNaN(s) && h >= 0 && h <= 23 && mi >= 0 && mi <= 59 && s >= 0 && s <= 59
            && /^\d{4}-\d{2}-\d{2}$/.test(root.editDateKey)
    }

    function saveTimeEdit() {
        if (!root.calendarService || root.editingEventId === "" || !root.editTimeValid())
            return
        var h = parseInt(root.editHourText, 10), mi = parseInt(root.editMinuteText, 10), s = parseInt(root.editSecondText, 10)
        var timeStr = CalLogic.pad2(h) + ":" + CalLogic.pad2(mi) + (s > 0 ? ":" + CalLogic.pad2(s) : "")
        if (root.calendarService.setEventSchedule(root.editingEventId, root.editDateKey, timeStr)) {
            root.snoozeEditPending = false
            root.editingEventId = ""
            Qt.inputMethod.reset()
        }
    }

    // One click, one unit, wrapping at the segment edge (23->0, 59->0).
    function stepEditTime(unit, delta) {
        if (unit === "hour")
            root.editHourText = CalLogic.pad2(((parseInt(root.editHourText, 10) || 0) + delta + 24) % 24)
        else if (unit === "minute")
            root.editMinuteText = CalLogic.pad2(((parseInt(root.editMinuteText, 10) || 0) + delta + 60) % 60)
        else
            root.editSecondText = CalLogic.pad2(((parseInt(root.editSecondText, 10) || 0) + delta + 60) % 60)
    }

    function stepEditDate(delta) {
        var parts = String(root.editDateKey || "").split("-")
        if (parts.length !== 3)
            return
        var d = new Date(parseInt(parts[0], 10), parseInt(parts[1], 10) - 1, parseInt(parts[2], 10) + delta)
        root.editDateKey = CalLogic.dateKeyFor(d.getFullYear(), d.getMonth() + 1, d.getDate())
    }

    function focusEditFieldFor(eventId) {
        var target = String(eventId || "")
        for (var i = 0; i < eventsRepeater.count; i++) {
            var item = eventsRepeater.itemAt(i)
            if (item && item.eventId === target && item.editField) {
                item.editField.focusEditor()
                return
            }
        }
    }

    // Snooze landing pad: select the event's day, scroll to the agenda and
    // open (and focus) its time editor.
    function focusEventTimeEdit(eventId, dateKey) {
        var parts = String(dateKey || "").split("-")
        if (parts.length === 3) {
            root.viewYear = parseInt(parts[0], 10)
            root.viewMonth = parseInt(parts[1], 10)
            root.selectedDateKey = String(dateKey)
        }
        root.snoozeEditPending = true
        root.scrollToSection("agenda")
        root.openTimeEdit(eventId)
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
        root.closeAddEvent()
        root.closeTimeEdit()
        root.addZoneOpen = false
        root.ticktickNewUrl = ""
        if (root.calendarService && typeof root.calendarService.refreshTimezoneOffsets === "function")
            root.calendarService.refreshTimezoneOffsets()
    }

    function endSession() {
        root.closeAddEvent()
        root.closeTimeEdit()
        root.addZoneOpen = false
    }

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
        if (!activePage) {
            root.closeAddEvent()
            root.closeTimeEdit()
            root.addZoneOpen = false
            root.ticktickNewUrl = ""
        }
    }

    // Flat scrollable body starting directly below the pinned title band.
    Flickable {
        id: scrollView
        anchors.fill: parent
        contentWidth: width
        contentHeight: sectionHost.implicitHeight + 24
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        interactive: root.interactive && contentHeight > height

        SidebarSectionHost {
            id: sectionHost
            x: 12
            y: 12
            width: scrollView.width - 24
            spacing: 10
            sectionOrder: root.sectionOrder
            onOrderChanged: function (nextOrder) { root.sectionOrderEdited(nextOrder) }

            // Collapsible Section 1: Interactive Month Calendar & Selected Day Info.
            SidebarCollapsibleSection {
                sectionKey: "calendar"
                iconSource: Logic.sectionIconFor("calendar", "calendar")
                draggable: true
                width: sectionHost.width
                interactive: root.interactive
                title: Services.Tr.q("sidebar.calendar.tabCalendar")
                // No right readout: the grid's own centred header prints the
                // same year-month a few lines into the body.
                opacity: Logic.staggerEase(root.waveProgress, 0)
                transform: Translate {
                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 0, 20)
                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 0, 28)
                }

                Rectangle {
                    width: parent.width
                    height: monthCol.implicitHeight + 18
                    radius: 6
                    color: LazerTheme.settingsCard
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                    Column {
                        id: monthCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 9
                        spacing: 6

                        Item {
                            width: parent.width
                            height: 28

                            LazerSettingsActionButton {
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
                                    height: 38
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
                                                : (dayCell.modelData.isToday ? LazerTheme.accentColor : LazerTheme.textPrimary)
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

                                    HoverHandler { id: dayHover; enabled: root.interactive }
                                    TapHandler {
                                        enabled: root.interactive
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

                // Selected day lunar + holiday bar.
                Rectangle {
                    width: parent.width
                    height: selDayCol.implicitHeight + 16
                    radius: 6
                    color: LazerTheme.settingsCard

                    Column {
                        id: selDayCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 8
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
            }

            // Collapsible Section 2: Selected Day Agenda.
            SidebarCollapsibleSection {
                sectionKey: "agenda"
                iconSource: Logic.sectionIconFor("calendar", "agenda")
                draggable: true
                width: sectionHost.width
                interactive: root.interactive
                title: Services.Tr.q("sidebar.calendar.agenda")
                summaryText: root.selectedEvents.length > 0
                    ? (root.selectedDateKey + " · " + root.selectedEvents.length)
                    : root.selectedDateKey
                summaryFontFamily: root.monoFamily
                opacity: Logic.staggerEase(root.waveProgress, 1)
                transform: Translate {
                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 1, 20)
                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 28)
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

                            // Label-above-field form, matching the hidden-network
                            // card: the small muted label names the field, so the
                            // title needs no placeholder and the time placeholder
                            // only carries the format example.
                            Text {
                                width: parent.width
                                text: Services.Tr.q("sidebar.calendar.eventTitleLabel")
                                color: LazerTheme.settingsNavInactive
                                font.pixelSize: 11
                                elide: Text.ElideRight
                            }

                            LazerSettingsTextField {
                                id: eventTitleField
                                width: parent.width
                                requestedWidth: parent.width
                                text: root.newEventTitle
                                placeholderText: ""
                                onTextCommitted: function(v) { root.newEventTitle = v }
                                Connections {
                                    target: eventTitleField.editorItem
                                    function onTextChanged() { root.newEventTitle = eventTitleField.editorItem.text }
                                }
                            }

                            Text {
                                width: parent.width
                                text: Services.Tr.q("sidebar.calendar.eventTimeLabel")
                                color: LazerTheme.settingsNavInactive
                                font.pixelSize: 11
                                elide: Text.ElideRight
                            }

                            LazerSettingsTextField {
                                id: eventTimeField
                                width: parent.width
                                requestedWidth: parent.width
                                text: root.newEventTime
                                placeholderText: Services.Tr.q("sidebar.calendar.eventTimeExample")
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
                                    iconSource: Qt.resolvedUrl("icons/check.svg")
                                    labelText: Services.Tr.q("sidebar.calendar.saveEvent")
                                    onActivated: root.submitEvent()
                                }

                                LazerSettingsActionButton {
                                    width: (parent.width - 6) * 0.35
                                    iconSource: Qt.resolvedUrl("icons/close.svg")
                                    labelText: Services.Tr.q("common.cancel")
                                    onActivated: root.closeAddEvent()
                                }
                            }
                        }
                    }
                }

                Text {
                    width: parent.width
                    height: visible ? 26 : 0
                    visible: root.selectedEvents.length === 0 && !root.addEventOpen
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: Services.Tr.q("sidebar.calendar.noEvents")
                    color: LazerTheme.textMuted
                    font.pixelSize: 12
                }

                Repeater {
                    id: eventsRepeater
                    model: root.selectedEvents

                    delegate: Item {
                        id: evWrap
                        required property var modelData
                        readonly property string eventId: String(evWrap.modelData.id || "")
                        readonly property bool editing: root.editingEventId === evWrap.eventId && evWrap.eventId !== ""
                        width: parent.width
                        height: 40 + editDrawer.height

                        LazerSelectableRow {
                            width: parent.width - 34 - (evWrap.modelData.readOnly ? 0 : 40)
                            height: 40
                            selected: evWrap.modelData.done === true
                            labelDone: evWrap.modelData.done === true
                            labelText: String(evWrap.modelData.title || "")
                            stateText: String(evWrap.modelData.time || "")
                            stateFontFamily: root.monoFamily
                            stateColor: evWrap.modelData.done ? LazerTheme.osuGreen : LazerTheme.textMuted
                            onActivated: {
                                if (root.calendarService)
                                    root.calendarService.toggleEventDone(evWrap.modelData.id)
                            }
                        }

                        LazerSettingsActionButton {
                            visible: !evWrap.editing
                            anchors.top: parent.top
                            anchors.topMargin: 6
                            anchors.right: evWrap.modelData.readOnly ? parent.right : deleteEventBtn.left
                            anchors.rightMargin: evWrap.modelData.readOnly ? 0 : 6
                            width: 28
                            height: 28
                            iconSource: Qt.resolvedUrl("icons/clock.svg")
                            iconSize: 13
                            accessibleName: Services.Tr.q("sidebar.calendar.editEventTime")
                            onActivated: evWrap.editing ? root.closeTimeEdit() : root.openTimeEdit(evWrap.eventId)
                        }

                        LazerSettingsActionButton {
                            id: deleteEventBtn
                            visible: !evWrap.modelData.readOnly && !evWrap.editing
                            anchors.top: parent.top
                            anchors.topMargin: 6
                            anchors.right: parent.right
                            width: 28
                            height: 28
                            danger: true
                            iconSource: Qt.resolvedUrl("icons/close.svg")
                            iconSize: 14
                            accessibleName: Services.Tr.q("sidebar.calendar.deleteEvent")
                            onActivated: {
                                if (root.calendarService)
                                    root.calendarService.removeEvent(evWrap.modelData.id)
                            }
                        }

                        // Inline time editor for this event, unfolding below its row.
                        Item {
                            id: editDrawer
                            y: 40
                            width: parent.width
                            readonly property real targetHeight: evWrap.editing ? editCard.height : 0
                            height: targetHeight
                            visible: evWrap.editing || height > 0.5
                            clip: true

                            Behavior on height {
                                enabled: !MotionTokens.reducedMotion
                                NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                            }

                            Rectangle {
                                id: editCard
                                width: parent.width
                                height: editTimeCol.implicitHeight + 16
                                radius: 6
                                color: LazerTheme.settingsCard

                                Column {
                                    id: editTimeCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 8
                                    spacing: 6

                                    // Date adjuster: one day per click either way.
                                    Row {
                                        width: parent.width
                                        spacing: 6

                                        LazerSettingsActionButton {
                                            width: 36
                                            height: 28
                                            iconSource: Qt.resolvedUrl("icons/chevron-left.svg")
                                            iconSize: 13
                                            accessibleName: Services.Tr.q("sidebar.calendar.prevDay")
                                            onActivated: root.stepEditDate(-1)
                                        }

                                        Rectangle {
                                            width: parent.width - 84
                                            height: 28
                                            radius: LazerTheme.settingsControlRadius
                                            color: LazerTheme.settingsControlSurface
                                            border.width: 1
                                            border.color: LazerTheme.divider

                                            Text {
                                                anchors.centerIn: parent
                                                text: root.editDateKey
                                                color: LazerTheme.textPrimary
                                                font.family: root.monoFamily
                                                font.pixelSize: Math.round(12 * root.monoScale)
                                                font.bold: true
                                            }
                                        }

                                        LazerSettingsActionButton {
                                            width: 36
                                            height: 28
                                            iconSource: Qt.resolvedUrl("icons/chevron-right.svg")
                                            iconSize: 13
                                            accessibleName: Services.Tr.q("sidebar.calendar.nextDay")
                                            onActivated: root.stepEditDate(1)
                                        }
                                    }

                                    // Hour/minute/second stepped segments beside Save/Cancel.
                                    Row {
                                        width: parent.width
                                        spacing: 6

                                        Column {
                                            id: hourSeg
                                            width: 54
                                            spacing: 0

                                            Text {
                                                width: parent.width
                                                height: 16
                                                horizontalAlignment: Text.AlignHCenter
                                                verticalAlignment: Text.AlignVCenter
                                                text: Services.Tr.q("sidebar.calendar.editHourLabel")
                                                color: LazerTheme.settingsNavInactive
                                                font.pixelSize: 11
                                                elide: Text.ElideRight
                                            }

                                            LazerSettingsActionButton {
                                                width: 54
                                                height: 18
                                                iconSource: Qt.resolvedUrl("icons/chevron-up.svg")
                                                iconSize: 10
                                                onActivated: root.stepEditTime("hour", 1)
                                            }

                                            LazerSettingsTextField {
                                                id: hourField
                                                width: 54
                                                requestedWidth: 54
                                                text: root.editHourText
                                                onTextCommitted: function(v) { root.editHourText = v }
                                                Connections {
                                                    target: hourField.editorItem
                                                    function onTextChanged() { root.editHourText = hourField.editorItem.text }
                                                }
                                            }

                                            LazerSettingsActionButton {
                                                width: 54
                                                height: 18
                                                iconSource: Qt.resolvedUrl("icons/chevron-down.svg")
                                                iconSize: 10
                                                onActivated: root.stepEditTime("hour", -1)
                                            }
                                        }

                                        Item {
                                            width: 10
                                            height: hourSeg.implicitHeight

                                            Text {
                                                anchors.centerIn: parent
                                                text: ":"
                                                color: LazerTheme.textMuted
                                                font.pixelSize: 16
                                                font.bold: true
                                            }
                                        }

                                        Column {
                                            width: 54
                                            spacing: 0

                                            Text {
                                                width: parent.width
                                                height: 16
                                                horizontalAlignment: Text.AlignHCenter
                                                verticalAlignment: Text.AlignVCenter
                                                text: Services.Tr.q("sidebar.calendar.editMinuteLabel")
                                                color: LazerTheme.settingsNavInactive
                                                font.pixelSize: 11
                                                elide: Text.ElideRight
                                            }

                                            LazerSettingsActionButton {
                                                width: 54
                                                height: 18
                                                iconSource: Qt.resolvedUrl("icons/chevron-up.svg")
                                                iconSize: 10
                                                onActivated: root.stepEditTime("minute", 1)
                                            }

                                            LazerSettingsTextField {
                                                id: minuteField
                                                width: 54
                                                requestedWidth: 54
                                                text: root.editMinuteText
                                                onTextCommitted: function(v) { root.editMinuteText = v }
                                                Connections {
                                                    target: minuteField.editorItem
                                                    function onTextChanged() { root.editMinuteText = minuteField.editorItem.text }
                                                }
                                            }

                                            LazerSettingsActionButton {
                                                width: 54
                                                height: 18
                                                iconSource: Qt.resolvedUrl("icons/chevron-down.svg")
                                                iconSize: 10
                                                onActivated: root.stepEditTime("minute", -1)
                                            }
                                        }

                                        Item {
                                            width: 10
                                            height: hourSeg.implicitHeight

                                            Text {
                                                anchors.centerIn: parent
                                                text: ":"
                                                color: LazerTheme.textMuted
                                                font.pixelSize: 16
                                                font.bold: true
                                            }
                                        }

                                        Column {
                                            width: 54
                                            spacing: 0

                                            Text {
                                                width: parent.width
                                                height: 16
                                                horizontalAlignment: Text.AlignHCenter
                                                verticalAlignment: Text.AlignVCenter
                                                text: Services.Tr.q("sidebar.calendar.editSecondLabel")
                                                color: LazerTheme.settingsNavInactive
                                                font.pixelSize: 11
                                                elide: Text.ElideRight
                                            }

                                            LazerSettingsActionButton {
                                                width: 54
                                                height: 18
                                                iconSource: Qt.resolvedUrl("icons/chevron-up.svg")
                                                iconSize: 10
                                                onActivated: root.stepEditTime("second", 1)
                                            }

                                            LazerSettingsTextField {
                                                id: secondField
                                                width: 54
                                                requestedWidth: 54
                                                text: root.editSecondText
                                                onTextCommitted: function(v) { root.editSecondText = v }
                                                Connections {
                                                    target: secondField.editorItem
                                                    function onTextChanged() { root.editSecondText = secondField.editorItem.text }
                                                }
                                            }

                                            LazerSettingsActionButton {
                                                width: 54
                                                height: 18
                                                iconSource: Qt.resolvedUrl("icons/chevron-down.svg")
                                                iconSize: 10
                                                onActivated: root.stepEditTime("second", -1)
                                            }
                                        }

                                        Column {
                                            width: parent.parent.width - 228
                                            spacing: 6

                                            LazerSettingsActionButton {
                                                width: parent.width
                                                height: 42
                                                enabled: root.editTimeValid()
                                                iconSource: Qt.resolvedUrl("icons/check.svg")
                                                labelText: Services.Tr.q("sidebar.calendar.saveTime")
                                                onActivated: root.saveTimeEdit()
                                            }

                                            LazerSettingsActionButton {
                                                width: parent.width
                                                height: 42
                                                labelText: Services.Tr.q("common.cancel")
                                                onActivated: root.closeTimeEdit()
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        property alias editField: hourField
                    }
                }

                LazerSettingsActionButton {
                    width: parent.width
                    iconSource: Qt.resolvedUrl("icons/widget-add.svg")
                    labelText: Services.Tr.q("sidebar.calendar.addEvent")
                    onActivated: {
                        if (root.addEventOpen) root.closeAddEvent()
                        else root.openAddEvent()
                    }
                }
            }

            // Collapsible Section 3: Multi-Timezone World Clocks.
            SidebarCollapsibleSection {
                sectionKey: "clocks"
                iconSource: Logic.sectionIconFor("calendar", "clocks")
                draggable: true
                width: sectionHost.width
                interactive: root.interactive
                title: Services.Tr.q("sidebar.calendar.tabClocks")
                // No right readout: the hero card prints the same UTC offset.
                opacity: Logic.staggerEase(root.waveProgress, 2)
                transform: Translate {
                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 2, 20)
                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 2, 28)
                }

                // Local clock card.
                Rectangle {
                    width: parent.width
                    height: localClockCol.implicitHeight + 20
                    radius: 6
                    color: LazerTheme.settingsCard

                    Column {
                        id: localClockCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 3

                        Item {
                            width: parent.width
                            height: 26

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: Qt.formatTime(root.now, "HH:mm:ss")
                                color: LazerTheme.textPrimary
                                font.family: root.monoFamily
                                font.pixelSize: Math.round(22 * root.monoScale)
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

                Repeater {
                    model: root.worldClockZones

                    delegate: Rectangle {
                        id: tzCard
                        required property string modelData
                        readonly property var info: root.calendarService
                            ? root.calendarService.worldClockEntry(tzCard.modelData, root.now, root.isZh)
                            : ({ label: tzCard.modelData, timeText: "--:--", dayDelta: 0, diffLabel: "", utcLabel: "" })
                        width: parent.width
                        height: 52
                        radius: 6
                        color: tzHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.settingsCard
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

                LazerSettingsActionButton {
                    width: parent.width
                    visible: root.availablePresets.length > 0
                    iconSource: Qt.resolvedUrl("icons/widget-add.svg")
                    labelText: Services.Tr.q("sidebar.calendar.addZone")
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

            // Collapsible Section 4: TickTick ICS Subscriptions.
            SidebarCollapsibleSection {
                sectionKey: "ticktick"
                iconSource: Logic.sectionIconFor("calendar", "ticktick")
                draggable: true
                width: sectionHost.width
                interactive: root.interactive
                title: Services.Tr.q("sidebar.calendar.tabTicktick")
                summaryText: root.ticktickUrls.length > 0
                    ? String(root.calendarService && root.calendarService.ticktickEvents ? root.calendarService.ticktickEvents.length : 0)
                    : ""
                summaryFontFamily: root.monoFamily
                opacity: Logic.staggerEase(root.waveProgress, 3)
                transform: Translate {
                    x: MotionTokens.reducedMotion ? 0 : Logic.staggerOffset(root.waveProgress, 3, 20)
                    y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 3, 28)
                }

                // Sync status card.
                Rectangle {
                    width: parent.width
                    height: ticktickStatusCol.implicitHeight + 16
                    radius: 6
                    color: LazerTheme.settingsCard

                    Column {
                        id: ticktickStatusCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 8
                        spacing: 3

                        Text {
                            width: parent.width
                            text: root.ticktickStatusText
                            color: LazerTheme.textPrimary
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                            wrapMode: Text.Wrap
                        }

                        // Height wrapper: a wrapped Text's implicitHeight feeds
                        // back through its own height binding, so the collapse
                        // to zero happens on the wrapper instead.
                        Item {
                            width: parent.width
                            height: ticktickHintText.visible ? ticktickHintText.implicitHeight : 0

                            Text {
                                id: ticktickHintText
                                width: parent.width
                                visible: root.ticktickUrls.length === 0
                                text: Services.Tr.q("sidebar.calendar.ticktickHint")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }

                // Subscribed feed rows.
                Repeater {
                    model: root.ticktickUrls

                    delegate: Rectangle {
                        id: ticktickRow
                        required property string modelData
                        width: parent.width
                        height: 40
                        radius: 6
                        color: ticktickHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.settingsCard
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                        HoverHandler { id: ticktickHover }

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: 12
                            anchors.right: ticktickRemoveBtn.left
                            anchors.rightMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: ticktickRow.modelData
                            color: LazerTheme.textMuted
                            font.family: root.monoFamily
                            font.pixelSize: Math.round(10 * root.monoScale)
                            elide: Text.ElideRight
                        }

                        LazerSettingsActionButton {
                            id: ticktickRemoveBtn
                            anchors.right: parent.right
                            anchors.rightMargin: 6
                            anchors.verticalCenter: parent.verticalCenter
                            width: 28
                            height: 28
                            danger: true
                            iconSource: Qt.resolvedUrl("icons/close.svg")
                            iconSize: 13
                            accessibleName: Services.Tr.q("sidebar.calendar.removeTicktick")
                            onActivated: {
                                if (root.calendarService)
                                    root.calendarService.removeTicktickUrl(ticktickRow.modelData)
                            }
                        }
                    }
                }

                // Subscription editor card: same label-above-field form as the
                // add-event and hidden-network cards; the field+add row keeps
                // its 65/35 split inside the card.
                Rectangle {
                    width: parent.width
                    height: ticktickEditorCol.implicitHeight + 16
                    radius: 6
                    color: LazerTheme.settingsCard

                    Column {
                        id: ticktickEditorCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 8
                        spacing: 6

                        Text {
                            width: parent.width
                            text: Services.Tr.q("sidebar.calendar.ticktickLabel")
                            color: LazerTheme.settingsNavInactive
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }

                        Row {
                            width: parent.width
                            spacing: 6

                            LazerSettingsTextField {
                                id: ticktickUrlField
                                width: (parent.width - 6) * 0.65
                                requestedWidth: (parent.width - 6) * 0.65
                                text: root.ticktickNewUrl
                                placeholderText: Services.Tr.q("sidebar.calendar.ticktickExample")
                                onTextCommitted: function(v) { root.ticktickNewUrl = v }
                                Connections {
                                    target: ticktickUrlField.editorItem
                                    function onTextChanged() { root.ticktickNewUrl = ticktickUrlField.editorItem.text }
                                }
                            }

                            LazerSettingsActionButton {
                                width: (parent.width - 6) * 0.35
                                enabled: root.ticktickUrlValid
                                iconSource: Qt.resolvedUrl("icons/widget-add.svg")
                                labelText: Services.Tr.q("sidebar.calendar.ticktickAdd")
                                onActivated: {
                                    if (root.calendarService && root.calendarService.addTicktickUrl(root.ticktickNewUrl)) {
                                        root.ticktickNewUrl = ""
                                        Qt.inputMethod.reset()
                                    }
                                }
                            }
                        }
                    }
                }

                LazerSettingsActionButton {
                    width: parent.width
                    enabled: root.ticktickUrls.length > 0
                        && !(root.calendarService && root.calendarService.ticktickLoading)
                    labelText: Services.Tr.q("sidebar.calendar.ticktickRefresh")
                    onActivated: {
                        if (root.calendarService)
                            root.calendarService.refreshTicktick()
                    }
                }
            }
        }
    }
}
