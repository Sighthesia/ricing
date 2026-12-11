.pragma library

// Pure calendar, 1900-2100 Chinese lunar date, statutory holiday/festival,
// ICS event parsing, and world clock preset helpers.

// Standard 1900-2100 Chinese lunar calendar bitmask table (201 years).
// Bits 0..3: leap month (0 if none); Bits 4..15: 12 months (1=30d, 0=29d); Bit 16: leap month days (1=30d, 0=29d).
var LUNAR_INFO = [
    0x04bd8,0x04ae0,0x0a570,0x054d5,0x0d260,0x0d950,0x16554,0x056a0,0x09ad0,0x055d2,
    0x04ae0,0x0a5b6,0x0a4d0,0x0d250,0x1d255,0x0b540,0x0d6a0,0x0ada2,0x095b0,0x14977,
    0x04970,0x0a4b0,0x0b4b5,0x06a50,0x06d40,0x1ab54,0x02b60,0x09570,0x052f2,0x04970,
    0x06566,0x0d4a0,0x0ea50,0x06e95,0x05ad0,0x02b60,0x186e3,0x092e0,0x1c8d7,0x0c950,
    0x0d4a0,0x1d8a6,0x0b550,0x056a0,0x1a5b4,0x025d0,0x092d0,0x0d2b2,0x0a950,0x0b557,
    0x06ca0,0x0b550,0x15355,0x04da0,0x0a5b0,0x14573,0x052b0,0x0a9a8,0x0e950,0x06aa0,
    0x0aea6,0x0ab50,0x04b60,0x0aae4,0x0a570,0x05260,0x0f263,0x0d950,0x05b57,0x056a0,
    0x096d0,0x04dd5,0x04ad0,0x0a4d0,0x0d4d4,0x0d250,0x0d558,0x0b540,0x0b6a0,0x195a6,
    0x095b0,0x049b0,0x0a974,0x0a4b0,0x0b27a,0x06a50,0x06d40,0x0af46,0x0ab60,0x09570,
    0x04af5,0x04970,0x064b0,0x074a3,0x0ea50,0x06b58,0x055c0,0x0ab60,0x096d5,0x092e0,
    0x0c960,0x0d954,0x0d4a0,0x0da50,0x07552,0x056a0,0x0abb7,0x025d0,0x092d0,0x0cab5,
    0x0a950,0x0b4a0,0x0baa4,0x0ad50,0x055d9,0x04ba0,0x0a5b0,0x15176,0x052b0,0x0a930,
    0x07954,0x06aa0,0x0ad50,0x05b52,0x04b60,0x0a6e6,0x0a4e0,0x0d260,0x0ea65,0x0d530,
    0x05aa0,0x076a3,0x096d0,0x04afb,0x04ad0,0x0a4d0,0x1d0b6,0x0d250,0x0d520,0x0dd45,
    0x0b5a0,0x056d0,0x055b2,0x049b0,0x0a577,0x0a4b0,0x0aa50,0x1b255,0x06d20,0x0ada0,
    0x14b63,0x09370,0x049f8,0x04970,0x064b0,0x168a6,0x0ea50,0x06b20,0x1a6c4,0x0aae0,
    0x0a2e0,0x0d2e3,0x0c960,0x0d557,0x0d4a0,0x0da50,0x05d55,0x056a0,0x0a6d0,0x055d4,
    0x052d0,0x0a9b8,0x0a950,0x0b4a0,0x0b6a6,0x0ad50,0x055a0,0x0aba4,0x0a5b0,0x052b0,
    0x0b273,0x06930,0x07337,0x06aa0,0x0ad50,0x14b55,0x04b60,0x0a570,0x054e4,0x0d160,
    0x0e968,0x0d520,0x0daa0,0x16aa6,0x056d0,0x04ae0,0x0a9d4,0x0a2d0,0x0d150,0x0f252,
    0x0d520
]

var LUNAR_MONTHS = ["正", "二", "三", "四", "五", "六", "七", "八", "九", "十", "冬", "腊"]
var LUNAR_DAYS = [
    "初一","初二","初三","初四","初五","初六","初七","初八","初九","初十",
    "十一","十二","十三","十四","十五","十六","十七","十八","十九","二十",
    "廿一","廿二","廿三","廿四","廿五","廿六","廿七","廿八","廿九","三十"
]

