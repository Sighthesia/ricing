import QtQuick
import Quickshell
import Quickshell.Widgets
import Quickshell.Services.SystemTray
import ".."
import "../../lazerbar"
import "TraySlotLogic.js" as SlotLogic
import "../../../services" as Services

// StatusNotifier tray icons with activate and secondary actions.
//
// The strip is not a Repeater over `SystemTray.items.values`: that array swap
// rebuilds every delegate (flooding the async icon provider) and destroys a
// leaving icon before it can animate out. Instead the live list is diffed into
// a stable ListModel, so a surviving icon keeps its delegate and its decoded
// pixmap while a departing slot stays resident for its exit.
Item {
    id: root

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""

    property bool userExpanded: false
    property bool _manuallyFolded: false
    readonly property bool trayExpanded: !root._manuallyFolded
    readonly property bool canExpand: root.hasDrawerItems
    property bool layoutFitsNaturally: true
    property real layoutWidthLimit: Infinity
    property bool clipForcedExpansion: false

    readonly property bool barElides: true
    readonly property real compactWidth: root.hasDrawerItems ? LazerTheme.barWidgetHeight : 0
    readonly property real barNaturalWidth: root.trayExpanded ? root.compactWidth + root.trayStripWidth : root.compactWidth
    readonly property real barFloorWidth: root.compactWidth
    property real barElideBudget: Infinity
    readonly property bool barElided: root.trayExpanded && root.fittedIconCount < root.liveCount

    // Drawer holds all unpinned live items plus any pinned items elided by bar width.
    property var _allKeys: []
    property var _allItems: ({})
    property var _unpinnedKeys: []
    readonly property var drawerItems: {
        Services.SettingsService.traySettingsRevision
        var list = []
        var seen = ({})
        var i, key, item
        for (i = 0; i < root._unpinnedKeys.length; i++) {
            key = root._unpinnedKeys[i]
            item = root._allItems[key]
            if (!item || seen[key])
                continue
            seen[key] = true
            list.push(root.buildDrawerEntry(key, item, false, false))
        }
        if (root.barElided) {
            for (i = root.fittedIconCount; i < root._slotOrder.length; i++) {
                key = root._slotOrder[i]
                item = root._allItems[key]
                if (!item || seen[key])
                    continue
                seen[key] = true
                list.push(root.buildDrawerEntry(key, item, true, true))
            }
        }
        return list
    }
    readonly property bool hasDrawerItems: root.drawerItems.length > 0

    function openDrawerPopup() {
        if (!root.hasDrawerItems)
            return
        root.hoveredTrayModel = null
        root.hoveredTrayDelegate = null
        root.popupRequested(root.buildDrawerIntent())
    }

    function toggleTray() {
        root.openDrawerPopup()
    }

    function resetExpansionOverride() {
        root.userExpanded = false
    }

    onLayoutFitsNaturallyChanged: Qt.callLater(root.resetExpansionOverride)

    // Gap between slots. It lives *inside* each slot rather than in
    // Row.spacing so a slot collapsing to zero takes its gap with it; with
    // Row.spacing the icons after it would jump the gap's width the moment the
    // row is finally dropped.
    readonly property int slotGap: 2

    readonly property int liveCount: root._slotOrder.length
    readonly property real slotWidth: LazerTheme.barWidgetHeight + root.slotGap
    // Downward travel of a leaving icon, sized so the bar never slices it.
    readonly property real fallDistance: SlotLogic.fallDistance(LazerTheme.barWidgetHeight, LazerTheme.barGlyphSize)

    // Measure the open live slots independently of the visible row and motion.
    readonly property real trayStripWidth: Math.max(0, root.liveCount * root.slotWidth - root.slotGap)
    readonly property int fittedIconCount: SlotLogic.fittedIconCount(root.liveCount,
        root.barElideBudget - root.compactWidth, root.slotWidth, root.slotGap, trayMark.implicitWidth)
    // Folding by hand hides the whole strip; elision only shortens the run.
    readonly property int visibleIconCount: root.trayExpanded ? root.fittedIconCount : 0
    readonly property bool showElisionMark: root.barElided && root.fittedIconCount > 0
    // What the strip actually occupies: the kept slots, their last gap traded
    // for the mark when one is drawn, and never more than the bar granted.
    //
    // Read off the row, not off the count: an icon leaving the run closes its own
    // box over `MotionTokens.slow`, and the strip has to shrink with it instead
    // of snapping shut the frame the count changes.
    readonly property real stripContent: Math.max(0,
            trayRow.implicitWidth - (root.showElisionMark ? 0 : root.slotGap))

    // The reveal host follows the animated slots, within the granted width.
    property real trayReveal: root.trayExpanded ? 1 : 0
    // No budget clamp here: a slot that gives its place back closes over
    // `MotionTokens.slow`, and the strip has to be allowed to travel that whole
    // distance. `layoutWidthLimit` is what keeps the in-flight width inside the
    // section's own edge.
    implicitWidth: Math.min(root.layoutWidthLimit, root.compactWidth + root.stripContent * root.trayReveal)
    implicitHeight: LazerTheme.barWidgetHeight

    Behavior on trayReveal {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.medium; easing.type: MotionTokens.trayFoldEasing }
    }

    // Opt-in hover intent publication for BarPopupHost (per-delegate).
    signal popupRequested(var intent)
    signal popupCloseRequested()
    signal popupAnchorUpdate(var intent)

    // Track current hovered delegate for anchor updates when the tray moves.
    property var hoveredTrayModel: null
    property Item hoveredTrayDelegate: null
    property bool drawerHovered: false

    // --- Stable slot model -------------------------------------------------
    // One row per live tray item plus any slot still playing its exit.
    ListModel { id: slotModel }

    // Live list from the tray service; the diff below is what mutates the model.
    // `liveValuesOverride` is a test seam: a harness cannot unbind a QML
    // property, so it swaps the service list for a synthetic batch through this
    // instead. It stays null in production, leaving the binding as the only
    // source.
    property var liveValuesOverride: null
    property var liveValues: root.liveValuesOverride !== null
            ? root.liveValuesOverride
            : ((SystemTray.items && SystemTray.items.values)
                    ? SystemTray.items.values : [])
    property var _liveKeys: []
    // Live keys in display order, excluding the retiring slots between them.
    property var _slotOrder: []
    property var _liveItems: ({})
    // Registered object -> slot key, kept for as long as the object stays
    // registered. See TraySlotLogic: a string derived from the item is not
    // unique enough to file a slot under.
    property var _registry: SlotLogic.emptyRegistry()

    // The very first population must not replay an arrival for every icon the
    // shell already had on screen.
    property bool _primed: false
    readonly property bool primed: root._primed

    onLiveValuesChanged: Qt.callLater(root.syncSlots)
    Connections {
        target: Services.SettingsService
        function onTraySettingsRevisionChanged() {
            Qt.callLater(root.syncSlots)
        }
    }
    onTrayExpandedChanged: {
        if (!root.trayExpanded) {
            root.hoveredTrayModel = null
            root.hoveredTrayDelegate = null
            root.popupCloseRequested()
        }
    }

    Component.onCompleted: {
        root.syncSlots()
        Qt.callLater(function() { root._primed = true })
    }

    // Re-publish the hovered icon's intent after the strip moves. Only the
    // delegate that currently owns the hover may do this: a delegate whose
    // HoverHandler still reports hovered for the frame after the pointer has
    // already crossed to its neighbour would otherwise swap the popup back to
    // the icon the pointer just left, mid-sweep between two icons - which is
    // what painted the previous menu beside the new one.
    function buildHoverIntent() {
        if (root.hoveredTrayDelegate && root.hoveredTrayModel)
            return root.buildTrayIntent(root.hoveredTrayModel, root.hoveredTrayDelegate)
        if (root.drawerHovered && root.hasDrawerItems)
            return root.buildDrawerIntent()
        return null
    }

    function republishHoveredAnchor() {
        var intent = root.buildHoverIntent()
        if (!intent)
            return
        root.popupAnchorUpdate(intent)
    }

    // Build hover intent for a specific tray delegate.
    function resolveIconSource(source) {
        var normalized = String(source || "").trim()
        if (normalized === "" || normalized.indexOf(":") >= 0)
            return normalized
        if (normalized.charAt(0) === "." || normalized.charAt(0) === "/")
            return Qt.resolvedUrl(normalized)

        // Try common aliases for fcitx/rime/tray icons
        var candidates = []
        var seen = {}
        function push(v) {
            var s = String(v || "").trim()
            if (!s || seen[s])
                return
            seen[s] = true
            candidates.push(s)
        }
        push(normalized)
        var lower = normalized.toLowerCase()
        if (lower !== normalized)
            push(lower)
        if (normalized === "fcitx_rime_latin") {
            push("rime-latin")
            push("fcitx-rime-latin")
            push("fcitx_rime")
            push("fcitx-rime")
        } else if (normalized === "fcitx_rime_latin_upper") {
            push("rime-latin-symbolic")
            push("fcitx_rime_latin")
            push("rime-latin")
        } else if (normalized.indexOf("fcitx_rime") === 0) {
            push(normalized.replace(/_/g, "-"))
            push(normalized.replace("fcitx_", ""))
        } else if (normalized.indexOf("fcitx-") === 0) {
            push(normalized.replace(/-/g, "_"))
        }
        // Use unchecked icon lookup with fallback to avoid theme-check failures
        // (e.g. Papirus) leaving StatusNotifier icons blank.
        for (var i = 0; i < candidates.length; i++) {
            var path = Quickshell.iconPath(candidates[i], "application-x-executable")
            if (path)
                return String(path)
        }
        return String(Quickshell.iconPath(normalized, "application-x-executable") || "")
    }

    function normalizeTrayIconSource(source) {
        var normalized = String(source || "").trim()
        var pathSplit = normalized.indexOf("?path=")
        if (pathSplit < 0)
            return resolveIconSource(normalized)
        var name = normalized.substring(0, pathSplit)
        var dir = normalized.substring(pathSplit + 6)
        return resolveIconSource("file://" + dir + "/"
                + name.substring(name.lastIndexOf("/") + 1))
    }

    function iconSourceFor(item) {
        if (!item) return ""
        return root.normalizeTrayIconSource(item.icon || "")
    }

    function labelFor(item) {
        if (!item) return Services.Tr.q("tray.item")
        return item.title || item.tooltipTitle || item.id || Services.Tr.q("tray.item")
    }

    function slotIndexFor(key) {
        for (var i = 0; i < slotModel.count; i++) {
            if (slotModel.get(i).slotKey === key)
                return i
        }
        return -1
    }

    // Live StatusNotifier object behind a slot, or null once it is leaving.
    function liveItemFor(key) {
        root._liveItems
        return root._liveItems[key] || null
    }

    function buildDrawerEntry(slotKey, item, pinned, elided) {
        var pinKey = SlotLogic.pinKeyForItem(item)
        return {
            slotKey: slotKey,
            pinKey: pinKey,
            pinned: !!pinned,
            elided: !!elided,
            trayItem: item,
            label: root.labelFor(item),
            iconSource: root.iconSourceFor(item),
            summary: item ? (item.tooltipTitle || item.tooltipSubTitle || "") : "",
            hasMenu: !!(item && (item.hasMenu || item.menu)),
            onlyMenu: !!(item && item.onlyMenu),
            menuHandle: item ? item.menu : null,
            onActivate: function() { try { item.activate() } catch (e) {} },
            onSecondaryActivate: function() { try { item.secondaryActivate() } catch (e) {} }
        }
    }

    function buildDrawerIntent() {
        var centerX = 0
        try { centerX = foldButton.mapToGlobal(foldButton.width / 2, foldButton.height / 2).x } catch (e) {
            try { centerX = foldButton.mapToItem(root, foldButton.width / 2, 0).x + root.mapToGlobal(0, 0).x } catch (e2) { centerX = 0 }
        }
        if (!isFinite(centerX)) centerX = 0
        var count = root.drawerItems.length
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            delegateKey: "tray-drawer",
            screenName: root.screenName,
            title: Services.Tr.q("tray.drawerTitle"),
            iconSource: Qt.resolvedUrl("../../lazerbar/icons/apps.svg"),
            tintIcon: true,
            summary: Services.Tr.q("tray.hiddenCount", { n: count }),
            actionKind: "tray-drawer",
            anchorX: centerX,
            payload: {
                traySource: root,
                items: root.drawerItems
            }
        }
    }

    // One tray refresh, expressed as surgery on the stable model: arrivals are
    // appended, departures are flagged (their delegate keeps them alive for the
    // exit) and surviving rows only have their snapshot roles rewritten.
    function syncSlots() {
        var values = root.liveValues || []
        // Identity first: every live object keeps the slot key it already had,
        // so a reordered list moves slots instead of re-deriving their names.
        var registry = root._registry
        var allKeys = SlotLogic.reindex(registry, values)
        var allItems = ({})
        var pinnedKeys = []
        var unpinnedKeys = []
        var pinnedItems = ({})
        for (var i = 0; i < allKeys.length; i++) {
            var kAll = allKeys[i]
            var itemAll = registry.items[i]
            allItems[kAll] = itemAll
            var pinKey = SlotLogic.pinKeyForItem(itemAll)
            if (pinKey !== "" && Services.SettingsService.isTrayItemPinned(pinKey)) {
                pinnedKeys.push(kAll)
                pinnedItems[kAll] = itemAll
            } else {
                unpinnedKeys.push(kAll)
            }
        }

        root._allKeys = allKeys
        root._allItems = allItems
        root._unpinnedKeys = unpinnedKeys

        var change = SlotLogic.diff(root._liveKeys, pinnedKeys)
        root._liveKeys = pinnedKeys
        root._liveItems = pinnedItems

        var rows = ({})
        for (var r = 0; r < slotModel.count; r++)
            rows[slotModel.get(r).slotKey] = r

        // Departures first: an arrival landing in the same batch must not be
        // mistaken for the item that just left.
        for (var d = 0; d < change.removed.length; d++) {
            var gone = change.removed[d]
            var goneIndex = rows[gone]
            var goneRow = goneIndex === undefined ? null : slotModel.get(goneIndex)
            // A slot can be dropped by its own retire timer between two syncs,
            // so every index is re-read rather than trusted.
            if (!goneRow || goneRow.retiring) continue
            // Delay first: the delegate reads it the moment `retiring` flips.
            slotModel.setProperty(goneIndex, "delayMs",
                    SlotLogic.cascadeDelayMs(goneIndex, change.removed.length,
                            MotionTokens.trayIconStagger, true))
            slotModel.setProperty(goneIndex, "retiring", true)
        }

        var order = []
        for (var index = 0; index < slotModel.count; index++) {
            var key = slotModel.get(index).slotKey
            if (pinnedItems[key])
                order.push(key)
        }
        for (var key of change.added) {
            if (rows[key] === undefined)
                order.push(key)
        }
        root._slotOrder = order

        for (var a = 0; a < change.added.length; a++) {
            var added = change.added[a]
            if (rows[added] !== undefined) continue
            slotModel.append({
                slotKey: added,
                iconSource: root.iconSourceFor(pinnedItems[added]),
                label: root.labelFor(pinnedItems[added]),
                retiring: false,
                delayMs: SlotLogic.cascadeDelayMs(a, change.added.length,
                        MotionTokens.trayIconStagger, false)
            })
        }

        for (var k = 0; k < pinnedKeys.length; k++) {
            var liveKey = pinnedKeys[k]
            var index = rows[liveKey]
            var row = index === undefined ? null : slotModel.get(index)
            if (!row) continue
            if (row.retiring) {
                // The item came back mid-exit: revive the slot instead of
                // adding a second copy of the same identity.
                slotModel.setProperty(index, "retiring", false)
                slotModel.setProperty(index, "iconSource", root.iconSourceFor(pinnedItems[liveKey]))
                slotModel.setProperty(index, "label", root.labelFor(pinnedItems[liveKey]))
                continue
            }
            root.writeSnapshot(liveKey)
        }
    }

    // Refresh one live row's snapshot, addressed by key rather than by index.
