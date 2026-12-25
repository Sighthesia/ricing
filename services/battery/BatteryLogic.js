.pragma library

// Pure parsing and inline-SVG chart generation for BatteryService and SystemSidebarBattery.

function parseNumber(raw) {
    var m = /-?\d+(?:\.\d+)?/.exec(String(raw == null ? "" : raw))
    if (!m)
        return NaN
    var v = Number(m[0])
    return isFinite(v) ? v : NaN
}

// Parse `LC_ALL=C upower -i <devicePath>` output into structured health metrics.
function parseUpowerInfo(stdout) {
    var info = {
        vendor: "",
        model: "",
        technology: "",
        energy: 0,
        energyFull: 0,
        energyFullDesign: 0,
        capacity: 0,
        voltage: 0,
        voltageMinDesign: 0,
        cycles: -1,
        chargeThresholdSupported: false
    }
    var lines = String(stdout == null ? "" : stdout).split("\n")
    for (var i = 0; i < lines.length; i++) {
        var line = lines[i]
        var sep = line.indexOf(":")
        if (sep <= 0)
            continue
        var key = line.substring(0, sep).trim().toLowerCase()
        var val = line.substring(sep + 1).trim()
        if (key === "vendor") info.vendor = val
        else if (key === "model") info.model = val
        else if (key === "technology") info.technology = val
        else if (key === "energy") {
            var e = parseNumber(val)
            if (isFinite(e)) info.energy = e
        } else if (key === "energy-full") {
            var ef = parseNumber(val)
            if (isFinite(ef)) info.energyFull = ef
        } else if (key === "energy-full-design") {
            var efd = parseNumber(val)
            if (isFinite(efd)) info.energyFullDesign = efd
        } else if (key === "capacity") {
            var cap = parseNumber(val)
            if (isFinite(cap)) info.capacity = cap
        } else if (key === "voltage") {
            var v = parseNumber(val)
            if (isFinite(v)) info.voltage = v
        } else if (key === "voltage-min-design") {
            var vmd = parseNumber(val)
            if (isFinite(vmd)) info.voltageMinDesign = vmd
        } else if (key === "charge-cycles") {
            var cyc = parseInt(val, 10)
            if (isFinite(cyc) && cyc >= 0) info.cycles = cyc
        } else if (key === "charge-threshold-supported") {
            info.chargeThresholdSupported = val.toLowerCase() === "yes"
        }
    }
    if (info.capacity <= 0 && info.energyFull > 0 && info.energyFullDesign > 0)
        info.capacity = Math.min(100, (info.energyFull / info.energyFullDesign) * 100)
    return info
}

// Parse `busctl --system call org.freedesktop.UPower <path> org.freedesktop.UPower.Device GetHistory suu charge ...`
// Format: `a(udu) <count> <ts1> <val1> <state1> <ts2> <val2> <state2> ...`
// Filters out state === 0 (unknown / suspend gap) so the chart never drops to 0% spuriously.
function parseUpowerHistory(stdout) {
    var text = String(stdout == null ? "" : stdout).trim()
    if (text === "")
        return []
    var tokens = text.split(/\s+/)
    if (tokens.length < 2)
        return []
    var idx = 0
    if (tokens[0].indexOf("a(") === 0)
        idx = 2
    var pts = []
    for (var i = idx; i + 2 < tokens.length; i += 3) {
        var ts = Number(tokens[i])
        var val = Number(tokens[i + 1])
        var state = parseInt(tokens[i + 2], 10)
        if (!isFinite(ts) || !isFinite(val) || !isFinite(state))
            continue
        if (state === 0 || (val <= 0 && state !== 2))
            continue
        pts.push({
            ts: ts,
            value: Math.max(0, Math.min(100, val)),
            state: state
        })
    }
    pts.sort(function (a, b) { return a.ts - b.ts })
    return pts
}