var WORLD_CLOCK_PRESETS = [
    { tz: "Asia/Tokyo", zh: "东京", en: "Tokyo" },
    { tz: "Asia/Seoul", zh: "首尔", en: "Seoul" },
    { tz: "Asia/Singapore", zh: "新加坡", en: "Singapore" },
    { tz: "Asia/Hong_Kong", zh: "香港", en: "Hong Kong" },
    { tz: "Australia/Sydney", zh: "悉尼", en: "Sydney" },
    { tz: "Asia/Dubai", zh: "迪拜", en: "Dubai" },
    { tz: "Europe/Berlin", zh: "柏林", en: "Berlin" },
    { tz: "Europe/London", zh: "伦敦", en: "London" },
    { tz: "UTC", zh: "UTC", en: "UTC" },
    { tz: "America/New_York", zh: "纽约", en: "New York" },
    { tz: "America/Chicago", zh: "芝加哥", en: "Chicago" },
    { tz: "America/Los_Angeles", zh: "洛杉矶", en: "Los Angeles" }
]

function pad2(n) {
    return n < 10 ? "0" + n : String(n)
}

function dateKeyFor(year, month, day) {
    return String(year) + "-" + pad2(month) + "-" + pad2(day)
}

function _lunarYearDays(y) {
    var sum = 348
    var info = LUNAR_INFO[y - 1900]
    for (var mask = 0x8000; mask > 0x8; mask >>= 1)
        sum += (info & mask) ? 1 : 0
    return sum + _leapDays(y)
}

function _leapMonth(y) {
    return LUNAR_INFO[y - 1900] & 0xf
}

function _leapDays(y) {
    if (_leapMonth(y))
        return (LUNAR_INFO[y - 1900] & 0x10000) ? 30 : 29
    return 0
}

function _monthDays(y, m) {
    return (LUNAR_INFO[y - 1900] & (0x10000 >> m)) ? 30 : 29
}

function solarToLunar(year, month, day) {
    if (year < 1900 || year > 2100)
        return null
    var baseMs = Date.UTC(1900, 0, 31)
    var targetMs = Date.UTC(year, month - 1, day)
    var offset = Math.round((targetMs - baseMs) / 86400000)
    if (offset < 0)
        return null

    var lunarYear = 1900
    var temp = 0
    for (lunarYear = 1900; lunarYear <= 2100 && offset > 0; lunarYear++) {
        temp = _lunarYearDays(lunarYear)
        if (offset < temp)
            break
        offset -= temp
    }

    var leap = _leapMonth(lunarYear)
    var isLeap = false
    var lunarMonth = 1
    for (lunarMonth = 1; lunarMonth <= 12 && offset > 0; lunarMonth++) {
        if (leap > 0 && lunarMonth === (leap + 1) && !isLeap) {
            --lunarMonth
            isLeap = true
            temp = _leapDays(lunarYear)
        } else {
            temp = _monthDays(lunarYear, lunarMonth)
        }
        if (isLeap && lunarMonth === (leap + 1))
            isLeap = false
        if (offset < temp)
            break
        offset -= temp
    }
    if (offset === 0 && leap > 0 && lunarMonth === leap + 1) {
        if (isLeap) {
            isLeap = false
        } else {
            isLeap = true
            --lunarMonth
        }
    }
    if (offset < 0) {
        offset += temp
        --lunarMonth
    }
    var lunarDay = offset + 1
    var monthLen = isLeap ? _leapDays(lunarYear) : _monthDays(lunarYear, lunarMonth)
    var mName = (isLeap ? "闰" : "") + LUNAR_MONTHS[lunarMonth - 1] + "月"
    var dName = LUNAR_DAYS[Math.max(0, Math.min(29, lunarDay - 1))]
    return {
        year: lunarYear,
        month: lunarMonth,
        day: lunarDay,
        isLeap: isLeap,
        isLastDayOfYear: !isLeap && lunarMonth === 12 && lunarDay === monthLen,
        monthName: mName,
        dayName: dName,
        shortLabel: lunarDay === 1 ? mName : dName,
        fullLabel: mName + dName
    }
}

function qingmingDay(year) {
    if (year >= 2000 && year <= 2099) {
        var y = year % 100
        return Math.floor(y * 0.2422 + 4.81) - Math.floor((y - 1) / 4)
    }
    return 5
}

