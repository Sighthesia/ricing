import QtQuick
import "../lazerbar" as Lazer
import "../../services" as Services

// Paged tray drawer body: lists hidden/elided tray items with pin toggles and
// slides in-place to a selected item's native D-Bus BarTrayMenuContent.
Item {
    id: root
    objectName: "trayDrawerRoot"

    property var payload: null
    readonly property var drawerItems: payload && payload.traySource
        ? (payload.traySource.drawerItems || [])
        : (payload && Array.isArray(payload.items) ? payload.items : [])
    readonly property real primaryMenuWidth: 244
    readonly property var activeTrayMenuContent: drawerTrayMenu

    // "list" is the folded-item list; "menu" shows the selected item's menu.
    property string page: "list"
    property var selectedEntry: null
    property real pageSlideProgress: 1
    property int pageSlideSign: 1
    property bool _pageSwapActive: false
    property real _pageFromHeight: 0

    signal dismissRequested()

    readonly property real listNaturalHeight: drawerItems.length > 0
        ? Math.min(360, listColumn.implicitHeight)
        : 36
    readonly property real menuNaturalHeight: menuHeader.height + 4 + drawerTrayMenu.implicitHeight
    readonly property real activePageHeight: root.page === "menu"
        ? root.menuNaturalHeight
        : root.listNaturalHeight

    implicitWidth: primaryMenuWidth
    implicitHeight: root._pageSwapActive
        ? root._pageFromHeight + (root.activePageHeight - root._pageFromHeight) * root.pageSlideProgress
        : root.activePageHeight

    function resetToList() {
        pageSlideAnim.stop()
        drawerTrayMenu.closeSubmenu()
        drawerTrayMenu.forgetCursor()
        root._pageSwapActive = false
        root.pageSlideProgress = 1
        root.page = "list"
        root.selectedEntry = null
    }

    function openItemMenu(entry) {
        if (!entry)
            return
        root._pageFromHeight = root.activePageHeight
        root.selectedEntry = entry
        root.pageSlideSign = 1
        if (Lazer.MotionTokens.reducedMotion) {
            root._pageSwapActive = false
            root.page = "menu"
            root.pageSlideProgress = 1
            return
        }
        root._pageSwapActive = true
        root.pageSlideProgress = 0
        root.page = "menu"
        pageSlideAnim.restart()
    }

    function returnToList() {
        if (root.page === "list")
            return
        drawerTrayMenu.closeSubmenu()
        drawerTrayMenu.forgetCursor()
        root._pageFromHeight = root.activePageHeight
        root.pageSlideSign = -1
        if (Lazer.MotionTokens.reducedMotion) {
            root._pageSwapActive = false
            root.page = "list"
            root.selectedEntry = null
            root.pageSlideProgress = 1
            return
        }
        root._pageSwapActive = true
        root.pageSlideProgress = 0
        root.page = "list"
        pageSlideAnim.restart()
    }

    onVisibleChanged: {
        if (!visible)
            root.resetToList()
    }

    onDrawerItemsChanged: {
        if (root.visible && root.page === "list" && root.drawerItems.length === 0) {
            root.dismissRequested()
            return
        }
        if (root.page !== "menu" || !root.selectedEntry)
            return
        var key = String(root.selectedEntry.slotKey || "")
        var found = null
        for (var i = 0; i < root.drawerItems.length; i++) {
            if (String(root.drawerItems[i].slotKey || "") === key) {
                found = root.drawerItems[i]
                break
            }
        }
        if (found)
            root.selectedEntry = found
    }

    NumberAnimation {
        id: pageSlideAnim
        target: root
        property: "pageSlideProgress"
        from: 0
        to: 1
        duration: Lazer.MotionTokens.medium
        easing.type: Easing.OutQuint
        onFinished: {
            root._pageSwapActive = false
            if (root.page === "list")
                root.selectedEntry = null
        }
    }

    // Main-column viewport clips only during page slides so second-level D-Bus
    // submenus remain unclipped at rest.
    Item {
        id: pageViewport
        x: 0
        y: 0
        width: root.primaryMenuWidth
        height: root.implicitHeight
        clip: root._pageSwapActive

        // Page 0: scrollable list of hidden and elided tray icons.
        Item {
            id: listPage
            objectName: "trayDrawerListPage"
            width: root.primaryMenuWidth
            height: root.listNaturalHeight
            visible: root.page === "list" || root._pageSwapActive
            enabled: root.page === "list" && !root._pageSwapActive
            x: root.page === "list"
                ? (root._pageSwapActive ? root.pageSlideSign * root.primaryMenuWidth * (1 - root.pageSlideProgress) : 0)
                : (-root.pageSlideSign * root.primaryMenuWidth * root.pageSlideProgress)
            opacity: root.page === "list"
                ? (root._pageSwapActive ? root.pageSlideProgress : 1)
                : (1 - root.pageSlideProgress)

            // Empty placeholder when all tray icons are pinned and fit on the bar.
            Rectangle {
                anchors.fill: parent
                radius: 0
                color: Lazer.LazerTheme.settingsCard
                visible: root.drawerItems.length === 0

                Text {
                    anchors.centerIn: parent
                    text: Services.Tr.q("tray.drawerEmpty")
                    color: Lazer.LazerTheme.textMuted
                    font.pixelSize: 11
                }
            }

            Flickable {
                id: listFlick
                anchors.fill: parent
                visible: root.drawerItems.length > 0
                clip: true
                contentWidth: width
                contentHeight: listColumn.implicitHeight
                interactive: contentHeight > height + 1
                boundsBehavior: Flickable.StopAtBounds

                Column {
                    id: listColumn
                    width: listFlick.width
                    spacing: 4

                    Repeater {
                        model: root.drawerItems

                        // One folded tray item row with activate, menu and pin actions.
                        delegate: Rectangle {
                            id: entryRow
                            objectName: "trayDrawerRow"

                            required property var modelData
                            required property int index

                            readonly property string pinKey: String(modelData && modelData.pinKey ? modelData.pinKey : "")
                            readonly property bool isPinned: {
                                Services.SettingsService.traySettingsRevision
                                return pinKey !== "" && Services.SettingsService.isTrayItemPinned(pinKey)
                            }
                            readonly property bool hasMenu: !!(modelData && modelData.hasMenu)

                            width: listColumn.width
                            height: 36
                            radius: 0
                            color: rowHover.hovered
                                ? Lazer.LazerTheme.settingsCardHover
                                : Lazer.LazerTheme.settingsCard

                            Behavior on color { ColorAnimation { duration: Lazer.MotionTokens.fast } }

                            // Click flash confirms row activation.
                            Lazer.ClickFlash {
                                id: rowFlash
                                anchors.fill: parent
                                radius: 0
                                surfaceColor: Lazer.LazerTheme.settingsCard
                                glowSpread: Lazer.LazerTheme.glowReachNarrow
                            }

                            HoverHandler {
                                id: rowHover
                                blocking: false
                            }

                            // Primary click activates or opens menu; right click opens menu.
                            TapHandler {
                                acceptedButtons: Qt.LeftButton
                                gesturePolicy: TapHandler.ReleaseWithinBounds
                                onTapped: {
                                    rowFlash.restart()
                                    if (entryRow.modelData && entryRow.modelData.onlyMenu && entryRow.hasMenu) {
                                        root.openItemMenu(entryRow.modelData)
                                        return
                                    }
                                    if (entryRow.modelData && typeof entryRow.modelData.onActivate === "function") {
                                        entryRow.modelData.onActivate()
                                        root.dismissRequested()
                                    } else if (entryRow.hasMenu) {
                                        root.openItemMenu(entryRow.modelData)
                                    }
                                }
                            }

                            TapHandler {
                                acceptedButtons: Qt.RightButton
                                gesturePolicy: TapHandler.ReleaseWithinBounds
                                onTapped: {
                                    if (entryRow.hasMenu) {
                                        rowFlash.restart()
                                        root.openItemMenu(entryRow.modelData)
                                    }
                                }
                            }

                            // Leading icon and title label.
                            Row {
                                anchors.left: parent.left
                                anchors.leftMargin: 10
                                anchors.right: actionButtons.left
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 8

                                Image {
                                    width: 18
                                    height: 18
                                    anchors.verticalCenter: parent.verticalCenter
                                    source: entryRow.modelData ? String(entryRow.modelData.iconSource || "") : ""
                                    sourceSize.width: 24
                                    sourceSize.height: 24
                                    asynchronous: true
                                    fillMode: Image.PreserveAspectFit
                                    smooth: true
                                }

                                Text {
                                    width: Math.max(0, parent.width - 26)
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: entryRow.modelData ? String(entryRow.modelData.label || "") : ""
                                    color: Lazer.LazerTheme.textPrimary
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                }
                            }

                            // Trailing pin and menu disclosure actions.
                            Row {
                                id: actionButtons
                                anchors.right: parent.right
                                anchors.rightMargin: 4
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2

                                // Pin/unpin toggle button.
                                Rectangle {
                                    id: pinBtn
                                    objectName: "trayDrawerPinButton"
                                    width: 28
                                    height: 28
                                    radius: 4
                                    visible: entryRow.pinKey !== ""
                                    color: pinHover.hovered
                                        ? Lazer.LazerTheme.hoverFill
                                        : Lazer.LazerTheme.shade(Lazer.LazerTheme.hoverFill, 0)
                                    scale: pinTap.pressed ? Lazer.MotionTokens.pressScale : 1

                                    Behavior on color { ColorAnimation { duration: Lazer.MotionTokens.fast } }
                                    Behavior on scale {
                                        enabled: !Lazer.MotionTokens.reducedMotion
                                        NumberAnimation { duration: Lazer.MotionTokens.fast; easing.type: Easing.OutQuint }
                                    }

                                    Lazer.ClickFlash {
                                        id: pinFlash
                                        anchors.fill: parent
                                        radius: 4
                                        surfaceColor: Lazer.LazerTheme.settingsCard
                                        glowSpread: Lazer.LazerTheme.glowReachNarrow
                                    }

                                    BarIcon {
                                        anchors.centerIn: parent
                                        width: 14
                                        height: 14
                                        source: Qt.resolvedUrl("../lazerbar/icons/pin.svg")
                                        tint: entryRow.isPinned
                                            ? Lazer.LazerTheme.accentColor
                                            : (pinHover.hovered ? Lazer.LazerTheme.textPrimary : Lazer.LazerTheme.textMuted)
                                        opacity: entryRow.isPinned ? 1 : (pinHover.hovered ? 0.95 : 0.72)

                                        Behavior on opacity { NumberAnimation { duration: Lazer.MotionTokens.fast } }
                                    }

                                    HoverHandler { id: pinHover; blocking: false }
                                    TapHandler {
                                        id: pinTap
                                        acceptedButtons: Qt.LeftButton
                                        gesturePolicy: TapHandler.ReleaseWithinBounds
                                        onTapped: {
                                            pinFlash.restart()
                                            Services.SettingsService.toggleTrayItemPinned(entryRow.pinKey)
                                        }
                                    }
                                }

                                // Menu disclosure button opens the item's native D-Bus menu page.
                                Rectangle {
                                    id: menuBtn
                                    objectName: "trayDrawerMenuButton"
                                    width: 28
                                    height: 28
                                    radius: 4
                                    visible: entryRow.hasMenu
                                    color: menuHover.hovered
                                        ? Lazer.LazerTheme.hoverFill
                                        : Lazer.LazerTheme.shade(Lazer.LazerTheme.hoverFill, 0)
                                    scale: menuTap.pressed ? Lazer.MotionTokens.pressScale : 1

                                    Behavior on color { ColorAnimation { duration: Lazer.MotionTokens.fast } }
                                    Behavior on scale {
                                        enabled: !Lazer.MotionTokens.reducedMotion
                                        NumberAnimation { duration: Lazer.MotionTokens.fast; easing.type: Easing.OutQuint }
                                    }

                                    Lazer.ClickFlash {
                                        id: menuFlash
                                        anchors.fill: parent
                                        radius: 4
                                        surfaceColor: Lazer.LazerTheme.settingsCard
                                        glowSpread: Lazer.LazerTheme.glowReachNarrow
                                    }

                                    BarIcon {
                                        anchors.centerIn: parent
                                        width: 14
                                        height: 14
                                        source: Qt.resolvedUrl("../lazerbar/icons/chevron-right.svg")
                                        tint: menuHover.hovered ? Lazer.LazerTheme.textPrimary : Lazer.LazerTheme.textMuted
                                    }

                                    HoverHandler { id: menuHover; blocking: false }
                                    TapHandler {
                                        id: menuTap
                                        acceptedButtons: Qt.LeftButton
                                        gesturePolicy: TapHandler.ReleaseWithinBounds
                                        onTapped: {
                                            menuFlash.restart()
                                            root.openItemMenu(entryRow.modelData)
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

    // Page 1: selected item's back header + native BarTrayMenuContent. Kept
    // outside `pageViewport` when settled so second-level D-Bus submenus paint
    // and receive pointer input beyond `primaryMenuWidth`.
    Item {
        id: menuPage
        objectName: "trayDrawerMenuPage"
        width: root.width
        height: root.menuNaturalHeight
        visible: root.page === "menu" || root._pageSwapActive
        enabled: root.page === "menu" && !root._pageSwapActive
        clip: root._pageSwapActive
        x: root.page === "menu"
            ? (root._pageSwapActive ? root.pageSlideSign * root.primaryMenuWidth * (1 - root.pageSlideProgress) : 0)
            : (-root.pageSlideSign * root.primaryMenuWidth * root.pageSlideProgress)
        opacity: root.page === "menu"
            ? (root._pageSwapActive ? root.pageSlideProgress : 1)
            : (1 - root.pageSlideProgress)

        // Compact back header for returning to the drawer list or pinning the active item.
        Rectangle {
            id: menuHeader
            width: root.primaryMenuWidth
            height: 34
            radius: 0
            color: Lazer.LazerTheme.settingsCard

            readonly property string selectedPinKey: root.selectedEntry
                ? String(root.selectedEntry.pinKey || "") : ""
            readonly property bool selectedPinned: {
                Services.SettingsService.traySettingsRevision
                return selectedPinKey !== "" && Services.SettingsService.isTrayItemPinned(selectedPinKey)
            }

            // Back button returns to page 0.
            Rectangle {
                id: backBtn
                objectName: "trayDrawerBackButton"
                anchors.left: parent.left
                anchors.leftMargin: 3
                anchors.verticalCenter: parent.verticalCenter
                width: 28
                height: 28
                radius: 4
                color: backHover.hovered
                    ? Lazer.LazerTheme.hoverFill
                    : Lazer.LazerTheme.shade(Lazer.LazerTheme.hoverFill, 0)
                scale: backTap.pressed ? Lazer.MotionTokens.pressScale : 1

                Behavior on color { ColorAnimation { duration: Lazer.MotionTokens.fast } }
                Behavior on scale {
                    enabled: !Lazer.MotionTokens.reducedMotion
                    NumberAnimation { duration: Lazer.MotionTokens.fast; easing.type: Easing.OutQuint }
                }

                Lazer.ClickFlash {
                    id: backFlash
                    anchors.fill: parent
                    radius: 4
                    surfaceColor: Lazer.LazerTheme.settingsCard
                    glowSpread: Lazer.LazerTheme.glowReachNarrow
                }

                BarIcon {
                    anchors.centerIn: parent
                    width: 14
                    height: 14
                    source: Qt.resolvedUrl("../lazerbar/icons/chevron-left.svg")
                    tint: backHover.hovered ? Lazer.LazerTheme.textPrimary : Lazer.LazerTheme.textMuted
                }

                HoverHandler { id: backHover; blocking: false }
                TapHandler {
                    id: backTap
                    acceptedButtons: Qt.LeftButton
                    gesturePolicy: TapHandler.ReleaseWithinBounds
                    onTapped: {
                        backFlash.restart()
                        root.returnToList()
                    }
                }
            }

            // Selected item icon and title.
            Row {
                anchors.left: backBtn.right
                anchors.leftMargin: 6
                anchors.right: headerPinBtn.left
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6

                Image {
                    width: 16
                    height: 16
                    anchors.verticalCenter: parent.verticalCenter
                    source: root.selectedEntry ? String(root.selectedEntry.iconSource || "") : ""
                    sourceSize.width: 20
                    sourceSize.height: 20
                    asynchronous: true
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                }

                Text {
                    width: Math.max(0, parent.width - 22)
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.selectedEntry ? String(root.selectedEntry.label || "") : ""
                    color: Lazer.LazerTheme.textPrimary
                    font.pixelSize: 12
                    font.bold: true
                    elide: Text.ElideRight
                }
            }

            // Pin button on the menu subpage.
            Rectangle {
                id: headerPinBtn
                anchors.right: parent.right
                anchors.rightMargin: 3
                anchors.verticalCenter: parent.verticalCenter
                width: 28
                height: 28
                radius: 4
                visible: menuHeader.selectedPinKey !== ""
                color: headerPinHover.hovered
                    ? Lazer.LazerTheme.hoverFill
                    : Lazer.LazerTheme.shade(Lazer.LazerTheme.hoverFill, 0)
                scale: headerPinTap.pressed ? Lazer.MotionTokens.pressScale : 1

                Behavior on color { ColorAnimation { duration: Lazer.MotionTokens.fast } }
                Behavior on scale {
                    enabled: !Lazer.MotionTokens.reducedMotion
                    NumberAnimation { duration: Lazer.MotionTokens.fast; easing.type: Easing.OutQuint }
                }

                Lazer.ClickFlash {
                    id: headerPinFlash
                    anchors.fill: parent
                    radius: 4
                    surfaceColor: Lazer.LazerTheme.settingsCard
                    glowSpread: Lazer.LazerTheme.glowReachNarrow
                }

                BarIcon {
                    anchors.centerIn: parent
                    width: 14
                    height: 14
                    source: Qt.resolvedUrl("../lazerbar/icons/pin.svg")
                    tint: menuHeader.selectedPinned
                        ? Lazer.LazerTheme.accentColor
                        : (headerPinHover.hovered ? Lazer.LazerTheme.textPrimary : Lazer.LazerTheme.textMuted)
                }

                HoverHandler { id: headerPinHover; blocking: false }
                TapHandler {
                    id: headerPinTap
                    acceptedButtons: Qt.LeftButton
                    gesturePolicy: TapHandler.ReleaseWithinBounds
                    onTapped: {
                        headerPinFlash.restart()
                        Services.SettingsService.toggleTrayItemPinned(menuHeader.selectedPinKey)
                    }
                }
            }
        }

        // Native D-Bus tray menu for the selected drawer item.
        BarTrayMenuContent {
            id: drawerTrayMenu
            y: menuHeader.height + 4
            width: parent.width
            menuHandle: root.page === "menu" && root.selectedEntry
                ? (root.selectedEntry.menuHandle || null) : null
            trayItem: root.page === "menu" && root.selectedEntry
                ? (root.selectedEntry.trayItem || null) : null
            onDismissRequested: root.dismissRequested()
        }
    }
}
