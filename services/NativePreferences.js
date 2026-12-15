.pragma library
.import "ColorSchemeLogic.js" as Color
.import "SolarCalc.js" as Solar

// A bounded projection, not a settings.json transport. Only the host knows
// the writable keys and their typed values. Keep row order stable per page.
function project(s, tr, fonts, colors) {
    const a = s.appearance
    const groups = [a, s.bar, s.notifications]
    const defaults = [s.appearanceDefaults, s.barDefaults, s.notificationDefaults]
    const sections = ["appearance", "bar", "notifications"].map(k => tr.q("settings." + k))
    const rows = []
    let group = 0
    function q(k) { return tr.q("settings." + k) }
    function add(key, title, kind, values, labels, enabled, note) {
        const current = groups[group][key]
        const original = defaults[group][key]
        let value = values.indexOf(current)
        if (kind === "slider" && value < 0) {
            value = 0
            for (let i = 1; i < values.length; ++i)
                if (Math.abs(values[i] - current) < Math.abs(values[value] - current)) value = i
        }
        rows.push({group, key, title: q(title), kind, values, labels, value: Math.max(0, value),
                   reset: values.indexOf(original), changed: current !== original,
                   enabled: enabled !== false, note: note ? q(note) : ""})
    }
    function toggle(key, title, enabled, note) {
        add(key, title || key, "toggle", [false, true], ["", ""], enabled, note)
    }
    function slider(key, title, low, high, step, factor, suffix, enabled, note) {
        const values = [], labels = []
        for (let n = low; n <= high; n += step) {
            values.push(n / factor)
            labels.push(String(n) + (suffix || ""))
        }
        add(key, title, "slider", values, labels, enabled, note)
    }
    function choice(key, title, values, enabled, note) {
        add(key, title, "choice", values, values.map(v => q(title + "." + v)), enabled, note)
    }
    function font(key, title, choices) {
        const names = [""]
        for (const item of choices || [])
            if (item.value && names.length < 8192) names.push(String(item.value))
        if (a[key] && names.indexOf(a[key]) < 0) names.push(a[key])
        add(key, title, "choice", names, names.map(v => v || q("font.followSystem")))
    }
    function text(key, title, placeholder, enabled, note) {
        add(key, title, "text", [defaults[group][key]], [placeholder], enabled, note)
        rows[rows.length - 1].text = String(a[key])
    }

    choice("language", "language", ["auto", "zh", "en"])
    font("fontDefault", "font.ui", fonts.availableFontList)
    font("fontFixed", "font.mono", fonts.monospaceFontList)
    const maximum = Math.max(100, Math.round(s.fontScaleMaximum * 100))
    slider("fontDefaultScale", "font.uiScale", 80, maximum, 5, 100, "%")
    slider("fontFixedScale", "font.monoScale", 80, maximum, 5, 100, "%")
    text("wallpaperPath", "wallpaperPath", q("wallpaperPath.placeholder"))
    choice("wallpaperMode", "wallpaperMode", ["crop", "fit", "stretch", "tile", "center"])
    toggle("lockClockAutoPlacement")
    choice("colorScheme", "colorScheme", ["auto", "dark", "light"])
    const auto = a.colorScheme === "auto"
    choice("colorSchemeAutoMode", "autoMode", ["time", "location", "system"], auto, auto ? "" : "autoMode.blocked")
    const timed = auto && a.colorSchemeAutoMode === "time"
    const located = auto && a.colorSchemeAutoMode === "location"
    text("autoSunrise", "sunrise", "06:30", timed, timed ? "" : "autoTime.blocked")
    text("autoSunset", "sunset", "18:30", timed, timed ? "" : "autoTime.blocked")
    text("autoCity", "city", q("city.placeholder"), located, located ? "" : "autoLocation.blocked")
    text("autoLatitude", "latitude", "", located, located ? "" : "autoLocation.blocked")
    text("autoLongitude", "longitude", "", located, located ? "" : "autoLocation.blocked")
    slider("panelOpacity", "panelOpacity", 35, 100, 5, 100, "%")
    toggle("enableBlur")
    slider("blurSurfaceOpacity", "blurSurfaceOpacity", 0, 100, 5, 100, "%", a.enableBlur,
           a.enableBlur ? "" : "blurSurfaceOpacity.blocked")
    toggle("overviewBackground")
    toggle("overviewBackgroundSolid", "overviewBackgroundSolid", a.overviewBackground)
    slider("overviewBackgroundBlur", "overviewBlur", 0, 100, 5, 100, "%",
           a.overviewBackground && !a.overviewBackgroundSolid)
    slider("overviewBackgroundTint", "overviewTint", 0, 100, 5, 100, "%", a.overviewBackground)
    toggle("screenRoundedCorners")
    slider("screenCornerRadius", "screenCornerRadius", 0, 32, 1, 1, "", a.screenRoundedCorners)
    slider("glassHighlightIntensity", "glassHighlightIntensity", 0, 100, 5, 100, "%")
    slider("glassGlowIntensity", "glassGlowIntensity", 0, 100, 5, 100, "%")
    toggle("glassThemeAdaptive", "themeAdaptation")
    toggle("themeAdaptation", "themeColor")
    toggle("syncSystemTheme")
    toggle("syncAppThemes")
    toggle("terminalClearText")
    toggle("ripplePulseEnabled", "ripplePulse")
    toggle("flashGlowEnabled", "flashGlow")

    group = 1
    slider("height", "bar.height", 40, 64, 1, 1)
    choice("position", "bar.position", ["top", "bottom"])
    toggle("floating", "bar.floating")
    slider("floatingMargin", "bar.floatingMargin", 0, 24, 1, 1, "", s.bar.floating,
           s.bar.floating ? "" : "bar.floatingMargin.blocked")
    slider("cornerRadius", "bar.cornerRadius", 0, 24, 1, 1)
    toggle("autoHideFullscreen", "bar.autoHideFullscreen")

    group = 2
    toggle("dnd")
    slider("maxVisible", "maxVisible", 1, 8, 1, 1)
    const seconds = tr.q("common.seconds")
    for (const key of ["timeoutLow", "timeout", "timeoutCritical"])
        slider(key, key, key === "timeoutCritical" ? 0 : 2, 15, 1, .001, seconds, true,
               key === "timeoutCritical" ? "timeoutCritical.footer" : "")
    add("position", "notificationPosition", "choice", ["top-left", "top-right", "bottom-left", "bottom-right"],
        ["topLeft", "topRight", "bottomLeft", "bottomRight"].map(k => q("notificationPosition." + k)))
    return {sections, rows, colors, title: tr.q("context.shellSettings"), empty: q("noMatches"),
            placeholder: q("searchPlaceholder")}
}

