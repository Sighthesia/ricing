import QtQuick
import "NotificationCenterLogic.js" as Logic

// Dynamic vertical layout host for SidebarCollapsibleSection children.
// Lays out sections according to `sectionOrder` without destroying delegates,
// supports live vertical drag-to-reorder with animated sibling reflow, and
// exposes yForSection() / expandSection() for rail sub-menu navigation.
Item {
    id: root

    property var sectionOrder: []
    property real spacing: 10
    property string _draggingKey: ""
    property bool _reordering: false
    property bool _initialized: false
    property var _sectionMap: ({})
    property var _wiredKeys: ({})
    // Derived activation set: every visible, expanded section intersecting the
    // Flickable viewport is active. Membership is purely derived from the
    // viewport and expanded state.
    property var activeSectionKeys: []
    // Expanded state independent of the viewport: drives the rail's left
    // sub mark length (long = expanded anywhere, short = collapsed).
    property var expandedSectionKeys: []
    property var _flickable: null
    // Last rail-clicked section that was jumped to. The panel contrasts it
    // with expanded state to decide jump vs collapse on the next click.
    // It does not affect the derived active set.
    property string jumpedKey: ""
    property bool _jumpedSeen: false

    signal activeSectionsChanged(var keys)
    signal expandedSectionsChanged(var keys)

    // Page highlight is the shared click-flash wash after a rail click
    // jump, fully decoupled from derived activation.
    Timer {
        id: _jumpedTimer
        interval: 1200
        repeat: false
        onTriggered: {
            // Grace period for the jump flight only: a landed jumped
            // section keeps its mark until it collapses or leaves view.
            if (!root._jumpedSeen) {
                root.jumpedKey = ""
                root._jumpedSeen = false
            }
        }
    }

    Timer {
        id: reorderAnimTimer
        interval: MotionTokens.medium + 30
        repeat: false
        onTriggered: {
            root._reordering = false
            root._syncAnimateFlags(false)
        }
    }

    function _syncAnimateFlags(enabled) {
        for (var k in root._sectionMap) {
            var item = root._sectionMap[k]
            if (item && item.animatePosition !== undefined)
                item.animatePosition = enabled
        }
    }

    signal orderChanged(var nextOrder)

    implicitHeight: 0
    height: implicitHeight

    function _rebuildMap() {
        var map = {}
        var kids = root.children
        for (var i = 0; i < kids.length; i++) {
            var c = kids[i]
            if (c && c.sectionKey !== undefined && String(c.sectionKey) !== "") {
                var key = String(c.sectionKey)
                map[key] = c
                if (!root._wiredKeys[key]) {
                    root._wiredKeys[key] = true
                    c.heightChanged.connect(root.relayout)
                    c.visibleChanged.connect(root.relayout)
                    c.expandedChanged.connect(root._recomputeActive)
                    c.dragStarted.connect(root._onSectionDragStarted)
                    c.dragMoved.connect(root._onSectionDragMoved)
                    c.dragEnded.connect(root._onSectionDragEnded)
                }
            }
        }
        root._sectionMap = map
    }

    function _effectiveOrder() {
        var order = Array.isArray(root.sectionOrder) ? root.sectionOrder.slice(0) : []
        var kids = root.children
        for (var i = 0; i < kids.length; i++) {
            var c = kids[i]
            if (c && c.sectionKey !== undefined && String(c.sectionKey) !== "") {
                var key = String(c.sectionKey)
                if (order.indexOf(key) === -1)
                    order.push(key)
            }
        }
        return order
    }

    function relayout() {
        var order = root._effectiveOrder()
        var cursorY = 0
        var visibleCount = 0
        for (var i = 0; i < order.length; i++) {
            var key = order[i]
            var item = root._sectionMap[key]
            if (!item || !item.visible)
                continue
            if (visibleCount > 0)
                cursorY += root.spacing
            if (key !== root._draggingKey) {
                if (item.animatePosition !== undefined)
                    item.animatePosition = root._reordering
                item.y = cursorY
            }
            cursorY += Math.max(0, Number(item.height) || 0)
            visibleCount++
        }
        root.implicitHeight = cursorY
        root._recomputeActive()
    }

    // Locate the Flickable ancestor once mounted; its scroll position and
    // height are the viewport this host derives activation from.
    function _detectFlickable() {
        var node = root.parent
        while (node) {
            if (node.contentItem !== undefined && node.contentY !== undefined) {
                root._flickable = node
                node.contentYChanged.connect(root._recomputeActive)
                node.heightChanged.connect(root._recomputeActive)
                return
            }
            node = node.parent
        }
    }

    function isSectionExpanded(key) {
        var item = root._sectionMap[String(key || "")]
        return !!(item && item.expanded)
    }

    function markJumped(key) {
        root.jumpedKey = String(key || "")
        root._jumpedSeen = false
        _jumpedTimer.restart()
        root._recomputeActive()
    }

    // Flash one section block after a rail click jump (shared ClickFlash).
    function flashSection(key) {
        var item = root._sectionMap[String(key || "")]
        if (item && item.flashSection !== undefined)
            item.flashSection()
    }

    // Derived activation set: all visible, expanded sections intersecting the
    // Flickable viewport, in layout order. Recomputed on scroll, resize,
    // expand/collapse and layout changes; the panel never forces the set.
    function _recomputeActive() {
        if (!root._flickable || !root._flickable.contentItem)
            return
        var top = root._flickable.contentY
            - root.mapToItem(root._flickable.contentItem, 0, 0).y
        var bottom = top + root._flickable.height
        // Maintain the jumped-to mark: land it once the section is in
        // view, drop it on collapse, or once it has left the viewport
        // after landing. In flight (unseen, timer running) it persists.
        if (root.jumpedKey !== "") {
            var jItem = root._sectionMap[root.jumpedKey]
            var jInView = !!(jItem && jItem.visible && jItem.expanded
                && jItem.y + jItem.height > top && jItem.y < bottom)
            if (jInView) {
                root._jumpedSeen = true
            } else if (!jItem || !jItem.visible || !jItem.expanded || root._jumpedSeen) {
                root.jumpedKey = ""
                root._jumpedSeen = false
                _jumpedTimer.stop()
            }
        }
        var keys = []
        var expandedKeys = []
        var order = root._effectiveOrder()
        for (var i = 0; i < order.length; i++) {
            var k = order[i]
            var item = root._sectionMap[k]
            if (!item || !item.visible || !item.expanded)
                continue
            expandedKeys.push(k)
            if (item.y + item.height > top && item.y < bottom)
                keys.push(k)
        }
        var prev = Array.isArray(root.activeSectionKeys)
            ? root.activeSectionKeys : []
        if (keys.join(",") !== prev.join(",")) {
            root.activeSectionKeys = keys.slice(0)
            root.activeSectionsChanged(keys)
        }
        var prevExpanded = Array.isArray(root.expandedSectionKeys)
            ? root.expandedSectionKeys : []
        if (expandedKeys.join(",") !== prevExpanded.join(",")) {
            root.expandedSectionKeys = expandedKeys.slice(0)
            root.expandedSectionsChanged(expandedKeys)
        }
    }

    function _onSectionDragStarted(key) {
        reorderAnimTimer.stop()
        root._reordering = true
        root._syncAnimateFlags(true)
        root._draggingKey = String(key || "")
    }

    function _onSectionDragMoved(key, headerCenterY) {
        var order = root._effectiveOrder()
        var currentIdx = order.indexOf(key)
        if (currentIdx === -1)
            return
        // Compute target slot by comparing dragged header midpoint against each slot's midpoint.
        var cursorY = 0
        var targetIdx = currentIdx
        var visibleOrder = []
        for (var i = 0; i < order.length; i++) {
            var item = root._sectionMap[order[i]]
            if (item && item.visible)
                visibleOrder.push(order[i])
        }
        var visTarget = visibleOrder.indexOf(key)
        for (var v = 0; v < visibleOrder.length; v++) {
            var k = visibleOrder[v]
            var sec = root._sectionMap[k]
            var h = Math.max(32, Number(sec.height) || 32)
            var mid = cursorY + h / 2
            if (v < visTarget && headerCenterY < mid) {
                visTarget = v
                break
            }
            if (v > visTarget && headerCenterY > mid) {
                visTarget = v
                break
            }
            cursorY += h + root.spacing
        }
        if (visTarget >= 0 && visTarget < visibleOrder.length) {
            targetIdx = order.indexOf(visibleOrder[visTarget])
        }
        if (targetIdx !== currentIdx && targetIdx >= 0) {
            var next = Logic.moveKeyToIndex(order, key, targetIdx)
            root.orderChanged(next)
            root.relayout()
        }
    }

    function _onSectionDragEnded(key) {
        root._draggingKey = ""
        root._reordering = true
        root._syncAnimateFlags(true)
        root.relayout()
        reorderAnimTimer.restart()
    }

    function yForSection(key) {
        var order = root._effectiveOrder()
        var cursorY = 0
        var visibleCount = 0
        for (var i = 0; i < order.length; i++) {
            var k = order[i]
            var item = root._sectionMap[k]
            if (!item || !item.visible)
                continue
            if (visibleCount > 0)
                cursorY += root.spacing
            if (k === key)
                return cursorY
            cursorY += Math.max(0, Number(item.height) || 0)
            visibleCount++
        }
        return 0
    }

    function expandSection(key) {
        var item = root._sectionMap[String(key || "")]
        if (item && item.expanded === false)
            item.expanded = true
    }

    function collapseSection(key) {
        var k = String(key || "")
        if (k !== "" && k === root.jumpedKey) {
            root.jumpedKey = ""
            root._jumpedSeen = false
            _jumpedTimer.stop()
        }
        var item = root._sectionMap[k]
        if (item && item.expanded === true)
            item.expanded = false
    }

    onSectionOrderChanged: {
        if (root._initialized && root._draggingKey === "") {
            root._reordering = true
            root._syncAnimateFlags(true)
            reorderAnimTimer.restart()
        }
        root.relayout()
    }
    onChildrenChanged: {
        root._rebuildMap()
        root.relayout()
    }
    Component.onCompleted: {
        root._detectFlickable()
        root._rebuildMap()
        root.relayout()
        root._initialized = true
    }
}
