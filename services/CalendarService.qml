pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Io
import "./" as Services
import "calendar/CalendarLogic.js" as Logic

// Local calendar agenda (persisted JSON, optional read-only .ics import, and
// TickTick ICS subscriptions) and DST-aware multi-timezone world clocks
// powered by Python zoneinfo offsets.
Singleton {
    id: root

    readonly property string configDir: (Quickshell.env("HOME") || "") + "/.config/afloat"
    readonly property string eventsPath: root.configDir + "/calendar-events.json"
    readonly property string clocksPath: root.configDir + "/world-clocks.json"
    // The subscription URL is a capability credential: it lives in this
    // service-owned config file (chmod 600), never in settings.json.
    readonly property string ticktickConfigPath: root.configDir + "/ticktick.json"
    readonly property string ticktickCachePath: Quickshell.cacheDir + "/ticktick-cache.json"

    property var localEvents: []
    property var icsEvents: []
    property int eventsRevision: 0

    property var worldClockZones: ["Asia/Tokyo", "Europe/London", "America/New_York"]
    property var _zoneOffsets: ({})
    property int clocksRevision: 0
    property date now: new Date()

    // --- TickTick ICS subscription source (read-only, cache-first) ---
    property var ticktickUrls: []
    property var ticktickEvents: []
    property bool ticktickLoading: false
    property string ticktickLastError: ""
    property double ticktickUpdatedAt: 0
    property int ticktickRevision: 0
    property int _ticktickPending: 0
    property var _ticktickResults: []
    property var _ticktickSettled: []
    property string _ticktickFirstError: ""

    // --- Reminder bookkeeping (persisted, one day deep) ---
    readonly property string remindersPath: Quickshell.cacheDir + "/calendar-reminders.json"
    property var _reminderHandled: []
    property var _reminderPinned: []
    property bool _remindersReady: false

    readonly property var allEvents: (root.localEvents || []).concat(root.icsEvents || []).concat(root.ticktickEvents || [])

    Timer {
        interval: 1000
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: root.now = new Date()
    }

    // Re-query zoneinfo offsets every 30 minutes so DST boundaries stay exact.
    Timer {
        interval: 1800000
        repeat: true
        running: true
        onTriggered: root.refreshTimezoneOffsets()
    }

    Component.onCompleted: {
        root.refreshTimezoneOffsets()
        icsScanProcess.running = true
        if (ticktickCacheFile.loaded)
            root._adoptTicktickCache(ticktickCacheFile.text())
    }

    // Any event-table change (local edit, ICS load, TickTick import) asks for
    // a reminder scan one event-loop turn later, once bindings have settled.
    onEventsRevisionChanged: _reminderDebounceTimer.restart()

    // --- Event CRUD ---

    function eventsForDate(dateKey) {
        var key = String(dateKey || "")
        var list = root.allEvents
        var out = []
        for (var i = 0; i < list.length; i++) {
            if (list[i] && list[i].dateKey === key)
                out.push(list[i])
        }
        out.sort(function (a, b) {
            var ta = String(a.time || "99:99")
            var tb = String(b.time || "99:99")
            if (ta !== tb) return ta.localeCompare(tb)
            return String(a.title || "").localeCompare(String(b.title || ""))
        })
        return out
    }

    function eventCountForDate(dateKey) {
        var key = String(dateKey || "")
        var list = root.allEvents
        var count = 0
        for (var i = 0; i < list.length; i++) {
            if (list[i] && list[i].dateKey === key && !list[i].done)
                count++
        }
        return count
    }

    function hasEventsOnDate(dateKey) {
        var key = String(dateKey || "")
        var list = root.allEvents
        for (var i = 0; i < list.length; i++) {
            if (list[i] && list[i].dateKey === key)
                return true
        }
        return false
    }

    function addEvent(dateKey, title, timeStr) {
        var cleanTitle = String(title == null ? "" : title).trim()
        var cleanDate = String(dateKey || "").trim()
        if (cleanTitle === "" || cleanDate === "")
            return
        var cleanTime = String(timeStr == null ? "" : timeStr).trim()
        var next = (root.localEvents || []).slice(0)
        next.push({
            id: "ev-" + Date.now() + "-" + Math.floor(Math.random() * 10000),
            dateKey: cleanDate,
            time: cleanTime,
            title: cleanTitle,
            done: false,
            readOnly: false
        })
        root.localEvents = next
        root.eventsRevision++
        root._saveEvents()
    }

    function toggleEventDone(eventId) {
        var target = String(eventId || "")
        var next = (root.localEvents || []).slice(0)
        var changed = false
        for (var i = 0; i < next.length; i++) {
            if (next[i] && next[i].id === target) {
                next[i] = {
                    id: next[i].id,
                    dateKey: next[i].dateKey,
                    time: next[i].time,
                    title: next[i].title,
                    done: !next[i].done,
                    readOnly: false
                }
                changed = true
                break
            }
        }
        if (!changed) return
        root.localEvents = next
        root.eventsRevision++
        root._saveEvents()
    }

    function removeEvent(eventId) {
        var target = String(eventId || "")
        var next = []
        var changed = false
        var list = root.localEvents || []
        for (var i = 0; i < list.length; i++) {
            if (list[i] && list[i].id === target) {
                changed = true
                continue
            }
            next.push(list[i])
        }
        if (!changed) return
        root.localEvents = next
        root.eventsRevision++
        root._saveEvents()
    }

    function _saveEvents() {
        eventsFile.setText(JSON.stringify(root.localEvents || [], null, 2))
    }

    // --- World Clocks ---

    function addWorldClock(tz) {
        var clean = String(tz || "").trim()
        if (clean === "")
            return
        var list = (root.worldClockZones || []).slice(0)
        if (list.indexOf(clean) !== -1)
            return
        list.push(clean)
        root.worldClockZones = list
        root.clocksRevision++
        root._saveClocks()
        root.refreshTimezoneOffsets()
    }

    function removeWorldClock(tz) {
        var clean = String(tz || "").trim()
        var list = root.worldClockZones || []
        var next = []
        for (var i = 0; i < list.length; i++) {
            if (list[i] !== clean)
                next.push(list[i])
        }
        root.worldClockZones = next
        root.clocksRevision++
        root._saveClocks()
    }

    function _saveClocks() {
        clocksFile.setText(JSON.stringify(root.worldClockZones || [], null, 2))
    }

    // --- TickTick ICS subscriptions ---

    // Add one subscription URL. Returns whether it was accepted, so the caller
    // can keep the editor text when the value is refused (not http(s), or a
    // duplicate of a feed already held).
    function addTicktickUrl(url) {
        var clean = String(url == null ? "" : url).trim()
        if (!/^https?:\/\//i.test(clean))
            return false
        var next = (root.ticktickUrls || []).slice(0)
        if (next.indexOf(clean) !== -1)
            return false
        next.push(clean)
        root.ticktickUrls = next
        root.ticktickRevision++
        root._saveTicktickConfig()
        _ticktickChangedTimer.restart()
        return true
    }

    function removeTicktickUrl(url) {
        var target = String(url || "")
        var next = []
        var changed = false
        var list = root.ticktickUrls || []
        for (var i = 0; i < list.length; i++) {
            if (list[i] === target)
                changed = true
            else
                next.push(list[i])
        }
        if (!changed)
            return
        root.ticktickUrls = next
        root.ticktickRevision++
        root._saveTicktickConfig()
        _ticktickChangedTimer.restart()
    }

    // Fetch every configured feed now. Returns whether a request was started:
    // with no subscription there is nothing to fetch (and any adopted cache
    // rows are dropped, because the feed that produced them is gone).
    function refreshTicktick() {
        if (root.ticktickLoading)
            return false
        var urls = (root.ticktickUrls || []).slice(0)
        if (urls.length === 0) {
            if (root.ticktickEvents.length > 0) {
                root.ticktickEvents = []
                root.eventsRevision++
                root._persistTicktickCache()
            }
            root.ticktickUpdatedAt = 0
            root.ticktickLastError = ""
            return false
        }
        root.ticktickLoading = true
        root._ticktickPending = urls.length
        root._ticktickResults = []
        root._ticktickSettled = []
        root._ticktickFirstError = ""
        for (var i = 0; i < urls.length; i++)
            root._fetchTicktickFeed(urls[i], i)
        return true
    }

    // One feed fetch. Bounded so a stalled host cannot leave the source
    // loading forever; timeout and DONE can both fire for one request, so the
    // settled flag keeps each feed counted exactly once.
    function _fetchTicktickFeed(url, index) {
        root._ticktickSettled[index] = false
        var xhr = new XMLHttpRequest()
        xhr.timeout = 15000
        xhr.ontimeout = function () {
            root._ticktickFeedDone(index, null, Services.Tr.q("calendar.ticktick.timeout"))
        }
        xhr.onreadystatechange = function () {
            if (xhr.readyState !== XMLHttpRequest.DONE)
                return
            if (xhr.status === 200)
                root._ticktickFeedDone(index, xhr.responseText, "")
            else
                root._ticktickFeedDone(index, null, Services.Tr.q("calendar.ticktick.httpFailed", { status: xhr.status }))
        }
        try {
            xhr.open("GET", url)
            xhr.send()
        } catch (err) {
            root._ticktickFeedDone(index, null, Services.Tr.q("calendar.ticktick.requestFailed"))
        }
    }

    // Collect one finished feed; the last one completes the refresh. Partial
    // success replaces the event table with what did arrive (a feed that
    // fails keeps its rows only while every feed fails), and total failure
    // leaves the previous table and cache untouched.
    function _ticktickFeedDone(index, body, error) {
        if (root._ticktickSettled[index])
            return
        root._ticktickSettled[index] = true
        root._ticktickResults[index] = body
        if (error !== "" && root._ticktickFirstError === "")
            root._ticktickFirstError = error
        root._ticktickPending--
        if (root._ticktickPending > 0)
            return
        root.ticktickLoading = false
        var merged = []
        var succeeded = 0
        for (var i = 0; i < root._ticktickResults.length; i++) {
            if (root._ticktickResults[i] != null) {
                succeeded++
                merged = merged.concat(Logic.parseIcsEvents(root._ticktickResults[i]))
            }
        }
        if (succeeded === 0) {
            root.ticktickLastError = root._ticktickFirstError !== ""
                ? root._ticktickFirstError
                : Services.Tr.q("calendar.ticktick.requestFailed")
            console.warn("CalendarService: TickTick sync failed:", root.ticktickLastError)
            root._ticktickFirstError = ""
            return
        }
        root.ticktickEvents = Logic.normalizeImportedEvents(merged, "tt:")
        root.ticktickUpdatedAt = Date.now()
        root.ticktickLastError = succeeded < root._ticktickResults.length ? root._ticktickFirstError : ""
        root._ticktickFirstError = ""
        root.eventsRevision++
        root.ticktickRevision++
        root._persistTicktickCache()
        console.log("[Calendar] TickTick imported", root.ticktickEvents.length,
            "events from", succeeded, "feed(s)")
    }

    function _saveTicktickConfig() {
        ticktickConfigFile.setText(JSON.stringify({ urls: root.ticktickUrls || [] }))
        _ticktickChmodTimer.restart()
    }

    function _adoptTicktickConfig(text) {
        var parsed = null
        try {
            parsed = text ? JSON.parse(String(text)) : null
        } catch (e) {
            console.warn("[Calendar] unreadable ticktick.json:", e)
            return
        }
        var urls = []
        if (parsed && Array.isArray(parsed.urls)) {
            for (var i = 0; i < parsed.urls.length; i++) {
                var u = String(parsed.urls[i] || "").trim()
                if (/^https?:\/\//i.test(u) && urls.indexOf(u) === -1)
                    urls.push(u)
            }
        }
        root.ticktickUrls = urls
        root.ticktickRevision++
        // Config edits land inside a settings cascade, so the first refresh is
        // asked for one event-loop turn later (see ticktickChangedTimer).
        _ticktickFirstTimer.restart()
    }

    // Adopt the persisted event cache. Guarded so a late async load cannot
    // overwrite a reading a refresh already installed.
    function _adoptTicktickCache(text) {
        if (root.ticktickEvents.length > 0)
            return
        var parsed = null
        try {
            parsed = text ? JSON.parse(String(text)) : null
        } catch (e) {
            console.warn("[Calendar] unreadable ticktick-cache.json:", e)
            return
        }
        if (!parsed || !Array.isArray(parsed.events))
            return
        var events = Logic.normalizeImportedEvents(parsed.events, "tt:")
        if (events.length === 0)
            return
        root.ticktickEvents = events
        root.ticktickUpdatedAt = Number(parsed.updatedAt) || 0
        root.eventsRevision++
    }

    // Replace the whole cache record in one write, so a reader either sees
    // the previous complete record or the new one.
    function _persistTicktickCache() {
        ticktickCacheFile.setText(JSON.stringify({
            updatedAt: root.ticktickUpdatedAt,
            events: root.ticktickEvents || []
        }))
    }

    // --- Reminders ---

    function _reminderKey(ev) {
        return "t:" + String(ev.id || "") + "@" + String(ev.dateKey || "")
    }

    function _allDayNotifId(ev) {
        return "calendar-allday:" + String(ev.id || "") + "@" + String(ev.dateKey || "")
    }

    // Announce + pin scan over today's events. Timed events whose time has
    // arrived fire a one-shot bar notice; all-day events become sticky
    // notifications the user dismisses by hand. Each effect is recorded in
    // the persisted handled/pinned state, so a shell reload replays nothing
    // and yesterday's pins retire themselves.
    function refreshReminders() {
        if (!root._remindersReady)
            return false
        var todayKey = Logic.dateKeyFor(root.now.getFullYear(), root.now.getMonth() + 1, root.now.getDate())
        var nowMinutes = root.now.getHours() * 60 + root.now.getMinutes()
        var changed = false

        var keptHandled = Logic.pruneReminderKeys(root._reminderHandled, todayKey)
        if (keptHandled.length !== root._reminderHandled.length) {
            root._reminderHandled = keptHandled
            changed = true
        }

        var timed = Logic.dueTimedEvents(root.allEvents, todayKey, nowMinutes)
        for (var i = 0; i < timed.length; i++) {
            var ev = timed[i]
            var key = root._reminderKey(ev)
            if (root._reminderHandled.indexOf(key) !== -1)
                continue
            Services.TransientMessageService.announce(
                String(ev.title || ""),
                Services.Tr.q("calendar.reminderTimedBody", { time: String(ev.time || "") }),
                key)
            root._reminderHandled = root._reminderHandled.concat([key])
            changed = true
        }

        var desired = ({})
        var allday = Logic.allDayEvents(root.allEvents, todayKey)
        for (var j = 0; j < allday.length; j++)
            desired[root._allDayNotifId(allday[j])] = allday[j]

        var keptPinned = []
        for (var p = 0; p < (root._reminderPinned || []).length; p++) {
            var entry = root._reminderPinned[p]
            if (desired[entry.notifId]) {
                keptPinned.push(entry)
            } else {
                Services.NotificationService.removeHistory(entry.notifId)
                changed = true
            }
        }
        for (var nid in desired) {
            var held = false
            for (var q = 0; q < keptPinned.length; q++) {
                if (keptPinned[q].notifId === nid) {
                    held = true
                    break
                }
            }
            if (held)
                continue
            var wanted = desired[nid]
            Services.NotificationService.recordNotification({
                id: nid,
                appName: Services.Tr.q("calendar.appName"),
                summary: String(wanted.title || ""),
                body: Services.Tr.q("calendar.reminderAllDayBody", { date: todayKey }),
                appIcon: ""
            })
            Services.NotificationService.setSticky(nid, true)
            keptPinned.push({ notifId: nid, dateKey: todayKey })
            changed = true
        }
        root._reminderPinned = keptPinned

        if (changed)
            root._persistReminders()
        return true
    }

    function _persistReminders() {
        remindersFile.setText(JSON.stringify({
            handled: root._reminderHandled || [],
            pinned: root._reminderPinned || []
        }))
    }

    // Adopt the persisted reminder state; scans stay gated until this has run
    // (loaded or failed-empty) so a late adopt cannot re-fire what it records.
    function _adoptReminders(text) {
        var parsed = null
        try {
            parsed = text ? JSON.parse(String(text)) : null
        } catch (e) {
            console.warn("[Calendar] unreadable calendar-reminders.json:", e)
        }
        if (parsed) {
            if (Array.isArray(parsed.handled))
                root._reminderHandled = parsed.handled.filter(function(k) { return typeof k === "string" })
            if (Array.isArray(parsed.pinned))
                // Notification history does not survive a process restart, so
                // a persisted pin whose row is gone must re-inject on the
                // first scan instead of being treated as already showing. A
                // pin the user closed mid-session is dropped from history too,
                // but adopt only runs at construction, before any close.
                root._reminderPinned = parsed.pinned.filter(function(p) {
                    return p && typeof p.notifId === "string" && typeof p.dateKey === "string"
                        && Services.NotificationService.hasNotification(p.notifId)
                })
        }
        root._remindersReady = true
        _reminderFirstTimer.restart()
    }

    function refreshTimezoneOffsets() {
        if (tzOffsetProcess.running)
            return
        var zones = (root.worldClockZones || []).slice(0)
        for (var i = 0; i < Logic.WORLD_CLOCK_PRESETS.length; i++) {
            var p = Logic.WORLD_CLOCK_PRESETS[i].tz
            if (zones.indexOf(p) === -1)
                zones.push(p)
        }
        var script = "import json,sys; from datetime import datetime; from zoneinfo import ZoneInfo\n"
            + "now=datetime.now().astimezone()\n"
            + "out={}\n"
            + "for z in sys.argv[1:]:\n"
            + "  try:\n"
            + "    off=datetime.now(ZoneInfo(z)).utcoffset()\n"
            + "    out[z]=int(off.total_seconds()//60) if off is not None else 0\n"
            + "  except Exception: pass\n"
            + "print(json.dumps(out))\n"
        tzOffsetProcess.command = ["python3", "-c", script].concat(zones)
        Qt.callLater(function () {
            if (!tzOffsetProcess.running)
                tzOffsetProcess.running = true
        })
    }

    function worldClockEntry(tz, nowDate, isZh) {
        var preset = Logic.presetForTimezone(tz)
        var off = root._zoneOffsets[tz]
        var fmt = (off !== undefined && off !== null)
            ? Logic.formatWorldClock(nowDate, Number(off))
            : { timeText: "--:--", dayDelta: 0, diffLabel: "", utcLabel: "" }
        return {
            tz: tz,
            label: isZh ? preset.zh : preset.en,
            timeText: fmt.timeText,
            dayDelta: fmt.dayDelta,
            diffLabel: fmt.diffLabel,
            utcLabel: fmt.utcLabel
        }
    }

    // --- FileView persistence ---

    FileView {
        id: eventsFile
        path: root.eventsPath
        // External edits to the hand-editable events file apply without a
        // shell restart; own writes reload identical content, which only
        // re-reads the table and bumps the revision once.
        watchChanges: true
        onLoaded: {
            try {
                var parsed = JSON.parse(eventsFile.text())
                if (Array.isArray(parsed)) {
                    root.localEvents = parsed
                    root.eventsRevision++
                }
            } catch (e) {}
        }
        onLoadFailed: function (error) {
            if (error !== FileViewError.FileNotFound)
                console.warn("[Calendar] events load failed:", error)
        }
    }

    FileView {
        id: clocksFile
        path: root.clocksPath
        onLoaded: {
            try {
                var parsed = JSON.parse(clocksFile.text())
                if (Array.isArray(parsed)) {
                    root.worldClockZones = parsed
                    root.clocksRevision++
                    root.refreshTimezoneOffsets()
                }
            } catch (e) {}
        }
        onLoadFailed: function (error) {
            if (error !== FileViewError.FileNotFound)
                console.warn("[Calendar] clocks load failed:", error)
        }
    }

    // The TickTick subscription list. Loaded at construction; a missing file
    // is the valid unconfigured state.
    FileView {
        id: ticktickConfigFile
        path: root.ticktickConfigPath
        watchChanges: false
        onLoaded: root._adoptTicktickConfig(ticktickConfigFile.text())
        onLoadFailed: function (error) {
            if (error !== FileViewError.FileNotFound)
                console.warn("[Calendar] ticktick config load failed:", error)
            root._adoptTicktickConfig("")
        }
    }

    // The persisted TickTick event cache, adopted without waiting for the
    // network so the agenda never starts blank when a reading exists.
    FileView {
        id: ticktickCacheFile
        path: root.ticktickCachePath
        blockLoading: true
        watchChanges: false
        onLoaded: root._adoptTicktickCache(ticktickCacheFile.text())
        onLoadFailed: function (error) {
            if (error !== FileViewError.FileNotFound)
                console.warn("[Calendar] ticktick cache load failed:", error)
            root._adoptTicktickCache("")
        }
    }

    // The persisted reminder bookkeeping, adopted before the first scan so a
    // reload never replays notices the user already saw or pinned.
    FileView {
        id: remindersFile
        path: root.remindersPath
        blockLoading: true
        watchChanges: false
        onLoaded: root._adoptReminders(remindersFile.text())
        onLoadFailed: function (error) {
            if (error !== FileViewError.FileNotFound)
                console.warn("[Calendar] reminders load failed:", error)
            root._adoptReminders("")
        }
    }

    Process {
        id: tzOffsetProcess
        running: false
        command: ["true"]
        stdout: StdioCollector {
            onStreamFinished: {
                try {
                    var parsed = JSON.parse(text.trim())
                    if (parsed && typeof parsed === "object") {
                        root._zoneOffsets = parsed
                        root.clocksRevision++
                    }
                } catch (e) {}
            }
        }
        stderr: StdioCollector {}
    }

    // Optional read-only import of ~/.local/share/calendars/*.ics if present.
    Process {
        id: icsScanProcess
        running: false
        command: ["sh", "-c", "cat \"$HOME/.local/share/calendars\"/*.ics 2>/dev/null || true"]
        stdout: StdioCollector {
            onStreamFinished: {
                if (text.trim() !== "") {
                    root.icsEvents = Logic.parseIcsEvents(text)
                    root.eventsRevision++
                }
            }
        }
        stderr: StdioCollector {}
    }

    // TickTick refresh cadence: a short first attempt after the config lands,
    // then every 30 minutes. refreshTicktick() itself gates the no-feed and
    // already-loading cases, so these timers need no guards of their own.
    Timer {
        interval: 1800000
        repeat: true
        running: true
        onTriggered: root.refreshTicktick()
    }

    // First refresh shortly after construction, so a configured subscription
    // appears without waiting for the 30-minute tick.
    Timer {
        id: _ticktickFirstTimer
        interval: 1500
        repeat: false
        onTriggered: root.refreshTicktick()
    }

    // Subscription edits ask for one event-loop turn of settling before the
    // refresh reads the new list, mirroring the settings-cascade deferral.
    Timer {
        id: _ticktickChangedTimer
        interval: 0
        repeat: false
        onTriggered: root.refreshTicktick()
    }

    // Restrict the subscription config to owner-only access shortly after a
    // save lands (the write itself is asynchronous, hence the small delay).
    Timer {
        id: _ticktickChmodTimer
        interval: 500
        repeat: false
        onTriggered: {
            ticktickChmodProcess.command = ["chmod", "600", root.ticktickConfigPath]
            if (!ticktickChmodProcess.running)
                ticktickChmodProcess.running = true
        }
    }

    // Best-effort permission tightening for the credential-bearing config.
    Process {
        id: ticktickChmodProcess
        running: false
        command: ["true"]
        stdout: StdioCollector {}
        stderr: StdioCollector {}
    }

    // Reminder cadence: a first scan shortly after the persisted state lands,
    // a refresh one event-loop turn after any event-table change (so the scan
    // never reads a mid-cascade table), and a periodic sweep for due times
    // that arrive while the shell idles.
    Timer {
        interval: 30000
        repeat: true
        running: true
        onTriggered: root.refreshReminders()
    }

    Timer {
        id: _reminderFirstTimer
        interval: 1500
        repeat: false
        onTriggered: root.refreshReminders()
    }

    Timer {
        id: _reminderDebounceTimer
        interval: 0
        repeat: false
        onTriggered: root.refreshReminders()
    }
}
