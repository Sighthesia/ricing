pragma ComponentBehavior: Bound
import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services

// Hold the filters and persistent actions on the screen-side rail.
Item {
    id: root

    property bool expanded: true
    property real expansionProgress: expanded ? 1 : 0
    property bool interactive: false
    property bool sessionActive: false
    property int selectedIndex: 0
    property int historyCount: 0
    property int unreadCount: 0
    property int stickyCount: 0
    property bool dndEnabled: false

    signal filterSelected(int index)
    signal closeRequested()
    signal dndToggleRequested()
    signal clearAllRequested()
    signal collapseToggleRequested()

    readonly property var filterIcons: ["icons/bell.svg", "icons/chat.svg", "icons/podium.svg"]

    function focusFilter(index: int): void {
        const item = filters.itemAt(index)
        if (item && root.interactive)
            item.forceActiveFocus()
    }

    function countFor(index: int): int {
        return index === 0 ? root.historyCount : index === 1 ? root.unreadCount : root.stickyCount
    }

    // Paint an unbroken rail above the moving content background.
    Rectangle {
        anchors.fill: parent
        color: LazerTheme.settingsRail
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Carry the settings selection wake between filter rows.
    TrailIndicator {
        id: selection
        z: 2
        crossAxis: 14 + 5 * root.expansionProgress
        markLength: 24
        markThickness: 4
        markRadius: 2
        markColor: LazerTheme.settingsAccent
        flashSurface: LazerTheme.settingsRail
        targetCenter: 62 + root.selectedIndex * (46 + 4) + 23
        targetKey: String(root.selectedIndex)
        opacity: root.sessionActive ? 1 : 0
        Behavior on opacity {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.settingsSidebarFade; easing.type: Easing.OutQuint }
        }
    }

    // Keep close in the settings rail's top action slot.
    RailActionButton {
        y: 10
        width: root.width
        height: 40
        interactive: root.interactive
        accessibleName: Services.Tr.q("common.close")
        iconSource: "icons/close.svg"
        flashSurface: LazerTheme.settingsRail
        onActivated: root.closeRequested()
    }

    // Stagger the three filter entries on the same clock as settings navigation.
    Column {
        id: filterColumn
        x: 10
        y: 62
        width: Math.max(0, root.width - 20)
        spacing: 4

        Repeater {
            id: filters
            model: Logic.filters

            // Keep the selection and count in the existing settings navigation item.
            LazerSettingsNavItem {
                id: nav
                required property int index
                required property string modelData
                width: filterColumn.width
                label: Services.Tr.q("notificationCenter.filter." + nav.modelData)
                badgeText: String(root.countFor(nav.index))
                iconSource: root.filterIcons[nav.index]
                expanded: root.expanded
                expansionProgress: root.expansionProgress
                appearOpacity: 0
                selected: root.selectedIndex === nav.index
                sharedSelectionIndicator: selection
                flashSurface: LazerTheme.settingsRail
                interactive: root.interactive && appearOpacity > 0
                onActivated: root.filterSelected(nav.index)
                onMoveRequested: direction => {
                    const next = Math.max(0, Math.min(filters.count - 1, nav.index + direction))
                    root.filterSelected(next)
                    root.focusFilter(next)
                }

                function syncEntrance(): void {
                    entrance.stop()
                    if (root.sessionActive && !MotionTokens.reducedMotion)
                        entrance.restart()
                    else
                        nav.appearOpacity = root.sessionActive ? 1 : 0
                }

                // Follow the rail's open session without owning its slide.
                Connections {
                    target: root
                    function onSessionActiveChanged() { nav.syncEntrance() }
                }
                Connections {
                    target: MotionTokens
                    function onReducedMotionChanged() {
                        if (MotionTokens.reducedMotion)
                            nav.syncEntrance()
                    }
                }

                // Reveal each item after its index's share of the settings cascade.
                SequentialAnimation {
                    id: entrance
                    PauseAnimation { duration: nav.index * MotionTokens.settingsSidebarStagger }
                    NumberAnimation {
                        target: nav
                        property: "appearOpacity"
                        from: 0
                        to: 1
                        duration: MotionTokens.settingsSidebarFade
                        easing.type: Easing.OutQuint
                    }
                }
            }
        }
    }

    // Keep notification actions above the same bottom collapse slot as settings.
    Column {
        width: root.width
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 12
        spacing: 4

        // Share the hover popup's DND state and vocabulary.
        RailActionButton {
            width: root.width
            height: 40
            interactive: root.interactive
            active: root.dndEnabled
            labelText: Services.Tr.q(root.dndEnabled ? "popup.notifications.dndOn" : "popup.notifications.dndOff")
            iconSource: root.dndEnabled ? "icons/bell-off.svg" : "icons/bell.svg"
            flashSurface: LazerTheme.settingsRail
            onActivated: root.dndToggleRequested()
        }

        // Leave bulk read status control with the user, not the open action.
        RailActionButton {
            width: root.width
            height: 40
            interactive: root.interactive
            labelText: Services.Tr.q("notificationCenter.markAllRead")
            iconSource: "icons/check.svg"
            flashSurface: LazerTheme.settingsRail
            // Clearing also retires every card, not only the read state.
            onActivated: root.clearAllRequested()
        }

        // Point the collapse affordance toward the screen edge.
        RailActionButton {
            width: root.width
            height: 40
            interactive: root.interactive
            accessibleName: Services.Tr.q(root.expanded ? "settings.collapseSidebar" : "settings.expandSidebar")
            iconSource: root.expanded ? "icons/chevron-right.svg" : "icons/chevron-left.svg"
            flashSurface: LazerTheme.settingsRail
            onActivated: root.collapseToggleRequested()
        }
    }
}