// Return holiday/festival info for a solar date (Chinese statutory + traditional + international).
function holidayForDate(year, month, day, isZh) {
    var lunar = solarToLunar(year, month, day)
    if (lunar) {
        if (lunar.isLastDayOfYear)
            return { name: isZh ? "除夕" : "Lunar Eve", statutory: true }
        if (!lunar.isLeap) {
            if (lunar.month === 1 && lunar.day === 1)
                return { name: isZh ? "春节" : "Spring Fest", statutory: true }
            if (lunar.month === 1 && lunar.day === 15)
                return { name: isZh ? "元宵" : "Lantern", statutory: false }
            if (lunar.month === 5 && lunar.day === 5)
                return { name: isZh ? "端午" : "Dragon Boat", statutory: true }
            if (lunar.month === 7 && lunar.day === 7)
                return { name: isZh ? "七夕" : "Qixi", statutory: false }
            if (lunar.month === 8 && lunar.day === 15)
                return { name: isZh ? "中秋" : "Mid-Autumn", statutory: true }
            if (lunar.month === 9 && lunar.day === 9)
                return { name: isZh ? "重阳" : "Double 9th", statutory: false }
            if (lunar.month === 12 && lunar.day === 8)
                return { name: isZh ? "腊八" : "Laba", statutory: false }
        }
    }
    if (month === 4 && day === qingmingDay(year))
        return { name: isZh ? "清明" : "Qingming", statutory: true }
    if (month === 1 && day === 1)
        return { name: isZh ? "元旦" : "New Year", statutory: true }
    if (month === 5 && day === 1)
        return { name: isZh ? "劳动节" : "Labor Day", statutory: true }
    if (month === 10 && day === 1)
        return { name: isZh ? "国庆节" : "National Day", statutory: true }
    if (month === 2 && day === 14)
        return { name: isZh ? "情人节" : "Valentine's", statutory: false }
    if (month === 6 && day === 1)
        return { name: isZh ? "儿童节" : "Children's", statutory: false }
    if (month === 12 && day === 25)
        return { name: isZh ? "圣诞节" : "Christmas", statutory: false }
    return null
}

// Build a 42-cell Monday-first month grid with lunar labels and holiday badges.
function buildMonthGrid(year, month, todayKey, isZh) {
    var first = new Date(year, month - 1, 1)
    var firstDow = (first.getDay() + 6) % 7 // Monday = 0 .. Sunday = 6
    var startDate = new Date(year, month - 1, 1 - firstDow)
    var cells = []
    for (var i = 0; i < 42; i++) {
        var d = new Date(startDate.getFullYear(), startDate.getMonth(), startDate.getDate() + i)
        var y = d.getFullYear()
        var m = d.getMonth() + 1
        var day = d.getDate()
        var key = dateKeyFor(y, m, day)
        var lunar = solarToLunar(y, m, day)
        var hol = holidayForDate(y, m, day, isZh)
        var dow = d.getDay()
        cells.push({
            year: y,
            month: m,
            day: day,
            dateKey: key,
            inMonth: (y === year && m === month),
            isToday: key === todayKey,
            isWeekend: dow === 0 || dow === 6,
            lunarShort: lunar ? lunar.shortLabel : "",
            lunarFull: lunar ? lunar.fullLabel : "",
            holidayName: hol ? hol.name : "",
            isStatutory: !!(hol && hol.statutory)
        })
    }
    return cells
}

// Undo iCalendar text escaping (\, \; \\ and the \n newline). The newline
// becomes a space: agenda titles are single-line.
function _icsUnescape(text) {
    return String(text || "")
        .replace(/\\n|\\N/g, " ")
        .replace(/\\,/g, ",")
        .replace(/\\;/g, ";")
        .replace(/\\\\/g, "\\")
        .trim()
}

