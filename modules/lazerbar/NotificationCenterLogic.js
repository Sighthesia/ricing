.pragma library

var filters = ["all", "unread", "sticky"]
var pages = ["notifications", "audio", "network", "bluetooth", "battery", "calendar"]

var defaultSectionKeys = {
    notifications: ["all", "unread", "sticky"],
    audio: ["output", "input", "apps", "config"],
    network: ["wifi", "wired", "profiles"],
    bluetooth: ["paired", "nearby"],
    battery: ["health", "history", "power"],
    calendar: ["calendar", "agenda", "clocks"]
}

var sectionIcons = {
    notifications: {
        all: "icons/bell.svg",
        unread: "icons/news.svg",
        sticky: "icons/pin.svg"
    },
    audio: {
        output: "../bar/icons/volume.svg",
        input: "icons/chat.svg",
        apps: "icons/apps.svg",
        config: "icons/settings.svg"
    },
    network: {
        wifi: "../bar/icons/wifi.svg",
        wired: "../bar/icons/network-wired.svg",
        profiles: "icons/library.svg"
    },
    bluetooth: {
        paired: "../bar/icons/bluetooth.svg",
        nearby: "icons/search.svg"
    },
    battery: {
        health: "../bar/icons/battery-100.svg",
        history: "icons/system-monitor.svg",
        power: "../bar/icons/power-bolt.svg"
    },
    calendar: {
        calendar: "icons/layout.svg",
        agenda: "icons/playlist.svg",
        clocks: "icons/globe.svg"
    }
}

function sectionIconFor(page, key) {
    var byPage = sectionIcons[String(page || "")]
    if (!byPage)
        return ""
    return byPage[String(key || "")] || ""
}

function defaultSectionsFor(page) {
    var list = defaultSectionKeys[String(page || "")]
    return list ? list.slice(0) : []
}

function pageHasDraggableSections(page) {
    return String(page || "") !== "notifications"
}

function parseSectionLayout(rawJson) {
    if (!rawJson || typeof rawJson !== "string")
        return {}
    try {
        var parsed = JSON.parse(rawJson)
        return (parsed && typeof parsed === "object" && !Array.isArray(parsed)) ? parsed : {}
    } catch (e) {
        return {}
    }
}

function serializeSectionLayout(layoutObj) {
    try {
        return JSON.stringify(layoutObj || {})
    } catch (e) {
        return "{}"
    }
}

// Merge persisted section order with canonical defaults so new sections never disappear.
function orderedSectionsFor(page, layoutObj) {
    var defaults = defaultSectionsFor(page)
    if (defaults.length === 0)
        return []
    var saved = layoutObj && Array.isArray(layoutObj[page]) ? layoutObj[page] : null
    if (!saved || saved.length === 0)
        return defaults
    var result = []
    for (var i = 0; i < saved.length; i++) {
        var key = String(saved[i] || "")
        if (defaults.indexOf(key) !== -1 && result.indexOf(key) === -1)
            result.push(key)
    }
    for (var j = 0; j < defaults.length; j++) {
        if (result.indexOf(defaults[j]) === -1)
            result.push(defaults[j])
    }
    return result
}

function moveKeyToIndex(list, key, targetIndex) {
    var arr = Array.isArray(list) ? list.slice(0) : []
    var fromIdx = arr.indexOf(key)
    if (fromIdx === -1)
        return arr
    var clamped = Math.max(0, Math.min(arr.length - 1, Math.round(Number(targetIndex) || 0)))
    if (clamped === fromIdx)
        return arr
    arr.splice(fromIdx, 1)
    arr.splice(clamped, 0, key)
    return arr
}

function pageIndex(page) {
    var idx = pages.indexOf(String(page || ""))
    return idx >= 0 ? idx : 0
}

// Single-clock 600ms stagger wave (MotionTokens.settingsSlide):
// 42ms lead-in while the outgoing page clears, 42ms step per slot (0..6),
// and a 300ms OutCubic curve per slot so the cascade is clearly readable.
function staggerEase(progress, index) {
    var p = Number(progress)
    if (!isFinite(p) || p >= 1)
        return 1
    if (p <= 0)
        return 0
    var slot = Math.max(0, Math.min(6, Number(index) || 0))
    var start = 0.07 + slot * 0.07
    var span = 0.50
    var local = (p - start) / span
    if (local <= 0)
        return 0
    if (local >= 1)
        return 1
    var inv = 1 - local
    return 1 - inv * inv * inv
}

function staggerOffset(progress, index, travel) {
    var e = staggerEase(progress, index)
    return (Number(travel) || 24) * (1 - e)
}

// Project service history into plain rows; the service remains the only writer.
function rowsFor(history, filter) {
    const rows = []
    if (!history)
        return rows
    for (let i = 0; i < history.count; ++i) {
        const row = history.get(i)
        if ((filter === "unread" && row.read) || (filter === "sticky" && !row.sticky))
            continue
        rows.push({
            notificationId: String(row.notifId),
            appName: row.appName || "",
            summary: row.summary || "",
            body: row.body || "",
            iconSource: row.icon || "",
            timestamp: Number(row.timestamp) || 0,
            unread: !row.read,
            sticky: !!row.sticky
        })
    }
    // Replacements can update a timestamp without moving the service entry.
    rows.sort((a, b) => b.timestamp - a.timestamp)
    return rows
}

function indexOfId(model, notificationId, start) {
    for (let i = start; i < model.count; ++i) {
        if (model.get(i).notificationId === notificationId)
            return i
    }
    return -1
}

// Keep existing delegates for surviving ids so ListView can animate real edits.
function reconcile(model, rows) {
    const wanted = new Set(rows.map(row => row.notificationId))
    for (let i = model.count - 1; i >= 0; --i) {
        if (!wanted.has(model.get(i).notificationId))
            model.remove(i)
    }
    for (let i = 0; i < rows.length; ++i) {
        const row = rows[i]
        const existing = indexOfId(model, row.notificationId, i)
        if (existing < 0) {
            model.insert(i, row)
        } else {
            if (existing !== i)
                model.move(existing, i, 1)
            model.set(i, row)
        }
    }
}