//
// `ListModel.get()` does not reject a bad index — handed `undefined` it
// returns the *first* row. A delegate cannot supply a trustworthy row index
// anyway (`index` is injected into its scope, not a property of the item), so
// an app changing its icon wrote itself over slot 0 and QQ wore the input
// method's glyph. Looking the row up by key removes the whole hazard.
    function writeSnapshot(key) {
        var item = root.liveItemFor(key)
        if (!item) return
        var index = root.slotIndexFor(key)
        if (index < 0) return
        var row = slotModel.get(index)
        if (!row || row.slotKey !== key) return
        // An app that briefly reports no icon (mid-reload) must not blank the
        // slot: an empty source makes the icon vanish, and it only comes back if
        // the app signs another icon change.
        var source = root.iconSourceFor(item)
        if (source !== "" && row.iconSource !== source)
            slotModel.setProperty(index, "iconSource", source)
        var label = root.labelFor(item)
        if (row.label !== label)
            slotModel.setProperty(index, "label", label)
    }

    // The slot finished collapsing. Drop the row only if the item really is
    // gone — one that returned during the exit keeps its slot.
    function completeRetire(key) {
        if (root.liveItemFor(key) !== null) return
        var index = root.slotIndexFor(key)
        if (index >= 0)
            slotModel.remove(index)
    }

    // Reduced motion has no exit to show: the slot leaves in one step.
    function retireNow(key) {
        var index = root.slotIndexFor(key)
        if (index >= 0)
            slotModel.remove(index)
    }

    function buildTrayIntent(modelData, delegateItem) {
        var centerX = 0
        try { centerX = delegateItem.mapToGlobal(delegateItem.width / 2, delegateItem.height / 2).x } catch (e) {
            try { centerX = delegateItem.mapToItem(root, delegateItem.width / 2, 0).x + root.mapToGlobal(0, 0).x } catch (e2) { centerX = 0 }
        }
        if (!isFinite(centerX)) centerX = 0
        var titleText = (delegateItem && delegateItem.label) ? delegateItem.label : (modelData.title || modelData.tooltipTitle || modelData.id || Services.Tr.q("tray.item"))
        // Tray delegates share widgetId/instanceKey, so the host tells icons
        // apart by this key. It must be the slot key: an item's own `id` is not
        // unique across registered items, and a collision here makes the popup
        // replace itself with another icon's card. The same icon refreshing its
        // label keeps the popup live; a different icon gets the full
        // glide/slide replacement.
        var delegateKey = String((delegateItem && delegateItem.slotKey)
                || (modelData && modelData.id) || titleText || "tray")
        var iconSrc = normalizeTrayIconSource((delegateItem && delegateItem.iconSource)
                ? delegateItem.iconSource : (modelData.icon || ""))
        var summaryText = modelData.tooltipTitle || modelData.tooltipSubTitle || ""
        // The title already fell back to the tooltip when the item has no
        // title of its own; printing it again as the summary stacked the
        // same line twice.
        if (summaryText !== "" && summaryText === titleText)
            summaryText = ""
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            delegateKey: delegateKey,
            screenName: root.screenName,
            title: titleText,
            iconSource: iconSrc,
            summary: summaryText,
            actionKind: "tray",
            anchorX: centerX,
            payload: {
                trayModel: modelData,
                trayItem: modelData,
                pinKey: SlotLogic.pinKeyForItem(modelData),
                title: titleText,
                iconSource: iconSrc,
                hasMenu: !!(modelData && (modelData.hasMenu || modelData.menu)),
                menuHandle: modelData ? modelData.menu : null,
                onActivate: function() { try { modelData.activate() } catch (e) {} },
                onSecondaryActivate: function() { try { modelData.secondaryActivate() } catch (e) {} }
            }
        }
    }

    onXChanged: republishHoveredAnchor()
    onWidthChanged: republishHoveredAnchor()

    Row {
        id: trayLayout

        // The gap rides inside each slot, so this stays 0 (see root.slotGap).
        spacing: 0
        anchors.verticalCenter: parent.verticalCenter
        anchors.left: parent.left

        // Fold toggle: reveals or hides the icon strip while staying addressable.
        Item {
            id: foldButton

            width: LazerTheme.barWidgetHeight
            height: LazerTheme.barWidgetHeight
            // The strip's clipping host is a full bar tall so the icons' hover
            // margins survive, which makes this row taller than a widget; a Row
            // lays its children out from the top, so without this the button (and
            // its hover square) would ride the gutter while the icons are out.
            y: (parent.height - height) / 2
            visible: root.hasDrawerItems
            Accessible.role: Accessible.Button
            Accessible.name: Services.Tr.q("tray.drawerTitle")
            Accessible.onPressAction: root.openDrawerPopup()

            readonly property bool hovered: foldHover.hovered
            readonly property real slantSurfaceHeight: Math.max(16, height - 4)
            readonly property real slantInset: Math.ceil(Math.abs(LazerTheme.barSlantShear) * slantSurfaceHeight / 2)

            // Slanted hover surface inset by shear overhang so clipping ancestors never truncate it.
            Rectangle {
                id: foldHoverSurface
                x: foldButton.slantInset
                y: 2
                width: Math.max(0, parent.width - foldButton.slantInset * 2)
                height: foldButton.slantSurfaceHeight
                visible: width > 0.5
                radius: 0
                antialiasing: true
                color: foldButton.hovered ? LazerTheme.hoverFill : LazerTheme.shade(LazerTheme.hoverFill, 0)
                transform: Matrix4x4 {
                    matrix: Qt.matrix4x4(
                        1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * foldHoverSurface.height / 2,
                        0, 1, 0, 0,
                        0, 0, 1, 0,
                        0, 0, 0, 1)
                }

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            // Chevron points toward the drawer popup direction.
            BarIcon {
                anchors.centerIn: parent
                width: LazerTheme.barGlyphSize
                height: LazerTheme.barGlyphSize
                source: Qt.resolvedUrl("../../lazerbar/icons/chevron-down.svg")
                rotation: Services.SettingsService.bar.position === "bottom" ? 180 : 0
                opacity: foldButton.hovered ? 1 : 0.85

                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
                Behavior on rotation {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: MotionTokens.trayFoldEasing }
                }
            }

            HoverHandler {
                id: foldHover
                objectName: "trayFoldHoverHandler"
                // Reach the bar's gutter strips above and below the strip.
                margin: LazerTheme.barWidgetGutter
                onHoveredChanged: {
                    root.drawerHovered = hovered
                    if (hovered) {
                        root.openDrawerPopup()
                    } else {
                        root.popupCloseRequested()
                    }
                }
            }

            TapHandler {
                objectName: "trayFoldTap"
                acceptedButtons: Qt.LeftButton
                gesturePolicy: TapHandler.ReleaseWithinBounds
                onTapped: root.openDrawerPopup()
            }
        }

        // Reveal container: clips the icon strip as the tray folds away.
        Item {
            id: trayRevealHost

            width: Math.max(0, root.width - root.compactWidth)
            // Full bar height, for the same reason as BarContent's SectionRow:
            // this is a clipping ancestor, and a 42px clip cut off the 3px hover
            // margin each slot uses to reach the gutter strips above and below.
            height: LazerTheme.barLiveHeight
            clip: true
            // A zero-width host still lets the Row measure its slots on expansion.
            enabled: width > 0.5

            Row {
                id: trayRow

                // The gap rides inside each slot, so this stays 0 (see root.slotGap).
                spacing: 0
                anchors.verticalCenter: parent.verticalCenter
                // Keep the outermost icons when a right-side strip hits the hard edge.
                x: root.slotGap / 2 - (root.clipForcedExpansion && root.section === "right"
                    ? Math.max(0, trayRow.implicitWidth - root.slotGap - parent.width) : 0)

                Repeater {
                    model: slotModel

                    // One slot per tray item. The slot is the layout box: it opens
                    // before its ink starts and closes only once the ink is gone, so
                    // the strip never drags a neighbour across a half-drawn icon.
                    delegate: Item {
                        id: trayIcon

                        // Snapshot contract from the stable model. Everything an exit
                        // needs lives here, so a leaving slot never reads a
                        // SystemTrayItem that has already been unregistered.
                        required property string slotKey
                        required property string iconSource
                        required property string label
                        required property bool retiring
                        required property int delayMs

                        // Live object for activation, menus and hover. Null the moment
                        // the slot starts leaving.
                        readonly property var liveItem: trayIcon.retiring
                                ? null : root.liveItemFor(trayIcon.slotKey)
                        readonly property int liveIndex: root._slotOrder.indexOf(trayIcon.slotKey)
                        property bool wasShownAtRetirement: false
                        readonly property bool insideElision: trayIcon.liveIndex >= 0
                            && trayIcon.liveIndex < root.fittedIconCount

                        // 0 while the slot is closed, 1 while it is open. Drives the
                        // box width only, so the falling icon keeps the position it had.
                        property real presence: root.primed ? 0 : 1
                        // Ink opacity: 0 until the box has finished opening, 0 again
                        // once the icon has dissolved under the closing box.
                        property real ink: root.primed ? 0 : 1
                        // Downward travel of a leaving icon.
                        property real fall: 0

                        width: root.slotWidth * trayIcon.presence
                        height: LazerTheme.barWidgetHeight
                        // A slot that is folding away stays mounted until its box
                        // has closed, so the departure is seen rather than cut.
                        visible: trayIcon.retiring ? trayIcon.wasShownAtRetirement
                                : (trayIcon.insideElision || trayIcon.presence > 0)
                        // Off while folded or mid-flight: these slots take no hover or tap.
                        enabled: root.trayExpanded && trayIcon.insideElision
                            && !trayIcon.retiring && trayIcon.ink > 0.99
                        // Nothing clips here — the icon has to be able to leave the
                        // shrinking box, the same contract the marquee ghosts ride.
                        Accessible.role: Accessible.Button
                        Accessible.name: trayIcon.label

                        readonly property bool hovered: iconHover.hovered
                        readonly property real slantSurfaceHeight: Math.max(16, height - 4)
                        readonly property real slantInset: Math.ceil(Math.abs(LazerTheme.barSlantShear) * slantSurfaceHeight / 2)

                        // Test seam: the enter/exit recipes, exposed the way
                        // OsuTopBarButton exposes its flash animation so a harness can
                        // assert the contract instead of sampling a frame mid-flight.
                        readonly property Animation openAnimationItem: openAnim
                        readonly property Animation enterAnimationItem: enterInkAnim
                        readonly property Animation exitAnimationItem: exitInkAnim
                        readonly property Animation fallAnimationItem: fallAnim
                        readonly property Animation closeAnimationItem: closeAnim

                        // One slanted hover surface per tray item; icons stay theme-provided.
                        // It fills the open slot, so it tracks the box as it collapses.
                        Rectangle {
                            id: slotHoverSurface
                            x: trayIcon.slantInset
                            y: 2
                            width: Math.max(0, parent.width - trayIcon.slantInset * 2)
                            height: trayIcon.slantSurfaceHeight
                            visible: width > 0.5
                            radius: 0
                            antialiasing: true
                            color: trayIcon.hovered ? LazerTheme.hoverFill : LazerTheme.shade(LazerTheme.hoverFill, 0)
                            transform: Matrix4x4 {
                                matrix: Qt.matrix4x4(
                                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * slotHoverSurface.height / 2,
                                    0, 1, 0, 0,
                                    0, 0, 1, 0,
                                    0, 0, 0, 1)
                            }

                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }

                        // The icon rides the slot's open box, not its shrinking width,
                        // so a closing slot closes around the falling icon instead of
                        // dragging it sideways.
                        IconImage {
                            id: glyph

                            readonly property string requestedSource: trayIcon.iconSource
                            readonly property string fallbackSource: Quickshell.iconPath("application-x-executable")
                            readonly property int glyphSize: LazerTheme.barGlyphSize
                            property real hoverOpacity: trayIcon.hovered ? 1 : 0.90
                            Behavior on hoverOpacity { NumberAnimation { duration: MotionTokens.fast } }
                            property bool useFallback: false
                            readonly property bool showFallback: useFallback || requestedSource === ""
                            x: (LazerTheme.barWidgetHeight - glyphSize) / 2
                            y: (LazerTheme.barWidgetHeight - glyphSize) / 2 + trayIcon.fall
                            width: glyphSize
                            height: glyphSize
                            asynchronous: true
                            backer.fillMode: Image.PreserveAspectFit
                            source: showFallback ? fallbackSource : requestedSource
                            onRequestedSourceChanged: useFallback = false
                            onStatusChanged: {
                                if (status === Image.Error && !useFallback && requestedSource !== "")
                                    useFallback = true
                            }
                            // Fall back to the default theme icon on load failure
                            // or missing source instead of leaving a blank slot.
                            opacity: trayIcon.ink * (status === Image.Ready ? hoverOpacity : 0)
                        }

                        // --- Arrival: open the box, then fade the ink in. ---
                        // Sequential on purpose. The slot has to be fully open before
                        // any ink lands in it, otherwise the icon it is pushing aside
                        // would slide across a half-drawn neighbour.
                        SequentialAnimation {
                            id: enterAnim

                            animations: [openAnim, enterInkAnim]
                        }
                        Timer {
                            id: enterDelay

                            interval: trayIcon.delayMs
                            onTriggered: enterAnim.restart()
                        }
                        NumberAnimation {
                            id: openAnim

                            target: trayIcon
                            property: "presence"
                            to: 1
                            duration: MotionTokens.fast
                            easing.type: Easing.OutQuad
                        }
                        NumberAnimation {
                            id: enterInkAnim

                            target: trayIcon
                            property: "ink"
                            to: 1
                            duration: MotionTokens.trayIconEnter
                            easing.type: Easing.OutQuad
                        }

                        // --- Departure: drop and dissolve while the box closes. ---
                        // The ink fade is front-loaded and the box's collapse is
                        // InQuad on purpose: together they keep the neighbour that
                        // slides into the freed slot from ever crossing a readable icon.
                        ParallelAnimation {
                            id: exitAnim

                            animations: [exitInkAnim, fallAnim, closeAnim]
                        }

                        // Elision is not a departure: the item stays registered, so
                        // its slot only closes and dissolves - the fall belongs to an
                        // icon that actually left the tray.
                        ParallelAnimation {
                            id: foldAnim

                            animations: [foldInkAnim, foldCloseAnim]
                        }
                        NumberAnimation {
                            id: foldInkAnim

                            target: trayIcon
                            property: "ink"
                            to: 0
                            duration: MotionTokens.trayIconExit
                            easing.type: Easing.OutQuad
                        }
                        NumberAnimation {
                            id: foldCloseAnim

                            target: trayIcon
                            property: "presence"
                            to: 0
                            duration: MotionTokens.slow
                            easing.type: Easing.InQuad
                        }
                        Timer {
                            id: exitDelay

                            interval: trayIcon.delayMs
                            onTriggered: exitAnim.restart()
                        }
                        // The row is dropped on its own clock rather than from the
                        // collapse's onFinished: an animation nested in a group does
                        // not reliably report completion, and a slot left behind would
                        // hold its gap open forever.
                        Timer {
                            id: retireTimer

                            interval: trayIcon.delayMs + MotionTokens.slow
                            onTriggered: root.completeRetire(trayIcon.slotKey)
                        }
                        NumberAnimation {
                            id: exitInkAnim

                            target: trayIcon
                            property: "ink"
                            to: 0
                            duration: MotionTokens.trayIconExit
                            easing.type: Easing.OutQuad
                        }
                        NumberAnimation {
                            id: fallAnim

                            target: trayIcon
                            property: "fall"
                            to: root.fallDistance
                            duration: MotionTokens.trayIconExit
                            easing.type: Easing.OutQuad
                        }
                        NumberAnimation {
                            id: closeAnim

                            target: trayIcon
                            property: "presence"
                            to: 0
                            duration: MotionTokens.slow
                            easing.type: Easing.InQuad
                        }

                        function startEnter() {
                            exitDelay.stop()
                            retireTimer.stop()
                            exitAnim.stop()
                            foldAnim.stop()
                            enterDelay.stop()
                            if (MotionTokens.reducedMotion || !root.primed) {
                                trayIcon.presence = 1
                                trayIcon.ink = 1
                                trayIcon.fall = 0
                                return
                            }
                            // Outside the run the slot holds nothing open, so that
                            // entering it later has something to animate from.
                            if (!trayIcon.insideElision) {
                                trayIcon.presence = 0
                                trayIcon.ink = 0
                                trayIcon.fall = 0
                                return
                            }
                            if (trayIcon.presence >= 1 && trayIcon.ink >= 1)
                                return
                            // Captured before the restart: the sequential group reads
                            // each `from` when its own leg begins.
                            openAnim.from = trayIcon.presence
                            enterInkAnim.from = trayIcon.ink
                            enterDelay.restart()
                        }

                        // Give the slot back to the run without dropping the row.
                        function foldOut() {
                            enterDelay.stop()
                            enterAnim.stop()
                            if (MotionTokens.reducedMotion) {
                                trayIcon.presence = 0
                                trayIcon.ink = 0
                                trayIcon.fall = 0
                                return
                            }
                            foldInkAnim.from = trayIcon.ink
                            foldCloseAnim.from = trayIcon.presence
                            foldAnim.restart()
                        }

                        function startExit() {
                            enterDelay.stop()
                            enterAnim.stop()
                            if (MotionTokens.reducedMotion) {
                                root.retireNow(trayIcon.slotKey)
                                return
                            }
                            exitInkAnim.from = trayIcon.ink
                            fallAnim.from = trayIcon.fall
                            closeAnim.from = trayIcon.presence
                            exitDelay.restart()
                            retireTimer.restart()
                        }

                        onRetiringChanged: {
                            if (trayIcon.retiring) {
                                trayIcon.wasShownAtRetirement = trayIcon.insideElision
                                    && trayIcon.presence > 0
                                trayIcon.startExit()
                            } else {
                                trayIcon.startEnter()
                            }
                        }
                        // The run the bar grants changed: open or close this slot,
                        // with the same motion a fold and a fresh arrival already use.
                        onInsideElisionChanged: trayIcon.insideElision
                                ? trayIcon.startEnter() : trayIcon.foldOut()
                        Component.onCompleted: trayIcon.startEnter()

                        Component.onDestruction: {
                            if (root.hoveredTrayDelegate === trayIcon) {
                                root.hoveredTrayModel = null
                                root.hoveredTrayDelegate = null
                                root.popupCloseRequested()
                            }
                        }

                        // An app that swaps its own icon mid-life reuses the slot.
                        Connections {
                            target: trayIcon.liveItem
                            function onIconChanged() { root.writeSnapshot(trayIcon.slotKey) }
                            function onTitleChanged() { root.writeSnapshot(trayIcon.slotKey) }
                            function onTooltipTitleChanged() { root.writeSnapshot(trayIcon.slotKey) }
                        }

                        HoverHandler {
                            id: iconHover
                            objectName: "trayHoverHandler"
                            // The tray strip is `barWidgetHeight` tall inside a
                            // taller bar; the gutter strips are still the bar,
                            // and leaving the icon into one closed its menu.
                            margin: LazerTheme.barWidgetGutter
                            onHoveredChanged: {
                                if (hovered) {
                                    if (!trayIcon.liveItem) return
                                    root.hoveredTrayModel = trayIcon.liveItem
                                    root.hoveredTrayDelegate = trayIcon
                                    root.popupRequested(root.buildTrayIntent(trayIcon.liveItem, trayIcon))
                                } else {
                                    if (root.hoveredTrayDelegate === trayIcon) {
                                        root.hoveredTrayModel = null
                                        root.hoveredTrayDelegate = null
                                        root.popupCloseRequested()
                                    }
                                }
                            }
                        }

                        // Update anchor while the delegate or bar layout moves. The
                        // ownership check is the point: `iconHover.hovered` alone is
                        // stale for a frame after the pointer crosses to the next icon.
                        onXChanged: {
                            if (root.hoveredTrayDelegate === trayIcon)
                                root.republishHoveredAnchor()
                        }

                        // Confirm an accepted tray action over the slot.
                        ClickFlash {
                            id: trayIconFlash
                            x: trayIcon.slantInset
                            y: 2
                            width: Math.max(0, parent.width - trayIcon.slantInset * 2)
                            height: trayIcon.slantSurfaceHeight
                            visible: width > 0.5
                            radius: 0
                            transform: Matrix4x4 {
                                matrix: Qt.matrix4x4(
                                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * trayIconFlash.height / 2,
                                    0, 1, 0, 0,
                                    0, 0, 1, 0,
                                    0, 0, 0, 1)
                            }
                        }

                        TapHandler {
                            objectName: "trayActivateTap"
                            acceptedButtons: Qt.LeftButton
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            onTapped: {
                                trayIconFlash.restart()
                                if (trayIcon.liveItem) trayIcon.liveItem.activate()
                            }
                        }

                        TapHandler {
                            objectName: "traySecondaryTap"
                            acceptedButtons: Qt.RightButton
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            onTapped: {
                                trayIconFlash.restart()
                                if (trayIcon.liveItem) trayIcon.liveItem.secondaryActivate()
                            }
                        }
                    }
                }

                // Mark the icons beyond the kept prefix at the outer edge.
                BarOverflowMark {
                    id: trayMark
                    inline: true
                    shown: root.showElisionMark
                }
            }
        }
    }
}
