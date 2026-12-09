import QtQuick
import "../lazerbar" as Lazer
import "../../services" as Services

// Paged tray drawer body aligned with BarContextPopupActions: lists hidden and
// elided tray items on the root page ("") and slides in-place to a selected
// item's native BarTrayMenuContent ("menu") inside a strictly clipped frame.
Item {
    id: root
    objectName: "trayDrawerRoot"

    property var payload: null
    readonly property var drawerItems: payload && payload.traySource
        ? (payload.traySource.drawerItems || [])
        : (payload && Array.isArray(payload.items) ? payload.items : [])
    readonly property real primaryMenuWidth: 244
    readonly property var activeTrayMenuContent: drawerTrayMenu

    // "" is the folded-item list; "menu" is the selected item's native menu.
    property string page: ""
    // A selected item's menu page is a deliberate page switch, like a
    // context menu's subpage: the host holds the hover popup while it is up
    // instead of collapsing it when the pointer leaves.
    readonly property bool holdOpen: page === "menu"
    property string _outgoingPage: ""
    property var selectedEntry: null
    property real _pageFromHeight: 0
    property bool _pageSwapActive: false
    property real pageSlideProgress: 1
    property int pageSlideSign: 1
    readonly property real pageSlideDistance: primaryMenuWidth

    signal dismissRequested()

    // Header slot open fraction (0..1) riding the same clock as the page slide,
    // matching BarContextPopupActions.headerWeight.
    readonly property real headerWeight: {
        if (root._outgoingPage === "")
            return root.page === "" ? 0 : root.pageSlideProgress
        if (root.page === "")
            return 1 - root.pageSlideProgress
        return 1
    }

    readonly property real listNaturalHeight: drawerItems.length > 0
        ? Math.min(360, listColumn.implicitHeight)
        : 36
    readonly property real menuNaturalHeight: Math.max(32, drawerTrayMenu.implicitHeight)

    function naturalPageHeight(name) {
        return name === "menu" ? root.menuNaturalHeight : root.listNaturalHeight
    }

    readonly property real pageHeight: root.naturalPageHeight(root.page)
    readonly property real pageClipHeight: !root._pageSwapActive
        ? root.pageHeight
        : root._pageFromHeight + (root.pageHeight - root._pageFromHeight) * root.pageSlideProgress

    implicitWidth: primaryMenuWidth
    implicitHeight: bodyFrame.implicitHeight

    function pageVisible(name) {
        return root.page === name || root._outgoingPage === name
    }

    function pageX(name) {
        if (root.page === name)
            return root.pageSlideSign * root.pageSlideDistance * (1 - root.pageSlideProgress)
        if (root._outgoingPage === name)
            return -root.pageSlideSign * root.pageSlideDistance * root.pageSlideProgress
        return 0
    }

    function pageOpacity(name) {
        if (root.page === name)
            return root.pageSlideProgress
        if (root._outgoingPage === name)
            return 1 - root.pageSlideProgress
        return 0
    }

    function resetToList() {
        pageSlideMotion.stop()
        drawerTrayMenu.closeSubmenu()
        drawerTrayMenu.forgetCursor()
        root._outgoingPage = ""
        root._pageFromHeight = 0
        root._pageSwapActive = false
        root.pageSlideProgress = 1
        root.page = ""
        root.selectedEntry = null
    }

    function beginPageSwap(next, sign) {
        if (next === root.page && root._outgoingPage === "")
            return
        if (root.pageSlideProgress < 1) {
            pageSlideMotion.stop()
            root.pageSlideProgress = 1
        }
        root._pageFromHeight = root.naturalPageHeight(root.page)
        root.pageSlideSign = Number(sign) < 0 ? -1 : 1
        if (Lazer.MotionTokens.reducedMotion) {
            root._pageSwapActive = false
            root._outgoingPage = ""
            root.page = next
            root.pageSlideProgress = 1
            if (next === "")
                root.selectedEntry = null
            return
        }
        root._pageSwapActive = true
        root.pageSlideProgress = 0
        root._outgoingPage = root.page
        root.page = next
        pageSlideMotion.restart()
    }

    function openItemMenu(entry) {
        if (!entry)
            return
        root.selectedEntry = entry
        root.beginPageSwap("menu", 1)
    }

    function returnToList() {
        if (root.page === "")
            return
        drawerTrayMenu.closeSubmenu()
        drawerTrayMenu.forgetCursor()
        root.beginPageSwap("", -1)
    }

    onVisibleChanged: {
        if (!visible)
            root.resetToList()
    }

    onDrawerItemsChanged: {
        if (root.visible && root.page === "" && root.drawerItems.length === 0) {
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

    // Fixed-width frame clipped during page transitions so neither the sliding
    // header nor either page can overflow outside the 244px primary column.
    // Releases clip at rest on "menu" so BarTrayMenuContent's second-level
    // D-Bus submenu can paint and receive input beyond the primary column.
    Item {
        id: bodyFrame
        objectName: "trayDrawerBodyFrame"
        x: 0
        y: 0
        width: root.primaryMenuWidth
        readonly property real headerGap: 6 * root.headerWeight
        readonly property real headerSlotHeight: pageHeader.height + headerGap
        implicitHeight: headerSlotHeight + pageHost.height
        height: implicitHeight
        clip: root._pageSwapActive || root.page === ""

        // Collapsible page header aligned with BarContextPopupActions.pageHeader.
        Item {
            id: pageHeader
            objectName: "trayDrawerPageHeader"
            width: bodyFrame.width
            y: 0
            height: 32 * root.headerWeight
            visible: height > 0.5
            x: root.page === ""
                ? -root.pageSlideSign * root.pageSlideDistance * root.pageSlideProgress
                : root.pageSlideSign * root.pageSlideDistance * (1 - root.pageSlideProgress)
            opacity: root.page === ""
                ? 1 - root.pageSlideProgress
                : root.pageSlideProgress

            readonly property string selectedPinKey: root.selectedEntry
                ? String(root.selectedEntry.pinKey || "") : ""
            readonly property bool selectedPinned: {
                Services.SettingsService.traySettingsRevision
                return selectedPinKey !== "" && Services.SettingsService.isTrayItemPinned(selectedPinKey)
            }

            Rectangle {
                anchors.fill: parent
                radius: 6
                color: Lazer.LazerTheme.settingsCard
            }

            // Back button returns to the folded tray list.
            Item {
                id: backButton
                objectName: "trayDrawerBackButton"
                width: 32
                height: parent.height
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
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
                anchors.left: backButton.right
                anchors.leftMargin: 4
                anchors.right: headerPinBtn.left
                anchors.rightMargin: 4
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

            // Pin button on the menu subpage header.
            Item {
                id: headerPinBtn
                width: 32
                height: parent.height
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                visible: pageHeader.selectedPinKey !== ""

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: 4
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
                        tint: pageHeader.selectedPinned
                            ? Lazer.LazerTheme.accentColor
                            : (headerPinHover.hovered ? Lazer.LazerTheme.textPrimary : Lazer.LazerTheme.textMuted)
                    }
                }

                HoverHandler { id: headerPinHover; blocking: false }
                TapHandler {
                    id: headerPinTap
                    acceptedButtons: Qt.LeftButton
                    gesturePolicy: TapHandler.ReleaseWithinBounds
                    onTapped: {
                        headerPinFlash.restart()
                        Services.SettingsService.toggleTrayItemPinned(pageHeader.selectedPinKey)
                    }
                }
            }
        }

        // Page host aligned with BarContextPopupActions.pageHost: both pages live
        // inside this fixed-width viewport, clipped during every transition.
        Item {
            id: pageHost
            objectName: "trayDrawerPageHost"
            width: bodyFrame.width
            y: bodyFrame.headerSlotHeight
            height: root.pageClipHeight
            clip: root._pageSwapActive || root.page === ""

            NumberAnimation {
                id: pageSlideMotion
                target: root
                property: "pageSlideProgress"
                from: 0
                to: 1
                duration: Lazer.MotionTokens.reducedMotion ? 0 : Lazer.MotionTokens.slow
                easing.type: Easing.OutCubic
                onFinished: {
                    if (root.pageSlideProgress >= 1) {
                        root._outgoingPage = ""
                        root._pageSwapActive = false
                        if (root.page === "")
                            root.selectedEntry = null
                    }
                }
            }

            // Root page (""): scrollable list of hidden and elided tray icons.
            Item {
                id: listPage
                objectName: "trayDrawerListPage"
                width: pageHost.width
                height: root.listNaturalHeight
                y: 0
                x: root.pageX("")
                visible: root.pageVisible("")
                enabled: root.page === "" && !root._pageSwapActive
                opacity: root.pageOpacity("")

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

                            // One folded tray item row with activate, pin and menu actions.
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

                                Row {
                                    id: actionButtons
                                    anchors.right: parent.right
                                    anchors.rightMargin: 4
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 2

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

            // Subpage ("menu"): selected item's native BarTrayMenuContent inside
            // the same clipped pageHost during transitions; unclipped at rest so
            // second-level D-Bus submenus remain accessible.
            Item {
                id: menuPage
                objectName: "trayDrawerMenuPage"
                width: pageHost.width
                height: root.menuNaturalHeight
                y: 0
                x: root.pageX("menu")
                visible: root.pageVisible("menu")
                enabled: root.page === "menu" && !root._pageSwapActive
                opacity: root.pageOpacity("menu")

                BarTrayMenuContent {
                    id: drawerTrayMenu
                    objectName: "trayDrawerMenuContent"
                    width: parent.width
                    menuHandle: (root.page === "menu" || root._outgoingPage === "menu") && root.selectedEntry
                        ? (root.selectedEntry.menuHandle || null) : null
                    trayItem: (root.page === "menu" || root._outgoingPage === "menu") && root.selectedEntry
                        ? (root.selectedEntry.trayItem || null) : null
                    onDismissRequested: root.dismissRequested()
                }
            }
        }
    }
}