// Parse `busctl get-property` output for the five charge-threshold
// properties requested in this order: ChargeThresholdSupported ("b true"),
// ChargeThresholdSettingsSupported ("u 4"), ChargeThresholdEnabled
// ("b false"), ChargeEndThreshold ("u 0"), ChargeStartThreshold ("u 0").
// A short or malformed reply keeps the defaults instead of guessing.
function parseChargeThresholdProperties(text) {
    var result = {
        supported: false,
        settingsSupported: 0,
        enabled: false,
        startThreshold: 0,
        endThreshold: 0
    }
    var lines = String(text == null ? "" : text).split("\n")
    if (lines.length < 5)
        return result
    function boolAt(i) {
        return /true\s*$/.test(lines[i].trim())
    }
    function uintAt(i) {
        var m = /^u\s+(\d+)\s*$/.exec(lines[i].trim())
        return m ? parseInt(m[1], 10) : 0
    }
    result.supported = boolAt(0)
    result.settingsSupported = uintAt(1)
    result.enabled = boolAt(2)
    result.endThreshold = uintAt(3)
    result.startThreshold = uintAt(4)
    return result
}

// Custom-ceiling values the hysteresis manager accepts: 0 is off, anything
// else clamps to the 60-100 band (below the firmware conservation ceiling
// around 60 a custom limit cannot be honoured at all).
function clampChargeLimit(value) {
    var n = Math.round(Number(value) || 0)
    if (n <= 0)
        return 0
    return Math.max(60, Math.min(100, n))
}

// Decide whether the custom ceiling needs the firmware limit toggled.
// Enable at the ceiling, re-enable charging 5 points below it so the
// threshold does not flap on a single percentage step.
function chargeLimitAction(percentage, limit, enabled) {
    var lim = clampChargeLimit(limit)
    if (lim <= 0)
        return ""
    var pct = Number(percentage) || 0
    if (!enabled && pct >= lim)
        return "enable"
    if (enabled && pct <= lim - 5)
        return "disable"
    return ""
}

function parseScheduleMinutes(raw) {
    var m = /^(\d{1,2}):(\d{2})$/.exec(String(raw == null ? "" : raw).trim())
    if (!m)
        return -1
    var h = parseInt(m[1], 10)
    var min = parseInt(m[2], 10)
    if (!isFinite(h) || !isFinite(min) || h < 0 || h >= 24 || min < 0 || min >= 60)
        return -1
    return h * 60 + min
}

function normalizeScheduleTime(raw, fallback) {
    var mins = parseScheduleMinutes(raw)
    if (mins < 0)
        mins = parseScheduleMinutes(fallback)
    if (mins < 0)
        return "22:00"
    return pad2(Math.floor(mins / 60)) + ":" + pad2(mins % 60)
}

function isInChargeScheduleWindow(nowMin, startMin, endMin) {
    if (startMin < 0 || endMin < 0 || startMin === endMin)
        return false
    if (startMin < endMin)
        return nowMin >= startMin && nowMin < endMin
    return nowMin >= startMin || nowMin < endMin
}

function stepScheduleTime(hhmm, deltaMinutes) {
    var mins = parseScheduleMinutes(hhmm)
    if (mins < 0)
        mins = 0
    var next = ((mins + Math.round(Number(deltaMinutes) || 0)) % 1440 + 1440) % 1440
    return pad2(Math.floor(next / 60)) + ":" + pad2(next % 60)
}

function pad2(n) {
    return n < 10 ? "0" + n : String(n)
}

function formatHistoryTime(tsSeconds, spanSeconds) {
    var ts = Number(tsSeconds)
    if (!isFinite(ts) || ts <= 0)
        return ""
    var d = new Date(ts * 1000)
    if (spanSeconds >= 172800)
        return pad2(d.getMonth() + 1) + "-" + pad2(d.getDate())
    return pad2(d.getHours()) + ":" + pad2(d.getMinutes())
}

