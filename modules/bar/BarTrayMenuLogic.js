.pragma library

function entryList(children) {
    if (!children)
        return []
    if (Array.isArray(children))
        return children
    var values = children.values !== undefined ? children.values : children
    if (values && typeof values.length === "number") {
        var out = []
        for (var i = 0; i < values.length; i++) {
            if (values[i])
                out.push(values[i])
        }
        return out
    }
    return []
}

function isSeparator(entry) { return !!(entry && entry.isSeparator) }
// Split entries into settings-style section blocks at separators, dropping
// empty blocks from leading/trailing/consecutive separators. Blocks (not
// divider lines) plus the gaps between them carry the grouping.
function sectionList(entries) {
    var sections = []
    var current = null
    var list = entryList(entries)
    for (var i = 0; i < list.length; i++) {
        if (isSeparator(list[i])) {
            current = null
            continue
        }
        if (!current) {
            current = []
            sections.push(current)
        }
        current.push(list[i])
    }
    return sections
}
function isEnabled(entry) { return !!(entry && entry.enabled !== false) && !isSeparator(entry) }
function hasChildren(entry) { return !!(entry && entry.hasChildren) }
function isChecked(entry) { return !!(entry && entry.checkState === Qt.Checked) }
function labelOf(entry) {
    if (!entry || entry.text == null) return ""
    return String(entry.text).replace(/[\n\r]+/g, " ")
}
function shouldOpenSubmenu(entry) {
    return hasChildren(entry) && isEnabled(entry) && !isSeparator(entry)
}
// QsMenuButtonType.Enum: None = 0, CheckBox = 1, RadioButton = 2. Stub rows are
// plain objects without the property, so a missing kind means "not a toggle".
function isToggleEntry(entry) {
    if (!entry)
        return false
    var kind = entry.buttonType
    if (kind === undefined || kind === null)
        return false
    return Number(kind) === 1 || Number(kind) === 2
}
function shouldCloseSubmenuOnRow(level, rowHasChildren) {
    return Number(level) === 1 && !rowHasChildren
}
// A toggle keeps the menu open so several can be flipped; anything else is a
// committed action and closes it. This must read `buttonType`, not `checkState`:
// every native QsMenuEntry carries a real Qt::CheckState (default Unchecked = 0),
// so testing it for undefined made ordinary items look like toggles and nothing
// ever dismissed - the popup only disappeared when the app invalidated the menu
// data on activation, which is also why no exit motion was ever visible.
function shouldDismissOnTrigger(entry) {
    if (!entry || isSeparator(entry) || hasChildren(entry))
        return false
    return !isToggleEntry(entry)
}
function emptyStateVisible(handle, entries, loading) {
    if (!handle)
        return true
    if (loading)
        return false
    return entryList(entries).length === 0
}
function menuHandleFromPayload(payload) {
    if (!payload) return null
    if (payload.menuHandle !== null && payload.menuHandle !== undefined)
        return payload.menuHandle
    if (payload.menu !== null && payload.menu !== undefined)
        return payload.menu
    if (payload.hasMenu === false)
        return null
    if (payload.trayItem && payload.trayItem.menu !== null && payload.trayItem.menu !== undefined)
        return payload.trayItem.menu
    if (payload.trayModel && payload.trayModel.menu !== null && payload.trayModel.menu !== undefined)
        return payload.trayModel.menu
    return null
}
function submenuTitle(entry) { return labelOf(entry) }
function heldHeight(rawHeight, previousHeld) {
    var raw = Number(rawHeight)
    var prev = Number(previousHeld)
    if (!isFinite(raw) || raw <= 20)
        return isFinite(prev) && prev > 0 ? prev : 0
    return raw
}
function releaseSubmenuData(progress, phase) {
    return Number(progress) === 0 && String(phase || "") === "closed"
}
