pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Io
import "./" as Services
import "WidgetSettingsRegistry.js" as WidgetSettingsRegistry
import "ColorSchemeLogic.js" as ColorSchemeLogic
import "SolarCalc.js" as SolarCalc

// Persist user-facing shell settings (bar, appearance, notifications) to settings.json.
QtObject {
    id: root

    readonly property alias bar: adapter.bar
    readonly property alias appearance: adapter.appearance
    readonly property alias notifications: adapter.notifications
    readonly property alias controls: adapter.controls
    // Panel chrome that outlives a session: both side rails remember whether the
    // user left them collapsed, so reopening (or restarting) does not silently
    // re-expand a rail they put away.
    readonly property alias ui: adapter.ui
    // Device power policy: edited from the battery popup, read by LidService.
    readonly property alias power: adapter.power
    // Media surface preference: which app owns the on-screen media surface.
    readonly property alias media: adapter.media
    readonly property alias widgetSettings: adapter.widgetSettings
    readonly property alias widgetInstanceSettings: adapter.widgetInstanceSettings
    // Keep the settings-panel defaults beside the persisted category schemas.
    readonly property var appearanceDefaults: ({
        // Interface language: "auto" follows the OS locale, otherwise a forced
        // "zh"/"en" (see services/Tr.qml).
        language: "auto",
        wallpaperPath: "",
        wallpaperMode: "crop",
        colorScheme: "auto",
        colorSchemeAutoMode: "time",
        autoSunrise: "06:30",
        autoSunset: "18:30",
        // Location-driven timetable (cf. noctalia LocationService): city is
        // geocoded to coordinates, then SolarCalc derives sunrise/sunset.
        autoCity: "",
        autoLatitude: "",
        autoLongitude: "",
        themeScheme: "tonal-spot",
        presetScheme: "",
        syncAppThemes: false,
        syncSystemTheme: true,
        terminalClearText: true,
        panelOpacity: 0.9,
        cornerRadius: 12,
        enableBlur: true,
        blurPasses: 2,
        blurOffset: 1.25,
        blurNoise: 0.02,
        blurSaturation: 1.0,
        blurSurfaceOpacity: 0.35,
        glassHighlightWidth: 2,
        glassHighlightIntensity: 0.56,
        glassGlowWidth: 5,
        glassGlowIntensity: 0.22,
        glassThemeAdaptive: true,
        themeAdaptation: true,
        ripplePulseEnabled: true,
        flashGlowEnabled: true,
        transientMediaCover: false,
        fontDefault: "",
        fontFixed: "",
        fontDefaultScale: 1.0,
        fontFixedScale: 1.0,
        windowHintMode: "attached-island",
        overviewBackground: false,
        overviewBackgroundSolid: false,
        overviewBackgroundBlur: 0.4,
        overviewBackgroundTint: 0.5,
        // Fake rounded display corners: a black bezel masks the screen corners.
        screenRoundedCorners: true,
        screenCornerRadius: 16,
        // Place the lock-screen clock over the blankest part of the wallpaper.
        lockClockAutoPlacement: true,
    })
    readonly property var barDefaults: ({
        height: 48,
        position: "top",
        floating: false,
        floatingMargin: 4,
        cornerRadius: 12,
        autoHideFullscreen: true,
    })
    readonly property var notificationDefaults: ({
        maxVisible: 3,
        timeoutLow: 3000,
        timeout: 5000,
        timeoutCritical: 0,
        position: "top-right",
        dnd: false,
    })
    readonly property var powerDefaults: ({
        // Closing the lid darkens the panel instead of suspending. On is the
        // shipping default because that is what the switch replaces: the
        // distro's own logind policy suspends on the same event.
        lidScreenOff: true,
        // Custom charge ceiling in percent, 0 = off. Hardware without
        // settable thresholds (firmware conservation only) emulates the
        // ceiling in software: see BatteryService charge-limit management.
        chargeLimitPercent: 0,
    })
    property int widgetSettingsRevision: 0
    property int traySettingsRevision: 0
    // True once the persisted settings adapter has either loaded or reached a
    // terminal missing/error state. Wallpaper bootstrap must not treat the
    // default empty path as the user's actual wallpaper before this settles.
    property bool settingsReady: false
    readonly property real panelSurfaceOpacity: appearance.enableBlur
        ? appearance.blurSurfaceOpacity
        : appearance.panelOpacity
    // Blur-region edge inset for attached surfaces (bar dockzones, island).
    // Zero so the hard-edged wl_region reaches the painted arc/edge and the
    // acrylic covers the fill completely, with no un-blurred transparent rim.
    readonly property int blurRegionInset: 0

    // --- Resolved bar fonts ---
    // The persisted keys are intents (an empty family means "follow the
    // system"); the bar reads these resolved values so a widget never has to
    // decide what an empty string means. Scale is clamped to a range the bar
    // can still hold two lines of.
    readonly property real fontScaleMinimum: 0.8
    // Derived from the bar height instead of fixed: the binding constraint is
    // the clock's two-line stack, a 16px rolling strip (1.35x overscan for the
    // digit roll) plus a 10px date line, which is ~34.8px at scale 1. A taller
    // bar holds more of it, and 1.6 is the ceiling past which the single-line
    // widgets start crowding the widget gutters.
    readonly property real fontScaleMaximum: {
        var live = Math.max(40, Math.min(64, Number(bar.height) || 48))
        var widgetHeight = live - 6   // two 3px gutters, mirroring LazerTheme.barWidgetHeight
        return Math.max(root.fontScaleMinimum, Math.min(1.6, widgetHeight / 34.8))
    }
    readonly property string uiFontFamily:
        root._cleanFontFamily(appearance.fontDefault, Qt.application.font.family)
    readonly property string monoFontFamily:
        root._cleanFontFamily(appearance.fontFixed, "monospace")
    readonly property real uiFontScale: root._cleanFontScale(appearance.fontDefaultScale)
    readonly property real monoFontScale: root._cleanFontScale(appearance.fontFixedScale)

    function _cleanFontFamily(value, fallback) {
        var family = value == null ? "" : String(value).trim()
        return family !== "" ? family : fallback
    }

    // A missing or non-numeric scale falls back to 1, and anything outside the
    // supported range is clamped rather than trusted.
    function _cleanFontScale(value) {
        var number = Number(value)
        if (value == null || value === "" || !isFinite(number) || number <= 0)
            return 1.0
        return Math.max(root.fontScaleMinimum, Math.min(root.fontScaleMaximum, number))
    }

    // OS-reported color scheme ("dark"/"light"/"unknown"); unknown when the
    // desktop portal offers no preference, in which case auto falls back to
    // the sunrise/sunset timetable.
    readonly property string systemColorScheme: Qt.styleHints.colorScheme === Qt.Dark
        ? "dark" : (Qt.styleHints.colorScheme === Qt.Light ? "light" : "unknown")
    // Slow tick re-evaluating effectiveColorScheme so sunrise/sunset flips
    // apply while the shell runs; settings edits re-evaluate immediately
    // through the binding dependencies below.
    property int themeClockTick: 0
    // The mode the shell should actually paint. Manual intents pass through;
    // "auto" resolves via the timetable or the OS scheme (see ColorSchemeLogic).
    // Location mode resolves sunrise/sunset from coordinates via SolarCalc.
    readonly property bool locationCoordsValid: SolarCalc.isValidLatitude(parseFloat(appearance.autoLatitude))
        && SolarCalc.isValidLongitude(parseFloat(appearance.autoLongitude))
    readonly property var solarTimes: {
        root.themeClockTick
        if (!root.locationCoordsValid)
            return null
        return SolarCalc.sunTimesForDate(new Date(),
            parseFloat(appearance.autoLatitude), parseFloat(appearance.autoLongitude))
    }
    // Effective timetable after location resolution; manual values survive
    // as the fallback when the location fix is missing/invalid.
    readonly property var effectiveTimetable: ColorSchemeLogic.resolveTimetableTimes(
        appearance.colorSchemeAutoMode, appearance.autoSunrise, appearance.autoSunset,
        solarTimes ? solarTimes.sunrise : "", solarTimes ? solarTimes.sunset : "")
    readonly property string effectiveSunrise: effectiveTimetable.sunrise
    readonly property string effectiveSunset: effectiveTimetable.sunset
    readonly property string effectiveColorScheme: {
        root.themeClockTick
        var now = new Date()
        return ColorSchemeLogic.effectiveMode(appearance.colorScheme,
            appearance.colorSchemeAutoMode, effectiveSunrise, effectiveSunset,
            now.getHours() * 60 + now.getMinutes(), root.systemColorScheme)
    }

    // Panel visibility state (driven by bar widget, consumed by SettingsWindow)
    property bool panelVisible: false
    // Keep hover diagnostics opt-in and independent from persisted settings.
    property bool hoverDebugEnabled: false
    // Popup surface shape, switchable so it can be A/B'd on a live desktop
    // without a restart: "fullscreen" (the default, and what has been failing)
    // is a full-screen transparent surface with a small input mask; "sized" makes
    // the surface itself only as large as the popup, so the entire surface is
    // the input region and no mask is involved at all.
    property string popupSurfaceMode: "fullscreen"
    // Newest popup hover snapshot, kept as a short timeline. Mirrored to disk
    // because the popup half of the diagnostics otherwise exists only in the
    // shell's stdout, which a bug report cannot reach (and which is
    // unreachable when the shell was started outside this terminal). The host
    // already suppresses identical snapshots, so every line here is a change.
    property string lastHoverSnapshot: ""
    property var hoverHistory: []
    readonly property int hoverHistoryLimit: 80
    property FileView _hoverSnapshotFile: FileView {
        path: Quickshell.cacheDir + "/hover-debug.json"
        printErrors: false
    }
    function recordHoverSnapshot(line) {
        root.lastHoverSnapshot = line
        var next = root.hoverHistory.slice()
        next.push(line)
        while (next.length > root.hoverHistoryLimit)
            next.shift()
        root.hoverHistory = next
        root._hoverSnapshotFile.setText(next.join("\n"))
    }
    property int hoverDebugToken: 0
    property int hoverDebugOpenToken: 0
    property string hoverDebugOpenScreen: ""
    property string hoverDebugCategory: ""
    // Process-local diagnostic override; never persisted with settings.
    property string settingsMaskOverride: "auto"
    property int settingsMaskOverrideToken: 0
    function togglePanel() {
        Services.NativeBridge.send("hide")
        if (Services.IslandService.expanded && Services.IslandService.panelPage === "settings-center")
            Services.IslandService.close()
        else
            Services.IslandService.showSettingsCenter()
    }
    function closePanel() {
        panelVisible = false

        if (Services.IslandService.panelPage === "settings-center")
            Services.IslandService.close()
    }

    // Expose settings visibility over Quickshell IPC for compositor-managed hotkeys.
    property IpcHandler ipc: IpcHandler {
        target: "settings"

        function toggle() { root.togglePanel() }
        function debugHover(enabled: string) { root.setHoverDebug(enabled) }
        function lastHover() {
            // Echo to stdout as well as returning: `qs ipc call` does not
            // reliably echo a string return, and the file mirror
            // (cacheDir/hover-debug.json) is the channel a report can read.
            console.log("[afloat:LastHover]", root.lastHoverSnapshot)
            return root.lastHoverSnapshot
        }
        function snapshotHover() { root.requestHoverSnapshot() }
        function debugSurface(mode: string) {
            root.popupSurfaceMode = String(mode) === "sized" ? "sized" : "fullscreen"
            console.log("[afloat:PopupSurfaceMode]", root.popupSurfaceMode)
            return root.popupSurfaceMode
        }

        function openHoverDebug(screenName: string) { root.requestHoverDebugOpen(screenName) }
        function debugCategory(category: string) { root.setHoverDebugCategory(category) }
        function maskOverride(mode: string) { root.setSettingsMaskOverride(mode) }
    }

    function setHoverDebug(enabled) {
        root.hoverDebugEnabled = enabled === true || String(enabled).toLowerCase() === "true" || String(enabled) === "1"
        root.hoverDebugToken += 1
        console.log("[afloat:SettingsHoverDebug]", JSON.stringify({
            "event": "debug",
            "enabled": root.hoverDebugEnabled,
            "token": root.hoverDebugToken,
        }))
    }

    function requestHoverSnapshot() {
        root.hoverDebugToken += 1
        if (!root.hoverDebugEnabled)
            return
        console.log("[afloat:SettingsHoverDebug]", JSON.stringify({
            "event": "snapshot-request",
            "token": root.hoverDebugToken,
        }))
    }

    function requestHoverDebugOpen(screenName) {
        if (!root.hoverDebugEnabled)
            return
        root.hoverDebugOpenScreen = String(screenName)
        if (root.hoverDebugOpenScreen.length === 0)
            return
        root.hoverDebugOpenToken += 1
        console.log("[afloat:SettingsHoverDebug]", JSON.stringify({
            "event": "open-request",
            "screen": root.hoverDebugOpenScreen,
            "token": root.hoverDebugOpenToken,
        }))
    }

    function setHoverDebugCategory(category) {
        var normalized = String(category).toLowerCase()
        if (normalized !== "appearance" && normalized !== "bar" && normalized !== "notifications")
            return
        root.hoverDebugCategory = normalized
        root.hoverDebugToken += 1
    }

    function setSettingsMaskOverride(mode) {
        var normalized = String(mode).toLowerCase()
        if (normalized !== "auto" && normalized !== "on" && normalized !== "off")
            normalized = "auto"
        root.settingsMaskOverride = normalized
        root.settingsMaskOverrideToken += 1
        console.log("[afloat:SettingsHoverDebug]", JSON.stringify({
            "event": "mask-override",
            "override": normalized,
            "token": root.settingsMaskOverrideToken,
        }))
    }

    // Short-lived single-writer handoff: a native child holding the settings
    // lease becomes the only writer. Quick stops watching/writing, flushes any
    // pending debounce before granting, and reloads from disk on release.
    property bool externalWriter: false
    property bool _suppressSave: false
    property bool _dirty: false
    property Timer _suppressReset: Timer {
        interval: 300
        onTriggered: root._suppressSave = false
    }
    function pauseFileWriter() {
        if (root.externalWriter)
            return true
        if (!root.settingsReady || root._suppressSave)
            return false
        const pending = root._dirty || debounce.running
        debounce.stop()
        root._dirty = false
        settingsFile.watchChanges = false
        root.externalWriter = true
        if (pending)
            settingsFile.writeAdapter()
        return true
    }
    function resumeFileWriter() {
        if (!root.externalWriter)
            return
        root.externalWriter = false
        root._suppressSave = true
        root._suppressReset.restart()
        settingsFile.watchChanges = true
        settingsFile.reload()
    }

    function save() {
        if (root.externalWriter || root._suppressSave)
            return
        root._dirty = true
        debounce.restart()
    }

    function resetCategorySetting(category, key, value) {
        var defaults = category === "appearance" ? appearanceDefaults
                : category === "bar" ? barDefaults
                : category === "notifications" ? notificationDefaults
                : category === "power" ? powerDefaults : null
        var target = category === "appearance" ? adapter.appearance
                : category === "bar" ? adapter.bar
                : category === "notifications" ? adapter.notifications
                : category === "power" ? adapter.power : null
        if (!defaults || !target || !key || !(key in defaults) || value !== defaults[key])
            return false

        if (target[key] === defaults[key])
            return false

        target[key] = defaults[key]
        save()
        return true
    }

    function _bumpWidgetSettingsRevision() {
        widgetSettingsRevision += 1
    }

    function trayPinnedIds() {
        root.traySettingsRevision
        var raw = adapter.tray ? adapter.tray.pinnedIds : null
        if (Array.isArray(raw))
            return raw.filter(function(k) { return String(k || "").trim() !== "" })
        if (typeof raw !== "string" || raw === "")
            return []
        return raw.split("\n").map(function(k) { return String(k).trim() })
            .filter(function(k) { return k !== "" })
    }

    function setTrayPinnedIds(keys) {
        if (!adapter.tray)
            return false
        var list = Array.isArray(keys) ? keys : String(keys || "").split("\n")
        list = list.map(function(k) { return String(k).trim() })
            .filter(function(k) { return k !== "" })
        var joined = list.join("\n")
        if (joined === String(adapter.tray.pinnedIds || ""))
            return true
        adapter.tray.pinnedIds = joined
        traySettingsRevision += 1
        save()
        return true
    }

    // Legacy settings files stored tray.pinnedIds as a JSON array. A var array
    // inside a nested JsonObject is written but never loaded back (verified:
    // the adapter comes up empty while the file still holds the keys), so the
    // live form is a newline-joined string and old files migrate on load.
    function migrateTrayPinnedIds() {
        var rawText = ""
        try { rawText = String(settingsFile.text()) } catch (e) { return false }
        if (rawText === "")
            return false
        var parsed = null
        try { parsed = JSON.parse(rawText) } catch (e2) { return false }
        var legacy = parsed && parsed.tray ? parsed.tray.pinnedIds : null
        if (!Array.isArray(legacy) || legacy.length === 0)
            return false
        var keys = legacy.map(function(k) { return String(k || "").trim() })
            .filter(function(k) { return k !== "" })
        if (keys.length === 0 || keys.join("\n") === String(adapter.tray.pinnedIds || ""))
            return false
        adapter.tray.pinnedIds = keys.join("\n")
        return true
    }

    function isTrayItemPinned(pinKey) {
        var key = String(pinKey || "").trim()
        if (key === "")
            return false
        var list = root.trayPinnedIds()
        return list.indexOf(key) >= 0
    }

    function setTrayItemPinned(pinKey, pinned) {
        var key = String(pinKey || "").trim()
        if (key === "" || !adapter.tray)
            return false
        var current = root.trayPinnedIds()
        var idx = current.indexOf(key)
        if (pinned) {
            if (idx >= 0)
                return false
            current.push(key)
        } else {
            if (idx < 0)
                return false
            current.splice(idx, 1)
        }
        adapter.tray.pinnedIds = current.join("\n")
        traySettingsRevision += 1
        save()
        return true
    }

    function toggleTrayItemPinned(pinKey) {
        var key = String(pinKey || "").trim()
        if (key === "")
            return false
        var next = !root.isTrayItemPinned(key)
        root.setTrayItemPinned(key, next)
        return next
    }

    function ensureWidgetSettingDefaults(widgetId) {
        var registryDefaults = WidgetSettingsRegistry.defaults(widgetId)
        var settingsKey = WidgetSettingsRegistry.settingsKey(widgetId)

        if (!settingsKey)
            return null

        var target = adapter.widgetSettings[settingsKey]
        if (!target)
            return null

        var changed = false
        for (var key in registryDefaults) {
            if (target[key] === undefined) {
                target[key] = registryDefaults[key]
                changed = true
            }
        }

        if (changed) {
            _bumpWidgetSettingsRevision()
            save()
        }

        return target
    }

    // Migrate the clock format away from the old 12h/24h preset values.
    function migrateClockTimeFormat() {
        if (!adapter.widgetSettings || !adapter.widgetSettings.clock)
            return false

        var clockSettings = adapter.widgetSettings.clock
        var currentFormat = clockSettings.timeFormat
        var nextFormat = ""

        if (currentFormat === "12h")
            nextFormat = "yyyy.MM.dd|hh:mm"
        else if (currentFormat === "24h")
            nextFormat = "yyyy.MM.dd|HH:mm"
        else
            return false

        if (currentFormat === nextFormat)
            return false

        clockSettings.timeFormat = nextFormat
        return true
    }

    function ensureWidgetInstanceSettingDefaults(widgetId, instanceKey) {
        if (!WidgetSettingsRegistry.isInstanceScoped(widgetId) || !instanceKey)
            return null

        var registryDefaults = WidgetSettingsRegistry.defaults(widgetId)
        var rootMap = Object.assign({}, adapter.widgetInstanceSettings || ({}))
        var target = Object.assign({}, rootMap[instanceKey] || ({}))
        var changed = false

        for (var key in registryDefaults) {
            if (target[key] === undefined) {
                target[key] = registryDefaults[key]
                changed = true
            }
        }

        if (!rootMap[instanceKey] || changed) {
            rootMap[instanceKey] = target
            adapter.widgetInstanceSettings = rootMap
            _bumpWidgetSettingsRevision()
            save()
        }

        return target
    }

    function ensureWidgetSettings(widgetId, instanceKey) {
        if (WidgetSettingsRegistry.isInstanceScoped(widgetId))
            return ensureWidgetInstanceSettingDefaults(widgetId, instanceKey)

        return ensureWidgetSettingDefaults(widgetId)
    }

    function widgetSettingsObject(widgetId, instanceKey) {
        root.widgetSettingsRevision

        if (WidgetSettingsRegistry.isInstanceScoped(widgetId))
            return WidgetSettingsRegistry.instanceSettingsObject(widgetId, instanceKey, adapter.widgetInstanceSettings)

        return WidgetSettingsRegistry.settingsObject(widgetId, adapter.widgetSettings)
    }

    function setWidgetInstanceSettingValue(widgetId, instanceKey, key, value) {
        if (!WidgetSettingsRegistry.isInstanceScoped(widgetId) || !instanceKey || !key)
            return

        ensureWidgetInstanceSettingDefaults(widgetId, instanceKey)

        var rootMap = Object.assign({}, adapter.widgetInstanceSettings || ({}))
        var target = Object.assign({}, rootMap[instanceKey] || ({}))
        if (target[key] === value)
            return

        target[key] = value
        rootMap[instanceKey] = target
        adapter.widgetInstanceSettings = rootMap
        _bumpWidgetSettingsRevision()
        save()
    }

    function removeWidgetInstanceSettings(instanceKey) {
        if (!instanceKey || !adapter.widgetInstanceSettings || adapter.widgetInstanceSettings[instanceKey] === undefined)
            return

        var rootMap = Object.assign({}, adapter.widgetInstanceSettings)
        delete rootMap[instanceKey]
        adapter.widgetInstanceSettings = rootMap
        _bumpWidgetSettingsRevision()
        save()
    }

    property Timer debounce: Timer {
        interval: 500
        onTriggered: {
            root._dirty = false
            if (!root.externalWriter && !root._suppressSave)
                settingsFile.writeAdapter()
        }
    }

    property Timer themeClock: Timer {
        interval: 30000
        repeat: true
        running: true
        onTriggered: root.themeClockTick += 1
    }

    property FileView settingsFile: FileView {
        path: Quickshell.statePath("settings.json")
        watchChanges: true
        blockLoading: true
        onFileChanged: {
            if (!root.externalWriter)
                reload()
        }
        onAdapterUpdated: {
            if (!root.externalWriter && !root._suppressSave)
                root.save()
        }
        onLoaded: {
            root.settingsReady = true
            root.ensureWidgetSettingDefaults("clock")
            root.ensureWidgetSettingDefaults("active-window")
            if (root.migrateClockTimeFormat() || root.migrateTrayPinnedIds())
                root.save()
            // Settings just became readable: let tray membership re-derive
            // instead of trusting any sync that raced this load.
            root.traySettingsRevision += 1
            root._bumpWidgetSettingsRevision()
        }
        onLoadFailed: error => {
            root.settingsReady = true
            if (error === FileViewError.FileNotFound) {
                if (!root.externalWriter && !root._suppressSave)
                    settingsFile.writeAdapter()
            } else {
                console.warn("SettingsService: failed to load settings.json, error =", error)
            }
        }

        JsonAdapter {
            id: adapter

            property JsonObject bar: JsonObject {
                // Size scale nudged toward the local quickshell bar reference while
                // keeping afloat's roomier capsule geometry and padding language.
                property int height: 48
                property string position: "top"
                property bool floating: false
                property int floatingMargin: 4
                property int cornerRadius: 12
                // Collapse the bar off-screen while a fullscreen window covers
                // the output; moving the pointer back to the bar edge reveals it.
                property bool autoHideFullscreen: true
            }

            property JsonObject appearance: JsonObject {
                // Interface language: "auto" follows the OS locale, otherwise a
                // forced "zh"/"en" (see services/Tr.qml).
                property string language: "auto"
                property string wallpaperPath: ""
                property string wallpaperMode: "crop"
                property string colorScheme: "auto"
                // Auto-mode source: "time" follows autoSunrise/autoSunset,
                // "location" follows the solar timetable derived from
                // autoLatitude/autoLongitude (autoCity geocodes into them),
                // "system" follows the OS color scheme with a time fallback.
                property string colorSchemeAutoMode: "time"
                // Timetable for automatic light/dark switching (HH:MM).
                property string autoSunrise: "06:30"
                property string autoSunset: "18:30"
                // Coordinates/city backing location mode (cf. noctalia's
                // LocationService stableLatitude/stableLongitude).
                property string autoCity: ""
                property string autoLatitude: ""
                property string autoLongitude: ""
                // Wallpaper palette scheme template (Material scheme type).
                property string themeScheme: "tonal-spot"
                // Color scheme preset name used when wallpaper adaptation is
                // off (see ColorSchemeService); empty falls back to the
                // built-in violet palette.
                property string presetScheme: ""
                // Sync GTK/Qt/kitty app themes and the system color scheme
                // when the shell's light/dark or palette changes.
                property bool syncAppThemes: false
                // Push the system light/dark preference (portals, libadwaita,
                // Electron) on mode flips, independent of syncAppThemes.
                property bool syncSystemTheme: true
                // Transparent-terminal clear text: full-brightness terminal
                // text on translucent backgrounds (manages dim_opacity and
                // background_tint in kitty.conf); hierarchy reads via color.
                property bool terminalClearText: true
   property real panelOpacity: 0.9
             property int cornerRadius: 12
                property bool enableBlur: true
                property int blurPasses: 2
                property real blurOffset: 1.25
                property real blurNoise: 0.02
                property real blurSaturation: 1.0
                property real blurSurfaceOpacity: 0.35
                property real glassHighlightWidth: 2
                property real glassHighlightIntensity: 0.56
                property real glassGlowWidth: 5
                property real glassGlowIntensity: 0.22
                property bool glassThemeAdaptive: true
                // Recolor shell surfaces from the wallpaper-extracted palette.
                property bool themeAdaptation: true
                // Glow pulse: the pre-lazer full-screen ripple, re-hosted on
                // the notification card and the top bar. No fullscreen variant
                // any more, so the old mode flag is gone with the overlay.
                property bool ripplePulseEnabled: true
                // Halo around every flash wash (click, beat, sweep, rail mark);
                // off leaves the wash alone.
                property bool flashGlowEnabled: true
                // Show album art in media transient messages (off by default since
                // the adjacent media widget already displays the cover).
                property bool transientMediaCover: false
                // Font family — empty string means system default (Qt.application.font.family)
                property string fontDefault: ""
                property string fontFixed: ""
                property real fontDefaultScale: 1.0
                property real fontFixedScale: 1.0
                // Window hint layout: "attached-island" extends from the island,
          // "floating-capsule" keeps the legacy independent floating popup.
                property string windowHintMode: "attached-island"
                // niri overview background: master toggle, solid-color method,
                // blur strength (0 = static wallpaper), and theme tint opacity.
                property bool overviewBackground: false
                property bool overviewBackgroundSolid: false
                property real overviewBackgroundBlur: 0.4
                property real overviewBackgroundTint: 0.5
                // Fake rounded display corners: black bezel wedges painted over
                // the screen corners, with their radius in pixels.
                property bool screenRoundedCorners: true
                property int screenCornerRadius: 16
                // Place the lock-screen clock over the blankest part of the
                // wallpaper (scripts/semantic_blank_region.py, run through
                // WallpaperClockLayout).  Off leaves it centred; the settings
                // row greys out when the Python runtime cannot run the scan.
                property bool lockClockAutoPlacement: true
     }

            property JsonObject notifications: JsonObject {
                property int maxVisible: 3
                // Per-urgency popup dwell; timeoutCritical 0 = never auto-dismiss.
                property int timeoutLow: 3000
                property int timeout: 5000
                property int timeoutCritical: 0
                property string position: "top-right"
                property bool dnd: false
            }

            property JsonObject controls: JsonObject {
                property real volumeStep: 0.05
                property real brightnessStep: 0.05
            }

            property JsonObject power: JsonObject {
                // Lid policy (see LidService): closing the lid darkens the
                // panel and holds logind's lid suspend off while it is on.
                property bool lidScreenOff: true
                property int chargeLimitPercent: 0
            }

            property JsonObject media: JsonObject {
                // App pinned to the front of the media surface (desktopEntry,
                // falling back to Identity). It keeps the surface while it has
                // a player that is playing or paused; empty means the newest
                // media wins on its own. Read by MediaService, set from the
                // media popup's source list.
                property string pinnedSource: ""
            }

            property JsonObject tray: JsonObject {
                // Normalized StatusNotifierItem pin keys shown directly on the
                // bar, newline-joined: a var array in a nested JsonObject is
                // written but never read back, which silently dropped every
                // pin on restart. See migrateTrayPinnedIds.
                property string pinnedIds: ""
            }

            // Persisted panel chrome. Defaults match the shipped look, and a
            // missing key falls back to them rather than to a stale file.
            property JsonObject ui: JsonObject {
                property bool settingsSidebarExpanded: true
                property bool notificationCenterSidebarExpanded: true
                property string sidebarSectionLayoutJson: ""
            }

            property JsonObject widgetSettings: JsonObject {
                property JsonObject activeWindow: JsonObject {
                    property bool showIcon: true
                    property int maxTitleWidth: 200
                    property int maxWidth: 240
                    property string desktopLabel: "Desktop"
                }

                property JsonObject clock: JsonObject {
                    property bool showDate: true
                    property string timeFormat: "yyyy.MM.dd|HH:mm"
                    property bool showDateWhenSimplified: false
                }
            }

            property var widgetInstanceSettings: ({})
        }
    }
}
