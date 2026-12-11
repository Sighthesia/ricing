import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services

// Mirror the settings composition while keeping the rail against the right edge,
// hosting Notifications, Audio, Network, and Bluetooth pages under pinned chrome
// with a single-clock stagger wave on page switches.
Item {
    id: root

    property var notificationService: null
    property var volumeService: null
    property var networkService: null
    property var bluetoothService: null
    property var batteryService: null
    property var calendarService: null
    property var uiSettings: null
    property var saveCallback: null
    property bool interactive: false
    property bool contentReady: false
    property real progress: 0
    property string activePage: "notifications"
    readonly property int selectedIndex: Logic.pageIndex(root.activePage)

    // Pinned-chrome page switch state: the outgoing page clears instantly
    // so only the incoming components carry the 600ms stagger fade.
    property string _currentPage: "notifications"
    property string _outgoingTitle: ""
    property int pageSlideSign: 1
    property real titleSwapProgress: 1
    property real incomingWaveProgress: 1
    property var sectionLayout: ({})
    property var activeSubKeys: []
    property var expandedSubKeys: []

    readonly property bool sidebarExpanded: !root.uiSettings || root.uiSettings.notificationCenterSidebarExpanded !== false
    property real collapseProgress: root.sidebarExpanded ? 1 : 0
    readonly property real panelWidth: width
    readonly property real sidebarWidth: LazerTheme.settingsSidebarContractedWidth
        + (LazerTheme.settingsSidebarExpandedWidth - LazerTheme.settingsSidebarContractedWidth) * collapseProgress
    readonly property real contentWidth: LazerTheme.settingsContentWidth
    readonly property real contentStartX: panelWidth * 2 - contentWidth
    readonly property real slideProgress: MotionTokens.reducedMotion ? 1 : root.progress

    readonly property int btConnectedCount: root.bluetoothService && root.bluetoothService.connectedDevices
        ? root.bluetoothService.connectedDevices.length : 0

    signal closeRequested()
    signal activePageSelected(string page)

    readonly property alias sidebarItem: sidebar
    readonly property alias contentItem: notificationsPage

    enabled: root.interactive
    focus: root.interactive
    activeFocusOnTab: root.interactive

    function pageHasTabs(page): bool {
        return page === "notifications"
    }

    function loadSectionLayout(): void {
        const raw = root.uiSettings ? String(root.uiSettings.sidebarSectionLayoutJson || "") : ""
        root.sectionLayout = Logic.parseSectionLayout(raw)
    }

    function sectionsOrderFor(page): var {
        return Logic.orderedSectionsFor(page, root.sectionLayout)
    }

    function updateSectionOrder(page, nextOrder): void {
        if (!page || !Array.isArray(nextOrder))
            return
        var next = {}
        for (var k in root.sectionLayout)
            next[k] = root.sectionLayout[k]
        next[String(page)] = nextOrder.slice(0)
        root.sectionLayout = next
        if (root.uiSettings) {
            root.uiSettings.sidebarSectionLayoutJson = Logic.serializeSectionLayout(next)
            if (root.saveCallback)
                root.saveCallback()
        }
    }

    function pageItemFor(page): var {
        if (page === "audio")
            return audioPage
        if (page === "network")
            return networkPage
        if (page === "bluetooth")
            return bluetoothPage
        if (page === "battery")
            return batteryPage
        if (page === "calendar")
            return calendarPage
        if (page === "notifications")
            return notificationsPage
        return null
    }

    function jumpToSection(page, key): void {
        const sectionKey = String(key || "")
        if (page === "notifications") {
            // Re-clicking the active filter folds the rail instead of reloading it.
            if (notificationsPage.filter === key)
                root.toggleRail()
            else
                notificationsPage.filter = key
            return
        }
        const pageItem = root.pageItemFor(page)
        const host = pageItem ? pageItem.sectionHost : null
        const expanded = host && typeof host.isSectionExpanded === "function"
            ? host.isSectionExpanded(sectionKey) : false
        if (sectionKey !== "" && expanded && host && host.jumpedKey === sectionKey) {
            // Already jumped to this expanded section: this click toggles
            // it shut, and the derivation drops it from the active set.
            if (pageItem && typeof pageItem.collapseSection === "function")
                pageItem.collapseSection(sectionKey)
            return
        }
        // First click on this section: jump to it (scrollToSection also
        // expands it when collapsed) and flash its block. Membership in
        // the active set stays owned by the host derivation.
        if (host && typeof host.flashSection === "function")
            host.flashSection(sectionKey)
        else if (pageItem && typeof pageItem.flashSection === "function")
            pageItem.flashSection(sectionKey)
        if (pageItem && typeof pageItem.scrollToSection === "function")
            pageItem.scrollToSection(sectionKey)
        if (host && typeof host.markJumped === "function")
            host.markJumped(sectionKey)
    }

    function titleForPage(page): string {
        if (page === "audio")
            return Services.Tr.q("sidebar.audio")
        if (page === "network")
            return Services.Tr.q("widget.network")
        if (page === "bluetooth")
            return Services.Tr.q("widget.bluetooth")
        if (page === "battery")
            return Services.Tr.q("widget.battery")
        if (page === "calendar")
            return Services.Tr.q("widget.calendar")
        return Services.Tr.q("widget.notifications")
    }

    function _snapToPage(page): void {
        const normalized = Logic.pages[Logic.pageIndex(page)]
        titleSwapMotion.stop()
        waveMotion.stop()
        root._currentPage = normalized
        root._outgoingTitle = ""
        root.titleSwapProgress = 1
        root.incomingWaveProgress = 1
    }

    function _syncPageTransition(nextPage, animate): void {
        const normalized = Logic.pages[Logic.pageIndex(nextPage)]
        if (normalized === root._currentPage)
            return
        if (!animate || MotionTokens.reducedMotion) {
            root._snapToPage(normalized)
            return
        }
        titleSwapMotion.stop()
        waveMotion.stop()
        const fromIdx = Logic.pageIndex(root._currentPage)
        const toIdx = Logic.pageIndex(normalized)
        root.pageSlideSign = toIdx >= fromIdx ? 1 : -1
        root._outgoingTitle = root.titleForPage(root._currentPage)
        // Reset both clocks before publishing the new page, so no frame
        // can paint it at the previous transition's completed values.
        root.titleSwapProgress = 0
        root.incomingWaveProgress = 0
        root._currentPage = normalized
        titleSwapMotion.restart()
        waveMotion.restart()
    }

    function pageVisible(key): bool {
        return root._currentPage === key
    }

    function pageOpacity(key): real {
        return root._currentPage === key ? 1 : 0
    }

    function pageY(key): real {
        return titleBand.height
    }

    function waveForPage(key): real {
        return root._currentPage === key ? root.incomingWaveProgress : 1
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
        batteryPage.beginSession()
        calendarPage.beginSession()
    }

    function endSession(): void {
        root._snapToPage(root._currentPage)
        notificationsPage.endSession()
        audioPage.endSession()
        networkPage.endSession()
        bluetoothPage.endSession()
        batteryPage.endSession()
        calendarPage.endSession()
        sidebar.sessionActive = false
    }

    function selectPage(page): void {
        const normalized = Logic.pages[Logic.pageIndex(page)]
        root.activePageSelected(normalized)
        if (root.activePage !== normalized)
            root.activePage = normalized
        // System pages report activation and expansion from their content;
        // notifications keep their rail binding on the filter instead.
        if (normalized !== "notifications") {
            const pageItem = root.pageItemFor(normalized)
            const host = pageItem ? pageItem.sectionHost : null
            root.activeSubKeys = host ? (host.activeSectionKeys || []).slice(0) : []
            root.expandedSubKeys = host ? (host.expandedSectionKeys || []).slice(0) : []
        }
        root.focusList()
    }

    function focusList(): void {
        if (root.activePage === "audio")
            audioPage.focusPrimary()
        else if (root.activePage === "network")
            networkPage.focusPrimary()
        else if (root.activePage === "bluetooth")
            bluetoothPage.focusPrimary()
        else if (root.activePage === "battery")
            batteryPage.focusPrimary()
        else if (root.activePage === "calendar")
            calendarPage.focusPrimary()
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
    onUiSettingsChanged: root.loadSectionLayout()
    Component.onCompleted: {
        root.loadSectionLayout()
        root._snapToPage(root.activePage)
    }

    Behavior on collapseProgress {
        enabled: !MotionTokens.reducedMotion && root.interactive
        NumberAnimation { duration: MotionTokens.settingsSidebarCollapse; easing.type: Easing.OutQuint }
    }

    // Directional vertical title swap inside the pinned title band.
    NumberAnimation {
        id: titleSwapMotion
        target: root
        property: "titleSwapProgress"
        from: 0
        to: 1
        duration: MotionTokens.reducedMotion ? 0 : MotionTokens.page
        easing.type: Easing.OutCubic
        onFinished: {
            if (root.titleSwapProgress >= 1)
                root._outgoingTitle = ""
        }
    }

    // Single-clock 600ms stagger wave matching the settings slide rhythm.
    NumberAnimation {
        id: waveMotion
        target: root
        property: "incomingWaveProgress"
        from: 0
        to: 1
        duration: MotionTokens.reducedMotion ? 0 : MotionTokens.settingsSlide
        easing.type: Easing.Linear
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
            audioStreamCount: root.volumeService
                ? ((root.volumeService.streams ? root.volumeService.streams.length : 0)
                    + (root.volumeService.captureStreams ? root.volumeService.captureStreams.length : 0))
                : 0
            bluetoothConnectedCount: root.btConnectedCount
            batteryPercentage: root.batteryService && root.batteryService.ready === true
                ? Number(root.batteryService.percentage) : -1
            todayEventCount: {
                const rev = root.calendarService ? root.calendarService.eventsRevision : 0
                void rev
                if (!root.calendarService)
                    return 0
                const d = root.calendarService.now
                const m = d.getMonth() + 1
                const day = d.getDate()
                const key = d.getFullYear() + "-" + (m < 10 ? "0" + m : m) + "-" + (day < 10 ? "0" + day : day)
                return root.calendarService.eventCountForDate(key)
            }
            dndEnabled: root.notificationService ? root.notificationService.dndEnabled : false
            networkScanning: root.networkService ? root.networkService.scanningActive === true : false
            bluetoothScanning: root.bluetoothService ? root.bluetoothService.scanningActive === true : false
            sectionLayout: root.sectionLayout
            activeSubKeys: root._currentPage === "notifications" ? [notificationsPage.filter] : root.activeSubKeys
            expandedSubKeys: root._currentPage === "notifications" ? [notificationsPage.filter] : root.expandedSubKeys
            onPageSelected: index => root.selectPage(Logic.pages[index])
            onSectionSelected: (page, key) => root.jumpToSection(page, key)
            onSectionOrderChanged: (page, nextOrder) => root.updateSectionOrder(page, nextOrder)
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

        // Unclipped content host so flung notification cards leave cleanly to the left.
        contentData: Item {
            id: pageStack
            z: 0
            width: root.contentWidth
            height: root.height
            clip: false

            // Pinned outer surfaces stay stationary across page switches.
            Rectangle {
                anchors.fill: parent
                color: LazerTheme.settingsPanel
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            Rectangle {
                id: pinnedTabBacking
                y: titleBand.height
                width: pageStack.width
                height: root.pageHasTabs(root._currentPage) ? 34 : 0
                visible: height > 0.5
                clip: true
                color: LazerTheme.settingsRail
                Behavior on height {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuint }
                }
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: LazerTheme.divider
                    opacity: 0.7
                }
            }

            Rectangle {
                id: pinnedSectionBacking
                anchors.top: pinnedTabBacking.bottom
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                color: LazerTheme.settingsSection
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            // Pinned 52px title band with in-place title transition. No right
            // readout: every page's status already lives in its rail badge or
            // in the page body directly below this band.
            Rectangle {
                id: titleBand
                z: 4
                width: pageStack.width
                height: 52
                color: LazerTheme.settingsRail
                clip: true
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                // Outgoing page title glides away vertically matching the rail direction.
                Text {
                    visible: root._outgoingTitle !== "" && opacity > 0.01
                    x: 16
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: MotionTokens.reducedMotion
                        ? 0 : -root.pageSlideSign * 18 * root.titleSwapProgress
                    width: Math.max(0, parent.width - 32)
                    text: root._outgoingTitle
                    color: LazerTheme.textPrimary
                    opacity: Math.max(0, 1 - root.titleSwapProgress * 1.6)
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }

                // Incoming page title glides into place vertically matching the rail direction.
                Text {
                    x: 16
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: MotionTokens.reducedMotion
                        ? 0 : root.pageSlideSign * 18 * (1 - root.titleSwapProgress)
                    width: Math.max(0, parent.width - 32)
                    text: root.titleForPage(root._currentPage)
                    color: LazerTheme.textPrimary
                    opacity: root.titleSwapProgress
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

            }

            // Chromeless page views sitting directly below the pinned title band.
            NotificationCenterContent {
                id: notificationsPage
                x: 0
                y: root.pageY("notifications")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "notifications" ? 2 : 1
                notificationService: root.notificationService
                interactive: root.interactive && root._currentPage === "notifications"
                contentReady: root.contentReady
                waveProgress: root.waveForPage("notifications")
                waveDirection: root.pageSlideSign
                opacity: root.pageOpacity("notifications")
                visible: root.pageVisible("notifications")
            }

            SystemSidebarAudio {
                id: audioPage
                x: 0
                y: root.pageY("audio")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "audio" ? 2 : 1
                volumeService: root.volumeService
                interactive: root.interactive && root._currentPage === "audio"
                contentReady: root.contentReady
                activePage: root._currentPage === "audio"
                waveProgress: root.waveForPage("audio")
                waveDirection: root.pageSlideSign
                sectionOrder: root.sectionsOrderFor("audio")
                onSectionOrderEdited: nextOrder => root.updateSectionOrder("audio", nextOrder)
                opacity: root.pageOpacity("audio")
                visible: root.pageVisible("audio")
            }

            SystemSidebarNetwork {
                id: networkPage
                x: 0
                y: root.pageY("network")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "network" ? 2 : 1
                networkService: root.networkService
                interactive: root.interactive && root._currentPage === "network"
                contentReady: root.contentReady
                activePage: root._currentPage === "network"
                waveProgress: root.waveForPage("network")
                waveDirection: root.pageSlideSign
                sectionOrder: root.sectionsOrderFor("network")
                onSectionOrderEdited: nextOrder => root.updateSectionOrder("network", nextOrder)
                opacity: root.pageOpacity("network")
                visible: root.pageVisible("network")
            }

            SystemSidebarBluetooth {
                id: bluetoothPage
                x: 0
                y: root.pageY("bluetooth")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "bluetooth" ? 2 : 1
                bluetoothService: root.bluetoothService
                volumeService: root.volumeService
                interactive: root.interactive && root._currentPage === "bluetooth"
                contentReady: root.contentReady
                activePage: root._currentPage === "bluetooth"
                waveProgress: root.waveForPage("bluetooth")
                waveDirection: root.pageSlideSign
                sectionOrder: root.sectionsOrderFor("bluetooth")
                onSectionOrderEdited: nextOrder => root.updateSectionOrder("bluetooth", nextOrder)
                opacity: root.pageOpacity("bluetooth")
                visible: root.pageVisible("bluetooth")
            }

            SystemSidebarBattery {
                id: batteryPage
                x: 0
                y: root.pageY("battery")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "battery" ? 2 : 1
                batteryService: root.batteryService
                interactive: root.interactive && root._currentPage === "battery"
                contentReady: root.contentReady
                activePage: root._currentPage === "battery"
                waveProgress: root.waveForPage("battery")
                waveDirection: root.pageSlideSign
                sectionOrder: root.sectionsOrderFor("battery")
                onSectionOrderEdited: nextOrder => root.updateSectionOrder("battery", nextOrder)
                opacity: root.pageOpacity("battery")
                visible: root.pageVisible("battery")
            }

            SystemSidebarCalendar {
                id: calendarPage
                x: 0
                y: root.pageY("calendar")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "calendar" ? 2 : 1
                calendarService: root.calendarService
                interactive: root.interactive && root._currentPage === "calendar"
                contentReady: root.contentReady
                activePage: root._currentPage === "calendar"
                waveProgress: root.waveForPage("calendar")
                waveDirection: root.pageSlideSign
                sectionOrder: root.sectionsOrderFor("calendar")
                onSectionOrderEdited: nextOrder => root.updateSectionOrder("calendar", nextOrder)
                opacity: root.pageOpacity("calendar")
                visible: root.pageVisible("calendar")
            }

            // Viewport-driven activation: each system page's section host
            // reports every expanded, visible section, accepted only while
            // that page is current so a background page cannot steal it.
            Connections {
                target: audioPage.sectionHost
                function onActiveSectionsChanged(keys) {
                    if (root._currentPage === "audio")
                        root.activeSubKeys = keys ? keys.slice(0) : []
                }
                function onExpandedSectionsChanged(keys) {
                    if (root._currentPage === "audio")
                        root.expandedSubKeys = keys ? keys.slice(0) : []
                }
            }

            Connections {
                target: networkPage.sectionHost
                function onActiveSectionsChanged(keys) {
                    if (root._currentPage === "network")
                        root.activeSubKeys = keys ? keys.slice(0) : []
                }
                function onExpandedSectionsChanged(keys) {
                    if (root._currentPage === "network")
                        root.expandedSubKeys = keys ? keys.slice(0) : []
                }
            }

            Connections {
                target: bluetoothPage.sectionHost
                function onActiveSectionsChanged(keys) {
                    if (root._currentPage === "bluetooth")
                        root.activeSubKeys = keys ? keys.slice(0) : []
                }
                function onExpandedSectionsChanged(keys) {
                    if (root._currentPage === "bluetooth")
                        root.expandedSubKeys = keys ? keys.slice(0) : []
                }
            }

            Connections {
                target: batteryPage.sectionHost
                function onActiveSectionsChanged(keys) {
                    if (root._currentPage === "battery")
                        root.activeSubKeys = keys ? keys.slice(0) : []
                }
                function onExpandedSectionsChanged(keys) {
                    if (root._currentPage === "battery")
                        root.expandedSubKeys = keys ? keys.slice(0) : []
                }
            }

            Connections {
                target: calendarPage.sectionHost
                function onActiveSectionsChanged(keys) {
                    if (root._currentPage === "calendar")
                        root.activeSubKeys = keys ? keys.slice(0) : []
                }
                function onExpandedSectionsChanged(keys) {
                    if (root._currentPage === "calendar")
                        root.expandedSubKeys = keys ? keys.slice(0) : []
                }
            }
        }
    }
}
