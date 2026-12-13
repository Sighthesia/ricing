import QtQuick
import "LazerSettingsLogic.js" as Logic

// Compose the sidebar rail and the flat, scrollable section stack of the
// settings panel. The sidebar only navigates; browsing follows the scroll.
Item {
    id: root

    // These inputs are owned by the host; navigation state is owned here.
    property var appearanceSettings: null
    property var barSettings: null
    property var notificationSettings: null
    property var saveCallback: null
    property var wallpaperService: null
    // Location-mode wiring for the appearance page (live shell injects
    // Services.LocationService + Services.SettingsService timetable values).
    property var locationService: null
    property string effectiveSunrise: ""
    property string effectiveSunset: ""
    property bool coordsValid: false
    property string locationError: ""
    property string locationDisplayName: ""
    property bool clockPlacementAvailable: true
    property string clockPlacementHint: ""
    property var appearanceDefaults: ({})
    property var barDefaults: ({})
    property var notificationDefaults: ({})
    property var settingsReset: null
    property bool interactive: true
    property string selectedCategory: "appearance"
    property real availableWidth: 1040
    property real availableHeight: 760
    property bool sidePanel: false

    // Session state: sidebar expansion, search, and the shared open progress.
    // `sidebarExpanded` is NOT session-local: the rail remembers whether the
    // user put it away, through SettingsService.ui, so closing the panel or
    // restarting the shell never silently re-expands it.
    property bool sidebarExpanded: true
    property var uiSettings: null
    property string searchQuery: ""
    property real progress: 0
    property bool contentReady: false
    property real collapseProgress: sidebarExpanded ? 1 : 0

    readonly property int selectedIndex: categoryIndex(selectedCategory)
    // Categories emptied by search lose their sidebar highlight.
    readonly property var categoryAvailable: sectionsItem ? [
        appearancePage.hasVisibleContent, barPage.hasVisibleContent, notificationPage.hasVisibleContent
    ] : [true, true, true]
    readonly property real panelWidth: sidePanel ? Logic.sidePanelWidth(availableWidth) : Logic.panelWidth(availableWidth)
    readonly property real panelHeight: sidePanel ? Math.max(0, availableHeight) : Logic.panelHeight(availableHeight)
    readonly property real navigationWidth: sidePanel ? sidebarWidth : Logic.navigationWidth(width)
    readonly property real railWidth: navigationWidth
    readonly property int categoryTransitionDuration: 160
    readonly property var contentTransitionEasing: MotionTokens.outSoft
    readonly property int indicatorCount: 3
    readonly property int contentTop: 56
    readonly property Item currentNav: [appearanceNav, barNav, notificationNav][selectedIndex]
    readonly property Item currentPage: sectionsItem

    // Animate the 70..170px sidebar width through one collapse transition.
    readonly property real sidebarWidth: Math.max(0, Math.min(panelWidth,
        Logic.sidebarContractedWidth + (Logic.sidebarExpandedWidth - Logic.sidebarContractedWidth) * collapseProgress))
    readonly property real contentWidth: Logic.contentWidth(panelWidth, sidebarWidth)
    readonly property real sidebarLayerX: MotionTokens.reducedMotion ? 0 : Logic.interpolate(Logic.sidebarStartX(), 0, progress)
    readonly property real contentLayerX: MotionTokens.reducedMotion ? sidebarWidth : Logic.interpolate(Logic.contentStartX(panelWidth), sidebarWidth, progress)
    // Keep the panel surfaces opaque while progress owns their translation.
    readonly property real layerOpacity: 1

    signal escapeRequested
    signal closeRequested
    signal categoryChanged(string category)
    readonly property Item appearancePage: sectionsItem ? sectionsItem.appearancePage : null
    readonly property Item barPage: sectionsItem ? sectionsItem.barPage : null
    readonly property Item notificationPage: sectionsItem ? sectionsItem.notificationPage : null
    property alias layerPopup: layerPopup
    property alias appearanceNav: sidebarLayer.appearanceNav
    property alias barNav: sidebarLayer.barNav
    property alias notificationNav: sidebarLayer.notificationNav
    property alias searchField: contentLayer.searchEditor
    property alias sidebar: sidebarLayer
    property alias content: contentLayer
    property alias sections: sectionsLoader.item
    readonly property Item sectionsItem: sectionsLoader.item
    property bool _sessionActive: false

    implicitWidth: panelWidth
    implicitHeight: panelHeight
    enabled: root.interactive
    focus: root.interactive
    activeFocusOnTab: root.interactive

    property bool _syncingCategory: false
    property int transitionToken: 0

    function _rect(item) {
        if (!item)
            return { "x": 0, "y": 0, "width": 0, "height": 0 }
        var pos = item.mapToItem(root, 0, 0)
        return { "x": Number(pos.x), "y": Number(pos.y),
            "width": Math.max(0, Number(item.width)), "height": Math.max(0, Number(item.height)) }
    }

    function debugSnapshot() {
        return {
            "rect": root._rect(root), "sidebar": { "rect": root._rect(layerPopup.sidebarLayer), "x": Number(layerPopup.sidebarLayer.x), "width": Number(layerPopup.sidebarLayer.width), "z": Number(layerPopup.sidebarLayer.z) },
            "content": { "rect": root._rect(layerPopup.contentLayer), "x": Number(layerPopup.contentLayer.x), "width": Number(layerPopup.contentLayer.width), "z": Number(layerPopup.contentLayer.z) },
            "selectedCategory": root.selectedCategory, "currentIndex": root.selectedIndex,
            "interactive": root.interactive, "visible": root.visible, "enabled": root.enabled,
            "opacity": Number(root.opacity), "z": Number(root.z),
            "contentSnapshot": contentLayer.debugSnapshot(),
        }
    }

    function categoryIndex(category) {
        return category === "appearance" ? 0 : category === "bar" ? 1 : category === "notifications" ? 2 : -1
    }

    function categoryAt(index) {
        return ["appearance", "bar", "notifications"][Math.max(0, Math.min(2, index))]
    }

    // Reset session-local state on every fresh open. The rail state is adopted
    // from storage rather than reset, which is the one piece of this that is
    // not session-local.
    function beginSession() {
        root.adoptSidebarState()
        searchQuery = ""
        sidebarLayer.beginSession()
        _sessionActive = true
        if (sectionsItem) startSections()
    }

    function startSections() {
        const requested = selectedIndex
        sectionsItem.resetScrollState()
        sectionsItem.syncSections()
        sectionsItem.playEntranceWave()
        if (requested > 0) sectionsItem.scrollTo(requested)
    }

    // Cancel session animations without touching persisted settings.
    function endSession() {
        _sessionActive = false
        sidebarLayer.endSession()
        if (sectionsItem) sectionsItem.cancelEntranceWave()
    }

    // Adopt the stored rail state. Runs on construction and whenever the
    // settings source appears or reloads, because the panel is built on first
    // open while settings.json may still be in flight.
    function adoptSidebarState() {
        if (!root.uiSettings)
            return
        root.sidebarExpanded = root.uiSettings.settingsSidebarExpanded !== false
    }

    Component.onCompleted: root.adoptSidebarState()
    onUiSettingsChanged: root.adoptSidebarState()

    // Toggle the rail and persist it through the shared save seam, so the next
    // open of the panel (or the next boot) reads back the state the user left.
    function toggleExpanded() {
        if (!root.interactive)
            return
        root.sidebarExpanded = !root.sidebarExpanded
        if (root.uiSettings)
            root.uiSettings.settingsSidebarExpanded = root.sidebarExpanded
        if (root.saveCallback)
            root.saveCallback()
    }

    // Navigate by scrolling the target section into view.
    function selectCategory(category) {
        if (!root.interactive || categoryIndex(category) < 0)
            return
        if (!sectionsItem) {
            if (category !== selectedCategory) {
                selectedCategory = category
                categoryChanged(category)
            }
            return
        }
        if (category === root.selectedCategory) {
            sectionsItem.scrollTo(root.selectedIndex)
            return
        }
        var maximumY = Math.max(0, sectionsItem.contentHeight - sectionsItem.height)
        if (maximumY > 0 && sectionsItem.contentY >= maximumY - 0.5 && category !== "notifications")
            sectionsItem.bottomBoundarySuppressed = true
        else if (category === "notifications")
            sectionsItem.bottomBoundarySuppressed = false
        root.selectedCategory = category
        categoryChanged(category)
    }

    // Move navigation focus with the newly selected category, not the old item.
    function moveNavigation(direction) {
        if (!root.interactive)
            return
        root.selectCategory(root.categoryAt(root.selectedIndex + Number(direction)))
        Qt.callLater(function() { root.focusNavigation() })
    }

    function focusNavigation() {
        if (!root.interactive)
            return
        currentNav.forceActiveFocus()
    }

    function focusSearch() {
        if (root.interactive && root.contentReady)
            contentLayer.focusSearch()
    }

    function focusFirstControl() {
        if (!root.interactive)
            return
        if (root.contentReady)
            contentLayer.focusSearch()
        else
            root.forceActiveFocus()
    }

    function requestClose() {
        if (!root.interactive)
            return
        closeRequested()
        escapeRequested()
    }

    // Keep the selected category and the browsed section in sync both ways.
    onSelectedCategoryChanged: {
        if (_syncingCategory)
            return
        var index = categoryIndex(selectedCategory)
        if (index < 0) {
            root.selectedCategory = "appearance"
            return
        }
        if (!sectionsItem) return
        if (selectedCategory === "notifications")
            sectionsItem.bottomBoundarySuppressed = false
        sectionsItem.scrollTo(index)
    }

    Connections {
        target: sectionsItem
        function onCurrentIndexChanged() {
            if (sectionsItem.dropdownOpen)
                return
            var index = sectionsItem.currentIndex
            var category = root.categoryAt(index)
            if (category !== root.selectedCategory) {
                if (category === "notifications")
                    sectionsItem.bottomBoundarySuppressed = false
                root._syncingCategory = true
                root.selectedCategory = category
                root._syncingCategory = false
                root.categoryChanged(category)
            }
        }
    }

    // Shared two-layer popup host for the settings panel.
    // Keeps sidebar and content as sibling hosts driven by revealProgress.
    TwoLayerPopup {
        id: layerPopup
        // Keep the shared clipping owner aligned with the fixed panel surface.
        anchors.fill: parent
        orientation: TwoLayerPopup.Orientation.Horizontal
        animateLayerOpacity: false
        revealProgress: root.progress
        horizontalSidebarX: root.sidebarLayerX
        horizontalContentX: root.contentLayerX

        // Preserve z-order via the injected layers; sidebar must sit above content.
        sidebarData: LazerSettingsSidebar {
            id: sidebarLayer
            z: 1
            x: 0
            y: 0
            width: root.sidebarWidth
            height: root.height
            expanded: root.sidebarExpanded
            expansionProgress: root.collapseProgress
            interactive: root.interactive
            selectedIndex: root.selectedIndex
            categoryAvailable: root.categoryAvailable
            opacity: root.layerOpacity
            onCategorySelected: index => root.selectCategory(root.categoryAt(index))
            onMoveRequested: direction => root.moveNavigation(direction)
            onCollapseToggleRequested: root.toggleExpanded()
            onCloseRequested: root.requestClose()
        }
        contentData: LazerSettingsContent {
            id: contentLayer
            z: 0
            x: 0
            y: 0
            width: root.contentWidth
            height: root.height
            backgroundExtend: Math.max(0, root.panelWidth - root.contentWidth)
            searchQuery: root.searchQuery
            interactive: root.interactive
            contentReady: root.contentReady
            expanded: root.sidebarExpanded
            currentSectionIndex: root.selectedIndex
            sections: root.sectionsItem
            opacity: root.layerOpacity
            onSearchQueryEdited: query => root.searchQuery = query

            // Only the scrolling content waits for incubation.
            LazerLoadingRing {
                anchors.centerIn: parent
                width: 44
                height: width
                withBox: true
                inverted: !LazerTheme.lightScheme
                active: root.interactive && sectionsLoader.status === Loader.Loading
                running: active && visible
            }

            // Keep search and navigation live while the flat scroll stack incubates.
            Loader {
                id: sectionsLoader
                anchors.fill: parent
                // Nested incubation otherwise holds the outer panel's Ready signal.
                active: !root.sidePanel
                asynchronous: root.sidePanel
                Component.onCompleted: if (root.sidePanel) Qt.callLater(activateSections)
                function activateSections() { active = true }
                focus: root.interactive
                onLoaded: if (root._sessionActive) root.startSections()

                sourceComponent: LazerSettingsSections {
                    readonly property alias appearancePage: appearanceSection
                    readonly property alias barPage: barSection
                    readonly property alias notificationPage: notificationSection
                    interactionEnabled: root.interactive
                    searchQuery: root.searchQuery
                    dropdownOpen: contentLayer.dropdownOpen

                    LazerSettingsAppearance {
                        id: appearanceSection
                        settingsObject: root.appearanceSettings
                        saveCallback: root.saveCallback
                        wallpaperService: root.wallpaperService
                        locationService: root.locationService
                        effectiveSunrise: root.effectiveSunrise
                        effectiveSunset: root.effectiveSunset
                        coordsValid: root.coordsValid
                        locationError: root.locationError
                        locationDisplayName: root.locationDisplayName
                        clockPlacementAvailable: root.clockPlacementAvailable
                        clockPlacementHint: root.clockPlacementHint
                        defaults: root.appearanceDefaults
                        resetCallback: function(key, value) { if (root.settingsReset) root.settingsReset("appearance", key, value) }
                        onActivated: root.selectCategory("appearance")
                    }

                    LazerSettingsBar {
                        id: barSection
                        settingsObject: root.barSettings
                        saveCallback: root.saveCallback
                        defaults: root.barDefaults
                        resetCallback: function(key, value) { if (root.settingsReset) root.settingsReset("bar", key, value) }
                        onActivated: root.selectCategory("bar")
                    }

                    LazerSettingsNotifications {
                        id: notificationSection
                        settingsObject: root.notificationSettings
                        saveCallback: root.saveCallback
                        defaults: root.notificationDefaults
                        resetCallback: function(key, value) { if (root.settingsReset) root.settingsReset("notifications", key, value) }
                        onActivated: root.selectCategory("notifications")
                    }
                }
            }
        }
    }

    // Collapse the sidebar smoothly without resizing the fixed owner surface.
    Behavior on collapseProgress {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.settingsSidebarCollapse; easing.type: Easing.OutQuint }
    }

    Keys.priority: Keys.AfterItem
    Keys.onPressed: event => {
        if (!root.interactive || !root.activeFocus)
            return
        if (event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
            var next = root.selectedIndex + (event.key === Qt.Key_Down ? 1 : -1)
            root.selectCategory(categoryAt(next))
            event.accepted = true
        }
    }
}
