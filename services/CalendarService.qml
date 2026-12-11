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

    // Events whose notification the user snoozed and whose time editor is
    // still open: scans leave them alone until the edit saves (or cancels,
    // which restores the notification). In-memory only, like the editor.
    property var _snoozedKeys: []

    // Local done/time overrides for imported (read-only) events, keyed by
    // event id: the subscription feed stays the source of newer titles, this
    // table only carries what the user changed here (complete, snooze time).
    readonly property string overridesPath: root.configDir + "/calendar-overrides.json"
    property var _eventOverrides: ({})

    // Icon carried by every calendar notification (absolute file URL, so the
    // card's icon resolution passes it through unchanged).
    readonly property string calendarIcon: Qt.resolvedUrl("../modules/lazerbar/icons/clock.svg").toString()

    // A calendar notification's snooze action asks the view layer to open the
    // calendar page with this event's time editor focused.
    signal snoozeRequested(string eventId, string dateKey)

    readonly property var allEvents: root._withOverrides((root.localEvents || []).concat(root.icsEvents || []).concat(root.ticktickEvents || []))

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
        root._clearSnooze(target)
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
        if (changed) {
            root.localEvents = next
            root.eventsRevision++
            root._saveEvents()
            return
        }
        // Imported event: flip through the override table instead.
        var ev = root._eventById(target)
        if (ev)
            root._setOverride(target, { done: !ev.done })
    }

    // Move one event to a new date/time (time "" means all-day). Local events
    // edit in place; imported events record dateKey/time overrides. False on
    // a malformed date/time or an unknown event.
    function setEventSchedule(eventId, dateKey, timeStr) {
        var target = String(eventId || "")
        var cleanDate = String(dateKey == null ? "" : dateKey).trim()
        var cleanTime = String(timeStr == null ? "" : timeStr).trim()
        if (!/^\d{4}-\d{2}-\d{2}$/.test(cleanDate))
            return false
        if (cleanTime !== "" && Logic.clockSeconds(cleanTime) < 0)
            return false
        var next = (root.localEvents || []).slice(0)
        for (var i = 0; i < next.length; i++) {
            if (next[i] && next[i].id === target) {
                next[i] = {
                    id: next[i].id,
                    dateKey: cleanDate,
                    time: cleanTime,
                    title: next[i].title,
                    done: next[i].done === true,
                    readOnly: false
                }
                root.localEvents = next
                root.eventsRevision++
                root._saveEvents()
                root._clearSnooze(target)
                return true
            }
        }
        if (root._eventById(target)) {
            root._setOverride(target, { dateKey: cleanDate, time: cleanTime })
            root._clearSnooze(target)
            return true
        }
        return false
    }

    // Time-only convenience over setEventSchedule, keeping the event's date.
    function setEventTime(eventId, timeStr) {
        var ev = root._eventById(String(eventId || ""))
        return ev ? root.setEventSchedule(eventId, ev.dateKey, timeStr) : false
    }

    // The effective (override-applied) event with this id, or null.
    function _eventById(eventId) {
        var target = String(eventId || "")
        var list = root.allEvents || []
        for (var i = 0; i < list.length; i++) {
            if (list[i] && String(list[i].id || "") === target)
                return list[i]
        }
        return null
    }

    // Apply the override table to a merged event list. Rows without an
    // override pass through untouched; overridden rows are rebuilt so the
    // feed's own objects are never mutated.
    function _withOverrides(list) {
        var overrides = root._eventOverrides || ({})
        var out = []
        for (var i = 0; i < (list || []).length; i++) {
            var ev = list[i]
            var o = ev ? overrides[String(ev.id || "")] : null
            if (!o) {
                out.push(ev)
                continue
            }
            out.push({
                id: ev.id,
                dateKey: o.dateKey !== undefined ? o.dateKey : ev.dateKey,
                time: o.time !== undefined ? o.time : (ev.time || ""),
                title: ev.title || "",
                done: o.done !== undefined ? o.done : ev.done === true,
                readOnly: ev.readOnly === true
            })
        }
        return out
    }

    // Merge one patch ({done} and/or {time}) into an event's override,
    // persist the table and refresh derived views.
    function _setOverride(eventId, patch) {
        var next = ({})
        for (var k in root._eventOverrides)
            next[k] = root._eventOverrides[k]
        var cur = next[eventId] ? JSON.parse(JSON.stringify(next[eventId])) : ({})
        for (var p in patch)
            cur[p] = patch[p]
        next[eventId] = cur
        root._eventOverrides = next
        root._persistOverrides()
        root.eventsRevision++
    }

    function _persistOverrides() {
        overridesFile.setText(JSON.stringify(root._eventOverrides || {}))
    }

    function _adoptOverrides(text) {
        var parsed = null
        try {
            parsed = text ? JSON.parse(String(text)) : null
        } catch (e) {
            console.warn("[Calendar] unreadable calendar-overrides.json:", e)
            return
        }
        if (!parsed || typeof parsed !== "object" || Array.isArray(parsed))
            return
        var clean = ({})
        for (var id in parsed) {
            var o = parsed[id]
            if (!o || typeof o !== "object")
                continue
            var entry = ({})
            if (o.done === true || o.done === false)
                entry.done = o.done
            if (typeof o.time === "string")
                entry.time = o.time
            if (typeof o.dateKey === "string" && /^\d{4}-\d{2}-\d{2}$/.test(o.dateKey))
                entry.dateKey = o.dateKey
            if (entry.done !== undefined || entry.time !== undefined || entry.dateKey !== undefined)
                clean[String(id)] = entry
        }
        root._eventOverrides = clean
        root.eventsRevision++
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
        var nowSeconds = root.now.getHours() * 3600 + root.now.getMinutes() * 60 + root.now.getSeconds()
        var changed = false

        var keptHandled = Logic.pruneReminderKeys(root._reminderHandled, todayKey)
        if (keptHandled.length !== root._reminderHandled.length) {
            root._reminderHandled = keptHandled
            changed = true
        }

        var timed = Logic.dueTimedEvents(root.allEvents, todayKey, nowSeconds)
        for (var i = 0; i < timed.length; i++) {
            var ev = timed[i]
            var key = root._reminderKey(ev)
            if (root._reminderHandled.indexOf(key) !== -1 || root._isSnoozed(ev))
                continue
            var nidTimed = root._timedNotifId(ev)
            var timedBody = Services.Tr.q("calendar.reminderTimedBody", { time: String(ev.time || "") })
            Services.NotificationService.recordNotification({
                id: nidTimed,
                appName: Services.Tr.q("calendar.appName"),
                summary: String(ev.title || ""),
                body: timedBody,
                appIcon: root.calendarIcon,
                actionsText: JSON.stringify(root._calendarActions())
            })
            root._registerCalendarActions(nidTimed, String(ev.id || ""), String(ev.dateKey || ""))
            root._showCalendarPopup(nidTimed, String(ev.title || ""), timedBody)
            root._reminderHandled = root._reminderHandled.concat([key])
            changed = true
        }

        // Timed notices of events completed through the agenda retire here
        // (the notification's own complete action clears its entry directly).
        var todayEvents = root.allEvents || []
        for (var d = 0; d < todayEvents.length; d++) {
            var doneEv = todayEvents[d]
            if (doneEv && doneEv.dateKey === todayKey && doneEv.done) {
                var doneNid = root._timedNotifId(doneEv)
                if (Services.NotificationService.hasNotification(doneNid))
                    Services.NotificationService.removeHistory(doneNid)
            }
        }

        var desired = ({})
        var allday = Logic.allDayEvents(root.allEvents, todayKey)
        for (var j = 0; j < allday.length; j++) {
            if (!root._isSnoozed(allday[j]))
                desired[root._allDayNotifId(allday[j])] = allday[j]
        }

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
                appIcon: root.calendarIcon,
                actionsText: JSON.stringify(root._calendarActions())
            })
            root._registerCalendarActions(nid, String(wanted.id || ""), String(wanted.dateKey || ""))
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

    function _timedNotifId(ev) {
        return "calendar-notif:" + String(ev.id || "") + "@" + String(ev.dateKey || "")
    }

    // The two actions every calendar notification carries, in display order.
    function _calendarActions() {
        return [
            { identifier: "complete", text: Services.Tr.q("calendar.actionComplete") },
            { identifier: "snooze", text: Services.Tr.q("calendar.actionSnooze") }
        ]
    }

    // Wire one synthesized calendar notification's actions back to the event
    // they belong to; resolution happens at tap time, not injection time, so
    // an event edited since still completes/snoozes the right row.
    function _registerCalendarActions(notifId, evId, dateKey) {
        Services.NotificationService.registerSyntheticActions(notifId, {
            complete: function () { root._handleCalendarComplete(evId, dateKey) },
            snooze: function () { root._handleCalendarSnooze(evId, dateKey) }
        })
    }

    // Show one calendar popup through the same gates the D-Bus path uses
    // (suppressed/DND record silently, cap evicts the oldest popup).
    function _showCalendarPopup(notifId, summary, body) {
        var ns = Services.NotificationService
        if (ns.popupSuppressed || ns.dndEnabled)
            return
        if (ns.popupList.count >= Services.SettingsService.notifications.maxVisible)
            ns.removeNotification(ns.popupList.get(0).notifId)
        ns.popupList.append({
            notifId: notifId,
            appName: Services.Tr.q("calendar.appName"),
            summary: summary,
            body: body,
            icon: root.calendarIcon,
            timestamp: Date.now(),
            actionsJson: JSON.stringify(root._calendarActions())
        })
    }

    // The effective event matching id+date, or null when it no longer exists.
    function _findEvent(evId, dateKey) {
        var list = root.allEvents || []
        for (var i = 0; i < list.length; i++) {
            if (list[i] && String(list[i].id || "") === evId
                    && String(list[i].dateKey || "") === dateKey)
                return list[i]
        }
        return null
    }

    // Drop an event's reminder bookkeeping (handled key + pin) and persist.
    function _forgetReminderState(evId, dateKey) {
        var key = "t:" + evId + "@" + dateKey
        var nid = "calendar-allday:" + evId + "@" + dateKey
        var changed = false
        var handled = (root._reminderHandled || []).filter(function(k) { return k !== key })
        if (handled.length !== (root._reminderHandled || []).length) {
            root._reminderHandled = handled
            changed = true
        }
        var pinned = (root._reminderPinned || []).filter(function(e) { return e.notifId !== nid })
        if (pinned.length !== (root._reminderPinned || []).length) {
            root._reminderPinned = pinned
            changed = true
        }
        if (changed)
            root._persistReminders()
    }

    // Card removal is deferred past the exit fling: deleting the history row
    // synchronously inside the action handler destroys the delegate before
    // its requestClose fade (MotionTokens.notificationFlingFade, 600ms) can
    // play. 650ms covers the fling plus a frame; the center delegate removes
    // its own row at fling end, making the deferred call a no-op there.
    property Timer _removalTimer: Timer {
        interval: 650
        repeat: false
        onTriggered: root._flushPendingRemovals()
    }

    property var _pendingRemovals: []

    function _queueNotificationRemoval(notifId) {
        if (root._pendingRemovals.indexOf(notifId) === -1)
            root._pendingRemovals = root._pendingRemovals.concat([notifId])
        _removalTimer.restart()
    }

    function _flushPendingRemovals() {
        var ids = root._pendingRemovals || []
        root._pendingRemovals = []
        for (var i = 0; i < ids.length; i++)
            Services.NotificationService.removeHistory(ids[i])
    }

    // "完成" action: mark the event done (locally or by override) and clear
    // every notification it owns. Safe to fire repeatedly.
    function _handleCalendarComplete(evId, dateKey) {
        root._clearSnooze(evId)
        var ev = root._findEvent(evId, dateKey)
        console.log("[Calendar] complete action", evId, dateKey, "found=", ev !== null, "done=", ev ? ev.done : "?")
        if (ev && !ev.done) {
            var isLocal = false
            var locals = root.localEvents || []
            for (var i = 0; i < locals.length; i++) {
                if (locals[i] && String(locals[i].id || "") === evId)
                    isLocal = true
            }
            if (isLocal)
                root.toggleEventDone(evId)
            else
                root._setOverride(evId, { done: true })
        }
        root._queueNotificationRemoval("calendar-notif:" + evId + "@" + dateKey)
        root._queueNotificationRemoval("calendar-allday:" + evId + "@" + dateKey)
        root._forgetReminderState(evId, dateKey)
    }

    // "推迟提醒" action: clear the notification now, suppress rescans while
    // the time editor is open, and ask the view layer to open that editor —
    // the user picks the new time there. Saving a time (setEventTime) or
    // completing the event lifts the suppression; cancelling the edit
    // (cancelSnooze) restores the notification on the next scan.
    function _handleCalendarSnooze(evId, dateKey) {
        root._queueNotificationRemoval("calendar-notif:" + evId + "@" + dateKey)
        root._queueNotificationRemoval("calendar-allday:" + evId + "@" + dateKey)
        root._forgetReminderState(evId, dateKey)
        var key = "s:" + evId + "@" + dateKey
        if (root._snoozedKeys.indexOf(key) === -1)
            root._snoozedKeys = root._snoozedKeys.concat([key])
        root.snoozeRequested(evId, dateKey)
    }

    function _snoozeKeyFor(ev) {
        return "s:" + String(ev.id || "") + "@" + String(ev.dateKey || "")
    }

    function _isSnoozed(ev) {
        return root._snoozedKeys.indexOf(root._snoozeKeyFor(ev)) !== -1
    }

    // Lift snooze suppression for one event id (any date suffix).
    function _clearSnooze(eventId) {
        var prefix = "s:" + String(eventId || "") + "@"
        var kept = (root._snoozedKeys || []).filter(function(k) {
            return String(k).indexOf(prefix) !== 0
        })
        if (kept.length !== (root._snoozedKeys || []).length)
            root._snoozedKeys = kept
    }

    // The time editor closed without saving: the notification comes back.
    function cancelSnooze(eventId) {
        root._clearSnooze(eventId)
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

    // The local done/time overrides for imported events, adopted at
    // construction so the agenda and the reminder scan see effective values.
    FileView {
        id: overridesFile
        path: root.overridesPath
        watchChanges: false
        onLoaded: root._adoptOverrides(overridesFile.text())
        onLoadFailed: function (error) {
            if (error !== FileViewError.FileNotFound)
                console.warn("[Calendar] overrides load failed:", error)
            root._adoptOverrides("")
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
