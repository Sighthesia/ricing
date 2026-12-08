pragma ComponentBehavior: Bound
import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services

// Present the selected history filter in the space beside the rail.
Item {
    id: root

    property var notificationService: null
    property string filter: "all"
    property bool contentReady: false
    property bool interactive: false
    property real backgroundExtend: 0
    property bool _presented: false

    function endSession(): void {
        root._presented = false
    }

    function focusList(): void {
        if (root.interactive && root.contentReady)
            list.forceActiveFocus()
    }

    function refreshRows(resetScroll: bool): void {
        if (!root.contentReady || !root.notificationService)
            return
        const index = list.currentIndex
        const id = index >= 0 && index < rows.count ? rows.get(index).notificationId : ""
        const atTop = list.atYBeginning && !list.moving
        const nextRows = Logic.rowsFor(root.notificationService.historyList, root.filter)
        const newestChanged = nextRows.length > 0
            && (rows.count === 0 || rows.get(0).notificationId !== nextRows[0].notificationId)
        Logic.reconcile(rows, nextRows)
        if (resetScroll) {
            list.cancelFlick()
            list.currentIndex = rows.count > 0 ? 0 : -1
        } else {
            const retained = Logic.indexOfId(rows, id, 0)
            list.currentIndex = retained >= 0 ? retained : Math.min(Math.max(0, index), rows.count - 1)
        }
        if (resetScroll || (atTop && newestChanged)) {
            list.forceLayout()
            list.positionViewAtBeginning()
        }
    }

    function refreshAfterRevision(): void {
        root.refreshRows(false)
    }

    onFilterChanged: root.refreshRows(true)
    onNotificationServiceChanged: root.refreshRows(true)
    onContentReadyChanged: {
        if (root.contentReady) {
            root.refreshRows(true)
            root._presented = true
        }
    }

    // Read the service only after its derived history state has settled.
    Connections {
        target: root.notificationService
        function onHistoryRevisionChanged() { Qt.callLater(root.refreshAfterRevision) }
    }

    // Store only the view's projection so insert/remove transitions retain delegates.
    ListModel { id: rows }
    readonly property alias listItem: list
    readonly property int rowCount: rows.count

    // Paint the content column and the gap the contracted rail opens beside it.
    Rectangle {
        width: root.width + root.backgroundExtend
        height: root.height
        color: LazerTheme.settingsPanel
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Keep the title and live unread count in a single square-edged band.
    Rectangle {
        id: titleBand
        width: root.width
        height: 56
        color: LazerTheme.settingsRail
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Text {
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.right: unreadText.left
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: Services.Tr.q("widget.notifications")
            color: LazerTheme.textPrimary
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            font.pixelSize: 18
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }
        Text {
            id: unreadText
            anchors.right: parent.right
            anchors.rightMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            text: {
                const unread = root.notificationService ? root.notificationService.unreadCount : 0
                return unread > 0 ? Services.Tr.n("cc.notifications.unread", unread)
                                  : Services.Tr.q("cc.notifications.noUnread")
            }
            color: LazerTheme.textMuted
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            font.pixelSize: 12
        }
    }

    // Group the cards on a single settings section surface.
    Rectangle {
        id: section
        anchors.top: titleBand.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 8
        color: LazerTheme.settingsSection
        visible: opacity > 0
        opacity: root._presented ? 1 : 0
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        Behavior on opacity {
            enabled: root._presented && !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }

        // Scroll and activate the matching rows without writing view state to history.
        ListView {
            id: list
            anchors.fill: parent
            anchors.topMargin: 6
            anchors.bottomMargin: 6
            clip: true
            spacing: 4
            model: rows
            enabled: root.contentReady && root.interactive
            interactive: enabled
            activeFocusOnTab: enabled
            keyNavigationEnabled: enabled
            boundsBehavior: Flickable.StopAtBounds
            readonly property NotificationCenterRow selectedRow: currentItem as NotificationCenterRow

            add: Transition {
                enabled: root._presented && !MotionTokens.reducedMotion
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: MotionTokens.fast; easing.type: Easing.OutQuint }
            }
            remove: Transition {
                enabled: root._presented && !MotionTokens.reducedMotion
                NumberAnimation { property: "opacity"; to: 0; duration: MotionTokens.fast; easing.type: Easing.InQuad }
            }
            displaced: Transition {
                enabled: root._presented && !MotionTokens.reducedMotion
                NumberAnimation { property: "y"; duration: MotionTokens.medium; easing.type: Easing.OutQuint }
            }
            move: Transition {
                enabled: root._presented && !MotionTokens.reducedMotion
                NumberAnimation { property: "y"; duration: MotionTokens.medium; easing.type: Easing.OutQuint }
            }

            delegate: NotificationCenterRow {
                id: row
                width: Math.min(LazerTheme.notificationCardWidth, list.width)
                height: implicitHeight
                interactive: list.enabled
                selected: list.activeFocus && list.currentItem === row
                onReadRequested: {
                    list.currentIndex = row.index
                    root.focusList()
                    root.notificationService.markRead(row.notificationId)
                }
                onRemoveRequested: {
                    list.currentIndex = row.index
                    root.focusList()
                    root.notificationService.removeHistory(row.notificationId)
                }
            }

            Keys.onPressed: event => {
                if (!list.enabled || !list.selectedRow)
                    return
                if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    list.selectedRow.markRead()
                    event.accepted = true
                } else if (event.key === Qt.Key_Delete) {
                    list.selectedRow.remove()
                    event.accepted = true
                }
            }
        }

        // Announce the selected filter's empty state after the last card leaves.
        Text {
            anchors.centerIn: parent
            width: Math.max(0, parent.width - 24)
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            visible: opacity > 0
            opacity: rows.count === 0 ? 1 : 0
            text: Services.Tr.q("notificationCenter.empty." + root.filter)
            color: LazerTheme.textMuted
            font.pixelSize: 15
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }
    }
}
