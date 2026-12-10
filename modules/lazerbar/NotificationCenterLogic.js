.pragma library

var filters = ["all", "unread", "sticky"]
var pages = ["notifications", "audio", "network", "bluetooth"]

function pageIndex(page) {
    var idx = pages.indexOf(String(page || ""))
    return idx >= 0 ? idx : 0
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
