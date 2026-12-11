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
        root._rebuildMap()
        root.relayout()
        root._initialized = true
    }
}