// Reject a stale menu or drag, including a font enumeration that changed
// under the pointer. Only numeric selections are accepted on this channel.
function apply(s, model, row, value) {
    const field = model.rows[row]
    if (!field || !field.enabled) return false
    const domain = ["appearance", "bar", "notifications"][field.group]
    const defaults = [s.appearanceDefaults, s.barDefaults, s.notificationDefaults][field.group]
    if (value === -1)
        return s.resetCategorySetting(domain, field.key, defaults[field.key])
    if (field.kind === "text" || value < 0 || value >= field.values.length) return false
    const next = field.values[value]
    if (typeof next !== typeof defaults[field.key]) return false
    if (s[domain][field.key] !== next) {
        s[domain][field.key] = next
        s.save()
    }
    return true
}

// Explicit commits only. Reuse the full editor's validation and service
// entrypoints; neither a partial keystroke nor Escape leaves the renderer.
function commitText(s, wallpaper, location, model, row, input) {
    const f = model.rows[row]
    if (!f || !f.enabled || f.kind !== "text" || /[\x00-\x1f]/.test(input)) return false
    let next = input.trim()
    switch (f.key) {
    case "wallpaperPath":
        if (next) {
            wallpaper.changeWallpaper(next)
            return true
        }
        break
    case "autoSunrise":
    case "autoSunset":
        if (Color.parseTimeMinutes(next) < 0) return false
        next = Color.normalizeTimeString(next, f.text)
        break
    case "autoLatitude":
        if (!next || !Solar.isValidLatitude(Number(next))) return false
        break
    case "autoLongitude":
        if (!next || !Solar.isValidLongitude(Number(next))) return false
        break
    case "autoCity": break
    default: return false
    }
    if (next !== f.text) {
        s.appearance[f.key] = next
        s.save()
    }
    if (f.key === "autoCity") {
        location.clearError()
        location.geocodeCity(next)
    }
    return true
}
