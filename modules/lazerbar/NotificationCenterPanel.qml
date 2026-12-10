import QtQuick
import "NotificationCenterLogic.js" as Logic

// Mirror the settings composition while keeping the rail against the right edge,
// hosting Notifications, Audio, Network, and Bluetooth pages with directional transitions.
Item {
    id: root

    property var notificationService: null
    property var volumeService: null
    property var networkService: null
    property var bluetoothService: null
    property var uiSettings: null
    property var saveCallback: null
    property bool interactive: false
    property bool contentReady: false
    property real progress: 0
    property string activePage: "notifications"
    readonly property int selectedIndex: Logic.pageIndex(root.activePage)

    // Single-clock directional vertical page switch matching the rail order.
    property string _currentPage: "notifications"
    property string _outgoingPage: ""
    property bool _pageSwapActive: false
    property real pageSlideProgress: 1
    property int pageSlideSign: 1
    readonly property real pageSlideTravel: 44

    readonly property bool sidebarExpanded: !root.uiSettings || root.uiSettings.notificationCenterSidebarExpanded !== false
    property real collapseProgress: root.sidebarExpanded ? 1 : 0
    readonly property real panelWidth: width
    readonly property real sidebarWidth: LazerTheme.settingsSidebarContractedWidth
        + (LazerTheme.settingsSidebarExpandedWidth - LazerTheme.settingsSidebarContractedWidth) * collapseProgress
    readonly property real contentWidth: LazerTheme.settingsContentWidth
    readonly property real contentStartX: panelWidth * 2 - contentWidth
    readonly property real slideProgress: MotionTokens.reducedMotion ? 1 : root.progress

    signal closeRequested()
    signal activePageSelected(string page)

    readonly property alias sidebarItem: sidebar
    readonly property alias contentItem: notificationsPage

    enabled: root.interactive
    focus: root.interactive
    activeFocusOnTab: root.interactive

    function _snapToPage(page): void {
        const normalized = Logic.pages[Logic.pageIndex(page)]
        pageSlideMotion.stop()
        root._currentPage = normalized
        root._outgoingPage = ""
        root._pageSwapActive = false
        root.pageSlideProgress = 1
    }

    function _syncPageTransition(nextPage, animate): void {
        const normalized = Logic.pages[Logic.pageIndex(nextPage)]
        if (normalized === root._currentPage && root._outgoingPage === "")
            return
        if (!animate || MotionTokens.reducedMotion) {
            root._snapToPage(normalized)
            return
        }
        if (root.pageSlideProgress < 1) {
            pageSlideMotion.stop()
            root.pageSlideProgress = 1
        }
        const fromIdx = Logic.pageIndex(root._currentPage)
        const toIdx = Logic.pageIndex(normalized)
        root.pageSlideSign = toIdx >= fromIdx ? 1 : -1
        root._outgoingPage = root._currentPage
        root._currentPage = normalized
        root._pageSwapActive = true
        root.pageSlideProgress = 0
        pageSlideMotion.restart()
    }

    function pageVisible(key): bool {
        return root._currentPage === key || root._outgoingPage === key
    }

    function pageY(key): real {
        if (!root._pageSwapActive)
            return 0
        if (root._currentPage === key)
            return root.pageSlideSign * root.pageSlideTravel * (1 - root.pageSlideProgress)
        if (root._outgoingPage === key)
            return -root.pageSlideSign * root.pageSlideTravel * root.pageSlideProgress
        return 0
    }

    function pageOpacity(key): real {
        if (!root._pageSwapActive)
            return root._currentPage === key ? 1 : 0
        if (root._currentPage === key)
            return Math.min(1, root.pageSlideProgress * 1.45)
        if (root._outgoingPage === key)
            return Math.max(0, 1 - root.pageSlideProgress * 1.6)
        return 0
    }

    function beginSession(initialPage): void {
        const target = initialPage && Logic.pages.indexOf(String(initialPage)) >= 0
            ? String(initialPage) : root.activePage
        root._snapToPage(target)
        if (root.activePage !== target)
            root.activePageSelected(target)
        sidebar.sessionActive = true
        notificationsPage.beginSession()
        audioPage.beginSession()
        networkPage.beginSession()
        bluetoothPage.beginSession()
    }

    function endSession(): void {
        root._snapToPage(root._currentPage)
        notificationsPage.endSession()
        audioPage.endSession()
        networkPage.endSession()
        bluetoothPage.endSession()
        sidebar.sessionActive = false
    }

    function selectPage(page): void {
        const normalized = Logic.pages[Logic.pageIndex(page)]
        root.activePageSelected(normalized)
        if (root.activePage !== normalized)
            root.activePage = normalized
        root.focusList()
    }

    function focusList(): void {
        if (root.activePage === "audio")
            audioPage.focusPrimary()
        else if (root.activePage === "network")
            networkPage.focusPrimary()
        else if (root.activePage === "bluetooth")
            bluetoothPage.focusPrimary()
        else
            notificationsPage.focusList()
    }

    function toggleRail(): void {
        if (!root.uiSettings)
            return
        root.uiSettings.notificationCenterSidebarExpanded = !root.sidebarExpanded
        if (root.saveCallback)
            root.saveCallback()
    }

    onActivePageChanged: root._syncPageTransition(root.activePage, root.interactive)
    Component.onCompleted: root._snapToPage(root.activePage)

    Behavior on collapseProgress {
        enabled: !MotionTokens.reducedMotion && root.interactive
        NumberAnimation { duration: MotionTokens.settingsSidebarCollapse; easing.type: Easing.OutQuint }
    }

    // One clock drives both outgoing and incoming pages during a rail switch.
    NumberAnimation {
        id: pageSlideMotion
        target: root
        property: "pageSlideProgress"
        from: 0
        to: 1
        duration: MotionTokens.reducedMotion ? 0 : MotionTokens.page
        easing.type: Easing.OutQuint
        onFinished: {
            if (root.pageSlideProgress >= 1) {
                root._outgoingPage = ""
                root._pageSwapActive = false
            }
        }
    }

    // Keep the rail leading the slide; both layers start outside the panel.
    TwoLayerPopup {
        anchors.fill: parent
        orientation: TwoLayerPopup.Orientation.Horizontal
        animateLayerOpacity: false
        revealProgress: root.progress
        horizontalSidebarX: root.panelWidth - root.sidebarWidth * root.slideProgress
        horizontalContentX: root.contentStartX * (1 - root.slideProgress)

        // The rail paints above the content when their travel overlaps.
        sidebarData: NotificationCenterSidebar {
            id: sidebar
            z: 1
            width: root.sidebarWidth
            height: root.height
            expanded: root.sidebarExpanded
            expansionProgress: root.collapseProgress
            interactive: root.interactive
            selectedIndex: root.selectedIndex
            unreadCount: root.notificationService ? root.notificationService.unreadCount : 0
            audioStreamCount: root.volumeService && root.volumeService.streams ? root.volumeService.streams.length : 0
            bluetoothConnectedCount: root.bluetoothService && root.bluetoothService.connectedDevices
                ? root.bluetoothService.connectedDevices.length : 0
            dndEnabled: root.notificationService ? root.notificationService.dndEnabled : false
            networkScanning: root.networkService ? root.networkService.scanningActive === true : false
            bluetoothScanning: root.bluetoothService ? root.bluetoothService.scanningActive === true : false
            onPageSelected: index => root.selectPage(Logic.pages[index])
            onCloseRequested: root.closeRequested()
            onDndToggleRequested: {
                if (root.notificationService)
                    root.notificationService.dndEnabled = !root.notificationService.dndEnabled
            }
            onClearAllRequested: {
                if (notificationsPage)
                    notificationsPage.clearAllAnimated()
                else if (root.notificationService)
                    root.notificationService.clearHistory()
            }
            onNetworkScanRequested: {
                if (root.networkService && typeof root.networkService.scan === "function")
                    root.networkService.scan()
            }
            onBluetoothScanRequested: {
                if (root.bluetoothService && typeof root.bluetoothService.startScan === "function")
                    root.bluetoothService.startScan()
            }
            onCollapseToggleRequested: root.toggleRail()
        }

        // Page host clips only while swapping so settled notification flings leave freely.
        contentData: Item {
            id: pageStack
            z: 0
            width: root.contentWidth
            height: root.height
            clip: root._pageSwapActive

            // Solid panel backing prevents transparency flash during page crossfade.
            Rectangle {
                anchors.fill: parent
                color: LazerTheme.settingsPanel
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            NotificationCenterContent {
                id: notificationsPage
                x: 0
                y: root.pageY("notifications")
                width: pageStack.width
                height: pageStack.height
                z: root._currentPage === "notifications" ? 2 : 1
                notificationService: root.notificationService
                interactive: root.interactive && root._currentPage === "notifications"
                contentReady: root.contentReady
                opacity: root.pageOpacity("notifications")
                visible: root.pageVisible("notifications")
            }

            SystemSidebarAudio {
                id: audioPage
                x: 0
                y: root.pageY("audio")
                width: pageStack.width
                height: pageStack.height
                z: root._currentPage === "audio" ? 2 : 1
                volumeService: root.volumeService
                interactive: root.interactive && root._currentPage === "audio"
                contentReady: root.contentReady
                activePage: root._currentPage === "audio"
                opacity: root.pageOpacity("audio")
                visible: root.pageVisible("audio")
            }

            SystemSidebarNetwork {
                id: networkPage
                x: 0
                y: root.pageY("network")
                width: pageStack.width
                height: pageStack.height
                z: root._currentPage === "network" ? 2 : 1
                networkService: root.networkService
                interactive: root.interactive && root._currentPage === "network"
                contentReady: root.contentReady
                activePage: root._currentPage === "network"
                opacity: root.pageOpacity("network")
                visible: root.pageVisible("network")
            }

            SystemSidebarBluetooth {
                id: bluetoothPage
                x: 0
                y: root.pageY("bluetooth")
                width: pageStack.width
                height: pageStack.height
                z: root._currentPage === "bluetooth" ? 2 : 1
                bluetoothService: root.bluetoothService
                interactive: root.interactive && root._currentPage === "bluetooth"
                contentReady: root.contentReady
                activePage: root._currentPage === "bluetooth"
                opacity: root.pageOpacity("bluetooth")
                visible: root.pageVisible("bluetooth")
            }
        }
    }
}
