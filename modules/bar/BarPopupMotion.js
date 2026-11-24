.pragma library

// Shared layered-reveal math for popup surfaces. The header leads the
// content with the exact settings-sidebar delay/fade contract.
function progress(value, start, end) {
    var current = Number(value)
    var from = Number(start)
    var to = Number(end)
    if (!isFinite(current) || !isFinite(from) || !isFinite(to) || to <= from)
        return 0
    return Math.max(0, Math.min(1, (current - from) / (to - from)))
}

function headerProgress(value, totalDuration, fadeDuration) {
    return progress(value, 0, Number(fadeDuration) / Number(totalDuration))
}

function contentProgress(value, totalDuration, delay, fadeDuration) {
    var start = Number(delay) / Number(totalDuration)
    return progress(value, start, start + Number(fadeDuration) / Number(totalDuration))
}

function offset(value, distance) {
    return Number(distance) * (1 - Math.max(0, Math.min(1, Number(value))))
}

// How wide one intent paints its panel: the single face width every layout
// width in the popup reads.
//
// The host used to carry the same width in four places at once - an identity
// slot, the section surface under the rows, a clip rect and an input canvas -
// and they disagreed on the frame an exchange started. That is how the identity
// rail ended up two to three times wider than the row block it heads: the rail
// was sized from the union of both sliding intents while the rows were sized
// from something else. The rule is that ONE intent has exactly ONE face width,
// resolved here:
//
//   * `tray` and `context` are the fixed column.
//   * `media` carries a wide card (cover + identity + spectrum).
//   * `window-hint` is as wide as its actions body's natural width, because its
//     column count follows how many workspaces have windows; an unmeasured
//     body falls back to the column rather than to zero.
//   * anything else is the column.
//
// Whatever the popup paints OUTSIDE the face - the tray's second-level band,
// the union both bodies slide through - is derived from these numbers at the
// call site. It is a canvas, and it is never a second answer for a layout
// width.
function panelFaceWidth(kind, actionsWidth) {
    var name = String(kind === null || kind === undefined ? "" : kind)
    if (name === "media")
        return 420
    if (name === "window-hint") {
        var natural = Number(actionsWidth)
        return isFinite(natural) && natural > 0 ? natural : 260
    }
    return 260
}

// What one layer of the popup paints, given the exchange state.
//
// During a replacement two bodies and two identity rails are mounted at once and
// every one of them decides its own opacity and x from the same handful of host
// fields. Written inline that decision was six copies of
// `committed ? slide : 1` / `committed ? ... : 0`, which is how "both layers
// fully opaque before commit" gets encoded: the two copies have to agree, and
// nothing makes them. Collected here the paint is one pure function of the
// transition state, so the numbers can be compared against a table instead of
// against five other bindings.
//
// `role` picks the direction: the incoming layer slides in from the right while
// fading up (`committed ? slide : 1`) and the outgoing one slides out to the
// left while fading down (`committed ? 1 - slide : 1`). The incoming offset is
// zero until the exchange commits, which is what parks it still for the measure
// window. The outgoing layer is NOT painted on that side of the commit - see
// the suppression branch below.
//
// `outgoingDistance` exists because the two layers are not obliged to travel the
// same distance forever - a media(420) -> tray(260) hop leaves a wider outgoing
// body. Today the host still encodes one shared distance, so an omitted
// `outgoingDistance` falls back to `slideDistance` and reproduces it exactly.
//
// Deliberately no clamping: `contentSlideProgress` is driven by OutCubic over
// [0, 1], and an opacity that silently saturated here would stop being the
// value the host reports in its own diagnostic snapshot.
function panelPaint(params) {
    var input = params || {}
    var committed = input.committed === true
    var slide = Number(input.slide)
    if (!isFinite(slide))
        slide = 0
    var sign = Number(input.sign)
    if (!isFinite(sign))
        sign = 1
    var distance = Number(input.slideDistance)
    if (!isFinite(distance))
        distance = 0
    var outDistance = Number(input.outgoingDistance)
    if (!isFinite(outDistance))
        outDistance = distance

    // The incoming layer paints at full opacity until the exchange commits; its
    // offset is likewise zero on that side of the commit.
    //
    // The outgoing layer before commit belongs to a PREVIOUS exchange: it is the
    // stale snapshot of the intent that exchange retired, still mounted only
    // because `settleContentSlide()` has not cleared it yet, or because a third
    // intent arrived mid-slide. The incoming layer already paints
    // `currentIntent` at full opacity on that side of the commit, so an opaque
    // outgoing layer paints a second face underneath it - that is exactly the
    // frame where two panels are drawn at once. Suppress it: zero opacity, still
    // parked at x 0 so nothing jumps when the commit lands. `tainted` is the
    // suppression flag the host's diagnostic snapshot echoes; it carries no
    // meaning for opacity or x.
    if (String(input.role) === "outgoing") {
        if (!committed)
            return { "opacity": 0, "x": 0, "tainted": true }
        // A committed exchange TRANSLATES the two panels; it does not fade
        // them. Both faces stay fully opaque while one slides out and the other
        // in, so the eye follows one surface moving rather than two films
        // dissolving.
        return {
            "opacity": 1,
            "x": -sign * outDistance * slide,
        }
    }
    return {
        "opacity": 1,
        "x": committed ? sign * distance * (1 - slide) : 0,
    }
}

// Whether the popup's content slot must keep its clip pinned to the painted
// panel instead of the wider input canvas.
//
// Three independent states each pin it, and none of them may be keyed off the
// exchange flag alone:
//
//   * A stale body is still mounted. The outgoing layer is cleared only after
//     the slide, so between the mount and that clear it paints at a partial
//     offset with rows that have not arrived - empty cards.
//   * A replacement is pending. Starting a replacement resets the exchange flag
//     on the very frame the new intent lands, while deliberately leaving the
//     outgoing layer mounted. That is the only window where the flag is false
//     and a stale body exists, and catching it needs a second hop to arrive
//     inside it - a fast sweep between two adjacent tray icons. Measured there:
//     the slot jumped 260 -> 504 while the clip stayed on, so the clip rect was
//     244px wider than the panel.
//   * A slide is in flight, on either body.
//
// Lives here rather than inline so the host and its regression test share one
// definition: a copy in the test passes vacuously whenever the host changes.
function contentBodiesDisplaced(outgoingMounted, pendingIntent, exchangeCommitted, slideProgress) {
    if (outgoingMounted === true)
        return true
    if (pendingIntent !== null && pendingIntent !== undefined)
        return true
    return exchangeCommitted === true && Number(slideProgress) < 1
}
