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
    property string activeSubKey: ""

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

    // Paint an unbroken rail above the moving content background.
    Rectangle {
        anchors.fill: parent
        color: LazerTheme.settingsRail
        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    // Carry the settings selection wake between page rows. The target uses
    // the stable header pitch, never live group y: on a downward switch the
    // collapsing sub-menu above still inflates y for ~240ms, which overshot
    // the target and then snapped back when the drift finally committed.
    TrailIndicator {
        id: selection
        z: 2
        // Left of the selected icon's highlight rectangle (which starts at
        // root x=19 contracted / 29 expanded): keep a clear gap in both.
        crossAxis: 8 + 5 * root.expansionProgress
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

    // Stagger the page entries and unfold each active page's section sub-menu underneath.
    Column {
        id: pageColumn
        x: 10
        y: 62
        width: Math.max(0, root.width - 20)
        spacing: 4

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
                width: pageColumn.width
                height: nav.height + subDrawer.height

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
                    highlightSelectedIcon: true
                    sharedSelectionIndicator: selection
                    flashSurface: LazerTheme.settingsRail
                    interactive: root.interactive && appearOpacity > 0
                    onActivated: root.pageSelected(navGroup.index)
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
                Item {
                    id: subDrawer
                    y: nav.height
                    width: navGroup.width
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

                    // Thin vertical guide line anchoring sub-items under the page icon.
                    Rectangle {
                        x: Math.round(3 + 21 * root.expansionProgress)
                        y: 4
                        width: 1
                        height: Math.max(0, subDrawer.height - 8)
                        color: LazerTheme.divider
                        opacity: (0.45 + 0.30 * root.expansionProgress) * (subDrawer.targetHeight > 0
                            ? Math.min(1, subDrawer.height / Math.min(subDrawer.targetHeight, 40)) : 0)
                    }

                    Column {
                        id: subCol
                        y: 3
                        width: subDrawer.width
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
                                readonly property bool isActive: root.selectedIndex === navGroup.index
                                    && root.activeSubKey === subRow.modelData
                                readonly property string iconSrc: Logic.sectionIconFor(navGroup.modelData, subRow.modelData)
                                property bool dragging: false
                                width: subCol.width
                                height: subDrawer.rowHeight
                                z: dragging ? 5 : 1

                                Rectangle {
                                    id: subBg
                                    x: Math.round(6 + 24 * root.expansionProgress)
                                    y: 1
                                    width: Math.max(0, parent.width - x - 2)
                                    height: parent.height - 2
                                    radius: 4
                                    color: subRow.dragging
                                        ? LazerTheme.settingsSelected
                                        : (subMouse.containsMouse
                                            ? LazerTheme.settingsRowHover
                                            : LazerTheme.shade(LazerTheme.settingsRowHover, 0))
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                Rectangle {
                                    x: Math.round(2 + 21 * root.expansionProgress)
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 3
                                    height: subRow.isActive ? 10 : 4
                                    radius: 1.5
                                    color: subRow.isActive || subRow.dragging
                                        ? LazerTheme.accentColor : LazerTheme.textMuted
                                    opacity: subRow.isActive || subMouse.containsMouse || subRow.dragging ? 1 : 0.45
                                    Behavior on height {
                                        enabled: !MotionTokens.reducedMotion
                                        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                                    }
                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                Item {
                                    id: subIconSlot
                                    readonly property real collapsedX: Math.round((subCol.width - 13) / 2) + 2
                                    x: Math.round(collapsedX + (36 - collapsedX) * root.expansionProgress)
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 13
                                    height: 13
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
                                    x: 55
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Math.max(0, parent.width - 61)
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
    }

    // Keep page-specific actions above the same bottom collapse slot as settings.
    Column {
        width: root.width
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 12
        spacing: 0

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
