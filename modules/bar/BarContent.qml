import QtQuick
import "../lazerbar"
import "./ShippedWidgets.js" as ShippedWidgets
import "./WidgetIcons.js" as WidgetIcons
import "../../services" as Services
import "../../services/barlayout/BarLayoutSections.js" as BarLayoutSections

// Lay out the enabled widgets into the left, center, and right sections.
Item {
    id: root

    property string screenName: ""
    // The bar window's place on its output, forwarded to widgets so the shared
    // glow ring is positioned in screen coordinates rather than the window's
    // own. See BarPill.barGlowOrigin.
    property real screenX: 0
    property real screenY: 0
    readonly property int sidePadding: 18
    // The left section starts closer than the right one ends: the leading edge
    // slash already reads as margin, so the same 18 there left the first widget's
    // icon with half again the gap it has to the text beside it.
    readonly property int leftSidePadding: sidePadding - 3
    // Room the side sections keep clear of the centre. The centre is painted on
    // the bar's midpoint and never moves, so this gap is the whole negotiation
    // between them: a side section that no longer fits its budget gives width
    // back instead of reaching across.
    readonly property int sectionGap: 16

    // Hover intent publication for BarPopupHost.
    signal popupRequested(var intent)
    signal popupCloseRequested()
    signal popupAnchorUpdate(var intent)
    signal contextPopupRequested(var intent)
    signal contextPopupCloseRequested()
    // The mod hint's anchor is the bar's own midpoint, so only a width change
    // moves it - but its intent is not a widget intent and would otherwise keep
    // the anchor it was built with.
    signal anchorInvalidated()

    // Track active hover intent for anchor re-emission when layout moves.
    property var _activeHoverIntent: null
    property var _activeHoverLoader: null

    // Widget loaders start one tick late so every service singleton is
    // fully registered before widget bindings evaluate.
    property bool widgetsReady: false

    // Startup staging releases widget batches one frame apart so the first
    // frame paints the time-critical chrome before the heavier widgets load.
    // `startupBatchLimit` is the number of released batches; a delegate is
    // active once its batch index falls below it. `startupBatchCount` binds
    // the derived batch total (see ShippedWidgets.startupBatchCount).
    property bool startupStaging: false
    property int startupBatchLimit: 0
    property bool startupReady: false
    readonly property int startupBatchCount: ShippedWidgets.startupBatchCount
    signal startupFinished()

    // One-way latch: once staging has started (or finished), turning
    // `startupStaging` back off never resets the limit, deactivates an
    // already-loaded widget, or re-runs a batch. The plain non-staging
    // one-tick path below only applies when staging was never entered.
    property bool _stagingEntered: false
    readonly property bool _stagingActive: root.startupStaging || root._stagingEntered

    // Test seams: the harness injects deterministic doubles for the two
    // services this component reads while staging, so the test never depends
    // on the session's persisted layout. Production leaves both null and the
    // real singletons answer. Only the staging seam reads them; hover, popup,
    // drag, and geometry paths keep their direct service bindings untouched.
    property var settingsServiceOverride: null
    property var layoutServiceOverride: null
    readonly property var _effectiveSettingsService: settingsServiceOverride || Services.SettingsService
    readonly property var _effectiveLayoutService: layoutServiceOverride || Services.BarLayoutService

    // Release the next startup batch. Idempotent past the last batch: once the
    // limit reaches the batch count the timer stops, readiness flips, and the
    // finish signal fires on the next event-loop turn.
    function advanceStartupBatch() {
        if (!root._stagingActive || !root.widgetsReady)
            return
        if (root.startupBatchLimit >= root.startupBatchCount)
            return
        root.startupBatchLimit++
        if (root.startupBatchLimit >= root.startupBatchCount) {
            startupBatchTimer.stop()
            root.startupReady = true
            Qt.callLater(function() { root.startupFinished() })
        }
    }

    // One batch per timer tick while staging; without staging the existing
    // one-tick activation stands and readiness follows it immediately.
    Timer {
        id: startupBatchTimer
        interval: 16
        repeat: true
        onTriggered: root.advanceStartupBatch()
    }

    onStartupStagingChanged: {
        if (root.startupStaging) {
            // First entry latches staging on and resets; re-entry after the
            // latch never rewinds the limit or clears readiness.
            if (!root._stagingEntered) {
                root._stagingEntered = true
                root.startupBatchLimit = 0
                root.startupReady = false
            }
            if (root.widgetsReady && !root.startupReady)
                startupBatchTimer.restart()
        } else if (!root._stagingEntered) {
            startupBatchTimer.stop()
            if (root.widgetsReady)
                root.startupReady = true
        } else if (root.widgetsReady && !root.startupReady) {
            // Staging was entered and then switched off mid-run: keep
            // releasing on the latched path instead of stalling or resetting.
            startupBatchTimer.restart()
        }
    }

    // Attach popup signals from a widget item to the BarContent forwarders.
    function debugLog(event, payload) {
        if (!root._effectiveSettingsService.hoverDebugEnabled)
            return
        console.log("[afloat:PopupDebug]", JSON.stringify(Object.assign({ "event": event }, payload || ({}))))
    }

    function attachPopupForwarding(loaderItem, loaderRef) {
        if (!loaderItem) return
        debugLog("attached", { "widgetId": String(loaderItem.widgetId || "") })
        if (loaderItem.popupRequested) {
            loaderItem.popupRequested.connect(function(intent) {
                debugLog("widgetEmit", { "widgetId": String(loaderItem.widgetId || "") })
                root._activeHoverIntent = intent
                root._activeHoverLoader = loaderRef
                root.popupRequested(intent)
            })
        }
        if (loaderItem.rightClicked) {
            loaderItem.rightClicked.connect(function() {
                debugLog("widgetRightClick", { "widgetId": String(loaderItem.widgetId || "") })
                root.contextPopupRequested(root.buildContextIntent(loaderRef))
            })
        }
        if (loaderItem.popupCloseRequested) {
            loaderItem.popupCloseRequested.connect(function() {
                // The previous widget can report its leave after the next widget enters.
                if (root._activeHoverLoader !== loaderRef)
                    return
                root._activeHoverIntent = null
                root._activeHoverLoader = null
                root.popupCloseRequested()
            })
        }
        if (loaderItem.popupAnchorUpdate) {
            loaderItem.popupAnchorUpdate.connect(function(intent) {
                if (root._activeHoverLoader !== loaderRef)
                    return
                root._activeHoverIntent = intent
                root.popupAnchorUpdate(intent)
            })
        }
    }

    // Find loader for a given intent (used for anchor refresh on layout change).
    function findLoaderForIntent(intent) {
        if (!intent) return null
        var targetId = intent.widgetId || ""
        var targetKey = intent.instanceKey || ""
        var rows = [leftRow, centerRow, rightRow]
        for (var r = 0; r < rows.length; r++) {
            var row = rows[r]
            for (var c = 0; c < row.children.length; c++) {
                var loader = row.children[c]
                if (!loader || !loader.item) continue
                if ((loader.item.widgetId || "") === targetId
                        && (loader.item.instanceKey || "") === targetKey)
                    return loader
            }
        }
        return null
    }

    // Screen-space x the mod hint popup anchors to: the bar's own midpoint, so
    // the menu stays centred under the bar no matter where the widgets sit.
    //
    // Deliberately not the active-window readout's position. The hint is driven
    // by a key, not by a pointer, so it has no widget to belong to, and a
    // widget-relative anchor would slide the menu across the bar whenever the
    // layout moved. The host subtracts half the popup width from this value and
    // clamps the result to the screen, so the bar midpoint centres the panel.
    function hintAnchorX() {
        return root.width / 2
    }

    // Re-publish the widget hover intent that the mod hint displaced. A widget
    // that is still under the pointer emits no new hover event when the hint
    // closes, so without this the widget's popup would stay gone until the
    // pointer left and came back.
    function reemitHoverIntent() {
        if (!root._activeHoverIntent) return false
        root.popupRequested(root._activeHoverIntent)
        return true
    }

    // Recompute anchor when geometry shifts while a widget is hovered.
    function refreshActiveAnchor() {
        if (!root._activeHoverIntent || !root._activeHoverLoader) return
        var loader = root._activeHoverLoader
        if (!loader || !loader.item) {
            loader = root.findLoaderForIntent(root._activeHoverIntent)
            if (!loader || !loader.item) return
            root._activeHoverLoader = loader
        }
        var item = loader.item
        var updated = null
        try {
            if (typeof item.buildHoverIntent === "function") {
                updated = item.buildHoverIntent()
            } else if (typeof item.buildTrayIntent === "function" && item.hoveredTrayDelegate) {
                updated = item.buildTrayIntent(item.hoveredTrayModel, item.hoveredTrayDelegate)
            }
        } catch (e) { updated = null }
        if (updated) {
            root._activeHoverIntent = updated
            root.popupAnchorUpdate(updated)
            return
        }
        // Fallback: patch anchor from loader position.
        try {
            var cx = item.mapToGlobal(item.width / 2, item.height / 2).x
            if (!isFinite(cx)) cx = root._activeHoverIntent.anchorX
            var patched = Object.assign({}, root._activeHoverIntent)
            patched.anchorX = cx
            root._activeHoverIntent = patched
            root.popupAnchorUpdate(patched)
        } catch (e2) {}
    }

    // Shared context payload so widget and empty-area menus stay in sync.
    function contextPayload(anchorX) {
        return {
            moveLeft: function(key, id, section) { Services.BarLayoutService.moveWidget(key, section, 0) },
            moveRight: function(key, id, section) { Services.BarLayoutService.moveWidget(key, section, 999) },
            moveToSection: function(key, id, section) {
                Services.BarLayoutService.moveWidget(key, section === "left" ? "right" : "left", 0)
            },
            openSettings: function(key, id, section) {
                Services.BarLayoutService.openWidgetSettings(key, id, Number(anchorX), root.screenName, section)
            },
            remove: function(key) { Services.BarLayoutService.removeWidget(key) },
            openShellSettings: function() { SettingsOverlayBridge.requestOpen() },
            toggleLayoutMode: function() { Services.BarLayoutService.toggleSettingsMode() },
            addWidget: function(widgetId, section) {
                Services.BarLayoutService.addWidgetToSection(widgetId, section)
            },
            close: function() {},
        }
    }

    // Section under a bar-local X coordinate for empty-area menus.
    function sectionForX(x) {
        var bounds = Services.BarLayoutService.sectionBounds
        for (var index = 0; index < bounds.length; index++) {
            if (x >= bounds[index].left && x <= bounds[index].right)
                return bounds[index].name
        }
        return "center"
    }

    // Build a context intent for the widget under the settings-mode pointer.
    function buildContextIntent(loader) {
        if (!loader || !loader.item)
            return null
        var item = loader.item
        var point = item.mapToGlobal(item.width / 2, item.height / 2)
        var widgetId = String(item.widgetId || "")
        var iconName = widgetId === "network"
                ? WidgetIcons.networkSource(Services.NetworkService.ethernetConnected)
                : WidgetIcons.sourceFor(widgetId)
        var iconSource = root.glyphUrl(iconName)
        return {
            kind: "context",
            widgetId: widgetId,
            instanceKey: String(item.instanceKey || ""),
            title: root.widgetTitle(widgetId),
            iconSource: iconSource,
            tintIcon: iconSource !== "",
            summary: String(item.section || "center"),
            anchorX: Number(point.x),
            section: String(item.section || "center"),
            hasSettings: Services.BarLayoutService.widgetSupportsSettings(widgetId),
            layoutMode: Services.BarLayoutService.settingsMode === true,
            availableWidgets: Services.BarLayoutService.availableWidgets,
            payload: root.contextPayload(Number(point.x)),
        }
    }

    // Turn a symbolic glyph name from WidgetIcons.js into a real URL. The table
    // is a library file, so it names the icon set rather than resolving a path
    // that would only be correct from one importer.
    function glyphUrl(iconName) {
        var name = String(iconName || "")
        if (name === "")
            return ""
        if (name.indexOf("bar:") === 0)
            return Qt.resolvedUrl("icons/" + name.slice(4))
        if (name.indexOf("lazer:") === 0)
            return Qt.resolvedUrl("../lazerbar/icons/" + name.slice(6))
        return ""
    }

    // Localised display name for a widget id. One table, so a widget's title in
    // the hover popup, the right-click menu and the settings catalog cannot
    // drift into three different names for the same thing.
    function widgetTitle(widgetId) {
        var key = "widget." + String(widgetId || "")
        if (String(widgetId) === "active-window")
            key = "widget.activeWindow"
        else if (String(widgetId) === "system-monitor")
            key = "widget.systemMonitor"
        var id = String(widgetId || "")
        if (id === "")
            return Services.Tr.q("widget.widget")
        return Services.Tr.q(key)
    }

    // Bar-level intent for empty gaps so right-click always opens the menu.
    function buildBarIntent(x) {
        var sectionName = root.sectionForX(x)
        var anchorPoint = root.mapToGlobal(x, root.height / 2)
        return {
            kind: "context",
            widgetId: "",
            instanceKey: "",
            title: Services.Tr.q("widget.bar"),
            iconSource: "",
            summary: sectionName,
            anchorX: Number(anchorPoint.x),
            section: sectionName,
            hasSettings: false,
            layoutMode: Services.BarLayoutService.settingsMode === true,
            availableWidgets: Services.BarLayoutService.availableWidgets,
            payload: root.contextPayload(Number(anchorPoint.x)),
        }
    }

    function contextIntentAt(x, y) {
        var hit = root.widgetAt(x, y)
        if (!hit)
            return root.buildBarIntent(x)
        var rows = [leftRow, centerRow, rightRow]
        for (var rowIndex = 0; rowIndex < rows.length; rowIndex++) {
            var row = rows[rowIndex]
            for (var childIndex = 0; childIndex < row.children.length; childIndex++) {
                var loader = row.children[childIndex]
                if (loader && loader.item && loader.item.instanceKey === hit.instanceKey)
                    return root.buildContextIntent(loader)
            }
        }
        return root.buildBarIntent(x)
    }

    // Filter a section's entries down to implemented widgets; the shipped
    // set lives in the shared ShippedWidgets source so it cannot drift
    // between production and tests. Each surviving entry is cloned and
    // annotated with its startup batch without changing the order.
    function loadableWidgets(sectionName) {
        var entries = root._effectiveLayoutService.sectionWidgets(sectionName)
        var filtered = ShippedWidgets.loadable(entries)
        var annotated = []
        for (var index = 0; index < filtered.length; index++) {
            var clone = Object.assign({}, filtered[index])
            clone.startupBatch = ShippedWidgets.startupBatch(filtered[index].id)
            annotated.push(clone)
        }
        return annotated
    }

    // Registry source paths are already relative to this file's directory.
    function widgetSourceUrl(source) {
        return Qt.resolvedUrl(String(source || ""))
    }

    // The three widths the bar negotiates with, in the order it must yield:
    //
    //  1. A side section over `softSideBudget` elides icons or cells first.
    //  2. Still over it, the side keeps its widgets and the centre gives way:
    //     first inside its widgets, then in whole slots down to `centerMin`.
    //  3. Only over `hardSideBudget`, when even the centre's floored content
    //     would not fit, does the side withdraw widgets of its own.
    //
    // `centerNatural` and `centerFloor` are measured from the widgets' own
    // reports, which never depend on the budget they are handed, so the two
    // decisions cannot feed each other. Editing the layout lifts every budget,
    // since a widget that is not painted cannot be dragged.
    readonly property bool layoutEditing: Services.BarLayoutService.settingsMode
    readonly property real leftNatural: BarLayoutSections.measuredWidth(leftRow.entries)
    readonly property real rightNatural: BarLayoutSections.measuredWidth(rightRow.entries)
    readonly property real centerNatural: BarLayoutSections.measuredWidth(centerRow.entries)
    readonly property real centerFloor: BarLayoutSections.floorWidth(centerRow.entries)
    readonly property real centerMin: centerRow.markWidth
    readonly property real totalSideSpaceSoft: Math.max(0,
            width - leftSidePadding - sidePadding - 2 * sectionGap - centerNatural)
    readonly property real totalSideSpaceHard: Math.max(0,
            width - leftSidePadding - sidePadding - 2 * sectionGap - Math.min(centerFloor, centerNatural))
    readonly property real halfSoftSideBudget: totalSideSpaceSoft / 2
    readonly property real halfHardSideBudget: totalSideSpaceHard / 2
    readonly property real softLeftBudget: layoutEditing ? Infinity
            : Math.max(halfSoftSideBudget, totalSideSpaceSoft - rightNatural)
    readonly property real softRightBudget: layoutEditing ? Infinity
            : Math.max(halfSoftSideBudget, totalSideSpaceSoft - leftNatural)
    readonly property real hardLeftBudget: layoutEditing ? Infinity
            : Math.max(halfHardSideBudget, totalSideSpaceHard - rightNatural)
    readonly property real hardRightBudget: layoutEditing ? Infinity
            : Math.max(halfHardSideBudget, totalSideSpaceHard - leftNatural)
    readonly property real centerLeftEdge: leftSidePadding + leftRow.rowWidth + sectionGap
    readonly property real centerRightEdge: width - sidePadding - rightRow.rowWidth - sectionGap
    // The centre's share of the bar spans the real gap between the two sides
    // instead of a 2x symmetric penalty, so free space on one side stays usable
    // while the centre shifts away from the busier edge only on collision.
    readonly property real centerBudget: layoutEditing ? Infinity
            : Math.max(centerMin, centerRightEdge - centerLeftEdge)
    property bool _centerPositioned: false

    // Read the natural width independently of each widget's fitted width.
    function sectionEntries(row) {
        var entries = []
        for (var child of row.children) {
            if (child.item === undefined)
                continue
            var item = child.item
            var id = child.modelData.id
            var elides = item && item.barElides === true
            var tray = item && id === "tray" && row.section !== "center"
            entries[child.index] = {
                width: elides ? item.barNaturalWidth : (item ? Number(item.implicitWidth) || 0 : 0),
                floor: elides ? item.barFloorWidth : Infinity,
                divider: id === "divider",
                tray: !!tray,
                userExpanded: tray && item.userExpanded,
                // Forced expansion can still be clipped down to the chevron.
                clipFloor: tray ? item.compactWidth : undefined,
            }
        }
        // Repeaters can expose later indices while earlier loaders are being rebuilt.
        for (var index = 0; index < entries.length; index++) {
            if (!entries[index])
                entries[index] = { width: 0 }
        }
        return entries
    }

    // Pixel bounds of one section as a {left, width} pair; zero width while
    // geometry has not been published yet.
    function sectionBound(sectionName) {
        var bounds = Services.BarLayoutService.sectionBounds
        for (var index = 0; index < bounds.length; index++) {
            if (bounds[index].name === sectionName)
                return { left: bounds[index].left, width: bounds[index].right - bounds[index].left }
        }
        return { left: 0, width: 0 }
    }

    // X of the drop caret: midway between the neighbors framing the ghost
    // insertion slot, or the section middle when it holds no widgets.
    function dropCaretX() {
        var service = Services.BarLayoutService
        if (!service.isDragging || !service.ghostSection)
            return -10
        var bound = root.sectionBound(service.ghostSection)
        var centers = service.widgetCentersBySection[service.ghostSection] || []
        if (!centers.length)
            return bound.left + bound.width / 2 - dropCaret.width / 2
        var index = service.ghostIndex
        if (index <= 0)
            return centers[0].centerX - BarLayoutSections.widgetSpacing / 2 - dropCaret.width / 2
        if (index >= centers.length)
            return centers[centers.length - 1].centerX + BarLayoutSections.widgetSpacing / 2
                    - dropCaret.width / 2
        return (centers[index - 1].centerX + centers[index].centerX) / 2 - dropCaret.width / 2
    }

    // Hit-test the section rows for the loader under a bar-local point.
    function widgetAt(x, y) {
        var rows = [
            { row: leftRow },
            { row: centerRow },
            { row: rightRow },
        ]

        for (var index = 0; index < rows.length; index++) {
            var row = rows[index].row
            for (var childIndex = 0; childIndex < row.children.length; childIndex++) {
                var loader = row.children[childIndex]
                // A widget the budget has withdrawn is not on screen, so it
                // cannot be under the pointer either.
                if (!loader || !loader.item || !loader.visible)
                    continue
                var pos = loader.mapToItem(root, 0, 0)
                if (x >= pos.x && x <= pos.x + loader.width
                        && y >= pos.y && y <= pos.y + loader.height) {
                    return {
                        instanceKey: loader.item.instanceKey || "",
                        widgetId: loader.item.widgetId || "",
                        centerX: pos.x + loader.width / 2,
                    }
                }
            }
        }

        return null
    }

    // Publish section bounds and widget centers for the layout service.
    function publishGeometry() {
        var bounds = []
        var centersBySection = {}
        var sections = [
            { name: "left", row: leftRow },
            { name: "center", row: centerRow },
            { name: "right", row: rightRow },
        ]

        for (var index = 0; index < sections.length; index++) {
            var entry = sections[index]
            var row = entry.row
            bounds.push({ name: entry.name, left: row.x, right: row.x + row.width })

            var centers = []
            for (var childIndex = 0; childIndex < row.children.length; childIndex++) {
                var loader = row.children[childIndex]
                // A withdrawn widget keeps the x it had when it left, which
                // would place a drop target where nothing is drawn.
                if (!loader || !loader.item || !loader.visible)
                    continue
                centers.push({
                    instanceKey: loader.item.instanceKey || "",
                    centerX: row.x + loader.x + loader.width / 2,
                })
            }
            centersBySection[entry.name] = centers
        }

        Services.BarLayoutService.sectionBounds = bounds
        Services.BarLayoutService.widgetCentersBySection = centersBySection
    }

    function schedulePublish() {
        Qt.callLater(publishGeometry)
    }

    Component.onCompleted: {
        // One full tick so lazily registered service singletons exist
        // before any widget binding evaluates.
        Qt.callLater(function () {
            widgetsReady = true
            if (root._stagingActive) {
                if (!root.startupReady)
                    startupBatchTimer.restart()
            } else {
                root.startupReady = true
            }
            schedulePublish()
        })
    }

    Connections {
        target: Services.BarLayoutService
        function onLayoutModelChanged() {
            root.schedulePublish()
            Qt.callLater(root.refreshActiveAnchor)
            Qt.callLater(root.anchorInvalidated)
        }
    }

    onWidthChanged: {
        if (!root._centerPositioned && width > 0)
            Qt.callLater(function() { if (root.width > 0) root._centerPositioned = true })
        Qt.callLater(root.refreshActiveAnchor)
        Qt.callLater(root.anchorInvalidated)
    }

    component SectionRow: Row {
        id: sectionRow

        property string section

        readonly property var entries: root.sectionEntries(sectionRow)
        readonly property real markWidth: overflowMark.implicitWidth
        readonly property real sideSoftBudget: section === "right" ? root.softRightBudget : root.softLeftBudget
        readonly property real sideHardBudget: section === "right" ? root.hardRightBudget : root.hardLeftBudget
        readonly property bool fitsNaturally: !root.layoutEditing
            && BarLayoutSections.measuredWidth(entries) <= (section === "center"
                ? root.centerBudget : sideSoftBudget)
        readonly property var fit: section === "center"
            ? BarLayoutSections.fitCenter(entries, root.centerBudget, markWidth)
            : BarLayoutSections.fitSide(entries, sideSoftBudget, sideHardBudget, section === "right")
        readonly property var fitMap: fit.visible
        // The width the fit accounted for, not the one being painted: an icon
        // closing its slot briefly makes the row wider than its allocation, and
        // the centre must wait for it (see root.centerBudget).
        readonly property real fittedWidth: fit.width
        readonly property real rowWidth: Math.max(fittedWidth, width)

        spacing: BarLayoutSections.widgetSpacing
        anchors.verticalCenter: parent.verticalCenter
        // The row is the BAR's height, not the widgets': every handler here
        // carries a 3px hover margin to reach the gutter strips above and below
        // a widget (the bar is `barLiveHeight`, a widget `barWidgetHeight`), and
        // Qt Quick clips pointer hit-testing to a clipping ancestor as well as
        // its pixels. At a 42px row the clip silently ate that margin - verified
        // with a pointer test under Xvfb: same handler, same margin, hover lost
        // 2px above the widget with a 42px clipping row, kept with a 48px one.
        height: LazerTheme.barLiveHeight
        // Clip the row so a shrinking widget's falling ghosts do not spill
        // into inter-section gaps; the row's own background (if any) and
        // neighboring rows at higher declaration order will then cover.
        clip: true
        onWidthChanged: {
            root.schedulePublish()
            root.scheduleWedges()
        }
        // A row that re-anchors (the centre re-centres as it withdraws
        // widgets) has published bounds that no longer name where it is.
        onXChanged: {
            root.schedulePublish()
            root.scheduleWedges()
            if (sectionRow.section === "center")
                Qt.callLater(root.refreshActiveAnchor)
        }

        Repeater {
            model: root.loadableWidgets(sectionRow.section)

            // Instantiate each registry entry and hand it its identity props.
            delegate: Loader {
                id: widgetLoader

                required property var modelData
                required property int index

                active: root.widgetsReady
                        && (!root._stagingActive
                            || Number(modelData.startupBatch || 0) < root.startupBatchLimit)
                source: modelData && modelData.source
                        ? root.widgetSourceUrl(modelData.source) : ""

                onLoaded: {
                    if (!item)
                        return
                    item.widgetId = modelData.id
                    item.instanceKey = modelData.instanceKey || ""
                    item.section = sectionRow.section
                    item.screenName = root.screenName
                    if (item.barElides === true)
                        item.barElideBudget = Qt.binding(() => sectionRow.fit.budgets[index] ?? Infinity)
                    if (item.layoutFitsNaturally !== undefined) {
                        item.layoutFitsNaturally = Qt.binding(() => sectionRow.fitsNaturally)
                        if (sectionRow.section !== "center") {
                            item.layoutWidthLimit = Qt.binding(() => sectionRow.fit.widthLimits[index] ?? Infinity)
                            item.clipForcedExpansion = Qt.binding(() => sectionRow.fit.clipForcedExpansion)
                        }
                    }
                    // Only the widgets that host a pulse need these, and only
                    // BarPill descendants declare them.
                    if (item.glowScreenX !== undefined) {
                        item.glowScreenX = root.screenX
                        item.glowScreenY = root.screenY
                    }
                    root.attachPopupForwarding(item, widgetLoader)
                    root.scheduleWedges()
                }

                onXChanged: root.scheduleWedges()
                onWidthChanged: root.scheduleWedges()

                // A widget that does not fit gives its slot back whole: half an
                // icon at a section's inner edge reads as a rendering bug, and
                // a clipped widget would still occupy the space it was denied.
                // Whole entries leave, inner-most first.
                readonly property bool fits: sectionRow.fitMap[index] !== false
                visible: fits

                // Nothing hidden can be hovered, so a popup anchored to this
                // widget has to be retired rather than left floating over a
                // slot that is no longer drawn.
                onVisibleChanged: {
                    root.schedulePublish()
                    root.scheduleWedges()
                    if (widgetLoader.visible || root._activeHoverLoader !== widgetLoader)
                        return
                    root._activeHoverIntent = null
                    root._activeHoverLoader = null
                    root.popupCloseRequested()
                }

                // Centred in the taller row: the row spans the bar, the widget
                // keeps its own height and therefore a gutter strip above and
                // below that the hover margin can reach.
                anchors.verticalCenter: parent.verticalCenter
                // The dragged widget recedes so the caret carries the intent.
                opacity: Services.BarLayoutService.draggedInstanceKey === modelData.instanceKey
                         ? 0.3 : 1
                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
            }
        }

        // Marks where the centre withdrew widgets. Without it the centre would
        // simply look emptier, which reads as "nothing to show" rather than
        // "there was no room".
        BarOverflowMark {
            id: overflowMark
            anchors.verticalCenter: parent.verticalCenter
            shown: sectionRow.fit.overflow === true
        }
    }

    // Coalesce stepped-wedge geometry updates after section reflows.
    property int _wedgeRevision: 0
    property bool _wedgeQueued: false
    function scheduleWedges() {
        if (root._wedgeQueued)
            return
        root._wedgeQueued = true
        Qt.callLater(function() {
            root._wedgeQueued = false
            root._wedgeRevision++
        })
    }

    // Collect visible widget loaders in visual order for one section row.
    function visibleSectionLoaders(sectionRow) {
        const list = []
        if (!sectionRow)
            return list
        const children = sectionRow.children
        for (let i = 0; i < children.length; i++) {
            const child = children[i]
            if (!child || !child.visible || !child.modelData || child.width <= 0.5)
                continue
            list.push(child)
        }
        return list
    }

    // Left stepped cascade boundaries: active-window anchors tier 3 (deepest),
    // remaining left widgets (e.g. media) step to tier 2.
    readonly property var leftWedgeGeometry: {
        root._wedgeRevision
        const visible = root.visibleSectionLoaders(leftRow)
        if (!visible.length || leftRow.width <= 1)
            return { hasLeft: false, tier3End: 0, tier2End: 0 }
        const last = visible[visible.length - 1]
        const totalEnd = leftRow.x + last.x + last.width + 14
        let splitX = totalEnd
        for (let i = 0; i < visible.length; i++) {
            const id = String(visible[i].modelData.id || "")
            if (id === "active-window") {
                if (i + 1 < visible.length) {
                    const next = visible[i + 1]
                    if (String(next.modelData.id || "") === "divider")
                        splitX = leftRow.x + next.x + next.width / 2
                    else
                        splitX = leftRow.x + (visible[i].x + visible[i].width + next.x) / 2
                }
                break
            }
        }
        return {
            hasLeft: true,
            tier3End: Math.max(0, Math.min(totalEnd, splitX)),
            tier2End: Math.max(0, totalEnd)
        }
    }

    // Right stepped cascade boundaries: controls sit on tier 1 (lightest),
    // battery/network telemetry step to tier 2, clock anchors tier 3 (deepest).
    readonly property var rightWedgeGeometry: {
        root._wedgeRevision
        const visible = root.visibleSectionLoaders(rightRow)
        if (!visible.length || rightRow.width <= 1)
            return { hasRight: false, startX: root.width, telemetryX: root.width, clockX: root.width }
        const first = visible[0]
        const startX = Math.max(0, rightRow.x + first.x - 14)
        let telemetryX = -1
        let clockX = -1
        for (let i = 0; i < visible.length; i++) {
            const id = String(visible[i].modelData.id || "")
            if (telemetryX < 0 && (id === "battery" || id === "network")) {
                if (i > 0 && String(visible[i - 1].modelData.id || "") === "divider")
                    telemetryX = rightRow.x + visible[i - 1].x + visible[i - 1].width / 2
                else
                    telemetryX = rightRow.x + visible[i].x - 3
            }
            if (clockX < 0 && id === "clock") {
                if (i > 0 && String(visible[i - 1].modelData.id || "") === "divider")
                    clockX = rightRow.x + visible[i - 1].x + visible[i - 1].width / 2
                else
                    clockX = rightRow.x + visible[i].x - 3
            }
        }
        if (clockX < 0)
            clockX = root.width
        if (telemetryX < 0)
            telemetryX = clockX
        const clampedClock = Math.max(startX, Math.min(root.width, clockX))
        const clampedTelem = Math.max(startX, Math.min(clampedClock, telemetryX))
        return {
            hasRight: true,
            startX: startX,
            telemetryX: clampedTelem,
            clockX: clampedClock
        }
    }

    // Continuous stepped osu!lazer diagonal wedges behind left and right rows.
    Item {
        id: wedgeBackdrop

        anchors.fill: parent
        z: -1
        clip: true
        enabled: false

        readonly property real overhang: Math.ceil(Math.abs(LazerTheme.barSlantShear) * height) + 4
        // Place outright on first valid layout; smooth subsequent boundary shifts.
        property bool leftPlaced: false
        property bool rightPlaced: false
        readonly property bool leftReady: root.leftWedgeGeometry.hasLeft
        readonly property bool rightReady: root.rightWedgeGeometry.hasRight
        onLeftReadyChanged: if (leftReady && !leftPlaced) Qt.callLater(() => { wedgeBackdrop.leftPlaced = true })
        onRightReadyChanged: if (rightReady && !rightPlaced) Qt.callLater(() => { wedgeBackdrop.rightPlaced = true })

        // Shared animated boundary scalars guarantee adjacent wedges stay locked
        // to the exact same diagonal line on every frame (zero 1px seam).
        property real animLeftTier3End: root.leftWedgeGeometry.tier3End
        property real animLeftTier2End: root.leftWedgeGeometry.tier2End
        property real animRightStartX: root.rightWedgeGeometry.startX
        property real animRightTelemX: root.rightWedgeGeometry.telemetryX
        property real animRightClockX: root.rightWedgeGeometry.clockX

        Behavior on animLeftTier3End {
            enabled: wedgeBackdrop.leftPlaced && !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }
        Behavior on animLeftTier2End {
            enabled: wedgeBackdrop.leftPlaced && !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }
        Behavior on animRightStartX {
            enabled: wedgeBackdrop.rightPlaced && !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }
        Behavior on animRightTelemX {
            enabled: wedgeBackdrop.rightPlaced && !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }
        Behavior on animRightClockX {
            enabled: wedgeBackdrop.rightPlaced && !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
        }

        // Left Tier 3 (deepest anchor: flush screen left edge -> active-window split).
        Rectangle {
            id: leftTier3
            x: -wedgeBackdrop.overhang
            y: 0
            width: root.leftWedgeGeometry.hasLeft
                ? Math.max(0, wedgeBackdrop.animLeftTier3End + wedgeBackdrop.overhang) : 0
            height: parent.height
            visible: width > 0.5
            antialiasing: true
            color: LazerTheme.barWedgeTier3
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * leftTier3.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Left Tier 2 (mid step: active-window split -> end of left section).
        Rectangle {
            id: leftTier2
            x: wedgeBackdrop.animLeftTier3End
            y: 0
            width: root.leftWedgeGeometry.hasLeft
                ? Math.max(0, wedgeBackdrop.animLeftTier2End - wedgeBackdrop.animLeftTier3End) : 0
            height: parent.height
            visible: width > 0.5
            antialiasing: true
            color: LazerTheme.barWedgeTier2
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * leftTier2.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Left-edge slanted coral anchor slash.
        Rectangle {
            id: leftEdgeSlash
            x: 7
            anchors.verticalCenter: parent.verticalCenter
            width: 3.5
            height: Math.max(18, LazerTheme.barWidgetHeight - 8)
            radius: 1.75
            visible: root.leftWedgeGeometry.hasLeft
            antialiasing: true
            color: LazerTheme.accentColor
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * leftEdgeSlash.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Right Tier 1 (lightest step: leading edge -> telemetry split).
        Rectangle {
            id: rightTier1
            x: wedgeBackdrop.animRightStartX
            y: 0
            width: root.rightWedgeGeometry.hasRight
                ? Math.max(0, wedgeBackdrop.animRightTelemX - wedgeBackdrop.animRightStartX) : 0
            height: parent.height
            visible: width > 0.5
            antialiasing: true
            color: LazerTheme.barWedgeTier1
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * rightTier1.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Right Tier 2 (mid step: telemetry split -> clock split).
        Rectangle {
            id: rightTier2
            x: wedgeBackdrop.animRightTelemX
            y: 0
            width: root.rightWedgeGeometry.hasRight
                ? Math.max(0, wedgeBackdrop.animRightClockX - wedgeBackdrop.animRightTelemX) : 0
            height: parent.height
            visible: width > 0.5
            antialiasing: true
            color: LazerTheme.barWedgeTier2
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * rightTier2.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Right Tier 3 (deepest anchor: clock split -> flush screen right edge).
        Rectangle {
            id: rightTier3
            x: wedgeBackdrop.animRightClockX
            y: 0
            width: root.rightWedgeGeometry.hasRight
                ? Math.max(0, root.width - wedgeBackdrop.animRightClockX + wedgeBackdrop.overhang) : 0
            height: parent.height
            visible: width > 0.5
            antialiasing: true
            color: LazerTheme.barWedgeTier3
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * rightTier3.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Right-edge slanted coral anchor slash.
        Rectangle {
            id: rightEdgeSlash
            x: root.width - 10.5
            anchors.verticalCenter: parent.verticalCenter
            width: 3.5
            height: Math.max(18, LazerTheme.barWidgetHeight - 8)
            radius: 1.75
            visible: root.rightWedgeGeometry.hasRight
            antialiasing: true
            color: LazerTheme.accentColor
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * rightEdgeSlash.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }
    }

    // Left section hugs the leading edge of the bar.
    SectionRow {
        id: leftRow
        section: "left"
        anchors.left: parent.left
        anchors.leftMargin: root.leftSidePadding
    }

    // Center section stays centered without lag when its own width animates,
    // and smoothly eases only the collision offset when a side section pushes in.
    SectionRow {
        id: centerRow
        section: "center"
        readonly property real idealX: (root.width - width) / 2
        readonly property real targetCollisionShiftX: {
            if (root.layoutEditing)
                return 0
            var minX = root.centerLeftEdge
            var maxX = root.centerRightEdge - width
            if (minX > maxX)
                return (minX + maxX) / 2 - idealX
            var clamped = Math.max(minX, Math.min(idealX, maxX))
            return clamped - idealX
        }
        property real collisionShiftX: targetCollisionShiftX

        Behavior on collisionShiftX {
            enabled: !MotionTokens.reducedMotion && !root.layoutEditing && root._centerPositioned
            NumberAnimation {
                duration: MotionTokens.medium
                easing.type: Easing.OutQuint
            }
        }

        x: idealX + collisionShiftX
    }

    // Right section trails the trailing edge of the bar.
    SectionRow {
        id: rightRow
        section: "right"
        anchors.right: parent.right
        anchors.rightMargin: root.sidePadding
    }

    // Dockzone outlines: reveal each section frame while arranging widgets.
    Repeater {
        model: ["left", "center", "right"]

        delegate: Rectangle {
            required property string modelData

            readonly property var bound: root.sectionBound(modelData)

            x: bound.left - 6
            y: 4
            width: bound.width + 12
            height: parent.height - 8
            radius: 0
            color: "transparent"
            border.width: 1
            border.color: LazerTheme.divider
            visible: opacity > 0 && width > 12
            opacity: Services.BarLayoutService.settingsMode ? 1 : 0

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }
    }

    // Drop caret: sharp accent strip marking the slot a dragged widget
    // will occupy; follows the ghost section/index from the layout service.
    Rectangle {
        id: dropCaret

        visible: Services.BarLayoutService.isDragging
        x: root.dropCaretX()
        y: 6
        width: 3
        height: parent.height - 12
        radius: 1.5
        antialiasing: true
        color: LazerTheme.osuGreen
    }

    // Layout-mode drag surface: grabs left-button presses over any widget
    // and feeds the pointer's bar-local X to the layout drag state machine.
    // Right-click always opens the context menu (even on empty gaps) so
    // layout mode can be exited from anywhere on the bar.
    MouseArea {
        anchors.fill: parent
        z: 50
        enabled: Services.BarLayoutService.settingsMode
        visible: Services.BarLayoutService.settingsMode
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Services.BarLayoutService.settingsMode ? Qt.DragMoveCursor : Qt.ArrowCursor

        onPressed: mouse => {
            if (mouse.button === Qt.RightButton) {
                root.contextPopupRequested(root.contextIntentAt(mouse.x, mouse.y))
                return
            }
            var hit = root.widgetAt(mouse.x, mouse.y)
            if (!hit)
                return
            Services.BarLayoutService.beginDrag(hit.instanceKey, hit.widgetId, mouse.x)
        }
        onPositionChanged: mouse => Services.BarLayoutService.updateDrag(mouse.x)
        onReleased: Services.BarLayoutService.endDrag()
        onCanceled: Services.BarLayoutService.cancelDrag()
    }

    // Handle context menus outside layout-editing mode without consuming left clicks.
    MouseArea {
        anchors.fill: parent
        z: 49
        enabled: !Services.BarLayoutService.settingsMode
        visible: enabled
        acceptedButtons: Qt.RightButton
        onPressed: mouse => root.contextPopupRequested(root.contextIntentAt(mouse.x, mouse.y))
    }


}