// Build an inline SVG data URL rendering the battery percentage curve with
// horizontal gridlines, subtle area fill, and charging/discharging stroke segments.
function buildHistorySvg(points, width, height, opts) {
    var w = Math.max(120, Math.round(Number(width) || 320))
    var h = Math.max(80, Math.round(Number(height) || 148))
    var o = opts || {}
    var gridColor = String(o.gridColor || "#444444")
    var dischargeColor = String(o.dischargeColor || "#ff66aa")
    var chargeColor = String(o.chargeColor || "#f5b041")
    var padX = 6
    var padY = 8
    var plotW = Math.max(10, w - padX * 2)
    var plotH = Math.max(10, h - padY * 2)

    var parts = []
    parts.push('<svg xmlns="http://www.w3.org/2000/svg" width="' + w + '" height="' + h + '" viewBox="0 0 ' + w + ' ' + h + '">')

    // Subtle horizontal guide lines at 0%, 25%, 50%, 75%, 100%.
    var levels = [0, 25, 50, 75, 100]
    for (var g = 0; g < levels.length; g++) {
        var gy = (padY + plotH * (1 - levels[g] / 100)).toFixed(1)
        var dash = (levels[g] === 0 || levels[g] === 100) ? "" : ' stroke-dasharray="3 3"'
        parts.push('<line x1="' + padX + '" y1="' + gy + '" x2="' + (w - padX) + '" y2="' + gy
            + '" stroke="' + gridColor + '" stroke-opacity="0.35" stroke-width="1"' + dash + '/>')
    }

    var list = points || []
    if (list.length >= 2) {
        var minTs = list[0].ts
        var maxTs = list[list.length - 1].ts
        var span = Math.max(1, maxTs - minTs)
        var coords = []
        for (var i = 0; i < list.length; i++) {
            var x = padX + ((list[i].ts - minTs) / span) * plotW
            var y = padY + plotH * (1 - list[i].value / 100)
            coords.push({ x: x, y: y, state: list[i].state })
        }

        // Translucent fill under the curve, one polygon per charging or
        // discharging run so the envelope matches the stroke segment above
        // it instead of taking the most recent phase's color for the whole span.
        var baselineY = (padY + plotH).toFixed(1)
        var segStart = 1
        while (segStart < coords.length) {
            var segCharge = (coords[segStart].state === 1 || coords[segStart].state === 4)
            var segEnd = segStart
            while (segEnd + 1 < coords.length
                    && ((coords[segEnd + 1].state === 1 || coords[segEnd + 1].state === 4) === segCharge))
                segEnd++
            var runPts = []
            runPts.push(coords[segStart - 1].x.toFixed(1) + "," + baselineY)
            for (var a = segStart - 1; a <= segEnd; a++)
                runPts.push(coords[a].x.toFixed(1) + "," + coords[a].y.toFixed(1))
            runPts.push(coords[segEnd].x.toFixed(1) + "," + baselineY)
            parts.push('<polygon points="' + runPts.join(" ") + '" fill="'
                + (segCharge ? chargeColor : dischargeColor) + '" fill-opacity="0.14"/>')
            segStart = segEnd + 1
        }

        // Colored polyline segments by charging (state 1/4) vs discharging.
        for (var s = 1; s < coords.length; s++) {
            var p0 = coords[s - 1]
            var p1 = coords[s]
            var segColor = (p1.state === 1 || p1.state === 4) ? chargeColor : dischargeColor
            parts.push('<line x1="' + p0.x.toFixed(1) + '" y1="' + p0.y.toFixed(1)
                + '" x2="' + p1.x.toFixed(1) + '" y2="' + p1.y.toFixed(1)
                + '" stroke="' + segColor + '" stroke-width="2" stroke-linecap="round"/>')
        }

        // Current sample dot.
        var tail = coords[coords.length - 1]
        var tailCharge = (tail.state === 1 || tail.state === 4)
        parts.push('<circle cx="' + tail.x.toFixed(1) + '" cy="' + tail.y.toFixed(1)
            + '" r="3.5" fill="' + (tailCharge ? chargeColor : dischargeColor) + '"/>')
    } else if (list.length === 1) {
        var sy = (padY + plotH * (1 - list[0].value / 100)).toFixed(1)
        var sColor = (list[0].state === 1 || list[0].state === 4) ? chargeColor : dischargeColor
        parts.push('<line x1="' + padX + '" y1="' + sy + '" x2="' + (w - padX) + '" y2="' + sy
            + '" stroke="' + sColor + '" stroke-width="2"/>')
    }

    parts.push('</svg>')
    return "data:image/svg+xml;utf8," + encodeURIComponent(parts.join(""))
}
