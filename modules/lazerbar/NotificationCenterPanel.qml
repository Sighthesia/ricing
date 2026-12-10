import QtQuick
import "NotificationCenterLogic.js" as Logic

// Mirror the settings composition while keeping the rail against the right edge,
// hosting Notifications, Audio, Network, and Bluetooth pages.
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

    readonly property bool sidebarExpanded: !root.uiSettings || root.uiSettings.notificationCenterSidebarExpanded !== false
    property real collapseProgress: root.sidebarExpanded ? 1 : 0
    readonly property real panelWidth: width
    readonly property real sidebarWidth: Math.min(panelWidth, LazerTheme.settingsSidebarContractedWidth
        + (LazerTheme.settingsSidebarExpandedWidth - LazerTheme.settingsSidebarContractedWidth) * collapseProgress)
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

    function beginSession(initialPage): void {
        if (initialPage && Logic.pages.indexOf(String(initialPage)) >= 0)
            root.activePage = String(initialPage)
        sidebar.sessionActive = true
        notificationsPage.beginSession()
        audioPage.beginSession()
        networkPage.beginSession()
        bluetoothPage.beginSession()
    }

    function endSession(): void {
        notificationsPage.endSession()
        audioPage.endSession()
        networkPage.endSession()
        bluetoothPage.endSession()
        sidebar.sessionActive = false
    }

    function selectPage(page): void {
        const normalized = Logic.pages[Logic.pageIndex(page)]
        root.activePage = normalized
        root.activePageSelected(normalized)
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

    Behavior on collapseProgress {
        enabled: !MotionTokens.reducedMotion && root.interactive
        NumberAnimation { duration: MotionTokens.settingsSidebarCollapse; easing.type: Easing.OutQuint }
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

        // Page host without clipping so flung notification cards can leave to the left reserve.
        contentData: Item {
            id: pageStack
            z: 0
            width: root.contentWidth
            height: root.height
            clip: false

            NotificationCenterContent {
                id: notificationsPage
                anchors.fill: parent
                notificationService: root.notificationService
                interactive: root.interactive && root.activePage === "notifications"
                contentReady: root.contentReady
                opacity: root.activePage === "notifications" ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutCubic }
                }
            }

            SystemSidebarAudio {
                id: audioPage
                anchors.fill: parent
                volumeService: root.volumeService
                interactive: root.interactive && root.activePage === "audio"
                contentReady: root.contentReady
                activePage: root.activePage === "audio"
                opacity: root.activePage === "audio" ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutCubic }
                }
            }

            SystemSidebarNetwork {
                id: networkPage
                anchors.fill: parent
                networkService: root.networkService
                interactive: root.interactive && root.activePage === "network"
                contentReady: root.contentReady
                activePage: root.activePage === "network"
                opacity: root.activePage === "network" ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutCubic }
                }
            }

            SystemSidebarBluetooth {
                id: bluetoothPage
                anchors.fill: parent
                bluetoothService: root.bluetoothService
                interactive: root.interactive && root.activePage === "bluetooth"
                contentReady: root.contentReady
                activePage: root.activePage === "bluetooth"
                opacity: root.activePage === "bluetooth" ? 1 : 0
                visible: opacity > 0
                Behavior on opacity {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutCubic }
                }
            }
        }
    }
}
