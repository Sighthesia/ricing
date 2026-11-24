// Offscreen token dumper for the light/dark parity audit.
//
// Loads the REAL LazerTheme singleton from the repo (no hand-copied constants)
// with fake settings/color services standing in for the live shell, and prints
// every audited token once, as tab-separated fields:
//
//   color:  <name>\tcolor\t<r>\t<g>\t<b>\t<a>     (sRGB channels, 0..1)
//   real:   <name>\treal\t<value>
//   bool:   <name>\tbool\t<true|false>
//   string: <name>\tstring\t<value>
//   absent: <name>\tmissing\t            (token not declared on LazerTheme)
//
// Driven by scripts/check-theme-parity.py, which runs this file once per scheme
// (a fresh process per scheme is what keeps `lightScheme` from being read
// through a half-updated binding) and reads the dump off stderr:
//
//   QT_FORCE_STDERR_LOGGING=1 QT_QPA_PLATFORM=offscreen \
//     qml6 scripts/theme-parity-dump.qml -- light 2> dump_light.txt
//
// The scheme arrives after `--`, because qml6 treats every positional argument
// as a QML file to load; the `--` separator is what keeps it from trying to open
// a file called `light`. The import below is relative, so the file runs from any
// working directory.
//
// Only reads LazerTheme; nothing here paints or maps a surface.
import QtQuick
import "../modules/lazerbar"

