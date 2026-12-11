import QtQuick
import QtQuick.Effects
import "LazerSettingsLogic.js" as Logic
import "../../services" as Services

// Own the settings sidebar rail: collapse toggle, staggered nav, back entry.
Item {
    id: root

    property bool expanded: true
    property real expansionProgress: expanded ? 1 : 0
    property bool interactive: true
    property bool sessionActive: false
    property int selectedIndex: 0
    // Per-category search availability; an emptied category never highlights.
    property var categoryAvailable: [true, true, true]
    property var labels: [Services.Tr.q("settings.appearance"), Services.Tr.q("settings.bar"), Services.Tr.q("settings.notifications")]
    property var icons: ["icons/settings.svg", "icons/podium.svg", "icons/bell.svg"]
    readonly property bool showLabels: root.expanded && root.width >= Logic.sidebarContractedWidth + 60
    readonly property bool selectedAvailable: root.indexAvailable(root.selectedIndex)
    readonly property real indicatorY: 62 + root.selectedIndex * (46 + 4) + 23

    function indexAvailable(index) {
        return index >= 0 && index < root.categoryAvailable.length
                && root.categoryAvailable[index] !== false
    }
    property alias collapseButton: collapseButton
    property alias backButton: backButton
    property alias collapseSurfaceItem: collapseButton.surfaceItem
    property alias collapseIconItem: collapseButton.iconItem
    property alias backSurfaceItem: backButton.surfaceItem
    property alias backIconItem: backButton.iconItem
    property alias appearanceNav: appearanceNav
    property alias barNav: barNav
    property alias notificationNav: notificationNav
    property alias selectionIndicator: rail.selectionIndicator

    signal categorySelected(int index)
    signal moveRequested(int direction)
    signal collapseToggleRequested()
    signal closeRequested()

    // Restart the per-item appear stagger or cancel it on session teardown.
    function beginSession() {
        _staggerToken += 1
        sessionActive = true
        if (MotionTokens.reducedMotion) {
            item0Stagger.stop(); item1Stagger.stop(); item2Stagger.stop()
            appearanceNav.appearOpacity = 1
            barNav.appearOpacity = 1
            notificationNav.appearOpacity = 1
            return
        }
        item0Stagger.restart()
        item1Stagger.restart()
        item2Stagger.restart()
    }

    function endSession() {
        _staggerToken += 1
        sessionActive = false
        item0Stagger.stop(); item1Stagger.stop(); item2Stagger.stop()
        appearanceNav.appearOpacity = 0
        barNav.appearOpacity = 0
        notificationNav.appearOpacity = 0
    }

    property int _staggerToken: 0

    // Shared rail chrome: surface, selection wake, item column and the
    // top/bottom action slots. This host only supplies its three entries.
    LazerRailSidebar {
        id: rail
        anchors.fill: parent
        expanded: root.expanded
        expansionProgress: root.expansionProgress
        selectedIndex: root.selectedIndex
        selectionValid: root.selectedAvailable
        selectionOpacity: (root.sessionActive && root.selectedAvailable) ? 1 : 0
        contentTop: 62

        LazerSettingsNavItem {
            id: appearanceNav
            width: parent.width
            label: root.labels[0]
            iconSource: root.icons[0]
            expanded: root.expanded
            selected: root.selectedIndex === 0 && root.indexAvailable(0)
            interactive: root.interactive
            expansionProgress: root.expansionProgress
            sharedSelectionIndicator: root.selectionIndicator
            appearOpacity: 0
            onActivated: root.categorySelected(0)
            onMoveRequested: direction => root.moveRequested(direction)
        }
        LazerSettingsNavItem {
            id: barNav
            width: parent.width
            label: root.labels[1]
            iconSource: root.icons[1]
            expanded: root.expanded
            selected: root.selectedIndex === 1 && root.indexAvailable(1)
            interactive: root.interactive
            expansionProgress: root.expansionProgress
            sharedSelectionIndicator: root.selectionIndicator
            appearOpacity: 0
            onActivated: root.categorySelected(1)
            onMoveRequested: direction => root.moveRequested(direction)
        }
        LazerSettingsNavItem {
            id: notificationNav
            width: parent.width
            label: root.labels[2]
            iconSource: root.icons[2]
            expanded: root.expanded
            selected: root.selectedIndex === 2 && root.indexAvailable(2)
            interactive: root.interactive
            expansionProgress: root.expansionProgress
            sharedSelectionIndicator: root.selectionIndicator
            appearOpacity: 0
            onActivated: root.categorySelected(2)
            onMoveRequested: direction => root.moveRequested(direction)
        }

    }

    // Back affordance in the top slot and collapse toggle in the bottom
    // slot: the same shared rail control at both ends of the rail. These
    // stay direct host children (not slot-assigned) so the host aliases
    // above can address them by id.
    RailActionButton {
        id: backButton
        x: 0
        y: 10
        width: root.width
        height: 40
        interactive: root.interactive
        accessibleName: Services.Tr.q("settings.back")
        iconSource: "icons/close.svg"
        onActivated: root.closeRequested()
    }

    RailActionButton {
        id: collapseButton
        x: 0
        y: root.height - height - 12
        width: root.width
        height: 40
        interactive: root.interactive
        accessibleName: root.expanded ? Services.Tr.q("settings.collapseSidebar") : Services.Tr.q("settings.expandSidebar")
        iconSource: root.expanded ? "icons/chevron-left.svg" : "icons/chevron-right.svg"
        onActivated: root.collapseToggleRequested()
    }

    // Reveal each nav entry with osu's per-item 40ms delay and 500ms fade.
    SequentialAnimation {
        id: item0Stagger
        running: false
        PauseAnimation { duration: 0 }
        NumberAnimation { target: appearanceNav; property: "appearOpacity"; from: 0; to: 1; duration: MotionTokens.settingsSidebarFade; easing.type: Easing.OutQuint }
    }
    SequentialAnimation {
        id: item1Stagger
        running: false
        PauseAnimation { duration: MotionTokens.settingsSidebarStagger }
        NumberAnimation { target: barNav; property: "appearOpacity"; from: 0; to: 1; duration: MotionTokens.settingsSidebarFade; easing.type: Easing.OutQuint }
    }
    SequentialAnimation {
        id: item2Stagger
        running: false
        PauseAnimation { duration: MotionTokens.settingsSidebarStagger * 2 }
        NumberAnimation { target: notificationNav; property: "appearOpacity"; from: 0; to: 1; duration: MotionTokens.settingsSidebarFade; easing.type: Easing.OutQuint }
    }
}
