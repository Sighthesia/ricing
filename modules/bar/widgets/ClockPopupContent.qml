import QtQuick
import "../../lazerbar"
import "../../../services" as Services
import "../../../services/calendar/CalendarLogic.js" as CalLogic

// Clock hover card body: the sidebar local clock card above the month
// calendar, both styled after the sidebar calendar page (settingsCard,
// Monday-first, lunar/holiday sublabels, event dots). Self-sufficient
// (own 1s clock); the host only toggles section visibility and calls
// resetView() on open.
Item {
    id: root

    property int viewYear: new Date().getFullYear()
    property int viewMonth: new Date().getMonth() + 1
    property date now: new Date()

    readonly property bool isZh: String(Services.Tr.qtLocaleName || "").indexOf("zh") === 0
    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale
    readonly property string todayKey: CalLogic.dateKeyFor(
        root.now.getFullYear(), root.now.getMonth() + 1, root.now.getDate())
    readonly property var monthCells: CalLogic.buildMonthGrid(
        root.viewYear, root.viewMonth, root.todayKey, root.isZh)
    readonly property var weekdayLabels: root.isZh
        ? ["一", "二", "三", "四", "五", "六", "日"]
        : ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]

    function resetView() {
        var today = new Date()
        root.viewYear = today.getFullYear()
        root.viewMonth = today.getMonth() + 1
    }

    function stepMonth(delta) {
        var d = new Date(root.viewYear, root.viewMonth - 1 + delta, 1)
        root.viewYear = d.getFullYear()
        root.viewMonth = d.getMonth() + 1
    }

    function jumpToToday() {
        root.viewYear = root.now.getFullYear()
        root.viewMonth = root.now.getMonth() + 1
    }

    function localUtcLabel() {
        var offMin = -root.now.getTimezoneOffset()
        var h = offMin / 60
        var sign = h >= 0 ? "+" : ""
        return "UTC" + sign + (Number.isInteger(h) ? h : h.toFixed(1))
    }

    implicitWidth: calendarColumn.implicitWidth
    // Explicit measure: positioners (Row/Grid/Column) expose read-only
    // implicit sizes driven only by unanchored children, so the fixed rows
    // and the delegate-measured grid are summed here directly.
    implicitHeight: clockCard.height + monthCard.height + calendarColumn.spacing
    height: implicitHeight

    // Tick every second so the clock seconds track wall time.
    Timer {
        interval: 1000
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: root.now = new Date()
    }

    Column {
        id: calendarColumn
        width: parent.width
        spacing: 10

        // Local clock card, styled after the sidebar world-clocks hero.
        Rectangle {
            id: clockCard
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

        // Month calendar card, styled after the sidebar calendar section.
        // Today carries the sidebar's selected fill; this grid has no
        // selection state of its own, so today is the only marked cell.
        Rectangle {
            id: monthCard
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

                // Header: prev/next chevrons, centred month, Today jump.
                Item {
                    width: parent.width
                    height: 28

                    LazerSettingsActionButton {
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 28
                        height: 28
                        iconSource: Qt.resolvedUrl("../../lazerbar/icons/chevron-left.svg")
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
                        iconSource: Qt.resolvedUrl("../../lazerbar/icons/chevron-right.svg")
                        iconSize: 13
                        onActivated: root.stepMonth(1)
                    }
                }

                // Weekday strip, Monday first; the weekend heads take the accent.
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

                // Day grid, six rows so every month keeps the same footprint.
                Grid {
                    width: parent.width
                    columns: 7
                    spacing: 2

                    Repeater {
                        model: root.monthCells

                        delegate: Rectangle {
                            id: dayCell
                            required property var modelData
                            readonly property bool hasEvent: {
                                var rev = Services.CalendarService.eventsRevision
                                void rev
                                return Services.CalendarService.hasEventsOnDate(dayCell.modelData.dateKey)
                            }
                            width: Math.floor((monthCol.width - 12) / 7)
                            height: 38
                            radius: 4
                            color: dayCell.modelData.isToday
                                ? LazerTheme.settingsSelected
                                : (dayHover.hovered ? LazerTheme.settingsRowHover : LazerTheme.shade(LazerTheme.settingsRowHover, 0))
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
                                    color: LazerTheme.textPrimary
                                    font.family: root.monoFamily
                                    font.pixelSize: Math.round(11 * root.monoScale)
                                    font.bold: dayCell.modelData.isToday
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

                            HoverHandler { id: dayHover }
                        }
                    }
                }
            }
        }
    }
}