Item {
    id: root

    // --- injected fakes -----------------------------------------------------
    // The only fields LazerTheme reads off settingsService: `adapt` wants
    // appearance.themeAdaptation (and presetScheme), `lightScheme` wants
    // effectiveColorScheme, glowEnabled wants appearance.flashGlowEnabled.
    property var fakeSettings: QtObject {
        property string effectiveColorScheme: "dark"
        property QtObject appearance: QtObject {
            property bool themeAdaptation: true
            property string presetScheme: ""
            property bool flashGlowEnabled: true
        }
    }

    // A fixed palette fixture: the wallpapered session the parity rules were
    // reviewed against. It is deliberately frozen here rather than read from
    // colors.json, so the gate measures the same input for every user and every
    // run. A different palette moves these numbers — and some verdicts with it.
    property var fakePaletteDark: QtObject {
        property color mPrimary: "#e58167"
        property color mOnSurface: "#f3f2f2"
        property color mSurface: "#291814"
        property color mSurfaceContainerLow: "#221411"
        property color mSurfaceContainerHigh: "#3e251e"
        property color mSurfaceContainerHighest: "#4c2d25"
        property color mPrimaryContainer: "#8f260b"
        property color mOutline: "#74645f"
        property color mOnSurfaceVariant: "#b6b0af"
        property color mTertiary: "#c3e151"
        property color mSecondary: "#ffb4a8"
        property color mError: "#ffb4ab"
    }
    property var fakePaletteLight: QtObject {
        property color mPrimary: "#c44422"
        property color mOnSurface: "#1b1918"
        property color mSurface: "#f8dbd3"
        property color mSurfaceContainerLow: "#f9e2dc"
        property color mSurfaceContainerHigh: "#f3c6b9"
        property color mSurfaceContainerHighest: "#f0b7a8"
        property color mPrimaryContainer: "#e6bdb3"
        property color mOutline: "#a97365"
        property color mOnSurfaceVariant: "#534c4b"
        property color mTertiary: "#7e981a"
        property color mSecondary: "#8e4c3a"
        property color mError: "#ba1a1a"
    }

    // Every token the audit reads. Grouped by the family that judges it.
    readonly property var colorTokens: [
        // surfaces
        "bgDark", "bgLight", "barSurface", "paperWhite",
        "settingsRail", "settingsPanel", "settingsSection", "settingsCard",
        "settingsCardHover", "settingsControlSurface", "settingsSearchSurface",
        "settingsTrack", "settingsToggleOff", "notificationRail",
        "overlayHeaderSurface", "overlaySectionSurface", "overlayContentSurface",
        "popupBackground", "musicBackground", "tooltipBackground", "settingsMenuBackground",
        // text
        "textPrimary", "textMuted", "barSubtitle", "barSubtitleOutline",
        "settingsNavInactive", "hoverForeground", "barIcon", "iconInactive", "musicMuted",
        // states
        "hoverFill", "pressedFill", "lightHoverWash", "activeFill",
        "settingsRowHover", "settingsSelected", "modeContainer",
        "modeContainerBorder", "focusRing", "settingsMenuHover", "settingsRow",
        // events
        "flashWash", "barTickWash", "barBeatTrackWash", "clickFlashWash",
        "notificationFlash", "errorFlash", "flashGlow", "glowPulseRing",
        // accents / semantic
        "accentColor", "settingsAccent", "osuPink", "osuGreen", "musicGold",
        "errorColor", "settingsWarning", "nubGlowColor", "settingsSliderThumb",
        "settingsSliderThumbLight", "settingsResetSurface", "settingsResetSurfaceHover",
        "osuButtonActive", "osuButtonHover",
        // borders / dividers
        "divider", "popupBorder", "settingsMenuBorder", "tooltipBorder",
        "settingsPanelBorder", "settingsTrackFocus"
    ]

    readonly property var realTokens: [
        "markTickPeak", "barTickPeak", "barTickGain", "flashGlowEdge", "glowOverlap",
        "glowPeakClick", "glowPeakBeat", "glowPeakSweep", "glowPeakEntry",
        "glowReachNarrow", "glowReach", "glowReachWide",
        "nubGlowOpacity", "settingsScrimOpacity"
    ]

    readonly property var boolTokens: ["adapt", "lightScheme", "glowEnabled"]

    // Event multipliers live on MotionTokens (click tier) and at the call sites
    // that scale it; dumping the ones MotionTokens owns keeps the audit from
    // hand-copying a constant.
    readonly property var motionTokens: [
        "clickFlashOpacity", "clickFlashDuration", "fast", "medium", "slow"
    ]

    // glowFor() is a function, not a token: the audit needs the concrete
    // results for the four input classes the brief names, plus the no-surface
    // branch (a host that cannot name what it lands on passes "transparent").
    readonly property var glowCases: [
        ["glowFor_flashWash_barSurface", function() { return LazerTheme.glowFor(LazerTheme.flashWash, LazerTheme.barSurface) }],
        ["glowFor_accent_barSurface", function() { return LazerTheme.glowFor(LazerTheme.accentColor, LazerTheme.barSurface) }],
        ["glowFor_osuGreen_barSurface", function() { return LazerTheme.glowFor(LazerTheme.osuGreen, LazerTheme.barSurface) }],
        ["glowFor_osuPink_barSurface", function() { return LazerTheme.glowFor(LazerTheme.osuPink, LazerTheme.barSurface) }],
        // A host that cannot name its surface reaches glowFor through a
        // `property color surfaceColor: "transparent"`, so the real call path
        // passes a transparent COLOR, not the string literal.
        ["glowFor_clickFlashWash_noSurface", function() { return LazerTheme.glowFor(LazerTheme.clickFlashWash, Qt.rgba(0, 0, 0, 0)) }],
        ["glowFor_flashWash_noSurface", function() { return LazerTheme.glowFor(LazerTheme.flashWash, Qt.rgba(0, 0, 0, 0)) }],
        ["glowFor_osuGreen_noSurface", function() { return LazerTheme.glowFor(LazerTheme.osuGreen, Qt.rgba(0, 0, 0, 0)) }],
        // Same input as the string literal, to show what a direct caller that
        // does not route through a `color` property would get.
        ["glowFor_clickFlashWash_rawString", function() { return LazerTheme.glowFor(LazerTheme.clickFlashWash, "transparent") }],
        ["glowFor_errorFlash_barSurface", function() { return LazerTheme.glowFor(LazerTheme.errorFlash, LazerTheme.barSurface) }]
    ]

    function fmt(v) { return Number(v).toFixed(6) }

    function emitColor(name, c) {
        if (!c || typeof c.r !== "number") {
            print(name + "\tmissing\t")
            return
        }
        print(name + "\tcolor\t" + fmt(c.r) + "\t" + fmt(c.g) + "\t" + fmt(c.b) + "\t" + fmt(c.a))
    }

    function emit(name) {
        var v = LazerTheme[name]
        if (v === undefined) {
            print(name + "\tmissing\t")
            return
        }
        var t = typeof v
        if (t === "number") {
            print(name + "\treal\t" + v)
            return
        }
        if (t === "boolean") {
            print(name + "\tbool\t" + v)
            return
        }
        if (t === "string") {
            print(name + "\tstring\t" + v)
            return
        }
        if (v && typeof v === "object" && typeof v.r === "number") {
            emitColor(name, v)
            return
        }
        print(name + "\tother\t" + v)
    }

    Component.onCompleted: {
        // Scheme comes from the word after `--` on the command line; a missing
        // or unrecognised word falls back to dark, which is the shell's default.
        var scheme = "dark"
        var argv = Qt.application.arguments
        for (var a = 0; a < argv.length; a++) {
            var word = String(argv[a]).toLowerCase()
            if (word === "light" || word === "dark") scheme = word
        }
        fakeSettings.effectiveColorScheme = scheme
        LazerTheme.settingsService = fakeSettings
        LazerTheme.colorService = scheme === "light" ? fakePaletteLight : fakePaletteDark

        print("scheme\tstring\t" + scheme)
        for (var i = 0; i < boolTokens.length; i++)
            emit(boolTokens[i])
        var p = scheme === "light" ? fakePaletteLight : fakePaletteDark
        var paletteNames = ["mPrimary", "mOnSurface", "mSurface", "mSurfaceContainerLow",
            "mSurfaceContainerHigh", "mSurfaceContainerHighest", "mPrimaryContainer",
            "mOutline", "mOnSurfaceVariant", "mTertiary", "mSecondary", "mError"]
        for (i = 0; i < paletteNames.length; i++)
            emitColor("palette." + paletteNames[i], p[paletteNames[i]])
        for (i = 0; i < colorTokens.length; i++)
            emit(colorTokens[i])
        for (i = 0; i < realTokens.length; i++)
            emit(realTokens[i])
        for (i = 0; i < glowCases.length; i++)
            emitColor(glowCases[i][0], glowCases[i][1]())
        for (i = 0; i < motionTokens.length; i++)
            print("motion." + motionTokens[i] + "\treal\t" + MotionTokens[motionTokens[i]])
        Qt.quit()
    }
}