// Resolve one ICS date-time value to a local { key, time }. A trailing Z marks
// UTC and converts to local wall time; a TZID parameter value (or a floating
// time) is taken as written — the feed's zone is the user's zone in practice,
// and converting zones without a tz database would only invent precision.
function _icsDateParts(value) {
    var m = /^(\d{4})(\d{2})(\d{2})(?:T(\d{2})(\d{2})(\d{2})?)?/.exec(String(value || ""))
    if (!m)
        return null
    var hasTime = !!(m[4] && m[5])
    var sec = m[6] ? parseInt(m[6], 10) : 0
    function fmt(h, mi, s) {
        return s > 0 ? (pad2(h) + ":" + pad2(mi) + ":" + pad2(s)) : (pad2(h) + ":" + pad2(mi))
    }
    if (/Z$/i.test(String(value || "").trim())) {
        var utc = new Date(Date.UTC(parseInt(m[1], 10), parseInt(m[2], 10) - 1,
            parseInt(m[3], 10), hasTime ? parseInt(m[4], 10) : 0,
            hasTime ? parseInt(m[5], 10) : 0, sec))
        return {
            key: dateKeyFor(utc.getFullYear(), utc.getMonth() + 1, utc.getDate()),
            time: hasTime ? fmt(utc.getHours(), utc.getMinutes(), utc.getSeconds()) : ""
        }
    }
    return {
        key: m[1] + "-" + m[2] + "-" + m[3],
        time: hasTime ? fmt(parseInt(m[4], 10), parseInt(m[5], 10), sec) : ""
    }
}

// Parse VEVENT blocks (and VTODO blocks, whose DUE stands in for DTSTART) from
// .ics text. A RECURRENCE-ID joins the id, so expanded recurring instances of
// one UID stay distinct events instead of collapsing onto each other.
function parseIcsEvents(icsText) {
    var raw = String(icsText == null ? "" : icsText).replace(/\r\n[ \t]/g, "").replace(/\r\n/g, "\n")
    var parts = raw.split(/BEGIN:(VEVENT|VTODO)/)
    var out = []
    for (var i = 1; i + 1 < parts.length; i += 2) {
        var kind = parts[i]
        var endAt = parts[i + 1].indexOf("END:" + kind)
        var body = endAt >= 0 ? parts[i + 1].substring(0, endAt) : parts[i + 1]
        var lines = body.split("\n")
        var summary = ""
        var dtstart = ""
        var due = ""
        var uid = ""
        var recurrenceId = ""
        var status = ""
        for (var l = 0; l < lines.length; l++) {
            var line = lines[l].trim()
            var colon = line.indexOf(":")
            if (colon <= 0)
                continue
            var name = line.substring(0, colon).split(";")[0].toUpperCase()
            var value = line.substring(colon + 1).trim()
            if (name === "SUMMARY")
                summary = _icsUnescape(value)
            else if (name === "DTSTART")
                dtstart = value
            else if (name === "DUE")
                due = value
            else if (name === "UID")
                uid = value
            else if (name === "RECURRENCE-ID")
                recurrenceId = value
            else if (name === "STATUS")
                status = value.toUpperCase()
        }
        if (status === "CANCELLED")
            continue
        var when = _icsDateParts(dtstart !== "" ? dtstart : due)
        if (!when || summary === "")
            continue
        var idBase = uid || (when.key + ":" + summary)
        out.push({
            id: "ics:" + idBase + (recurrenceId !== "" ? ("@" + recurrenceId) : ""),
            dateKey: when.key,
            time: when.time,
            title: summary,
            done: kind === "VTODO" && status === "COMPLETED",
            readOnly: true
        })
    }
    return out
}

// Sanitize and dedupe an imported event list under one id namespace: rows
// without a dateKey/title are dropped, ids are re-prefixed (an id already in
// the namespace is kept, so a persisted cache re-adopts unchanged), and the
// first row wins per id.
function normalizeImportedEvents(list, prefix) {
    var ns = String(prefix || "ics:")
    var out = []
    var seen = ({})
    for (var i = 0; i < (list || []).length; i++) {
        var ev = list[i]
        if (!ev || typeof ev !== "object")
            continue
        var key = String(ev.dateKey || "")
        var title = String(ev.title || "")
        if (key === "" || title === "")
            continue
        var id = String(ev.id || "")
        if (id.indexOf(ns) !== 0)
            id = ns + (id.indexOf("ics:") === 0 ? id.substring(4) : id)
        if (id === ns || seen[id])
            continue
        seen[id] = true
        out.push({
            id: id,
            dateKey: key,
            time: String(ev.time || ""),
            title: title,
            done: ev.done === true,
            readOnly: true
        })
    }
    return out
}

