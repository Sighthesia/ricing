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
    property real waveProgress: 1
    property int waveDirection: 1
    property bool _presented: false
    property bool _clearingAll: false
    property var _exitCards: []
    property int _exitIndex: 0

    // Populate before the slide starts so the cards are already there when the
    // panel arrives; subsequent arrivals still use the list's entry transition.
    function beginSession(): void {
        root.filter = "all"
        root.refreshRows(true, true)
        root._presented = true
    }

    function endSession(): void {
        root._presented = false
    }

    // Retire every visible card with the toast fling, then drop any history
    // that never had a delegate (offscreen rows) and the visible toasts.
    function clearAllAnimated(): void {
        if (root._clearingAll || !root.notificationService)
            return
        root._clearingAll = true
        root._exitCards = []
        for (let i = 0; i < list.count; ++i) {
            const item = list.itemAtIndex(i)
            if (item)
                root._exitCards.push(item)
        }
        root._exitIndex = 0
        if (root._exitCards.length === 0) {
            root.notificationService.clearHistory()
            root._clearingAll = false
            return
        }
        clearStep.stop()
        clearTail.stop()
        clearStep.restart()
    }

    function focusList(): void {
        if (root.interactive && root.contentReady)
            list.forceActiveFocus()
    }

    function refreshRows(resetScroll: bool, allowBeforeReady: bool): void {
        if (!root.notificationService || (!root.contentReady && allowBeforeReady !== true))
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

    // Segmented filter strip (All / Pinned) over the pinned rail backing.
    // Read state is not a category here: unread styling on the cards carries
    // it, and a separate Unread tab only duplicated the All list's head.
    // Opaque only when settled/active so scrolled cards pass cleanly underneath.
    Rectangle {
        id: filterBand
        z: 2
        y: 0
        width: root.width
        height: 34
        color: root.interactive ? LazerTheme.settingsRail : LazerTheme.shade(LazerTheme.settingsRail, 0)
        readonly property real tabWidth: width / Logic.filters.length
        readonly property int activeFilterIndex: Math.max(0, Logic.filters.indexOf(root.filter))
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

        Item {
            anchors.fill: parent
            opacity: Logic.staggerEase(root.waveProgress, 0)
            transform: Translate {
                y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 0, 14)
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: LazerTheme.divider
                opacity: 0.7
            }

            Repeater {
                model: Logic.filters

                delegate: Item {
                    id: filterTab
                    required property int index
                    required property string modelData
                    readonly property bool selected: root.filter === filterTab.modelData
                    readonly property int count: {
                        if (!root.notificationService)
                            return 0
                        if (filterTab.modelData === "sticky")
                            return root.notificationService.stickyList.count
                        return root.notificationService.historyList.count
                    }
                    x: filterTab.index * filterBand.tabWidth
                    width: filterBand.tabWidth
                    height: filterBand.height

                    Rectangle {
                        anchors.fill: parent
                        radius: 0
                        color: filterTabHover.hovered && !filterTab.selected
                            ? LazerTheme.settingsRowHover
                            : LazerTheme.shade(LazerTheme.settingsRowHover, 0)
                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }

                    Row {
                        anchors.centerIn: parent
                        spacing: 4

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: Services.Tr.q("notificationCenter.filter." + filterTab.modelData)
                            color: filterTab.selected || filterTabHover.hovered
                                ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                            font.pixelSize: 11
                            font.bold: filterTab.selected
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            visible: filterTab.count > 0
                            text: String(filterTab.count)
                            color: filterTab.selected ? LazerTheme.accentColor : LazerTheme.textMuted
                            font.family: Services.SettingsService.monoFontFamily
                            font.pixelSize: Math.round(10 * Services.SettingsService.monoFontScale)
                            font.bold: filterTab.selected
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }
                    }

                    ClickFlash {
                        id: filterTabFlash
                        anchors.fill: parent
                        radius: 0
                        surfaceColor: LazerTheme.settingsRail
                    }

                    HoverHandler { id: filterTabHover; enabled: root.interactive }
                    TapHandler {
                        enabled: root.interactive
                        onTapped: {
                            filterTabFlash.restart()
                            root.filter = filterTab.modelData
                        }
                    }
                }
            }

            Rectangle {
                y: filterBand.height - height
                x: filterBand.activeFilterIndex * filterBand.tabWidth + 12
                width: Math.max(16, filterBand.tabWidth - 24)
                height: LazerTheme.barIndicatorHeight
                radius: LazerTheme.barIndicatorRadius
                color: LazerTheme.accentColor
                Behavior on x {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                }
            }
        }
    }

    // Host the cards over the pinned section backing without clipping flings.
    Item {
        id: section
        anchors.top: filterBand.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottomMargin: 8
        visible: opacity > 0
        opacity: root._presented ? 1 : 0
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
            anchors.leftMargin: 20
            anchors.rightMargin: 20
            // The fling has to leave the list, so the view does not clip; the
            // opaque title band above covers rows scrolled past the top.
            clip: false
            spacing: 6
            model: rows
            enabled: root.contentReady && root.interactive
            interactive: enabled
            activeFocusOnTab: enabled
            keyNavigationEnabled: enabled
            boundsBehavior: Flickable.StopAtBounds
            readonly property LazerNotificationPopup selectedRow: currentItem as LazerNotificationPopup

            // History cards enter like a toast: their own card animation stays
            // off, and the view owns the slide/fade on model insertion.
            add: Transition {
                enabled: root._presented && !MotionTokens.reducedMotion
                NumberAnimation { property: "x"; from: list.width; to: 0; duration: MotionTokens.notificationEntrySlide; easing.type: Easing.OutQuint }
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: MotionTokens.notificationEntryFade; easing.type: Easing.OutQuint }
            }
            remove: Transition {
                enabled: root._presented && !MotionTokens.reducedMotion
                NumberAnimation { property: "opacity"; to: 0; duration: MotionTokens.fast; easing.type: Easing.InCubic }
                NumberAnimation { property: "scale"; to: 0.96; duration: MotionTokens.fast; easing.type: Easing.InCubic }
            }
            displaced: Transition {
                enabled: root._presented && !MotionTokens.reducedMotion
                NumberAnimation { property: "y"; duration: MotionTokens.medium; easing.type: Easing.OutQuint }
            }
            move: Transition {
                enabled: root._presented && !MotionTokens.reducedMotion
                NumberAnimation { property: "y"; duration: MotionTokens.medium; easing.type: Easing.OutQuint }
            }

            // The history row is the toast card with a read/remove contract.
            delegate: LazerNotificationPopup {
                id: card
                // This file is a bound component, so the view's model context
                // has to be requested explicitly.
                required property var model
                required property int index
                width: list.width
                historyMode: true
                waveDrivenOpacity: root.waveProgress < 1
                opacity: card.openState ? Logic.staggerEase(root.waveProgress, 1 + card.index) : 0
                transform: Translate {
                    x: MotionTokens.reducedMotion || root.waveProgress >= 1
                        ? 0 : Logic.staggerOffset(root.waveProgress, 1 + card.index, 20)
                    y: MotionTokens.reducedMotion || root.waveProgress >= 1
                        ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1 + card.index, 28)
                }
                appName: model.appName ?? ""
                summary: model.summary ?? ""
                body: model.body ?? ""
                iconSource: model.icon ?? ""
                metaTimestamp: model.timestamp ?? 0
                pinned: model.sticky ?? false
                selected: list.activeFocus && list.currentItem === card
                onReadRequested: {
                    list.currentIndex = index
                    root.focusList()
                    root.notificationService.markRead(model.notificationId)
                }
                onDismissRequested: root.notificationService.removeHistory(model.notificationId)
            }

            Keys.onPressed: event => {
                if (!list.enabled || !list.selectedRow)
                    return
                if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    list.selectedRow.markRead()
                    event.accepted = true
                } else if (event.key === Qt.Key_Delete) {
                    list.selectedRow.requestDismiss()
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
            opacity: rows.count === 0 ? Logic.staggerEase(root.waveProgress, 1) : 0
            transform: Translate {
                y: MotionTokens.reducedMotion ? 0 : root.waveDirection * Logic.staggerOffset(root.waveProgress, 1, 20)
            }
            text: Services.Tr.q("notificationCenter.empty." + root.filter)
            color: LazerTheme.textMuted
            font.pixelSize: 15
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            // Disabled while the wave owns opacity, or its reset to 0 lags
            // behind the switch and flashes the empty state at full alpha.
            Behavior on opacity {
                enabled: root.waveProgress >= 1
                NumberAnimation { duration: MotionTokens.fast }
            }
        }
    }

    // Stagger the visible cards into their flings, then retire the rest once
    // the last fling has had time to leave.
    Timer {
        id: clearStep
        interval: MotionTokens.settingsSidebarStagger
        repeat: true
        onTriggered: {
            if (root._exitIndex >= root._exitCards.length) {
                stop()
                clearTail.restart()
                return
            }
            const card = root._exitCards[root._exitIndex++]
            if (card)
                card.requestDismiss()
        }
    }

    Timer {
        id: clearTail
        interval: MotionTokens.notificationFlingFade + MotionTokens.fast
        repeat: false
        onTriggered: {
            if (root.notificationService)
                root.notificationService.clearHistory()
            root._clearingAll = false
            root._exitCards = []
            root._exitIndex = 0
        }
    }
}
