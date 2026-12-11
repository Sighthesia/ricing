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
    // Active section is derived from the viewport: the topmost expanded
    // section intersecting the Flickable viewport. Empty when none applies.
    property string activeSectionKey: ""
    property var _flickable: null
    // Clicked section stays active until it leaves the viewport or collapses:
    // a jump target near the page end cannot scroll to the viewport top, so
    // pure topmost-visible derivation would pick the section above it.
    property string _stickyKey: ""
    property bool _stickySeen: false

    signal activeSectionChanged(string key)

    Timer {
        id: _stickyTimer
        interval: 1200
        repeat: false
        onTriggered: {
            // Grace period for the jump flight only: a landed sticky
            // (seen) persists until it leaves the viewport or collapses.
            if (!root._stickySeen) {
                root._stickyKey = ""
                root._recomputeActive()
            }
        }
    }

    // Page highlight is a temporary flash after a rail click jump, fully
    // decoupled from derived activation.
    property string _flashKey: ""

    Timer {
        id: _flashTimer
        interval: 1000
        repeat: false
        onTriggered: {
            var item = root._sectionMap[root._flashKey]
            if (item && item.highlighted !== undefined)
                item.highlighted = false
            root._flashKey = ""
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

    // Report an active key change once. Page highlight is not driven from
    // here: it is a temporary flash owned by flashSection().
    function _applyActive(key) {
        if (key !== root.activeSectionKey) {
            root.activeSectionKey = key
            root.activeSectionChanged(key)
        }
    }

    // Temporarily highlight one section block after a rail click jump.
    function flashSection(key) {
        var k = String(key || "")
        if (root._flashKey !== "" && root._flashKey !== k) {
            var prev = root._sectionMap[root._flashKey]
            if (prev && prev.highlighted !== undefined)
                prev.highlighted = false
        }
        var item = root._sectionMap[k]
        if (item && item.highlighted !== undefined)
            item.highlighted = true
        root._flashKey = k
        _flashTimer.restart()
    }

    // Sticky activation for a clicked sub: its section cannot always reach
    // the viewport top near the page end. Cleared on collapse, on leaving the
    // viewport, or after the timer grace period if the jump never landed.
    function activateSection(key) {
        root._stickyKey = String(key || "")
        root._stickySeen = false
        _stickyTimer.restart()
        root._applyActive(root._stickyKey)
    }

    function _recomputeActive() {
        if (!root._flickable || !root._flickable.contentItem)
            return
        var top = root._flickable.contentY
            - root.mapToItem(root._flickable.contentItem, 0, 0).y
        var bottom = top + root._flickable.height
        var key = ""
        if (root._stickyKey !== "") {
            var stickyItem = root._sectionMap[root._stickyKey]
            if (stickyItem && stickyItem.visible && stickyItem.expanded
                    && stickyItem.y + stickyItem.height > top
                    && stickyItem.y < bottom) {
                root._stickySeen = true
                key = root._stickyKey
            } else if (!root._stickySeen && _stickyTimer.running) {
                key = root._stickyKey
            } else {
                root._stickyKey = ""
                root._stickySeen = false
                _stickyTimer.stop()
            }
        }
        if (key === "") {
            var order = root._effectiveOrder()
            for (var i = 0; i < order.length; i++) {
                var k = order[i]
                var item = root._sectionMap[k]
                if (!item || !item.visible)
                    continue
                if (item.y + item.height > top && item.y < bottom) {
                    key = item.expanded ? k : ""
                    break
                }
            }
        }
        root._applyActive(key)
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
        // Clear the sticky target before it collapses, or the recompute fired
        // by expandedChanged would resurrect it as active.
        if (k !== "" && k === root._stickyKey) {
            root._stickyKey = ""
            root._stickySeen = false
            _stickyTimer.stop()
        }
        if (k !== "" && k === root._flashKey) {
            var flashItem = root._sectionMap[k]
            if (flashItem && flashItem.highlighted !== undefined)
                flashItem.highlighted = false
            root._flashKey = ""
            _flashTimer.stop()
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
