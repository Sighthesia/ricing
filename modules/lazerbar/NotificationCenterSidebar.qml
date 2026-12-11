pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import "NotificationCenterLogic.js" as Logic
import "../../services" as Services

// Hold the right system sidebar's top-level pages, an expandable section
// sub-menu directly under the active page's icon (with click-to-jump and
// drag-to-reorder), and page-specific bottom rail actions.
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
    property var sectionLayout: ({})
    property var activeSubKeys: []
    property var expandedSubKeys: []

    signal pageSelected(int index)
    signal sectionSelected(string page, string sectionKey)
    signal sectionOrderChanged(string page, var nextOrder)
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

    function sectionLabelFor(page: string, key: string): string {
        if (page === "notifications")
            return Services.Tr.q("notificationCenter.filter." + key)
        if (page === "audio") {
            if (key === "output") return Services.Tr.q("popup.audio.output")
            if (key === "input") return Services.Tr.q("popup.audio.input")
            if (key === "apps") return Services.Tr.q("popup.audio.applications")
            if (key === "config") return Services.Tr.q("sidebar.audio.config")
        }
        if (page === "network") {
            if (key === "wifi") return Services.Tr.q("popup.network.title")
            if (key === "wired") return Services.Tr.q("common.wired")
            if (key === "profiles") return Services.Tr.q("sidebar.network.profiles")
        }
        if (page === "bluetooth") {
            if (key === "paired") return Services.Tr.q("sidebar.bluetooth.pairedDevices")
            if (key === "nearby") return Services.Tr.q("sidebar.bluetooth.nearbyDevices")
        }
        if (page === "battery") {
            if (key === "health") return Services.Tr.q("sidebar.battery.health")
            if (key === "history") return Services.Tr.q("sidebar.battery.chargeHistory")
            if (key === "power") return Services.Tr.q("sidebar.battery.powerOptions")
        }
        if (page === "calendar") {
            if (key === "calendar") return Services.Tr.q("sidebar.calendar.tabCalendar")
            if (key === "agenda") return Services.Tr.q("sidebar.calendar.agenda")
            if (key === "clocks") return Services.Tr.q("sidebar.calendar.tabClocks")
        }
        return key
    }

    function sectionsFor(page: string): var {
        return Logic.orderedSectionsFor(page, root.sectionLayout)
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
        const group = navRepeater.itemAt(index)
        if (group && root.interactive)
            group.forceActiveFocus()
    }

    // Shared rail chrome: surface, selection wake on the stable pitch
    // (live group y overshoots on downward switches while the sub-menu
    // above is still collapsing), item column and top/bottom slots.
    LazerRailSidebar {
        id: rail
        anchors.fill: parent
        expanded: root.expanded
        expansionProgress: root.expansionProgress
        selectedIndex: root.selectedIndex
        selectionOpacity: root.sessionActive ? 1 : 0
        contentTop: 62

        // Keep close in the top action slot.
        topActions: RailActionButton {
            y: 10
            width: root.width
            height: 40
            interactive: root.interactive
            accessibleName: Services.Tr.q("common.close")
            iconSource: "icons/close.svg"
            flashSurface: LazerTheme.settingsRail
            onActivated: root.closeRequested()
        }

        // Stagger the page entries and unfold each active page's section sub-menu underneath.
        Repeater {
            id: navRepeater
            model: Logic.pages

            Item {
                id: navGroup
                required property int index
                required property string modelData
                readonly property var subKeys: root.sectionsFor(navGroup.modelData)
                readonly property bool canReorderSubs: Logic.pageHasDraggableSections(navGroup.modelData)
                readonly property bool subOpen: root.selectedIndex === navGroup.index
                    && subKeys.length > 0
                width: parent.width
                height: nav.height + subDrawer.height

                // Lighter rounded backing covering the selected page row
                // and its whole submenu: same width and radius as the main
                // nav surface, bottom following the drawer height. The nav
                // surface paints over it at full strength, so the main row
                // and the submenu extension read as two clear tones inside
                // one silhouette.
                Rectangle {
                    id: groupSurface
                    x: 2
                    y: 2
                    width: Math.max(0, navGroup.width - 4)
                    readonly property real drawerFullHeight: navGroup.subKeys.length * subDrawer.rowHeight + 6
                    readonly property real drawerOpenProgress: drawerFullHeight > 0
                        ? Math.min(1, subDrawer.height / drawerFullHeight) : 0
                    // Extra bottom extension grows with the drawer so the
                    // last sub icon ends up the same distance from the
                    // bottom edge as the main icon is from the top (11px).
                    height: (nav.height - 4) + Math.max(0, subDrawer.height - 2)
                        + 8 * drawerOpenProgress
                    radius: 10
                    visible: subDrawer.height > 0.5
                    opacity: Math.min(1, subDrawer.height / 40)
                    color: LazerTheme.shade(LazerTheme.settingsSelected,
                                            LazerTheme.settingsSelected.a * 0.5)
                }

                LazerSettingsNavItem {
                    id: nav
                    width: navGroup.width
                    label: root.labelFor(navGroup.modelData)
                    badgeText: root.badgeFor(navGroup.index)
                    iconSource: root.pageIcons[navGroup.index]
                    expanded: root.expanded
                    expansionProgress: root.expansionProgress
                    appearOpacity: 0
                    selected: root.selectedIndex === navGroup.index
                    sharedSelectionIndicator: rail.selectionIndicator
                    flashSurface: LazerTheme.settingsRail
                    interactive: root.interactive && appearOpacity > 0
                    onActivated: {
                        // Re-clicking the active page toggles rail expansion.
                        if (root.selectedIndex === navGroup.index)
                            root.collapseToggleRequested()
                        else
                            root.pageSelected(navGroup.index)
                    }
                    onMoveRequested: direction => {
                        const next = Math.max(0, Math.min(navRepeater.count - 1, navGroup.index + direction))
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
                        PauseAnimation { duration: navGroup.index * MotionTokens.settingsSidebarStagger }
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

                // Smoothly unfolding section sub-menu directly below the active page icon.
                // The drawer origin sits on the main rail indicator's line
                // (rail x=4, 6px left of the item column) so sub marks and
                // the guide line can paint there despite the column inset
                // and this drawer's own clipping; the column shifts back.
                Item {
                    id: subDrawer
                    x: -6
                    y: nav.height
                    width: navGroup.width + 6
                    readonly property real rowHeight: 28
                    readonly property real targetHeight: navGroup.subOpen
                        ? (navGroup.subKeys.length * rowHeight + 6) : 0
                    height: targetHeight
                    visible: navGroup.subOpen || height > 0.5
                    clip: true

                    Behavior on height {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutQuint }
                    }

                    // Thin vertical guide line through the sub marks, on the
                    // same cross-axis as the main rail indicator. It spans
                    // only between the first and last mark centres, so it
                    // never protrudes past the submenu's ends.
                    Rectangle {
                        x: 1.5
                        y: subCol.y + subDrawer.rowHeight / 2
                        width: 1
                        height: Math.max(0, (navGroup.subKeys.length - 1) * subDrawer.rowHeight)
                        color: LazerTheme.divider
                        opacity: (0.45 + 0.30 * root.expansionProgress) * (subDrawer.targetHeight > 0
                            ? Math.min(1, subDrawer.height / Math.min(subDrawer.targetHeight, 40)) : 0)
                    }

                    Column {
                        id: subCol
                        x: 6
                        y: 3
                        width: navGroup.width
                        spacing: 0
                        opacity: subDrawer.targetHeight > 0
                            ? Math.min(1, subDrawer.height / Math.min(subDrawer.targetHeight, 44))
                            : Math.min(1, subDrawer.height / 44)

                        Repeater {
                            model: navGroup.subKeys

                            delegate: Item {
                                id: subRow
                                required property int index
                                required property string modelData
                                readonly property bool isActive: navGroup.subOpen
                                    && root.activeSubKeys.indexOf(subRow.modelData) >= 0
                                // Expanded anywhere, viewport or not: drives
                                // only the left mark's length.
                                readonly property bool isExpanded: navGroup.subOpen
                                    && root.expandedSubKeys.indexOf(subRow.modelData) >= 0
                                readonly property string iconSrc: Logic.sectionIconFor(navGroup.modelData, subRow.modelData)
                                property bool dragging: false
                                width: subCol.width
                                height: subDrawer.rowHeight
                                z: dragging ? 5 : 1

                                // Sub-row surface stays centred in the group
                                // surface: full width when expanded, collapsing
                                // to a square around the icon when contracted.
                                Rectangle {
                                    id: subBg
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    y: 1
                                    width: Math.max(0, (parent.height - 2)
                                        + root.expansionProgress * ((parent.width - 16) - (parent.height - 2)))
                                    height: parent.height - 2
                                    radius: 4
                                    color: subRow.dragging
                                        ? LazerTheme.settingsSelected
                                        : (subMouse.containsMouse
                                            ? LazerTheme.settingsRowHover
                                            : LazerTheme.shade(LazerTheme.settingsRowHover, 0))
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                // Sub mark on the main indicator's line:
                                // rail x=4..8, thickness 4 like the TrailIndicator.
                                // Length encodes expanded state; accent colour
                                // and full opacity remain viewport-membership.
                                Rectangle {
                                    x: -6
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 4
                                    height: subRow.isExpanded ? 10 : 4
                                    radius: 2
                                    color: subRow.isActive || subRow.dragging
                                        ? LazerTheme.accentColor : LazerTheme.textMuted
                                    opacity: subRow.isActive || subMouse.containsMouse || subRow.dragging
                                        ? 1 : (subRow.isExpanded ? 0.7 : 0.45)
                                    Behavior on height {
                                        enabled: !MotionTokens.reducedMotion
                                        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                                    }
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                // Icon geometry mirrors the main nav icon exactly
                                // (LazerSettingsNavItem: x=15+10*progress, 20px).
                                Item {
                                    id: subIconSlot
                                    x: 15 + 10 * root.expansionProgress
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 20
                                    height: 20
                                    visible: subRow.iconSrc !== ""

                                    Image {
                                        id: subIconImg
                                        anchors.fill: parent
                                        source: subRow.iconSrc
                                        fillMode: Image.PreserveAspectFit
                                        visible: false
                                    }

                                    MultiEffect {
                                        anchors.fill: subIconImg
                                        source: subIconImg
                                        colorization: 1
                                        colorizationColor: subRow.isActive || subRow.dragging
                                            ? LazerTheme.accentColor
                                            : (subMouse.containsMouse ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive)
                                        Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
                                    }
                                }

                                Text {
                                    x: 60
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Math.max(0, parent.width - 66)
                                    visible: root.expansionProgress > 0.35
                                    opacity: Math.max(0, Math.min(1, (root.expansionProgress - 0.35) / 0.65))
                                    text: root.sectionLabelFor(navGroup.modelData, subRow.modelData)
                                    color: subRow.isActive || subMouse.containsMouse || subRow.dragging
                                        ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                                    font.pixelSize: 11
                                    font.bold: subRow.isActive
                                    elide: Text.ElideRight
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                ClickFlash {
                                    id: subFlash
                                    x: subBg.x
                                    y: subBg.y
                                    width: subBg.width
                                    height: subBg.height
                                    radius: 4
                                    surfaceColor: LazerTheme.settingsRail
                                }

                                MouseArea {
                                    id: subMouse
                                    anchors.fill: parent
                                    enabled: root.interactive && navGroup.subOpen
                                    hoverEnabled: true
                                    preventStealing: subRow.dragging
                                    cursorShape: subRow.dragging
                                        ? Qt.ClosedHandCursor
                                        : (navGroup.canReorderSubs && containsMouse ? Qt.OpenHandCursor : Qt.PointingHandCursor)

                                    property real pressColY: 0
                                    property int lastSwapIndex: -1

                                    onPressed: function (mouse) {
                                        var pt = subMouse.mapToItem(subCol, mouse.x, mouse.y)
                                        pressColY = pt.y
                                        lastSwapIndex = subRow.index
                                    }

                                    onPositionChanged: function (mouse) {
                                        if (!pressed || !navGroup.canReorderSubs)
                                            return
                                        var pt = subMouse.mapToItem(subCol, mouse.x, mouse.y)
                                        if (!subRow.dragging && Math.abs(pt.y - pressColY) >= 6)
                                            subRow.dragging = true
                                        if (subRow.dragging) {
                                            var targetIdx = Math.max(0, Math.min(navGroup.subKeys.length - 1,
                                                Math.floor(pt.y / subDrawer.rowHeight)))
                                            if (targetIdx !== lastSwapIndex) {
                                                lastSwapIndex = targetIdx
                                                var next = Logic.moveKeyToIndex(navGroup.subKeys, subRow.modelData, targetIdx)
                                                root.sectionOrderChanged(navGroup.modelData, next)
                                            }
                                        }
                                    }

                                    onReleased: {
                                        if (subRow.dragging) {
                                            subRow.dragging = false
                                        } else {
                                            // Always report the click: whether it jumps,
                                            // collapses or toggles the rail is the panel's call.
                                            subFlash.restart()
                                            root.sectionSelected(navGroup.modelData, subRow.modelData)
                                        }
                                    }

                                    onCanceled: subRow.dragging = false
                                }
                            }
                        }
                    }
                }
            }
        }

    // Keep page-specific actions above the same bottom collapse slot as settings.
    bottomActions: [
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
                expansionProgress: root.expansionProgress
                active: root.dndEnabled
                labelText: Services.Tr.q("settings.dnd")
                iconSource: root.dndEnabled ? "icons/bell-off.svg" : "icons/bell.svg"
                flashSurface: LazerTheme.settingsRail
                onActivated: root.dndToggleRequested()
            }
        },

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
                expansionProgress: root.expansionProgress
                labelText: Services.Tr.q("notificationCenter.clearNotifications")
                iconSource: "icons/check.svg"
                flashSurface: LazerTheme.settingsRail
                onActivated: root.clearAllRequested()
            }
        },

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
                expansionProgress: root.expansionProgress
                active: root.networkScanning
                busy: root.networkScanning
                labelText: Services.Tr.q(root.networkScanning ? "common.scanning" : "common.scanDevices")
                iconSource: "icons/search.svg"
                flashSurface: LazerTheme.settingsRail
                onActivated: root.networkScanRequested()
            }
        },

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
                expansionProgress: root.expansionProgress
                active: root.bluetoothScanning
                busy: root.bluetoothScanning
                labelText: Services.Tr.q(root.bluetoothScanning ? "common.scanning" : "common.scanDevices")
                iconSource: "icons/search.svg"
                flashSurface: LazerTheme.settingsRail
                onActivated: root.bluetoothScanRequested()
            }
        },

        RailActionButton {
            width: root.width
            height: 40
            interactive: root.interactive
            accessibleName: Services.Tr.q(root.expanded ? "settings.collapseSidebar" : "settings.expandSidebar")
            iconSource: root.expanded ? "icons/chevron-right.svg" : "icons/chevron-left.svg"
            flashSurface: LazerTheme.settingsRail
            onActivated: root.collapseToggleRequested()
        }
        ]
    }
}
