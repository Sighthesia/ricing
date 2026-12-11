pragma ComponentBehavior: Bound
import QtQuick
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services

// Hold the right system sidebar's top-level pages and page-specific rail actions.
Item {
    id: root

    property bool expanded: true
    property real expansionProgress: expanded ? 1 : 0
    property bool interactive: false
    property bool sessionActive: false
    property int selectedIndex: 0
    property int unreadCount: 0
    property int audioStreamCount: 0
    property int bluetoothConnectedCount: 0
    property int batteryPercentage: -1
    property int todayEventCount: 0
    property bool dndEnabled: false
    property bool networkScanning: false
    property bool bluetoothScanning: false

    signal pageSelected(int index)
    signal closeRequested()
    signal dndToggleRequested()
    signal clearAllRequested()
    signal networkScanRequested()
    signal bluetoothScanRequested()
    signal collapseToggleRequested()

    readonly property var pageIcons: [
        "icons/bell.svg",
        "../bar/icons/volume.svg",
        "../bar/icons/wifi.svg",
        "../bar/icons/bluetooth.svg",
        "../bar/icons/battery.svg",
        "icons/clock.svg"
    ]

    function labelFor(page: string): string {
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

    function badgeFor(index: int): string {
        if (index === 0)
            return root.unreadCount > 0 ? String(root.unreadCount) : ""
        if (index === 1)
            return root.audioStreamCount > 0 ? String(root.audioStreamCount) : ""
        if (index === 3)
            return root.bluetoothConnectedCount > 0 ? String(root.bluetoothConnectedCount) : ""
        if (index === 4)
            return root.batteryPercentage >= 0 ? (root.batteryPercentage + "%") : ""
        if (index === 5)
            return root.todayEventCount > 0 ? String(root.todayEventCount) : ""
        return ""
    }

    function focusPage(index: int): void {
        const item = navRepeater.itemAt(index)
        if (item && root.interactive)
            item.forceActiveFocus()
    }

    // Paint an unbroken rail above the moving content background.
    Rectangle {
        anchors.fill: parent
        color: LazerTheme.settingsRail
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Carry the settings selection wake between page rows.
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

    // Stagger the four page entries on the same clock as settings navigation.
    Column {
        id: pageColumn
        x: 10
        y: 62
        width: Math.max(0, root.width - 20)
        spacing: 4

        Repeater {
            id: navRepeater
            model: Logic.pages

            LazerSettingsNavItem {
                id: nav
                required property int index
                required property string modelData
                width: pageColumn.width
                label: root.labelFor(nav.modelData)
                badgeText: root.badgeFor(nav.index)
                iconSource: root.pageIcons[nav.index]
                expanded: root.expanded
                expansionProgress: root.expansionProgress
                appearOpacity: 0
                selected: root.selectedIndex === nav.index
                sharedSelectionIndicator: selection
                flashSurface: LazerTheme.settingsRail
                interactive: root.interactive && appearOpacity > 0
                onActivated: root.pageSelected(nav.index)
                onMoveRequested: direction => {
                    const next = Math.max(0, Math.min(navRepeater.count - 1, nav.index + direction))
                    root.pageSelected(next)
                    root.focusPage(next)
                }

                function syncEntrance(): void {
                    entrance.stop()
                    if (root.sessionActive && !MotionTokens.reducedMotion)
                        entrance.restart()
                    else
                        nav.appearOpacity = root.sessionActive ? 1 : 0
                }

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

    // Keep page-specific actions above the same bottom collapse slot as settings,
    // folding slot spacing into animated heights so page changes glide smoothly.
    Column {
        width: root.width
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 12
        spacing: 0

        // Notifications page: DND toggle.
        Item {
            id: dndSlot
            readonly property bool activeSlot: root.selectedIndex === 0
            width: root.width
            height: activeSlot ? 44 : 0
            visible: activeSlot || height > 0.5
            opacity: activeSlot ? 1 : 0
            clip: !activeSlot || height < 43.5
            Behavior on height {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutQuint }
            }
            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

            RailActionButton {
                width: root.width
                height: 40
                interactive: root.interactive && dndSlot.activeSlot
                active: root.dndEnabled
                labelText: Services.Tr.q(root.dndEnabled ? "popup.notifications.dndOn" : "popup.notifications.dndOff")
                iconSource: root.dndEnabled ? "icons/bell-off.svg" : "icons/bell.svg"
                flashSurface: LazerTheme.settingsRail
                onActivated: root.dndToggleRequested()
            }
        }

        // Notifications page: bulk clear.
        Item {
            id: clearSlot
            readonly property bool activeSlot: root.selectedIndex === 0
            width: root.width
            height: activeSlot ? 44 : 0
            visible: activeSlot || height > 0.5
            opacity: activeSlot ? 1 : 0
            clip: !activeSlot || height < 43.5
            Behavior on height {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutQuint }
            }
            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

            RailActionButton {
                width: root.width
                height: 40
                interactive: root.interactive && clearSlot.activeSlot
                labelText: Services.Tr.q("notificationCenter.markAllRead")
                iconSource: "icons/check.svg"
                flashSurface: LazerTheme.settingsRail
                onActivated: root.clearAllRequested()
            }
        }

        // Network page: quick Wi-Fi rescan.
        Item {
            id: netScanSlot
            readonly property bool activeSlot: root.selectedIndex === 2
            width: root.width
            height: activeSlot ? 44 : 0
            visible: activeSlot || height > 0.5
            opacity: activeSlot ? 1 : 0
            clip: !activeSlot || height < 43.5
            Behavior on height {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutQuint }
            }
            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

            RailActionButton {
                width: root.width
                height: 40
                interactive: root.interactive && netScanSlot.activeSlot
                active: root.networkScanning
                labelText: Services.Tr.q(root.networkScanning ? "common.scanning" : "popup.rescan")
                iconSource: "icons/search.svg"
                flashSurface: LazerTheme.settingsRail
                onActivated: root.networkScanRequested()
            }
        }

        // Bluetooth page: quick device scan.
        Item {
            id: btScanSlot
            readonly property bool activeSlot: root.selectedIndex === 3
            width: root.width
            height: activeSlot ? 44 : 0
            visible: activeSlot || height > 0.5
            opacity: activeSlot ? 1 : 0
            clip: !activeSlot || height < 43.5
            Behavior on height {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutQuint }
            }
            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

            RailActionButton {
                width: root.width
                height: 40
                interactive: root.interactive && btScanSlot.activeSlot
                active: root.bluetoothScanning
                labelText: Services.Tr.q(root.bluetoothScanning ? "common.scanning" : "cc.bluetooth.scan")
                iconSource: "icons/search.svg"
                flashSurface: LazerTheme.settingsRail
                onActivated: root.bluetoothScanRequested()
            }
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
