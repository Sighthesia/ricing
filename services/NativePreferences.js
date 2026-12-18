.pragma library
.import "ColorSchemeLogic.js" as Color
.import "SolarCalc.js" as Solar
.import "WidgetSettingsRegistry.js" as Widgets

// A bounded projection, not a settings.json transport. Only the host knows
// the writable keys and their typed values. Keep row order stable per page.
function domainDefaults(s, domain) {
    switch (domain) {
    case "appearance": return s.appearanceDefaults
    case "bar": return s.barDefaults
    case "notifications": return s.notificationDefaults
    case "controls": return { volumeStep: 0.05, brightnessStep: 0.05 }
    case "power": return s.powerDefaults || { lidScreenOff: true, chargeLimitPercent: 0 }
    case "media": return { pinnedSource: "" }
    case "tray": return { pinnedIds: "" }
    default: return null
    }
}

function defaultForField(s, field) {
    if (!field)
        return undefined
    if (field.scope === "domain") {
        const defaults = domainDefaults(s, field.domain)
        return defaults ? defaults[field.settingKey] : undefined
    }
    return Widgets.defaults(field.widgetId)[field.settingKey]
}

function widgetCurrent(s, widgetId, instanceKey, settingKey) {
    const original = Widgets.defaults(widgetId)[settingKey]
    const object = s.widgetSettingsObject(widgetId, instanceKey || "")
    if (object && object[settingKey] !== undefined && object[settingKey] !== null)
        return object[settingKey]
    return original
}

function writeField(s, field, value) {
    if (field.scope === "widget") {
        const key = Widgets.settingsKey(field.widgetId) || field.widgetId
        const object = s.widgetSettings ? s.widgetSettings[key] : null
        if (!object)
            return false
        if (object[field.settingKey] !== value) {
            object[field.settingKey] = value
            s.widgetSettingsRevision = Number(s.widgetSettingsRevision || 0) + 1
            s.save()
        }
        return true
    }
    if (field.scope === "instance") {
        s.setWidgetInstanceSettingValue(field.widgetId, field.instanceKey, field.settingKey, value)
        return true
    }
    if (field.scope === "domain" && field.domain === "tray" && typeof s.setTrayPinnedIds === "function")
        return s.setTrayPinnedIds(value)
    const object = s[field.domain]
    if (!object)
        return false
    if (object[field.settingKey] !== value) {
        object[field.settingKey] = value
        s.save()
    }
    return true
}

