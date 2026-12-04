// Keep a contiguous run around the active workspace. Indices are inclusive.
function elideRun(widths, activeIndex, budget, markWidth, spacing) {
    if (!widths.length)
        return { start: -1, end: -1, markLeft: false, markRight: false, width: 0 }

    var last = widths.length - 1
    var natural = widths.reduce(function(total, width) { return total + width }, 0) + last * spacing
    if (natural <= budget)
        return { start: 0, end: last, markLeft: false, markRight: false, width: natural }

    var start = Math.max(0, Math.min(activeIndex, last))
    var end = start
    var markerSlot = markWidth + spacing
    var width = widths[start] + (start > 0 ? markerSlot : 0) + (end < last ? markerSlot : 0)
    while (true) {
        var previousStart = start
        var previousEnd = end
        // Try the next right cell first, then the next left cell. A final
        // cell gives back the space for the marker on that edge.
        if (end < last) {
            var rightWidth = width + widths[end + 1] + spacing - (end + 1 === last ? markerSlot : 0)
            if (rightWidth <= budget) {
                end++
                width = rightWidth
            }
        }
        if (start > 0) {
            var leftWidth = width + widths[start - 1] + spacing - (start === 1 ? markerSlot : 0)
            if (leftWidth <= budget) {
                start--
                width = leftWidth
            }
        }
        if (start === previousStart && end === previousEnd)
            break
    }

    return { start: start, end: end, markLeft: start > 0, markRight: end < last, width: width }
}
