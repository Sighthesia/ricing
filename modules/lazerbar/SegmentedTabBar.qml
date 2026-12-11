import QtQuick
import QtQuick.Effects
import "../../services" as Services

// Segmented tab bar shared by the hover popup menus and the launcher
// category lens: equal-width tabs with a sliding accent strip, per-tab
// icon/label/count, bottom hairline and the shared click flash.
//
// Everything the hosts used to hand-roll per menu lives here once: the
// indicator geometry, the hover wash, the count readout and the flash.
// Hosts keep owning what actually differs - the page-swap slide clocks
// behind the tabs, and (launcher only) the keyboard contract, via
// `keyboardBrowsing`, empty-tab dimming and press scale.
//
// Tabs share the bar width equally; when the model outgrows it they fall
// back to `minTabWidth` and the content scrolls instead (the launcher's
// ten categories in a narrow rail). Scrolling is programmatic only: the
// viewport never takes the wheel, so gestures keep scrolling whatever
// list sits below, exactly as the chip rail behaved.
//
// `fillWidth: false` pins every tab to `minTabWidth` instead, so a model
// whose tab count changes as data arrives (the launcher's shortcuts,
// whose categories come from the binds pool) only grows or shrinks at
// the tail - existing tabs and the indicator centre never move.
Item {
    id: root

    property var model: []
    property string selectedKey: ""
    property string tabObjectNamePrefix: "segmentedTab"
    // Empty tabs keep their slot but dim and refuse activation; the
    // selected tab stays live so it can always be switched back off.
    property bool dimEmptyTabs: false
    property bool keyboardBrowsing: false
    property bool pressScaleOnPress: false
    property int labelPixelSize: 11
    property int leftInset: 0
    property bool fillWidth: true
    // Host-held indicator: while the host's model is being replaced (the
    // launcher's shortcuts pool streaming in), the wake would otherwise
    // fly across a stale tab set and then reflow again at publication.
    // Hiding the mark lets the tracker settle unseen; it reappears at its
    // final geometry in one glide. The tracker keeps flying while hidden.
    property bool indicatorHeld: false
    // Set when the model changed under the hold; the mark then stays
    // hidden until its tracker settles, so a fast load cannot reveal a
    // half-flown wake across the stale tab set.
    property bool _modelChangedDuringHold: false
    property real minTabWidth: 60
    property color flashSurfaceColor: "transparent"

    signal activated(string key)

    property int _tabCountAtHoldStart: 0

    // Label centres captured at each model swap, by tab key. A counts-only
    // publish (the launcher's lens recounts on every query edit and at
    // stream completion) rebuilds every delegate, and a digit-width
    // change used to snap each label to its new centre in one frame.
    // Incoming delegates start from the captured centre and glide home
    // (see the delegate's _centreOffset), so the label never jumps.
    property var _prevLabelCentres: ({})

    // Displayed counts captured at each model swap, by tab key, plus the
    // key sequence they belong to. An incoming delegate starts from its
    // captured value and rolls to the target; a changed key sequence (a
    // mode swap) clears the captures so every number restarts from 0,
    // while a same-set recount rolls on from wherever it had reached.
    property var _prevCounts: ({})
    property var _lastModelKeys: []

    onModelChanged: {
        if (root.indicatorHeld)
            root._modelChangedDuringHold = true
        var centres = ({})
        var counts = ({})
        for (var i = 0; i < tabRepeater.count; i++) {
            var tab = tabRepeater.itemAt(i)
            if (tab && tab.modelData && typeof tab.labelCentre === "function") {
                var key = String(tab.modelData.key)
                centres[key] = tab.labelCentre()
                counts[key] = tab._displayedCount
            }
        }
        var next = root.model || []
        var lastKeys = root._lastModelKeys || []
        var freshSet = next.length !== lastKeys.length
        if (!freshSet) {
            for (var n = 0; n < next.length; n++) {
                if (String(next[n] ? next[n].key : "") !== lastKeys[n]) {
                    freshSet = true
                    break
                }
            }
        }
        var keys = []
        for (var m = 0; m < next.length; m++)
            keys.push(String(next[m] ? next[m].key : ""))
        root._lastModelKeys = keys
        root._prevLabelCentres = centres
        root._prevCounts = freshSet ? ({}) : counts
    }
    onIndicatorHeldChanged: {
        if (root.indicatorHeld) {
            root._tabCountAtHoldStart = root.tabCount
        } else if (root.tabCount !== root._tabCountAtHoldStart) {
            // The model swapped in the same frame the hold lifted (the
            // common completion path): still a changed-during-hold model.
            root._modelChangedDuringHold = true
        } else if (!tabIndicator.inFlight) {
            root._modelChangedDuringHold = false
        }
    }
    Connections {
        target: tabIndicator
        function onInFlightChanged() {
            if (!tabIndicator.inFlight && !root.indicatorHeld)
                root._modelChangedDuringHold = false
        }
    }

    implicitWidth: 260
    implicitHeight: 30

    readonly property int tabCount: root.model ? root.model.length : 0
    property real tabWidth: root.tabCount > 0
        ? (root.fillWidth ? Math.max(width / root.tabCount, root.minTabWidth)
                            : root.minTabWidth)
        : width

    // Tab counts only change at a mode swap, and the swap now lands as
    // one step (the session holds shortcuts publishes until the stream
    // is whole, the previous set freezes meanwhile), so gliding the
    // pitch here reads as a single morph to the final geometry rather
    // than a stretch-and-shrink cycle. The indicator stays held until
    // its wake settles, by which time the glide has finished.
    Behavior on tabWidth {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
    }
    readonly property int selectedIndex: root.indexOfKey(root.selectedKey)

    function indexOfKey(key) {
        var list = root.model || []
        for (var i = 0; i < list.length; i++) {
            if (list[i] && String(list[i].key) === String(key))
                return i
        }
        return -1
    }

    function tabAt(index) {
        return tabRepeater.itemAt(index)
    }

    function activateTab(index) {
        var tab = tabRepeater.itemAt(index)
        if (tab)
            tab.activate()
    }

    // Keyboard browsing skips empty tabs and wraps around, so arrowing
    // through the bar is a loop rather than a dead end.
    function focusSibling(fromIndex, direction) {
        var count = tabRepeater.count
        if (count <= 0)
            return
        var step = direction < 0 ? -1 : 1
        for (var hop = 1; hop <= count; hop++) {
            var index = (fromIndex + step * hop + count * count) % count
            var candidate = tabRepeater.itemAt(index)
            if (candidate && candidate.interactive) {
                candidate.forceActiveFocus()
                root.ensureVisible(candidate)
                return
            }
        }
    }

    // Manual scroll: the viewport refuses wheel/drag input, so focus
    // moving past an edge nudges contentX here instead.
    function ensureVisible(item) {
        if (!item)
            return
        var left = item.x
        var right = left + item.width
        if (left < rail.contentX) {
            rail.contentX = Math.max(0, left - root.leftInset)
        } else if (right > rail.contentX + rail.width) {
            var maximumX = Math.max(0, rail.contentWidth - rail.width)
            rail.contentX = Math.max(0, Math.min(maximumX, right - rail.width))
        }
    }

    Flickable {
        id: rail
        anchors.fill: parent
        contentWidth: tabContent.width
        contentHeight: height
        boundsBehavior: Flickable.StopAtBounds
        interactive: false
        clip: true

        Item {
            id: tabContent
            width: root.leftInset + root.tabCount * root.tabWidth
            height: rail.height

            Repeater {
                id: tabRepeater
                model: root.model

                delegate: Item {
                    id: tab

                    required property var modelData
                    required property int index

                    readonly property bool selected: root.selectedKey === String(modelData.key)
                    readonly property int count: modelData.count ? Number(modelData.count) : 0
                    readonly property bool interactive: !root.dimEmptyTabs || count > 0 || selected
                    readonly property string iconUrl: modelData.icon ? String(modelData.icon) : ""

                    objectName: root.tabObjectNamePrefix + "_" + modelData.key
                    x: root.leftInset + index * root.tabWidth
                    width: root.tabWidth
                    height: tabContent.height
                    activeFocusOnTab: root.keyboardBrowsing && tab.interactive
                    opacity: root.dimEmptyTabs && !tab.interactive ? LazerTheme.settingsDisabledAlpha : 1
                    scale: root.pressScaleOnPress && tabPress.pressed ? MotionTokens.pressScale : 1

                    // Centre-glide offset: the delegate starts displaced by
                    // (previous centre - its own), snapped, then the timer
                    // below releases it to 0 under the Behavior. Painted
                    // centre includes any in-flight offset, so rapid
                    // publishes hand over mid-glide without a seam.
                    property real _centreOffset: 0
                    property bool _centreGlide: false

                    Behavior on _centreOffset {
                        enabled: !MotionTokens.reducedMotion && tab._centreGlide
                        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                    }

                    Timer {
                        id: centreGlideTimer
                        interval: 0
                        repeat: false
                        onTriggered: tab._centreOffset = 0
                    }

                    // Count roll: the displayed value starts snapped at
                    // the captured count (see _prevCounts on the bar) and
                    // animates to the target under the Behavior; rapid
                    // recounts rebuild the delegate and hand over at the
                    // captured in-flight value, so numbers roll without
                    // ever snapping or restarting mid-typing.
                    property int _displayedCount: 0
                    property bool _countRoll: false

                    Behavior on _displayedCount {
                        enabled: !MotionTokens.reducedMotion && tab._countRoll
                        NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                    }

                    // Painted label centre in tab coordinates.
                    function labelCentre() {
                        return contentRow.x + labelText.x + labelText.width / 2
                    }

                    Component.onCompleted: {
                        var startCount = root._prevCounts[String(modelData.key)]
                        tab._countRoll = false
                        tab._displayedCount = (startCount === undefined || startCount === null)
                                ? 0 : Number(startCount)
                        tab._countRoll = true
                        tab._displayedCount = tab.count
                        if (MotionTokens.reducedMotion)
                            return
                        var prev = root._prevLabelCentres[String(modelData.key)]
                        if (prev === undefined || prev === null)
                            return
                        var delta = Number(prev) - tab.labelCentre()
                        if (Math.abs(delta) < 0.5)
                            return
                        tab._centreGlide = false
                        tab._centreOffset = delta
                        tab._centreGlide = true
                        centreGlideTimer.restart()
                    }

                    Behavior on opacity {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                    }
                    Behavior on scale {
                        enabled: !MotionTokens.reducedMotion && root.pressScaleOnPress
                        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                    }

                    Accessible.role: Accessible.Button
                    Accessible.name: tab.count > 0 ? String(modelData.label) + " " + tab.count : String(modelData.label)

                    function activate() {
                        if (!tab.interactive)
                            return
                        tabFlash.restart()
                        root.activated(String(modelData.key))
                    }

                    // Hover wash under inactive tabs; the active tab reads
                    // from its label weight and the sliding strip below.
                    Rectangle {
                        anchors.fill: parent
                        radius: 0
                        color: tabHover.hovered && !tab.selected
                            ? LazerTheme.settingsRowHover
                            : LazerTheme.shade(LazerTheme.settingsRowHover, 0)

                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    }

                    // Manual centre (not anchors.centerIn) so the
                    // centre-glide offset above can displace the row: the
                    // anchor would snap it home the frame the delegate is
                    // rebuilt, before any glide could start.
                    Row {
                        id: contentRow
                        x: (tab.width - width) / 2 + tab._centreOffset
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 4

                        // Tab glyph, tinted like the sidebar section heads:
                        // accent for the selected or hovered tab, muted else.
                        Item {
                            anchors.verticalCenter: parent.verticalCenter
                            width: tab.iconUrl !== "" ? 14 : 0
                            height: 14
                            visible: tab.iconUrl !== ""

                            Image {
                                id: tabIconImg
                                anchors.fill: parent
                                source: tab.iconUrl
                                fillMode: Image.PreserveAspectFit
                                visible: false
                            }

                            MultiEffect {
                                anchors.fill: tabIconImg
                                source: tabIconImg
                                colorization: 1
                                colorizationColor: tab.selected || tabHover.hovered
                                    ? LazerTheme.accentColor : LazerTheme.textMuted

                                Behavior on colorizationColor { ColorAnimation { duration: MotionTokens.fast } }
                            }
                        }

                        Text {
                            id: labelText
                            anchors.verticalCenter: parent.verticalCenter
                            text: String(modelData.label)
                            color: tab.selected || tabHover.hovered
                                ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                            font.pixelSize: root.labelPixelSize
                            font.weight: tab.selected ? Font.DemiBold : Font.Normal

                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            visible: tab.count > 0
                            text: String(tab._displayedCount)
                            color: tab.selected ? LazerTheme.accentColor : LazerTheme.textMuted
                            font.family: Services.SettingsService.monoFontFamily
                            font.pixelSize: Math.round(10 * Services.SettingsService.monoFontScale)
                            font.bold: tab.selected

                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }
                    }

                    ClickFlash {
                        id: tabFlash
                        anchors.fill: parent
                        radius: 0
                        surfaceColor: root.flashSurfaceColor
                    }

                    HoverHandler {
                        id: tabHover
                        enabled: tab.interactive
                    }
                    TapHandler {
                        id: tabPress
                        enabled: tab.interactive
                        onTapped: tab.activate()
                    }

                    Keys.onPressed: event => {
                        if (!tab.interactive)
                            return
                        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter
                                || event.key === Qt.Key_Space) {
                            tab.activate()
                            event.accepted = true
                        } else if (event.key === Qt.Key_Left || event.key === Qt.Key_Right) {
                            root.focusSibling(index, event.key === Qt.Key_Right ? 1 : -1)
                            event.accepted = true
                        }
                    }
                }
            }

            // Active-tab mark: the shared dual-speed TrailIndicator, same as
            // the workspace pill and the rail sidebars. It lives in the
            // scrolling content so it stays glued to its tab when the bar
            // overflows, and its centre is derived from the stable tab
            // pitch rather than live delegate geometry.
            TrailIndicator {
                id: tabIndicator
                objectName: root.tabObjectNamePrefix + "Indicator"

                axis: "x"
                markLength: Math.max(16, root.tabWidth - 20)
                markThickness: LazerTheme.barIndicatorHeight
                markRadius: LazerTheme.barIndicatorRadius
                markColor: LazerTheme.accentColor
                slantShear: LazerTheme.barSlantShear
                flashSurface: root.flashSurfaceColor
                crossAxis: tabContent.height - LazerTheme.barIndicatorHeight
                targetCenter: root.leftInset + Math.max(0, root.selectedIndex) * root.tabWidth + root.tabWidth / 2
                targetKey: root.selectedKey
                targetValid: root.selectedIndex >= 0
                visible: root.selectedIndex >= 0 && !root.indicatorHeld
                    && !(root._modelChangedDuringHold && tabIndicator.inFlight)
            }
        }
    }

    // Bottom hairline separating tabs from the active list. It spans the
    // viewport, not the scrolling content, so it never scrolls away.
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: LazerTheme.divider
        opacity: 0.7
    }
}