function project(s, tr, fonts, colors, expanded) {
    const a = s.appearance
    const groups = [a, s.bar, s.notifications]
    const defaults = [s.appearanceDefaults, s.barDefaults, s.notificationDefaults]
    const domains = ["appearance", "bar", "notifications"]
    const pages = [
        { icon: "settings.svg", title: "appearance" },
        { icon: "podium.svg", title: "bar" },
        { icon: "bell.svg", title: "notifications" },
        { icon: "control-center.svg", title: "controls" },
        { icon: "power.svg", title: "power" },
        { icon: "music.svg", title: "media" },
        { icon: "layout.svg", title: "tray" },
        { icon: "widget-add.svg", title: "widgets" },
    ]
    const activePages = expanded === true ? pages : pages.slice(0, 3)
    const sections = activePages.map(page => tr.q("settings." + page.title))
    const icons = activePages.map(page => page.icon)
    const rows = []
    let group = 0

    function q(k) { return tr.q("settings." + k) }

    function addRow(opts) {
        const values = opts.values
        const labels = opts.labels
        const original = opts.original
        const current = opts.current === undefined || opts.current === null ? original : opts.current
        let value = values.indexOf(current)
        if (opts.kind === "slider" && value < 0) {
            value = 0
            const numeric = Number(current)
            for (let i = 1; i < values.length; ++i)
                if (Math.abs(values[i] - numeric) < Math.abs(values[value] - numeric)) value = i
        }
        if (opts.kind !== "slider" && value < 0)
            value = 0
        const row = {
            group: opts.group === undefined ? group : opts.group,
            key: opts.key,
            title: opts.title,
            kind: opts.kind,
            values: values,
            labels: labels,
            value: Math.max(0, value),
            reset: values.indexOf(original),
            changed: current !== original,
            enabled: opts.enabled !== false,
            note: opts.note || "",
            scope: opts.scope || "domain",
            domain: opts.domain || "",
            settingKey: opts.settingKey || opts.key,
        }
        if (opts.widgetId) row.widgetId = opts.widgetId
        if (opts.instanceKey) row.instanceKey = opts.instanceKey
        if (opts.kind === "text")
            row.text = current === undefined || current === null ? "" : String(current)
        rows.push(row)
        return row
    }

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
                   enabled: enabled !== false, note: note ? q(note) : "",
                   scope: "domain", domain: domains[group], settingKey: key})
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

    if (expanded === true) {
        function addDirect(domain, settingKey, rowKey, title, kind, values, labels, enabled, note) {
            const original = domainDefaults(s, domain)[settingKey]
            const object = s[domain]
            let current = object && object[settingKey] !== undefined && object[settingKey] !== null
                ? object[settingKey] : original
            if (domain === "tray" && settingKey === "pinnedIds" && typeof s.trayPinnedIds === "function")
                current = s.trayPinnedIds().join("\n")
            return addRow({
                group, key: rowKey, title, kind, values, labels, current, original,
                enabled, note: note || "", scope: "domain", domain, settingKey,
            })
        }

        function addWidget(widgetId, settingKey, rowKey, title, kind, values, labels, enabled, note) {
            const original = Widgets.defaults(widgetId)[settingKey]
            const current = widgetCurrent(s, widgetId, "", settingKey)
            const row = addRow({
                group, key: rowKey, title, kind, values, labels, current, original,
                enabled, note: note || "", scope: "widget", widgetId, settingKey,
            })
            if (kind === "text")
                row.text = String(current === undefined || current === null ? "" : current)
            return row
        }

        function addInstance(widgetId, instanceKey, settingKey, title, kind, values, labels, enabled, note) {
            const original = Widgets.defaults(widgetId)[settingKey]
            const current = widgetCurrent(s, widgetId, instanceKey, settingKey)
            return addRow({
                group, key: instanceKey + "." + settingKey, title, kind, values, labels, current, original,
                enabled, note: note || "", scope: "instance", widgetId, instanceKey, settingKey,
            })
        }

        function percentageStep(low, high, step, factor) {
            const values = [], labels = []
            for (let n = low; n <= high; n += step) {
                values.push(n / factor)
                labels.push(String(n) + "%")
            }
            return { values, labels }
        }

        // --- Controls ---
        group = 3
        let steps = percentageStep(1, 20, 1, 100)
        addDirect("controls", "volumeStep", "volumeStep", q("controls.volumeStep"), "slider",
                  steps.values, steps.labels, true, "")
        steps = percentageStep(1, 20, 1, 100)
        addDirect("controls", "brightnessStep", "brightnessStep", q("controls.brightnessStep"), "slider",
                  steps.values, steps.labels, true, "")

        // --- Power ---
        group = 4
        addDirect("power", "lidScreenOff", "lidScreenOff", q("power.lidScreenOff"), "toggle",
                  [false, true], ["", ""], true, "")
        const chargeValues = [0], chargeLabels = [q("power.chargeLimit.off")]
        for (let n = 60; n <= 100; n += 5) {
            chargeValues.push(n)
            chargeLabels.push(String(n) + "%")
        }
        addDirect("power", "chargeLimitPercent", "chargeLimitPercent", q("power.chargeLimit"), "slider",
                  chargeValues, chargeLabels, true, "")

        // --- Media ---
        group = 5
        addDirect("media", "pinnedSource", "pinnedSource", q("media.pinnedSource"), "text",
                  [""], [q("media.pinnedSource.placeholder")], true, "")
        addInstance("media", "media:0", "minWidth", q("media.minWidth"), "slider",
                    [120, 140, 160, 180, 200, 220, 240, 260, 280, 300, 320, 340, 360],
                    ["120", "140", "160", "180", "200", "220", "240", "260", "280", "300", "320", "340", "360"],
                    true, "")

        // --- Tray ---
        group = 6
        const trayList = typeof s.trayPinnedIds === "function" ? s.trayPinnedIds() : []
        const trayRow = addDirect("tray", "pinnedIds", "pinnedIds", q("tray.pinnedIds"), "text",
                                  [""], [q("tray.pinnedIds.placeholder")], true, "")
        trayRow.text = trayList.map(x => String(x).trim()).filter(x => x !== "").join(", ")

        // --- Widgets ---
        group = 7
        addWidget("clock", "showDate", "clock.showDate", q("widgets.clock.showDate"), "toggle",
                  [false, true], ["", ""], true, "")
        addWidget("clock", "timeFormat", "clock.timeFormat", q("widgets.clock.timeFormat"), "text",
                  ["yyyy.MM.dd|HH:mm"], [q("widgets.clock.timeFormat.placeholder")], true, "")
        const showDate = widgetCurrent(s, "clock", "", "showDate") !== false
        addWidget("clock", "showDateWhenSimplified", "clock.showDateWhenSimplified",
                  q("widgets.clock.showDateWhenSimplified"), "toggle", [false, true], ["", ""],
                  showDate, showDate ? "" : q("widgets.clock.showDateWhenSimplified.blocked"))
        addWidget("active-window", "showIcon", "activeWindow.showIcon", q("widgets.activeWindow.showIcon"), "toggle",
                  [false, true], ["", ""], true, "")
        addWidget("active-window", "maxTitleWidth", "activeWindow.maxTitleWidth",
                  q("widgets.activeWindow.maxTitleWidth"), "slider",
                  [80, 100, 120, 140, 160, 180, 200, 220, 240, 260, 280, 300, 320, 340, 360, 380, 400],
                  ["80", "100", "120", "140", "160", "180", "200", "220", "240", "260", "280", "300", "320",
                   "340", "360", "380", "400"], true, "")
        addWidget("active-window", "maxWidth", "activeWindow.maxWidth", q("widgets.activeWindow.maxWidth"), "slider",
                  [120, 140, 160, 180, 200, 220, 240, 260, 280, 300, 320, 340, 360, 380, 400, 420, 440, 460, 480],
                  ["120", "140", "160", "180", "200", "220", "240", "260", "280", "300", "320", "340", "360",
                   "380", "400", "420", "440", "460", "480"], true, "")
        addWidget("active-window", "desktopLabel", "activeWindow.desktopLabel",
                  q("widgets.activeWindow.desktopLabel"), "text", ["Desktop"],
                  [q("widgets.activeWindow.desktopLabel.placeholder")], true, "")

        const readoutValues = ["transient", "always", "off"]
        addInstance("brightness", "brightness:0", "levelReadout",
                    tr.q("widgetSettings.brightness.levelReadout"),
                    "choice", readoutValues,
                    readoutValues.map(v => tr.q("widgetSettings.brightness.levelReadout." + v)), true, "")
        addInstance("volume", "volume:0", "deviceReadout",
                    tr.q("widgetSettings.volume.deviceReadout"),
                    "choice", readoutValues,
                    readoutValues.map(v => tr.q("widgetSettings.volume.deviceReadout." + v)), true, "")
        addInstance("network", "network:0", "showTraffic",
                    tr.q("widgetSettings.network.showTraffic"),
                    "toggle", [false, true], ["", ""], true, "")
        addInstance("battery", "battery:0", "showStateLabel", q("widgets.battery.showStateLabel"),
                    "toggle", [false, true], ["", ""], true, "")
        for (const item of [
            ["system-monitor", "system-monitor:0", "showCpu", "widgets.systemMonitor.showCpu"],
            ["system-monitor", "system-monitor:0", "showMemory", "widgets.systemMonitor.showMemory"],
            ["system-monitor", "system-monitor:0", "showNetwork", "widgets.systemMonitor.showNetwork"],
            ["system-monitor", "system-monitor:0", "showLoad", "widgets.systemMonitor.showLoad"],
        ]) {
            addInstance(item[0], item[1], item[2], q(item[3]), "toggle", [false, true], ["", ""], true, "")
        }
        addInstance("divider", "divider:0", "color", tr.q("widgetSettings.divider.color"), "choice",
                    ["default", "white", "muted", "pink", "green"],
                    ["default", "white", "muted", "pink", "green"].map(v => q("widgets.divider.color." + v)),
                    true, "")
        const opacityValues = [], opacityLabels = []
        for (let n = 5; n <= 100; ++n) {
            opacityValues.push(n)
            opacityLabels.push(String(n) + "%")
        }
        addInstance("divider", "divider:0", "opacity", tr.q("widgetSettings.divider.opacity"), "slider",
                    opacityValues, opacityLabels, true, "")
    }

    // Rows that may be written directly by a new native child while it holds
    // the settings write lease. Only plain fields with JSON values qualify;
    // text and linked theme/wallpaper fields keep the host intent path.
    function nativeWritePath(row) {
        if (row.kind === "text")
            return ""
        if (row.scope === "domain") {
            const allowed = {
                appearance: ["panelOpacity", "screenRoundedCorners", "screenCornerRadius", "flashGlowEnabled"],
                bar: ["height", "position", "floating", "floatingMargin"],
                notifications: ["dnd", "maxVisible", "position"],
                controls: ["volumeStep", "brightnessStep"],
                power: ["lidScreenOff", "chargeLimitPercent"],
            }
            const keys = allowed[row.domain]
            if (keys && keys.indexOf(row.settingKey) >= 0)
                return row.domain + "." + row.settingKey
            return ""
        }
        if (row.scope === "widget") {
            const key = Widgets.settingsKey(row.widgetId) || row.widgetId
            if (row.widgetId === "clock" && ["showDate", "showDateWhenSimplified"].indexOf(row.settingKey) >= 0)
                return "widgetSettings." + key + "." + row.settingKey
            if (row.widgetId === "active-window" && ["showIcon", "maxWidth"].indexOf(row.settingKey) >= 0)
                return "widgetSettings." + key + "." + row.settingKey
            return ""
        }
        if (row.scope === "instance") {
            const allowed = {
                "brightness:0": ["levelReadout"],
                "volume:0": ["deviceReadout"],
                "network:0": ["showTraffic"],
                "battery:0": ["showStateLabel"],
                "media:0": ["minWidth"],
            }
            const keys = row.instanceKey ? allowed[row.instanceKey] : null
            if (keys && keys.indexOf(row.settingKey) >= 0)
                return "widgetInstanceSettings." + row.instanceKey + "." + row.settingKey
        }
        return ""
    }
    if (expanded === true) {
        for (const row of rows) {
            const path = nativeWritePath(row)
            if (path && Array.isArray(row.values) && row.values.length > 0 && row.values.length <= 512) {
                row.path = path
                row.json = row.values.map(v => JSON.stringify(v))
            }
        }
    }

    return {sections, icons, rows, colors, title: tr.q("context.shellSettings"), empty: q("noMatches"),
            placeholder: q("searchPlaceholder")}
}

