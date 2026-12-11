pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Io
import "calendar/CalendarLogic.js" as Logic

// Local calendar agenda (persisted JSON + optional read-only .ics import) and
// DST-aware multi-timezone world clocks powered by Python zoneinfo offsets.
Singleton {
    id: root

    readonly property string configDir: (Quickshell.env("HOME") || "") + "/.config/afloat"
    readonly property string eventsPath: root.configDir + "/calendar-events.json"
    readonly property string clocksPath: root.configDir + "/world-clocks.json"

    property var localEvents: []
    property var icsEvents: []
    property int eventsRevision: 0

    property var worldClockZones: ["Asia/Tokyo", "Europe/London", "America/New_York"]
    property var _zoneOffsets: ({})
    property int clocksRevision: 0
    property date now: new Date()

    readonly property var allEvents: (root.localEvents || []).concat(root.icsEvents || [])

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
    }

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
}
