import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services

// Mirror the settings composition while keeping the rail against the right edge,
// hosting Notifications, Audio, Network, and Bluetooth pages under pinned chrome
// with a single-clock stagger wave on page switches. Pages are built by the
// first visit and kept afterwards, so opening the panel only pays for the page
// it actually shows.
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

    // Latched per page by its first visit and never cleared: an unvisited page
    // costs nothing when the panel opens, and a visited one keeps its
    // delegates, scroll offset and section state across switches and reopens.
    property var _visitedPages: ({})
    // True between beginSession() and endSession(). A page built while the
    // panel is already open missed the beginSession sweep, so its own
    // beginSession runs from Loader.onLoaded instead.
    property bool _sessionActive: false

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
    readonly property alias contentItem: notificationsPage.item

    // No `enabled: root.interactive` cascade: descendants dim on inherited
    // enabled (settingsDisabledAlpha), so the close click greyed every
    // button for the whole exit slide. Input during exit is blocked by the
    // catcher at the end of this file instead; focus drops via `focus`.
    focus: root.interactive
    activeFocusOnTab: root.interactive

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

    // Retain the latest navigation request only while its page owns the panel.
    property var _pendingJump: null
    onInteractiveChanged: if (!interactive) root._pendingJump = null
    on_CurrentPageChanged: root._pendingJump = null

    function pageItemFor(page): var {
        const loader = root.pageLoaderFor(page)
        return loader ? loader.item : null
    }

    function pageLoaderFor(page): var {
        var item = null
        if (page === "audio")
            item = audioPage
        else if (page === "network")
            item = networkPage
        else if (page === "bluetooth")
            item = bluetoothPage
        else if (page === "battery")
            item = batteryPage
        else if (page === "calendar")
            item = calendarPage
        else if (page === "notifications")
            item = notificationsPage
        return item
    }

    // Leaving an unfinished page cancels its Loader. Keep completed pages.
    function needsPage(page): bool {
        return root._visitedPages[page] === true || (root.interactive && root._currentPage === page)
    }

    function _retainPage(page): void {
        if (root._visitedPages[page] === true)
            return
        var next = {}
        for (var key in root._visitedPages)
            next[key] = root._visitedPages[key]
        next[page] = true
        root._visitedPages = next
    }

    // A page built after the session started never saw the beginSession()
    // sweep; initialize it here so its first frame is the state a resident
    // page would already be in.
    function _pageLoaded(page): void {
        root._retainPage(page)
        const item = root.pageItemFor(page)
        if (!item || !root._sessionActive)
            return
        if (typeof item.beginSession === "function")
            item.beginSession()
        if (!root.interactive || root._currentPage !== page)
            return
        const jump = root._pendingJump
        root._pendingJump = null
        if (root.contentReady)
            root.focusList()
        if (jump && jump.page === page) {
            if (jump.eventId !== undefined)
                item.focusEventTimeEdit(jump.eventId, jump.dateKey)
            else
                root.jumpToSection(page, jump.key)
        }
    }

    // The notifications rail filter, read through its Loader: the page is
    // built on first visit, and the rail can be composed before it exists.
    // Falls back to the page's own default filter.
    function notificationsFilter(): string {
        return notificationsPage.item ? notificationsPage.item.filter : "all"
    }

    function jumpToSection(page, key): void {
        if (root.interactive && page === root._currentPage && !root.pageItemFor(page)) {
            root._pendingJump = { page: page, key: key }
            return
        }
        const sectionKey = String(key || "")
        if (page === "notifications") {
            const pageItem = notificationsPage.item
            if (!pageItem)
                return
            // Re-clicking the active filter folds the rail instead of reloading it.
            if (pageItem.filter === key)
                root.toggleRail()
            else
                pageItem.filter = key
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
        // Only the pages built so far take the sweep; one built later runs its
        // own beginSession from Loader.onLoaded. The flag flips after the snap
        // above for that reason: a page built by the snap is initialized by
        // this loop, not twice.
        root._sessionActive = true
        for (const page of Logic.pages) {
            const item = root.pageItemFor(page)
            if (item && typeof item.beginSession === "function")
                item.beginSession()
        }
    }

    function endSession(): void {
        root._snapToPage(root._currentPage)
        for (const page of Logic.pages) {
            const item = root.pageItemFor(page)
            if (item && typeof item.endSession === "function")
                item.endSession()
        }
        root._sessionActive = false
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

    // Snooze landing pad: switch to the calendar page and open the event's
    // time editor there. TopBar delivers this only once the panel is up on
    // the calendar page, so beginSession has already run its closes.
    function focusCalendarEvent(eventId, dateKey) {
        root.selectPage("calendar")
        const pageItem = calendarPage.item
        if (!pageItem && root.interactive) {
            root._pendingJump = { page: "calendar", eventId: eventId, dateKey: dateKey }
            return
        }
        if (pageItem && typeof pageItem.focusEventTimeEdit === "function")
            pageItem.focusEventTimeEdit(eventId, dateKey)
    }

    function focusList(): void {
        const pageItem = root.pageItemFor(root.activePage)
        if (!pageItem)
            return
        // System pages expose focusPrimary(), notifications expose focusList().
        if (typeof pageItem.focusPrimary === "function")
            pageItem.focusPrimary()
        else if (typeof pageItem.focusList === "function")
            pageItem.focusList()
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
            activeSubKeys: root._currentPage === "notifications" ? [root.notificationsFilter()] : root.activeSubKeys
            expandedSubKeys: root._currentPage === "notifications" ? [root.notificationsFilter()] : root.expandedSubKeys
            onPageSelected: index => root.selectPage(Logic.pages[index])
            onSectionSelected: (page, key) => root.jumpToSection(page, key)
            onSectionOrderChanged: (page, nextOrder) => root.updateSectionOrder(page, nextOrder)
            onCloseRequested: root.closeRequested()
            onDndToggleRequested: {
                if (root.notificationService)
                    root.notificationService.dndEnabled = !root.notificationService.dndEnabled
            }
            onClearAllRequested: {
                if (notificationsPage.item)
                    notificationsPage.item.clearAllAnimated()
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
                id: pinnedSectionBacking
                anchors.top: titleBand.bottom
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

            // Chromeless page views sitting directly below the pinned title
            // band. Each page is built by the first visit (`_visitedPages` is
            // the latch) and then kept, so a switch never rebuilds a page and
            // an open never builds one it does not show. Keep navigation
            // interactive while the selected page incubates.
            LazerLoadingRing {
                anchors.centerIn: pinnedSectionBacking
                width: 44
                height: width
                withBox: true
                inverted: !LazerTheme.lightScheme
                active: root.interactive && root.pageLoaderFor(root._currentPage)?.status === Loader.Loading
                running: active && visible
            }

            Loader {
                id: notificationsPage
                active: root.needsPage("notifications")
                asynchronous: true
                x: 0
                y: root.pageY("notifications")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "notifications" ? 2 : 1
                opacity: root.pageOpacity("notifications")
                visible: root.pageVisible("notifications")
                onLoaded: root._pageLoaded("notifications")

                sourceComponent: Component {
                    NotificationCenterContent {
                        anchors.fill: parent
                        notificationService: root.notificationService
                        interactive: root.interactive && root._currentPage === "notifications"
                        contentReady: root.contentReady
                        waveProgress: root.waveForPage("notifications")
                        waveDirection: root.pageSlideSign
                    }
                }
            }

            Loader {
                id: audioPage
                active: root.needsPage("audio")
                asynchronous: true
                x: 0
                y: root.pageY("audio")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "audio" ? 2 : 1
                opacity: root.pageOpacity("audio")
                visible: root.pageVisible("audio")
                onLoaded: root._pageLoaded("audio")

                sourceComponent: Component {
                    SystemSidebarAudio {
                        anchors.fill: parent
                        volumeService: root.volumeService
                        interactive: root.interactive && root._currentPage === "audio"
                        contentReady: root.contentReady
                        activePage: root._currentPage === "audio"
                        waveProgress: root.waveForPage("audio")
                        waveDirection: root.pageSlideSign
                        sectionOrder: root.sectionsOrderFor("audio")
                        onSectionOrderEdited: nextOrder => root.updateSectionOrder("audio", nextOrder)
                    }
                }
            }

            Loader {
                id: networkPage
                active: root.needsPage("network")
                asynchronous: true
                x: 0
                y: root.pageY("network")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "network" ? 2 : 1
                opacity: root.pageOpacity("network")
                visible: root.pageVisible("network")
                onLoaded: root._pageLoaded("network")

                sourceComponent: Component {
                    SystemSidebarNetwork {
                        anchors.fill: parent
                        networkService: root.networkService
                        interactive: root.interactive && root._currentPage === "network"
                        contentReady: root.contentReady
                        activePage: root._currentPage === "network"
                        waveProgress: root.waveForPage("network")
                        waveDirection: root.pageSlideSign
                        sectionOrder: root.sectionsOrderFor("network")
                        onSectionOrderEdited: nextOrder => root.updateSectionOrder("network", nextOrder)
                    }
                }
            }

            Loader {
                id: bluetoothPage
                active: root.needsPage("bluetooth")
                asynchronous: true
                x: 0
                y: root.pageY("bluetooth")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "bluetooth" ? 2 : 1
                opacity: root.pageOpacity("bluetooth")
                visible: root.pageVisible("bluetooth")
                onLoaded: root._pageLoaded("bluetooth")

                sourceComponent: Component {
                    SystemSidebarBluetooth {
                        anchors.fill: parent
                        bluetoothService: root.bluetoothService
                        volumeService: root.volumeService
                        interactive: root.interactive && root._currentPage === "bluetooth"
                        contentReady: root.contentReady
                        activePage: root._currentPage === "bluetooth"
                        waveProgress: root.waveForPage("bluetooth")
                        waveDirection: root.pageSlideSign
                        sectionOrder: root.sectionsOrderFor("bluetooth")
                        onSectionOrderEdited: nextOrder => root.updateSectionOrder("bluetooth", nextOrder)
                    }
                }
            }

            Loader {
                id: batteryPage
                active: root.needsPage("battery")
                asynchronous: true
                x: 0
                y: root.pageY("battery")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "battery" ? 2 : 1
                opacity: root.pageOpacity("battery")
                visible: root.pageVisible("battery")
                onLoaded: root._pageLoaded("battery")

                sourceComponent: Component {
                    SystemSidebarBattery {
                        anchors.fill: parent
                        batteryService: root.batteryService
                        interactive: root.interactive && root._currentPage === "battery"
                        contentReady: root.contentReady
                        activePage: root._currentPage === "battery"
                        waveProgress: root.waveForPage("battery")
                        waveDirection: root.pageSlideSign
                        sectionOrder: root.sectionsOrderFor("battery")
                        onSectionOrderEdited: nextOrder => root.updateSectionOrder("battery", nextOrder)
                    }
                }
            }

            Loader {
                id: calendarPage
                active: root.needsPage("calendar")
                asynchronous: true
                x: 0
                y: root.pageY("calendar")
                width: pageStack.width
                height: pageStack.height - titleBand.height
                z: root._currentPage === "calendar" ? 2 : 1
                opacity: root.pageOpacity("calendar")
                visible: root.pageVisible("calendar")
                onLoaded: root._pageLoaded("calendar")

                sourceComponent: Component {
                    SystemSidebarCalendar {
                        anchors.fill: parent
                        calendarService: root.calendarService
                        interactive: root.interactive && root._currentPage === "calendar"
                        contentReady: root.contentReady
                        activePage: root._currentPage === "calendar"
                        waveProgress: root.waveForPage("calendar")
                        waveDirection: root.pageSlideSign
                        sectionOrder: root.sectionsOrderFor("calendar")
                        onSectionOrderEdited: nextOrder => root.updateSectionOrder("calendar", nextOrder)
                    }
                }
            }

            // Viewport-driven activation: each system page's section host
            // reports every expanded, visible section, accepted only while
            // that page is current so a background page cannot steal it.
            Connections {
                target: audioPage.item ? audioPage.item.sectionHost : null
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
                target: networkPage.item ? networkPage.item.sectionHost : null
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
                target: bluetoothPage.item ? bluetoothPage.item.sectionHost : null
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
                target: batteryPage.item ? batteryPage.item.sectionHost : null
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
                target: calendarPage.item ? calendarPage.item.sectionHost : null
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

    // Swallow pointer input while the panel exits, without disabling the
    // subtree (which would dim every control via inherited enabled).
    MouseArea {
        anchors.fill: parent
        z: 999
        enabled: !root.interactive
    }
}
