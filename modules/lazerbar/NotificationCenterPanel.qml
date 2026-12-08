import QtQuick
import "NotificationCenterLogic.js" as Logic

// Mirror the settings composition while keeping the rail against the right edge.
Item {
    id: root

    property var notificationService: null
    property var uiSettings: null
    property var saveCallback: null
    property bool interactive: false
    property bool contentReady: false
    property real progress: 0
    property int selectedIndex: 0

    readonly property bool sidebarExpanded: !root.uiSettings || root.uiSettings.notificationCenterSidebarExpanded !== false
    property real collapseProgress: root.sidebarExpanded ? 1 : 0
    readonly property real panelWidth: width
    readonly property real sidebarWidth: Math.min(panelWidth, LazerTheme.settingsSidebarContractedWidth
        + (LazerTheme.settingsSidebarExpandedWidth - LazerTheme.settingsSidebarContractedWidth) * collapseProgress)
    readonly property real contentWidth: Math.min(LazerTheme.settingsContentWidth, panelWidth - sidebarWidth)
    // Keep the reading column beside the rail; the spare width opens on the
    // inward edge exactly as the settings panel does when its rail contracts.
    readonly property real contentRestX: panelWidth - sidebarWidth - contentWidth
    readonly property real contentStartX: panelWidth * 2 - contentWidth
    readonly property real slideProgress: MotionTokens.reducedMotion ? 1 : root.progress

    signal closeRequested()

    // Read-only seams for probes; the layers stay owned here.
    readonly property alias sidebarItem: sidebar
    readonly property alias contentItem: content

    enabled: root.interactive
    focus: root.interactive
    activeFocusOnTab: root.interactive

    function beginSession(): void {
        root.selectedIndex = 0
        sidebar.sessionActive = true
    }

    function endSession(): void {
        content.endSession()
        sidebar.sessionActive = false
    }

    function focusList(): void {
        content.focusList()
    }

    function toggleRail(): void {
        if (!root.uiSettings)
            return
        root.uiSettings.notificationCenterSidebarExpanded = !root.sidebarExpanded
        if (root.saveCallback)
            root.saveCallback()
    }

    // Animate the internal seam, never the size of the owner window.
    Behavior on collapseProgress {
        enabled: !MotionTokens.reducedMotion && root.interactive
        NumberAnimation { duration: MotionTokens.settingsSidebarCollapse; easing.type: Easing.OutQuint }
    }

    // Mirror the settings travel: the rail enters first, and the content starts
    // one panel width beyond the edge rather than at it.
    TwoLayerPopup {
        anchors.fill: parent
        orientation: TwoLayerPopup.Orientation.Horizontal
        animateLayerOpacity: false
        revealProgress: root.progress
        horizontalSidebarX: root.panelWidth - root.sidebarWidth * root.slideProgress
        horizontalContentX: root.contentStartX + (root.contentRestX - root.contentStartX) * root.slideProgress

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
            historyCount: root.notificationService ? root.notificationService.historyList.count : 0
            unreadCount: root.notificationService ? root.notificationService.unreadCount : 0
            stickyCount: root.notificationService ? root.notificationService.stickyList.count : 0
            dndEnabled: root.notificationService ? root.notificationService.dndEnabled : false
            onFilterSelected: index => root.selectedIndex = index
            onCloseRequested: root.closeRequested()
            onDndToggleRequested: {
                if (root.notificationService)
                    root.notificationService.dndEnabled = !root.notificationService.dndEnabled
            }
            onMarkAllReadRequested: {
                if (root.notificationService)
                    root.notificationService.markAllRead()
            }
            onCollapseToggleRequested: root.toggleRail()
        }

        // Extend the background to the right without stretching the history list.
        contentData: NotificationCenterContent {
            id: content
            z: 0
            width: root.contentWidth
            height: root.height
            backgroundExtend: root.panelWidth - root.sidebarWidth - root.contentWidth
            notificationService: root.notificationService
            filter: Logic.filters[root.selectedIndex]
            interactive: root.interactive
            contentReady: root.contentReady
        }
    }
}