// Reject a stale menu or drag, including a font enumeration that changed
// under the pointer. Only numeric selections are accepted on this channel.
function apply(s, model, row, value) {
    const field = model.rows[row]
    if (!field || !field.enabled) return false
    const original = defaultForField(s, field)
    if (value === -1) {
        if (original === undefined) return false
        if (field.scope === "domain" &&
            (field.domain === "appearance" || field.domain === "bar" || field.domain === "notifications") &&
            typeof s.resetCategorySetting === "function")
            return s.resetCategorySetting(field.domain, field.settingKey, original)
        return writeField(s, field, original)
    }
    if (field.kind === "text" || value < 0 || value >= field.values.length) return false
    const next = field.values[value]
    if (typeof next !== typeof original) return false
    return writeField(s, field, next)
}

// Explicit commits only. Reuse the full editor's validation and service
// entrypoints; neither a partial keystroke nor Escape leaves the renderer.
function commitText(s, wallpaper, location, model, row, input) {
    const f = model.rows[row]
    if (!f || !f.enabled || f.kind !== "text" || /[\x00-\x1f]/.test(input)) return false
    let next = input.trim()
    if (f.scope !== "domain" || f.domain !== "appearance") {
        if (f.scope === "domain" && f.domain === "media" && f.settingKey === "pinnedSource") {
            if (next.length > 512) return false
            return writeField(s, f, next)
        }
        if (f.scope === "domain" && f.domain === "tray" && f.settingKey === "pinnedIds") {
            const parts = next === "" ? [] : next.split(/[,\n]/).map(v => v.trim()).filter(v => v !== "")
            if (parts.length > 128) return false
            const joined = parts.join("\n")
            if (joined.length > 4096) return false
            return writeField(s, f, joined)
        }
        if (f.scope === "widget" && f.widgetId === "clock" && f.settingKey === "timeFormat") {
            if (!next || next.length > 64) return false
            return writeField(s, f, next)
        }
        if (f.scope === "widget" && f.widgetId === "active-window" && f.settingKey === "desktopLabel") {
            if (next.length > 64) return false
            return writeField(s, f, next)
        }
        return false
    }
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