// "HH:mm" -> minutes since midnight, or -1 when the value carries no time
// (all-day events store an empty time, so this doubles as the all-day test).
function clockMinutes(timeStr) {
    var m = /^(\d{1,2}):(\d{2})$/.exec(String(timeStr || "").trim())
    return m ? (parseInt(m[1], 10) * 60 + parseInt(m[2], 10)) : -1
}

// "HH:mm" or "HH:mm:ss" -> seconds since midnight (a missing seconds segment
// reads as :00), or -1 when the value carries no valid time.
function clockSeconds(timeStr) {
    var m = /^(\d{1,2}):(\d{2})(?::(\d{2}))?$/.exec(String(timeStr || "").trim())
    if (!m)
        return -1
    var h = parseInt(m[1], 10), mi = parseInt(m[2], 10), s = m[3] ? parseInt(m[3], 10) : 0
    if (h > 23 || mi > 59 || s > 59)
        return -1
    return h * 3600 + mi * 60 + s
}

// Today's timed, unfinished events whose time has arrived (nowSeconds is
// seconds since midnight). All-day events are excluded: they pin instead.
function dueTimedEvents(events, todayKey, nowSeconds) {
    var out = []
    var list = events || []
    for (var i = 0; i < list.length; i++) {
        var ev = list[i]
        if (!ev || ev.dateKey !== todayKey || ev.done)
            continue
        var at = clockSeconds(ev.time)
        if (at >= 0 && at <= nowSeconds)
            out.push(ev)
    }
    return out
}

// Today's all-day (time-less), unfinished events.
function allDayEvents(events, todayKey) {
    var out = []
    var list = events || []
    for (var i = 0; i < list.length; i++) {
        var ev = list[i]
        if (ev && ev.dateKey === todayKey && !ev.done && clockMinutes(ev.time) < 0)
            out.push(ev)
    }
    return out
}

// Reminder bookkeeping keys embed their event date after the last "@";
// drop the ones from before today so the persisted state stays one day deep.
function pruneReminderKeys(keys, todayKey) {
    var out = []
    var list = keys || []
    for (var i = 0; i < list.length; i++) {
        var key = String(list[i] || "")
        var at = key.lastIndexOf("@")
        if (key !== "" && (at < 0 || key.substring(at + 1) >= todayKey))
            out.push(key)
    }
    return out
}

function presetForTimezone(tz) {
    for (var i = 0; i < WORLD_CLOCK_PRESETS.length; i++) {
        if (WORLD_CLOCK_PRESETS[i].tz === tz)
            return WORLD_CLOCK_PRESETS[i]
    }
    var parts = String(tz || "").split("/")
    var fallback = parts[parts.length - 1].replace(/_/g, " ")
    return { tz: tz, zh: fallback, en: fallback }
}

// Compute live HH:mm, day delta (-1/0/+1), and offset diff from cached UTC offset minutes.
function formatWorldClock(nowDate, targetOffsetMin) {
    var localOffsetMin = -nowDate.getTimezoneOffset()
    var diffMin = targetOffsetMin - localOffsetMin
    var shifted = new Date(nowDate.getTime() + diffMin * 60000)
    var hh = pad2(shifted.getHours())
    var mm = pad2(shifted.getMinutes())
    var localDay = Date.UTC(nowDate.getFullYear(), nowDate.getMonth(), nowDate.getDate())
    var targetDay = Date.UTC(shifted.getFullYear(), shifted.getMonth(), shifted.getDate())
    var dayDelta = Math.round((targetDay - localDay) / 86400000)
    var diffHours = diffMin / 60
    var diffSign = diffHours >= 0 ? "+" : ""
    var diffLabel = Number.isInteger(diffHours)
        ? (diffSign + diffHours + "h")
        : (diffSign + diffHours.toFixed(1) + "h")
    var utcHours = targetOffsetMin / 60
    var utcSign = utcHours >= 0 ? "+" : ""
    var utcLabel = "UTC" + utcSign + (Number.isInteger(utcHours) ? utcHours : utcHours.toFixed(1))
    return {
        timeText: hh + ":" + mm,
        dayDelta: dayDelta,
        diffLabel: diffLabel,
        utcLabel: utcLabel
    }
}
