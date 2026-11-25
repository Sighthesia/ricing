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

function _finite(value, fallback) {
    var n = Number(value)
    return isFinite(n) ? n : fallback
}

function _clamp01(value) {
    var n = Number(value)
    if (!isFinite(n))
        return 0
    return Math.max(0, Math.min(1, n))
}

// THE EXCHANGE, AS ONE SEAM BETWEEN TWO ADJACENT PANELS.
//
// A committed replacement draws both faces at full opacity and slides them past
// each other. What decides whether that reads as one panel moving or as two
// panels stacked is not the offset - it is whether the two painted intervals are
// ADJACENT and whether the clip that cuts them is the frame they actually fill.
// Both were wrong when each face carried its own `distance * (1 - slide)`:
//
//   * A media(420) -> tray(260) hop travelled both faces 420px, so the leaving
//     face cleared the panel while the arriving one was still 130px to the right
//     of its own edge. Between them sat 130px of nothing.
//   * The frame was the incoming face's width for the whole slide, so the wider
//     leaving face was cut at 260 from its left edge at slide 0 - the first frame
//     of the exchange was already narrower than the panel it was replacing.
//
// One number fixes both: the SEAM, the boundary the two faces share at progress
// `p`. Each face is placed against it, so the intervals are always adjacent, and
// the frame is their union, which interpolates from the outgoing face to the
// incoming one:
//
//   + direction (arriving from the right)
//       seam       = (1 - p) * fromWidth
//       outgoingX  = seam - fromWidth      paints [0, seam]
//       incomingX  = seam                  paints [seam, seam + toWidth]
//
//   - direction (arriving from the left)
//       seam       = p * toWidth
//       incomingX  = seam - toWidth        paints [0, seam]
//       outgoingX  = seam                  paints [seam, seam + fromWidth]
//
// The frame is `fromWidth + (toWidth - fromWidth) * p` in both directions, i.e.
// the panel morphs from the size it had to the size it is taking while the seam
// travels. At p = 0 it is exactly the old panel (outgoingX 0, incoming parked at
// its far edge), at p = 1 exactly the resting one (incomingX 0, outgoing one
// width past the left edge). No frame has a gap, and the terminal frame is the
// resting geometry by construction rather than by a second clock.
//
// `committed` false means "no exchange is painting": the incoming face owns the
// frame at x 0 and the outgoing layer is suppressed (see panelPaint).
function exchangeGeometry(params) {
    var input = params || {}
    var committed = input.committed === true
    var fromWidth = Math.max(0, _finite(input.fromWidth, 0))
    var toWidth = Math.max(0, _finite(input.toWidth, 0))
    if (!committed) {
        return {
            "committed": false,
            "progress": 0,
            "fromWidth": fromWidth,
            "toWidth": toWidth,
            "width": toWidth,
            "seam": 0,
            "incomingX": 0,
            "outgoingX": 0,
        }
    }
    var slide = _clamp01(input.slide)
    var sign = _finite(input.sign, 1) < 0 ? -1 : 1
    var seam = sign > 0 ? (1 - slide) * fromWidth : slide * toWidth
    return {
        "committed": true,
        "progress": slide,
        "fromWidth": fromWidth,
        "toWidth": toWidth,
        "width": fromWidth + (toWidth - fromWidth) * slide,
        "seam": seam,
        "incomingX": sign > 0 ? seam : seam - toWidth,
        "outgoingX": sign > 0 ? seam - fromWidth : seam,
    }
}

// What ONE layer of the exchange paints: its own face width, its offset off the
// seam above, and full opacity.
//
// During a replacement two bodies and two identity rails are mounted at once and
// every one of them decides its own opacity, x and width from the same handful of
// host fields. Written inline that decision was six copies of
// `committed ? slide : 1` / `committed ? ... : 0`, which is how "both layers
// fully opaque before commit" gets encoded: the copies have to agree, and nothing
// makes them. Collected here the paint is one pure function of the transition
// state, so the numbers can be compared against a table instead of against five
// other bindings.
//
// The face's WIDTH is `fromWidth` for the outgoing role and `toWidth` for the
// incoming one - never the frame width and never a canvas width. That is what
// stops a 504px input canvas from stretching the rows of a 260px panel, and what
// keeps a leaving 420px card 420px wide while it slides out from behind a 260px
// one.
//
// Both roles paint at opacity 1 once the exchange commits: a committed
// replacement TRANSLATES the two panels, it does not fade them, so the eye
// follows one surface moving rather than two films dissolving.
function panelPaint(geometry, outgoing) {
    var width = outgoing ? geometry.fromWidth : geometry.toWidth
    // Before the commit the outgoing layer belongs to a PREVIOUS exchange: it is
    // the stale snapshot of the intent that exchange retired, still mounted only
    // because `settleContentSlide()` has not cleared it yet, or because a third
    // intent arrived mid-slide. The incoming layer already paints
    // `currentIntent` at opacity 1 on that side of the commit, so an opaque
    // outgoing layer paints a second face underneath it - that is exactly the
    // frame where two panels are drawn at once. Suppress it: zero opacity, still
    // parked at x 0 so nothing jumps when the commit lands. `tainted` is the
    // suppression flag the host's diagnostic snapshot echoes; it carries no
    // meaning for opacity or x.
    if (outgoing && !geometry.committed)
        return { "opacity": 0, "x": 0, "width": width, "tainted": true }
    return {
        "opacity": 1,
        "x": outgoing ? geometry.outgoingX : geometry.incomingX,
        "width": width,
        "seam": geometry.seam,
        "frameWidth": geometry.width,
    }
}

// Shorten an OutCubic leg while keeping its current slope. Its remaining time
// is fullDuration * cbrt(1 - slide). For the shorter interval, the Bezier
// (1/3, ratio), (2/3, 1), (1, 1) starts at slope 3 * ratio and ends at rest.
function shortenedSlide(slide, fullDuration, fastDuration) {
    var remaining = 1 - _clamp01(slide)
    var outgoing = fullDuration * Math.pow(remaining, 1 / 3)
    var duration = Math.max(1, Math.round(Math.min(outgoing, fastDuration * remaining)))
    return {
        "duration": duration,
        "ratio": outgoing > 0 ? Math.min(1, duration / outgoing) : 1,
    }
}

// Whether the exchange must clip at the moving frame instead of at the resting
// input canvas.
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
