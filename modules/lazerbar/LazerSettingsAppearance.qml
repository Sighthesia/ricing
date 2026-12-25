import QtQuick
import "../../services/ColorSchemeLogic.js" as ColorLogic
import "../../services/SolarCalc.js" as SolarCalc
import "../../services" as Services

// Present the supported appearance settings as one flat section block.
LazerSettingsSection {
    id: root
    property var settingsObject: null
    property var saveCallback: null
    property var wallpaperService: null
    property var defaults: ({})
    property var resetCallback: null
    // Location-mode wiring (injected by the host so this page stays
    // singleton-free and derives its schedule from the values it is handed;
    // the live shell passes Services.LocationService + Services.SettingsService
    // values).
    property var locationService: null
    property string effectiveSunrise: ""
    property string effectiveSunset: ""
    property bool coordsValid: false
    property string locationError: ""
    property string locationDisplayName: ""
    // Lock-clock placement runtime availability.  Injected by the host for the
    // same reason as the location wiring above: this page stays singleton-free.
    property bool clockPlacementAvailable: true
    property string clockPlacementHint: ""
    title: Services.Tr.q("settings.appearance")

    property alias languageRow: languageRow
    property alias languageChoice: languageChoiceControl
    property alias wallpaperField: wallpaperFieldControl
    property alias colorSchemeChoice: colorSchemeChoiceControl
    property alias autoModeChoice: autoModeChoiceControl
    property alias sunriseField: sunriseFieldControl
    property alias sunsetField: sunsetFieldControl
    property alias panelOpacitySlider: panelOpacitySliderControl
    property alias enableBlurToggle: enableBlurToggleControl
    property alias blurSurfaceOpacitySlider: blurSurfaceOpacitySliderControl
    property alias blurSurfaceSlider: blurSurfaceOpacitySliderControl
    property alias glassHighlightIntensitySlider: glassHighlightIntensitySliderControl
    property alias glassGlowIntensitySlider: glassGlowIntensitySliderControl
    property alias glassThemeAdaptiveToggle: glassThemeAdaptiveToggleControl
    property alias themeAdaptationToggle: themeAdaptationToggleControl
    property alias ripplePulseToggle: ripplePulseToggleControl
    property alias flashGlowToggle: flashGlowToggleControl
    property alias reducedMotionRow: reducedMotionRow
    property alias reducedMotionChoice: reducedMotionChoiceControl
    property alias wallpaperRow: wallpaperRow
    property alias lockClockRow: lockClockRow
    property alias lockClockToggle: lockClockToggleControl
    property alias colorSchemeRow: colorSchemeRow
    property alias autoModeRow: autoModeRow
    property alias sunriseRow: sunriseRow
    property alias sunsetRow: sunsetRow
    property alias cityRow: cityRow
    property alias latitudeRow: latitudeRow
    property alias longitudeRow: longitudeRow
    property alias cityField: cityFieldControl
    property alias latitudeField: latitudeFieldControl
    property alias longitudeField: longitudeFieldControl
    readonly property Item themeSchemePicker: themeSchemePickerLoader.item
    readonly property Item presetSchemePicker: presetSchemePickerLoader.item
    property alias panelOpacityRow: panelOpacityRow
    property alias enableBlurRow: enableBlurRow
    property alias blurSurfaceRow: blurSurfaceRow
    property alias overviewBackgroundRow: overviewBackgroundRow
    property alias overviewSolidRow: overviewSolidRow
    property alias overviewBlurRow: overviewBlurRow
    property alias overviewTintRow: overviewTintRow
    property alias screenCornersRow: screenCornersRow
    property alias screenCornersToggle: screenCornersToggleControl
    property alias screenCornerRadiusRow: screenCornerRadiusRow
    property alias screenCornerRadiusSlider: screenCornerRadiusSliderControl
    property alias glassGlowRow: glassGlowRow

    function save() {
        if (root.saveCallback)
            root.saveCallback()
    }

    // Restore one key to its injected default through the host reset path.
    function resetKey(key) {
        if (root.resetCallback && root.defaults && (key in root.defaults))
            root.resetCallback(key, root.defaults[key])
    }

    function defaultOf(key) {
        return root.defaults && (key in root.defaults) ? root.defaults[key] : undefined
    }

    function normalizeColorScheme(value) {
        return value === "dark" || value === "light" || value === "auto" ? value : "auto"
    }

    function normalizeAutoMode(value) {
        var text = value != null ? String(value).toLowerCase() : ""
        if (text === "system" || text === "location")
            return text
        return "time"
    }

    function isAutoTimeMode() {
        var intent = normalizeColorScheme(root.settingsObject ? root.settingsObject.colorScheme : "auto")
        var mode = normalizeAutoMode(root.settingsObject ? root.settingsObject.colorSchemeAutoMode : "time")
        return intent === "auto" && mode === "time"
    }

    function isAutoLocationMode() {
        var intent = normalizeColorScheme(root.settingsObject ? root.settingsObject.colorScheme : "auto")
        var mode = normalizeAutoMode(root.settingsObject ? root.settingsObject.colorSchemeAutoMode : "time")
        return intent === "auto" && mode === "location"
    }

    function isAutoMode() {
        return normalizeColorScheme(root.settingsObject ? root.settingsObject.colorScheme : "auto") === "auto"
    }

    // Commit an HH:MM time edit: normalize liberal input ("6:5" -> "06:05"),
    // persist valid values, and snap rejected input back to the stored value.
    // The snap reuses the field's own sync so the text binding stays intact.
    function commitTime(field, key, text, fallback) {
        if (!root.settingsObject || !field)
            return
        var current = root.settingsObject[key] != null ? String(root.settingsObject[key]) : ""
        var normalized = ColorLogic.normalizeTimeString(text, current || fallback)
        if (normalized !== current) {
            root.settingsObject[key] = normalized
            root.save()
        }
        field.syncEditorFromText()
    }

    // Commit a coordinate edit: keep valid values, snap rejected input back
    // to the stored value so the text binding stays intact.
    function commitCoordinate(field, key, text, isLatitude) {
        if (!root.settingsObject || !field)
            return
        var current = root.settingsObject[key] != null ? String(root.settingsObject[key]) : ""
        var trimmed = String(text).trim()
        var valid = trimmed !== "" && (isLatitude
            ? SolarCalc.isValidLatitude(Number(trimmed))
            : SolarCalc.isValidLongitude(Number(trimmed)))
        if (valid && trimmed !== current) {
            root.settingsObject[key] = trimmed
            root.save()
        }
        field.syncEditorFromText()
    }

    // One-line summary of the solar timetable while in location mode.
    function locationTimetableHint() {
        if (!root.isAutoLocationMode())
            return ""
        if (!root.coordsValid)
            return Services.Tr.q("settings.location.computing")
        return Services.Tr.q("settings.location.computed", { sunrise: root.effectiveSunrise, sunset: root.effectiveSunset })
    }

    // Visible reason under the greyed sunrise/sunset fields: in location
    // mode the derived times themselves, otherwise why manual entry is off.
    function autoTimeFooterText() {
        if (root.isAutoTimeMode())
            return ""
        if (root.isAutoLocationMode())
            return root.locationTimetableHint()
        return Services.Tr.q("settings.autoTime.blocked")
    }

    // City commit goes through the injected location service when present
    // (live shell geocodes); otherwise store the text directly (tests).
    // The typed text is persisted first so the async round-trip never wipes
    // the editor and the field binding stays stable throughout.
    function commitCity(field, text) {
        if (!root.settingsObject || !field)
            return
        var next = String(text == null ? "" : text).trim()
        var current = root.settingsObject.autoCity != null ? String(root.settingsObject.autoCity) : ""
        if (next !== current) {
            root.settingsObject.autoCity = next
            root.save()
        }
        cityFieldControl.lastCommittedText = next
        if (root.locationService) {
            // Drop the previous inline error first so the new attempt
            // starts clean; a failure re-sets it via locationError.
            if (root.locationService.clearError)
                root.locationService.clearError()
            root.locationService.geocodeCity(next)
        }
        else if (next === "" && root.locationService)
            root.locationService.clearCity()
        field.syncEditorFromText()
    }

    // Pointer position that asked for a wallpaper switch, in screen coordinates.
    // The settings surface is full-screen, so a row scene point doubles as one;
    // a point still sitting on the surface origin means the pointer never
    // entered the row, which falls back to the screen centre.
    function wallpaperTriggerPoint() {
        var point = wallpaperRow.debugHoverScenePoint
        if (!point || (point.x <= 0 && point.y <= 0)) return null
        return point
    }

    // A failed geocode must not wedge the field: the text-field dedup would
    // otherwise swallow an identical retry, so reopen commits on error.
    onLocationErrorChanged: {
        if (root.locationError !== "" && cityFieldControl)
            cityFieldControl.lastCommittedText = ""
    }

    // Interface language. "auto" follows the OS locale through Tr, so the row
    // only stores the intent; the resolved language lives in services/Tr.qml.
    LazerSettingsRow {
        id: languageRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.language"); descriptionText: Services.Tr.q("settings.language.description")
        defaultValue: root.defaultOf("language")
        currentValue: languageChoiceControl.currentValue
        resetCallback: function() { root.resetKey("language") }
        LazerSettingsChoice {
            id: languageChoiceControl
            model: [{ value: "auto", label: Services.Tr.q("settings.language.auto") }, { value: "zh", label: Services.Tr.q("settings.language.zh") }, { value: "en", label: Services.Tr.q("settings.language.en") }]
            currentValue: root.settingsObject && root.settingsObject.language ? root.settingsObject.language : "auto"
            onValueSelected: function(value) {
                if (root.settingsObject && ["auto", "zh", "en"].indexOf(value) >= 0) {
                    root.settingsObject.language = value
                    root.save()
                }
            }
        }
    }

    // ── Bar fonts ────────────────────────────────────────────────────────
    // These four rows only affect the top bar: the panel's own typography,
    // the launcher, popups and the lock screen keep the application font.
    // FontService populates itself on first reference, so the fc-list scan
    // runs when this page loads rather than on every boot.

    // Slider ceiling follows the bar height: the service derives the largest
    // scale the widget band can hold, and the control must not offer more than
    // that or a drag would clamp silently under the thumb.
    readonly property int scaleSliderMaximum:
        Math.max(100, Math.round(Services.SettingsService.fontScaleMaximum * 100))

    // Replace the model's own placeholder label with the localized one, and
    // make sure the stored value is selectable even when the list has not
    // loaded yet or the file still holds a family this machine no longer has:
    // a dropdown whose current value is absent shows a blank header.
    function fontChoiceModel(choices, current) {
        var list = choices || []
        var stored = String(current == null ? "" : current)
        var out = []
        var hasStored = stored === ""
        for (var i = 0; i < list.length; i++) {
            if (String(list[i].value) === stored)
                hasStored = true
            if (i === 0 && String(list[i].value) === "")
                out.push({ value: "", label: Services.Tr.q("settings.font.followSystem") })
            else
                out.push(list[i])
        }
        if (!hasStored)
            out.push({ value: stored, label: stored })
        return out
    }

    LazerSettingsRow {
        id: fontUIRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.font.ui"); descriptionText: Services.Tr.q("settings.font.ui.description")
        defaultValue: root.defaultOf("fontDefault")
        currentValue: root.settingsObject && root.settingsObject.fontDefault != null ? root.settingsObject.fontDefault : ""
        resetCallback: function() { root.resetKey("fontDefault") }
        LazerSettingsChoice {
            id: fontUIChoiceControl
            model: root.fontChoiceModel(Services.FontService.availableFontList,
                root.settingsObject ? String(root.settingsObject.fontDefault) : "")
            currentValue: root.settingsObject && root.settingsObject.fontDefault != null ? root.settingsObject.fontDefault : ""
            onValueSelected: function(value) {
                if (!root.settingsObject)
                    return
                if (String(root.settingsObject.fontDefault) !== String(value)) {
                    root.settingsObject.fontDefault = value
                    root.save()
                }
            }
        }
    }

    LazerSettingsRow {
        id: fontMonoRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.font.mono"); descriptionText: Services.Tr.q("settings.font.mono.description")
        defaultValue: root.defaultOf("fontFixed")
        currentValue: root.settingsObject && root.settingsObject.fontFixed != null ? String(root.settingsObject.fontFixed) : ""
        resetCallback: function() { root.resetKey("fontFixed") }
        LazerSettingsChoice {
            id: fontMonoChoiceControl
            model: root.fontChoiceModel(Services.FontService.monospaceFontList,
                root.settingsObject ? String(root.settingsObject.fontFixed) : "")
            currentValue: root.settingsObject && root.settingsObject.fontFixed != null ? String(root.settingsObject.fontFixed) : ""
            onValueSelected: function(value) {
                if (!root.settingsObject)
                    return
                // An empty pick falls back to the monospace generic, which is
                // exactly what the stored key already means when blank.
                if (String(root.settingsObject.fontFixed) !== String(value)) {
                    root.settingsObject.fontFixed = value
                    root.save()
                }
            }
        }
    }

    // Scale rows store a factor (0.8–1.4) but present whole percent, so the
    // slider's 5-step ticks read as 5%.
    LazerSettingsRow {
        id: fontUIScaleRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.font.uiScale"); descriptionText: Services.Tr.q("settings.font.uiScale.description")
        defaultValue: root.defaultOf("fontDefaultScale")
        currentValue: root.settingsObject ? root.settingsObject.fontDefaultScale : null
        resetCallback: function() { root.resetKey("fontDefaultScale") }
        LazerSettingsSlider {
            id: fontUIScaleSliderControl; from: 80; to: root.scaleSliderMaximum; stepSize: 5; suffix: "%"
            defaultValue: root.defaultOf("fontDefaultScale") !== undefined
                          ? Math.round(Number(root.defaultOf("fontDefaultScale")) * 100) : undefined
            value: root.settingsObject && isFinite(Number(root.settingsObject.fontDefaultScale))
                   ? Math.round(Number(root.settingsObject.fontDefaultScale) * 100) : 100
            onValueModified: function(value) {
                if (root.settingsObject) {
                    root.settingsObject.fontDefaultScale = Math.max(80, Math.min(root.scaleSliderMaximum, Math.round(value))) / 100
                    root.save()
                }
            }
        }
    }

    LazerSettingsRow {
        id: fontMonoScaleRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.font.monoScale"); descriptionText: Services.Tr.q("settings.font.monoScale.description")
        defaultValue: root.defaultOf("fontFixedScale")
        currentValue: root.settingsObject ? root.settingsObject.fontFixedScale : null
        resetCallback: function() { root.resetKey("fontFixedScale") }
        LazerSettingsSlider {
            id: fontMonoScaleSliderControl; from: 80; to: root.scaleSliderMaximum; stepSize: 5; suffix: "%"
            defaultValue: root.defaultOf("fontFixedScale") !== undefined
                          ? Math.round(Number(root.defaultOf("fontFixedScale")) * 100) : undefined
            value: root.settingsObject && isFinite(Number(root.settingsObject.fontFixedScale))
                   ? Math.round(Number(root.settingsObject.fontFixedScale) * 100) : 100
            onValueModified: function(value) {
                if (root.settingsObject) {
                    root.settingsObject.fontFixedScale = Math.max(80, Math.min(root.scaleSliderMaximum, Math.round(value))) / 100
                    root.save()
                }
            }
        }
    }

    LazerSettingsRow {
        id: wallpaperRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.wallpaperPath"); descriptionText: Services.Tr.q("settings.wallpaperPath.description")
        defaultValue: root.defaultOf("wallpaperPath")
        currentValue: root.settingsObject ? root.settingsObject.wallpaperPath : ""
        resetCallback: function() { root.resetKey("wallpaperPath") }
        LazerSettingsTextField {
            id: wallpaperFieldControl
            text: root.settingsObject ? root.settingsObject.wallpaperPath : ""
            placeholderText: Services.Tr.q("settings.wallpaperPath.placeholder")
            onTextCommitted: function(path) {
                if (!root.settingsObject)
                    return
                if (path === "") {
                    root.settingsObject.wallpaperPath = ""
                    root.save()
                } else if (root.wallpaperService && path !== root.settingsObject.wallpaperPath) {
                    root.wallpaperService.changeWallpaper(path, root.wallpaperTriggerPoint())
                }
            }
            onClearRequested: function() {
                if (!root.settingsObject)
                    return
                if (root.settingsObject.wallpaperPath !== "") {
                    root.settingsObject.wallpaperPath = ""
                    root.save()
                }
            }
        }
    }

    LazerSettingsRow {
        id: wallpaperModeRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.wallpaperMode"); descriptionText: Services.Tr.q("settings.wallpaperMode.description")
        defaultValue: root.defaultOf("wallpaperMode")
        currentValue: wallpaperModeChoiceControl.currentValue
        resetCallback: function() { root.resetKey("wallpaperMode") }
        LazerSettingsChoice {
            id: wallpaperModeChoiceControl
            model: [{ value: "crop", label: Services.Tr.q("settings.wallpaperMode.crop") }, { value: "fit", label: Services.Tr.q("settings.wallpaperMode.fit") }, { value: "stretch", label: Services.Tr.q("settings.wallpaperMode.stretch") }, { value: "tile", label: Services.Tr.q("settings.wallpaperMode.tile") }, { value: "center", label: Services.Tr.q("settings.wallpaperMode.center") }]
            currentValue: root.settingsObject && root.settingsObject.wallpaperMode ? root.settingsObject.wallpaperMode : "crop"
            onValueSelected: function(value) {
                if (root.settingsObject) {
                    root.settingsObject.wallpaperMode = value
                    root.save()
                }
            }
        }
    }

    // Lock-screen clock placement.  The description stays searchable; the
    // visible reason for a greyed row goes in the footer, under the toggle.
    LazerSettingsRow {
        id: lockClockRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.lockClockAutoPlacement")
        descriptionText: root.clockPlacementAvailable
                         ? Services.Tr.q("settings.lockClockAutoPlacement.description")
                         : root.clockPlacementHint
        footerText: root.clockPlacementAvailable ? "" : root.clockPlacementHint
        enabled: root.clockPlacementAvailable
        defaultValue: root.defaultOf("lockClockAutoPlacement")
        currentValue: root.settingsObject ? root.settingsObject.lockClockAutoPlacement : true
        resetCallback: function() { root.resetKey("lockClockAutoPlacement") }
        LazerSettingsToggle {
            id: lockClockToggleControl
            checked: root.settingsObject
                     ? root.settingsObject.lockClockAutoPlacement === true
                     : true
            onToggled: function(value) {
                if (root.settingsObject) {
                    root.settingsObject.lockClockAutoPlacement = value
                    root.save()
                }
            }
        }
    }

    LazerSettingsRow {
        id: colorSchemeRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.colorScheme"); descriptionText: Services.Tr.q("settings.colorScheme.description")
        defaultValue: root.defaultOf("colorScheme")
        currentValue: colorSchemeChoiceControl.currentValue
        resetCallback: function() { root.resetKey("colorScheme") }
        LazerSettingsChoice {
            id: colorSchemeChoiceControl
            model: [{ value: "auto", label: Services.Tr.q("settings.colorScheme.auto") }, { value: "dark", label: Services.Tr.q("settings.colorScheme.dark") }, { value: "light", label: Services.Tr.q("settings.colorScheme.light") }]
            currentValue: root.normalizeColorScheme(root.settingsObject ? root.settingsObject.colorScheme : "auto")
            onValueSelected: function(value) {
                if (root.settingsObject && (value === "auto" || value === "dark" || value === "light")) {
                    root.settingsObject.colorScheme = value
                    root.save()
                }
            }
        }
    }

    // Automatic switching timetable: only editable while the scheme is auto.
    LazerSettingsRow {
        id: autoModeRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.isAutoMode()
        footerText: root.isAutoMode() ? "" : Services.Tr.q("settings.autoMode.blocked")
        labelText: Services.Tr.q("settings.autoMode"); descriptionText: Services.Tr.q("settings.autoMode.description")
        defaultValue: root.defaultOf("colorSchemeAutoMode")
        currentValue: autoModeChoiceControl.currentValue
        resetCallback: function() { root.resetKey("colorSchemeAutoMode") }
        LazerSettingsChoice {
            id: autoModeChoiceControl
            model: [{ value: "time", label: Services.Tr.q("settings.autoMode.time") }, { value: "location", label: Services.Tr.q("settings.autoMode.location") }, { value: "system", label: Services.Tr.q("settings.autoMode.system") }]
            currentValue: root.normalizeAutoMode(root.settingsObject ? root.settingsObject.colorSchemeAutoMode : "time")
            onValueSelected: function(value) {
                if (root.settingsObject && (value === "time" || value === "location" || value === "system")) {
                    root.settingsObject.colorSchemeAutoMode = value
                    root.save()
                }
            }
        }
    }

    LazerSettingsRow {
        id: sunriseRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.isAutoTimeMode()
        footerText: root.autoTimeFooterText()
        labelText: Services.Tr.q("settings.sunrise"); descriptionText: root.isAutoLocationMode() ? root.locationTimetableHint() : Services.Tr.q("settings.sunrise.description")
        defaultValue: root.defaultOf("autoSunrise")
        currentValue: root.settingsObject ? root.settingsObject.autoSunrise : ""
        resetCallback: function() { root.resetKey("autoSunrise") }
        LazerSettingsTextField {
            id: sunriseFieldControl
            text: root.settingsObject ? root.settingsObject.autoSunrise : ""
            placeholderText: "06:30"
            onTextCommitted: function(text) { root.commitTime(sunriseFieldControl, "autoSunrise", text, "06:30") }
        }
    }

    LazerSettingsRow {
        id: sunsetRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.isAutoTimeMode()
        footerText: root.autoTimeFooterText()
        labelText: Services.Tr.q("settings.sunset"); descriptionText: root.isAutoLocationMode() ? root.locationTimetableHint() : Services.Tr.q("settings.sunset.description")
        defaultValue: root.defaultOf("autoSunset")
        currentValue: root.settingsObject ? root.settingsObject.autoSunset : ""
        resetCallback: function() { root.resetKey("autoSunset") }
        LazerSettingsTextField {
            id: sunsetFieldControl
            text: root.settingsObject ? root.settingsObject.autoSunset : ""
            placeholderText: "18:30"
            onTextCommitted: function(text) { root.commitTime(sunsetFieldControl, "autoSunset", text, "18:30") }
        }
    }

    // Location-driven timetable (cf. noctalia LocationService): city resolves
    // to coordinates, then SolarCalc derives sunrise/sunset offline.
    LazerSettingsRow {
        id: cityRow
        width: parent.width - 16; x: 8
        labelText: Services.Tr.q("settings.city")
        searchQuery: root.searchQuery
        enabled: root.isAutoLocationMode()
        // A failed geocode surfaces inline under the field instead of a
        // toast; cleared on the next commit attempt or a success.
        footerText: root.locationError !== ""
            ? root.locationError
            : (root.isAutoLocationMode() ? "" : Services.Tr.q("settings.autoLocation.blocked"))
        defaultValue: root.defaultOf("autoCity")
        currentValue: root.settingsObject ? root.settingsObject.autoCity : ""
        resetCallback: function() { root.resetKey("autoCity") }
        LazerSettingsTextField {
            id: cityFieldControl
            text: root.settingsObject ? root.settingsObject.autoCity : ""
            placeholderText: Services.Tr.q("settings.city.placeholder")
            onTextCommitted: function(text) { root.commitCity(cityFieldControl, text) }
            onClearRequested: function() {
                if (root.locationService)
                    root.locationService.clearCity()
                else if (root.settingsObject && root.settingsObject.autoCity !== "") {
                    root.settingsObject.autoCity = ""
                    root.save()
                }
            }
        }
    }

    // Manual coordinates backing the solar timetable (-90..90 / -180..180).
    LazerSettingsRow {
        id: latitudeRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.isAutoLocationMode()
        footerText: root.isAutoLocationMode() ? "" : Services.Tr.q("settings.autoLocation.blocked")
        labelText: Services.Tr.q("settings.latitude"); descriptionText: Services.Tr.q("settings.latitude.description")
        defaultValue: root.defaultOf("autoLatitude")
        currentValue: root.settingsObject ? root.settingsObject.autoLatitude : ""
        resetCallback: function() { root.resetKey("autoLatitude") }
        LazerSettingsTextField {
            id: latitudeFieldControl
            text: root.settingsObject ? root.settingsObject.autoLatitude : ""
            placeholderText: "31.23"
            onTextCommitted: function(text) { root.commitCoordinate(latitudeFieldControl, "autoLatitude", text, true) }
        }
    }

    // Manual coordinates backing the solar timetable (-90..90 / -180..180).
    LazerSettingsRow {
        id: longitudeRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.isAutoLocationMode()
        footerText: root.isAutoLocationMode() ? "" : Services.Tr.q("settings.autoLocation.blocked")
        labelText: Services.Tr.q("settings.longitude"); descriptionText: Services.Tr.q("settings.longitude.description")
        defaultValue: root.defaultOf("autoLongitude")
        currentValue: root.settingsObject ? root.settingsObject.autoLongitude : ""
        resetCallback: function() { root.resetKey("autoLongitude") }
        LazerSettingsTextField {
            id: longitudeFieldControl
            text: root.settingsObject ? root.settingsObject.autoLongitude : ""
            placeholderText: "121.47"
            onTextCommitted: function(text) { root.commitCoordinate(longitudeFieldControl, "autoLongitude", text, false) }
        }
    }

    // Theme template cards previewing the wallpaper palette per scheme.
    // Loaded by path rather than by type name: naming the type here pulls the
    // whole picker (and its preview pipeline) into every boot's compilation
    // pass, for a panel most sessions never open.
    Loader {
        id: themeSchemePickerLoader
        width: parent.width - 16; x: 8
        source: "ThemeSchemePicker.qml"
        onLoaded: {
            if (!item)
                return
            item.searchQuery = Qt.binding(() => root.searchQuery)
            item.settingsObject = Qt.binding(() => root.settingsObject)
            item.saveCallback = Qt.binding(() => root.saveCallback)
            item.defaults = Qt.binding(() => root.defaults)
            item.resetCallback = function(key, value) { root.resetKey(key) }
        }
    }

    LazerSettingsRow {
        id: panelOpacityRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.panelOpacity"); descriptionText: Services.Tr.q("settings.panelOpacity.description")
        defaultValue: root.defaultOf("panelOpacity")
        currentValue: root.settingsObject ? root.settingsObject.panelOpacity : null
        resetCallback: function() { root.resetKey("panelOpacity") }
        LazerSettingsSlider {
            id: panelOpacitySliderControl; from: 0.35; to: 1; stepSize: 0.05
            defaultValue: root.defaultOf("panelOpacity")
            value: root.settingsObject ? root.settingsObject.panelOpacity : 0.9
            onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.panelOpacity = Math.max(0.35, Math.min(1, value)); root.save() } }
        }
    }

    LazerSettingsRow {
        id: enableBlurRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.enableBlur")
        defaultValue: root.defaultOf("enableBlur")
        currentValue: root.settingsObject ? root.settingsObject.enableBlur : null
        resetCallback: function() { root.resetKey("enableBlur") }
        LazerSettingsToggle {
            id: enableBlurToggleControl; checked: root.settingsObject ? root.settingsObject.enableBlur : false
            onToggled: function(value) { if (root.settingsObject) { root.settingsObject.enableBlur = value; root.save() } }
        }
    }

    LazerSettingsRow {
        id: blurSurfaceRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.settingsObject ? root.settingsObject.enableBlur : false
        footerText: root.settingsObject && root.settingsObject.enableBlur ? "" : Services.Tr.q("settings.blurSurfaceOpacity.blocked")
        labelText: Services.Tr.q("settings.blurSurfaceOpacity"); descriptionText: Services.Tr.q("settings.blurSurfaceOpacity.description")
        defaultValue: root.defaultOf("blurSurfaceOpacity")
        currentValue: root.settingsObject ? root.settingsObject.blurSurfaceOpacity : null
        resetCallback: function() { root.resetKey("blurSurfaceOpacity") }
        LazerSettingsSlider {
            id: blurSurfaceOpacitySliderControl; from: 0; to: 1; stepSize: 0.05
            defaultValue: root.defaultOf("blurSurfaceOpacity")
            value: root.settingsObject ? root.settingsObject.blurSurfaceOpacity : 0.35
            onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.blurSurfaceOpacity = Math.max(0, Math.min(1, value)); root.save() } }
        }
    }

    // niri overview backdrop — wallpaper blur/tint rendered inside niri's overview
    LazerSettingsRow {
        id: overviewBackgroundRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.overviewBackground"); descriptionText: Services.Tr.q("settings.overviewBackground.description")
        defaultValue: root.defaultOf("overviewBackground")
        currentValue: root.settingsObject ? root.settingsObject.overviewBackground : null
        resetCallback: function() { root.resetKey("overviewBackground") }
        LazerSettingsToggle {
            id: overviewBackgroundToggleControl
            checked: root.settingsObject ? root.settingsObject.overviewBackground : false
            onToggled: function(value) { if (root.settingsObject) { root.settingsObject.overviewBackground = value; root.save() } }
        }
    }

    LazerSettingsRow {
        id: overviewSolidRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.settingsObject ? root.settingsObject.overviewBackground : false
        footerText: root.settingsObject && root.settingsObject.overviewBackground ? "" : Services.Tr.q("settings.overviewBackground.blocked")
        labelText: Services.Tr.q("settings.overviewBackgroundSolid"); descriptionText: Services.Tr.q("settings.overviewBackgroundSolid.description")
        defaultValue: root.defaultOf("overviewBackgroundSolid")
        currentValue: root.settingsObject ? root.settingsObject.overviewBackgroundSolid : null
        resetCallback: function() { root.resetKey("overviewBackgroundSolid") }
        LazerSettingsToggle {
            id: overviewSolidToggleControl
            checked: root.settingsObject ? root.settingsObject.overviewBackgroundSolid : false
            onToggled: function(value) { if (root.settingsObject) { root.settingsObject.overviewBackgroundSolid = value; root.save() } }
        }
    }

    LazerSettingsRow {
        id: overviewBlurRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.settingsObject ? (root.settingsObject.overviewBackground && !root.settingsObject.overviewBackgroundSolid) : false
        footerText: root.settingsObject && root.settingsObject.overviewBackground
            ? (root.settingsObject.overviewBackgroundSolid ? Services.Tr.q("settings.overviewBlur.blockedSolid") : "")
            : Services.Tr.q("settings.overviewBackground.blocked")
        labelText: Services.Tr.q("settings.overviewBlur"); descriptionText: Services.Tr.q("settings.overviewBlur.description")
        defaultValue: root.defaultOf("overviewBackgroundBlur")
        currentValue: root.settingsObject ? root.settingsObject.overviewBackgroundBlur : null
        resetCallback: function() { root.resetKey("overviewBackgroundBlur") }
        LazerSettingsSlider {
            id: overviewBlurSliderControl; from: 0; to: 1; stepSize: 0.05
            defaultValue: root.defaultOf("overviewBackgroundBlur")
            value: root.settingsObject ? root.settingsObject.overviewBackgroundBlur : 0.4
            onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.overviewBackgroundBlur = Math.max(0, Math.min(1, value)); root.save() } }
        }
    }

    LazerSettingsRow {
        id: overviewTintRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.settingsObject ? root.settingsObject.overviewBackground : false
        footerText: root.settingsObject && root.settingsObject.overviewBackground ? "" : Services.Tr.q("settings.overviewBackground.blocked")
        labelText: Services.Tr.q("settings.overviewTint"); descriptionText: Services.Tr.q("settings.overviewTint.description")
        defaultValue: root.defaultOf("overviewBackgroundTint")
        currentValue: root.settingsObject ? root.settingsObject.overviewBackgroundTint : null
        resetCallback: function() { root.resetKey("overviewBackgroundTint") }
        LazerSettingsSlider {
            id: overviewTintSliderControl; from: 0; to: 1; stepSize: 0.05
            defaultValue: root.defaultOf("overviewBackgroundTint")
            value: root.settingsObject ? root.settingsObject.overviewBackgroundTint : 0.5
            onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.overviewBackgroundTint = Math.max(0, Math.min(1, value)); root.save() } }
        }
    }

    // 屏幕伪圆角：用黑色边框遮罩模拟显示器圆角
    LazerSettingsRow {
        id: screenCornersRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.screenRoundedCorners"); descriptionText: Services.Tr.q("settings.screenRoundedCorners.description")
        defaultValue: root.defaultOf("screenRoundedCorners")
        currentValue: root.settingsObject ? root.settingsObject.screenRoundedCorners : null
        resetCallback: function() { root.resetKey("screenRoundedCorners") }
        LazerSettingsToggle {
            id: screenCornersToggleControl
            checked: root.settingsObject ? root.settingsObject.screenRoundedCorners !== false : true
            onToggled: function(value) { if (root.settingsObject) { root.settingsObject.screenRoundedCorners = value; root.save() } }
        }
    }

    LazerSettingsRow {
        id: screenCornerRadiusRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        enabled: root.settingsObject ? root.settingsObject.screenRoundedCorners !== false : false
        footerText: root.settingsObject && root.settingsObject.screenRoundedCorners === false
            ? Services.Tr.q("settings.screenCornerRadius.blocked") : ""
        labelText: Services.Tr.q("settings.screenCornerRadius"); descriptionText: Services.Tr.q("settings.screenCornerRadius.description")
        defaultValue: root.defaultOf("screenCornerRadius")
        currentValue: root.settingsObject ? root.settingsObject.screenCornerRadius : null
        resetCallback: function() { root.resetKey("screenCornerRadius") }
        LazerSettingsSlider {
            id: screenCornerRadiusSliderControl; from: 0; to: 32; stepSize: 1
            defaultValue: root.defaultOf("screenCornerRadius")
            value: root.settingsObject ? root.settingsObject.screenCornerRadius : 16
            onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.screenCornerRadius = Math.round(Math.max(0, Math.min(32, value))); root.save() } }
        }
    }

    LazerSettingsRow {
        id: glassHighlightRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.glassHighlightIntensity"); descriptionText: Services.Tr.q("settings.glassHighlightIntensity.description")
        defaultValue: root.defaultOf("glassHighlightIntensity")
        currentValue: root.settingsObject ? root.settingsObject.glassHighlightIntensity : null
        resetCallback: function() { root.resetKey("glassHighlightIntensity") }
        LazerSettingsSlider {
            id: glassHighlightIntensitySliderControl; from: 0; to: 1; stepSize: 0.05
            defaultValue: root.defaultOf("glassHighlightIntensity")
            value: root.settingsObject ? root.settingsObject.glassHighlightIntensity : 0.56
            onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.glassHighlightIntensity = Math.max(0, Math.min(1, value)); root.save() } }
        }
    }

    LazerSettingsRow {
        id: glassGlowRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.glassGlowIntensity"); descriptionText: Services.Tr.q("settings.glassGlowIntensity.description")
        defaultValue: root.defaultOf("glassGlowIntensity")
        currentValue: root.settingsObject ? root.settingsObject.glassGlowIntensity : null
        resetCallback: function() { root.resetKey("glassGlowIntensity") }
        LazerSettingsSlider {
            id: glassGlowIntensitySliderControl; from: 0; to: 1; stepSize: 0.05
            defaultValue: root.defaultOf("glassGlowIntensity")
            value: root.settingsObject ? root.settingsObject.glassGlowIntensity : 0.22
            onValueModified: function(value) { if (root.settingsObject) { root.settingsObject.glassGlowIntensity = Math.max(0, Math.min(1, value)); root.save() } }
        }
    }

    LazerSettingsRow {
        id: themeAdaptiveRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.themeAdaptation")
        defaultValue: root.defaultOf("glassThemeAdaptive")
        currentValue: root.settingsObject ? root.settingsObject.glassThemeAdaptive : null
        resetCallback: function() { root.resetKey("glassThemeAdaptive") }
        LazerSettingsToggle { id: glassThemeAdaptiveToggleControl; checked: root.settingsObject ? root.settingsObject.glassThemeAdaptive : true; onToggled: function(value) { if (root.settingsObject) { root.settingsObject.glassThemeAdaptive = value; root.save() } } }
    }
    LazerSettingsRow {
        id: themeAdaptationRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.themeColor"); descriptionText: Services.Tr.q("settings.themeColor.description")
        defaultValue: root.defaultOf("themeAdaptation")
        currentValue: root.settingsObject ? root.settingsObject.themeAdaptation : null
        resetCallback: function() { root.resetKey("themeAdaptation") }
        LazerSettingsToggle { id: themeAdaptationToggleControl; checked: root.settingsObject ? root.settingsObject.themeAdaptation !== false : true; onToggled: function(value) { if (root.settingsObject) { root.settingsObject.themeAdaptation = value; root.save() } } }
    }

    // Preset color scheme cards (active while wallpaper adaptation is off).
    Loader {
        id: presetSchemePickerLoader
        width: parent.width - 16; x: 8
        source: "PresetSchemePicker.qml"
        onLoaded: {
            if (!item)
                return
            item.searchQuery = Qt.binding(() => root.searchQuery)
            item.settingsObject = Qt.binding(() => root.settingsObject)
            item.saveCallback = Qt.binding(() => root.saveCallback)
        }
    }

    // Push system light/dark preference independently of template sync.
    LazerSettingsRow {
        id: syncSystemThemeRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.syncSystemTheme"); descriptionText: Services.Tr.q("settings.syncSystemTheme.description")
        defaultValue: root.defaultOf("syncSystemTheme")
        currentValue: root.settingsObject ? root.settingsObject.syncSystemTheme : null
        resetCallback: function() { root.resetKey("syncSystemTheme") }
        LazerSettingsToggle { id: syncSystemThemeToggleControl; checked: root.settingsObject ? root.settingsObject.syncSystemTheme !== false : true; onToggled: function(value) { if (root.settingsObject) { root.settingsObject.syncSystemTheme = value; root.save() } } }
    }
    LazerSettingsRow {
        id: syncAppThemesRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.syncAppThemes"); descriptionText: Services.Tr.q("settings.syncAppThemes.description")
        defaultValue: root.defaultOf("syncAppThemes")
        currentValue: root.settingsObject ? root.settingsObject.syncAppThemes : null
        resetCallback: function() { root.resetKey("syncAppThemes") }
        LazerSettingsToggle { id: syncAppThemesToggleControl; checked: root.settingsObject ? root.settingsObject.syncAppThemes === true : false; onToggled: function(value) { if (root.settingsObject) { root.settingsObject.syncAppThemes = value; root.save() } } }
    }
    LazerSettingsRow {
        id: terminalClearTextRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.terminalClearText"); descriptionText: Services.Tr.q("settings.terminalClearText.description")
        defaultValue: root.defaultOf("terminalClearText")
        currentValue: root.settingsObject ? root.settingsObject.terminalClearText : null
        resetCallback: function() { root.resetKey("terminalClearText") }
        LazerSettingsToggle { id: terminalClearTextToggleControl; checked: root.settingsObject ? root.settingsObject.terminalClearText !== false : true; onToggled: function(value) { if (root.settingsObject) { root.settingsObject.terminalClearText = value; root.save() } } }
    }
    LazerSettingsRow {
        id: rippleRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.ripplePulse"); descriptionText: Services.Tr.q("settings.ripplePulse.description")
        defaultValue: root.defaultOf("ripplePulseEnabled")
        currentValue: root.settingsObject ? root.settingsObject.ripplePulseEnabled : null
        resetCallback: function() { root.resetKey("ripplePulseEnabled") }
        LazerSettingsToggle { id: ripplePulseToggleControl; checked: root.settingsObject ? root.settingsObject.ripplePulseEnabled : true; onToggled: function(value) { if (root.settingsObject) { root.settingsObject.ripplePulseEnabled = value; root.save() } } }
    }
    LazerSettingsRow {
        id: flashGlowRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.flashGlow"); descriptionText: Services.Tr.q("settings.flashGlow.description")
        defaultValue: root.defaultOf("flashGlowEnabled")
        currentValue: root.settingsObject ? root.settingsObject.flashGlowEnabled : null
        resetCallback: function() { root.resetKey("flashGlowEnabled") }
        LazerSettingsToggle { id: flashGlowToggleControl; checked: root.settingsObject ? root.settingsObject.flashGlowEnabled !== false : true; onToggled: function(value) { if (root.settingsObject) { root.settingsObject.flashGlowEnabled = value; root.save() } } }
    }
    LazerSettingsRow {
        id: reducedMotionRow
        width: parent.width - 16; x: 8
        searchQuery: root.searchQuery
        labelText: Services.Tr.q("settings.reducedMotionMode"); descriptionText: Services.Tr.q("settings.reducedMotionMode.description")
        defaultValue: root.defaultOf("reducedMotionMode")
        currentValue: root.settingsObject ? String(root.settingsObject.reducedMotionMode || "off") : "off"
        resetCallback: function() { root.resetKey("reducedMotionMode") }
        LazerSettingsChoice {
            id: reducedMotionChoiceControl
            options: [
                { value: "off", label: Services.Tr.q("settings.reducedMotionMode.off") },
                { value: "auto", label: Services.Tr.q("settings.reducedMotionMode.auto") },
                { value: "on", label: Services.Tr.q("settings.reducedMotionMode.on") }
            ]
            currentValue: root.settingsObject ? String(root.settingsObject.reducedMotionMode || "off") : "off"
            onActivated: function(value) {
                if (root.settingsObject) {
                    root.settingsObject.reducedMotionMode = String(value)
                    root.save()
                }
            }
        }
    }
}
