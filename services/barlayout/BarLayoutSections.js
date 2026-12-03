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

// Which widgets of one side section survive when the centre section has taken
// its own width off both sides of the bar. `entries` run from the bar's OUTER
// edge inward, so the tail of the list is what gives way; each entry carries
// the widget's width and whether it is a divider. A non-finite budget leaves
// the section untouched. Returns one boolean per entry, in entry order.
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

    var limit = Math.max(0, Number(budget) || 0)
    var used = 0
    var kept = 0
    for (index = 0; index < entries.length; index++) {
        var next = used + Math.max(0, Number(entries[index].width) || 0)
                + (index > 0 ? widgetSpacing : 0)
        if (next > limit) {
            break
        }
        used = next
        kept++
    }

    // A divider left standing at the inner edge separates the kept run from
    // nothing; it leaves with the widgets it framed. Only a run that was
    // actually cut short has such an edge — a section that fits keeps its own
    // trailing divider.
    while (kept > 0 && kept < entries.length && entries[kept - 1].divider === true) {
        kept--
    }

    for (index = 0; index < entries.length; index++) {
        visible.push(index < kept)
    }
    return visible
}
