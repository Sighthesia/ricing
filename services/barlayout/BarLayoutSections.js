var widgetSpacing = 6

function sectionWidth(sectionModel) {
    if (!sectionModel || !sectionModel.length) {
        return 0
    }

    const totalWidth = sectionModel.reduce(
        (total, widget) => total + (widget.implicitWidth || widget.width || 0),
        0,
    )

    return totalWidth + Math.max(0, sectionModel.length - 1) * widgetSpacing
}

// Measure the same nonempty slots and gaps as the rendered Row.
function measuredWidth(entries, visible) {
    var width = 0
    for (var index = 0; index < entries.length; index++) {
        var slot = entries[index].width
        if (slot > 0 && (!visible || visible[index]))
            width += (width > 0 ? widgetSpacing : 0) + slot
    }
    return width
}

// Keep the longest prefix that fits, dropping its cut-edge divider. Entries
// are in display order for the centre and outer-to-inner order for a side.
function fitFromOuter(entries, budget) {
    var visible = []
    var index
    if (!entries || !entries.length) {
        return visible
    }

    if (!isFinite(Number(budget))) {
        for (index = 0; index < entries.length; index++) {
            visible.push(true)
        }
        return visible
    }

    var used = 0
    var kept = 0
    for (index = 0; index < entries.length; index++) {
        var slot = entries[index].width
        if (slot > 0) {
            var next = used + (used > 0 ? widgetSpacing : 0) + slot
            if (next > budget)
                break
            used = next
        }
        kept++
    }

    // A divider left standing at the inner edge separates the kept run from
    // nothing; it leaves with the widgets it framed. Only a run that was
    // actually cut short has such an edge — a section that fits keeps its own
    // trailing divider.
    while (kept > 0 && kept < entries.length
            && (entries[kept - 1].divider || entries[kept - 1].width === 0)) {
        kept--
    }

    for (index = 0; index < entries.length; index++) {
        visible.push(index < kept)
    }
    return visible
}

// A centre cut reserves a slot for the mark and the gap before it, if any.
function fitCenter(entries, budget, markWidth) {
    var overflow = measuredWidth(entries) > budget
    return {
        visible: fitFromOuter(entries, overflow ? budget - markWidth - widgetSpacing : Infinity),
        overflow: overflow,
    }
}

// Fold from the inner edge against the soft budget, then give up whole
// widgets against the hard budget. Both passes preserve the model order.
function fitSide(entries, soft, hard, rightSide) {
    var fitted = entries.map(function(entry) { return { width: entry.width } })
    var visible = entries.map(function() { return true })
    var compacted = entries.map(function() { return false })
    var innerFirst = entries.map(function(entry, index) { return index })
    if (!rightSide)
        innerFirst.reverse()

    var width = measuredWidth(fitted, visible)
    for (var index of innerFirst) {
        var entry = entries[index]
        if (!entry.tray || entry.expandedWidth <= entry.compactWidth)
            continue
        // A manually folded tray still needs an override when reopening it
        // would immediately put this side over the soft budget.
        if (width + entry.expandedWidth - entry.width <= soft)
            continue
        compacted[index] = true
        if (!entry.userExpanded && entry.width > entry.compactWidth) {
            fitted[index].width = entry.compactWidth
            width = measuredWidth(fitted, visible)
        }
    }

    var hideOrder = innerFirst.filter(function(index) { return !entries[index].tray })
        .concat(innerFirst.filter(function(index) { return entries[index].tray && !entries[index].userExpanded }))
    for (var index of hideOrder) {
        if (width <= hard)
            break
        if (fitted[index].width === 0)
            continue
        visible[index] = false
        // A surviving divider directly outside the cut has lost its section.
        var step = rightSide ? 1 : -1
        for (var outer = index + step; outer >= 0 && outer < entries.length; outer += step) {
            if (!visible[outer] || fitted[outer].width === 0)
                continue
            if (!entries[outer].divider)
                break
            visible[outer] = false
        }
        width = measuredWidth(fitted, visible)
    }

    var widthLimits = entries.map(function() { return Infinity })
    var clipForcedExpansion = width > hard
    if (clipForcedExpansion) {
        var expanded = innerFirst.filter(function(index) {
            return visible[index] && entries[index].userExpanded && entries[index].width > 0
        })
        var minimum = fitted.map(function(entry, index) {
            return { width: entries[index].compactWidth }
        })
        var minimumWidth = measuredWidth(minimum, visible)
        for (var index of expanded) {
            if (minimumWidth <= hard)
                break
            visible[index] = false
            minimumWidth = measuredWidth(minimum, visible)
        }
        // At extreme widths, the inner clip preserves forced expansion without crossing the centre.
        var remaining = Math.max(0, hard - minimumWidth)
        for (var index of expanded.slice().reverse()) {
            if (!visible[index])
                continue
            var extra = Math.min(remaining, fitted[index].width - minimum[index].width)
            widthLimits[index] = minimum[index].width + extra
            remaining -= extra
        }
    } else {
        var folding = innerFirst.filter(function(index) {
            return visible[index] && entries[index].tray && fitted[index].width < entries[index].expandedWidth
        })
        // Keep an in-flight fold within the same hard boundary as its target.
        for (var index of folding)
            widthLimits[index] = fitted[index].width + (hard - width) / folding.length
    }

    return { visible: visible, compacted: compacted, widthLimits: widthLimits, clipForcedExpansion: clipForcedExpansion }
}
