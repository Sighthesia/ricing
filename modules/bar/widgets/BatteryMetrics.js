.pragma library

// Format a positive power rate without exposing noisy floating-point tails.
function formatRate(watts) {
    var value = Number(watts)
    if (!isFinite(value) || value <= 0)
        return "—"
    return (Math.round(value * 10) / 10).toFixed(1) + " W"
}

// Format UPower's seconds estimate as a compact human-readable duration.
function formatDuration(seconds) {
    var value = Number(seconds)
    if (!isFinite(value) || value <= 0)
        return "—"

    var totalMinutes = Math.max(1, Math.round(value / 60))
    if (totalMinutes < 60)
        return totalMinutes + " min"

    var hours = Math.floor(totalMinutes / 60)
    var minutes = totalMinutes % 60
    if (hours < 24)
        return hours + " h" + (minutes > 0 ? " " + minutes + " min" : "")

    var days = Math.floor(hours / 24)
    var remainingHours = hours % 24
    return days + " d" + (remainingHours > 0 ? " " + remainingHours + " h" : "")
}

// Compact form for the bar's one-line slot: never more than four characters, so
// a long estimate cannot widen the pill. The popup keeps the spoken form above.
function formatDurationCompact(seconds) {
    var value = Number(seconds)
    if (!isFinite(value) || value <= 0)
        return "\u2014"

    var totalMinutes = Math.max(1, Math.round(value / 60))
    if (totalMinutes < 60)
        return totalMinutes + "m"

    // One decimal at every magnitude, the way the network rates keep a fixed
    // digit count: 3h reads 3.0h so the line never changes width between
    // readings and never wraps to a different-looking precision.
    var hours = totalMinutes / 60
    if (hours < 24)
        return hours.toFixed(1) + "h"

    return (hours / 24).toFixed(1) + "d"
}

// Signed compact form for the bar's secondary line: "+" counts down to full,
// "-" counts down to empty. Five characters at most.
function formatSignedDurationCompact(seconds, sign) {
    var value = Number(seconds)
    if (!isFinite(value) || value <= 0)
        return "—"
    return sign + formatDurationCompact(value)
}
