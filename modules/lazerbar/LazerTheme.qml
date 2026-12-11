pragma Singleton
import QtQuick

// Centralize the lazer bar's visual language. Geometry tokens stay static;
// color tokens follow the wallpaper-extracted Material palette when the
// Theme Adaptation setting is enabled, otherwise they fall back to the
// built-in violet/osu defaults.
// Injection design: keep the singleton loadable without Quickshell, so it
// loads standalone and every token resolves deterministically, while the live
// shell injects the palette at startup (see shell.qml). When no palette is
// injected, adapt stays false and every token resolves to the built-in
// fallback.
QtObject {
    id: root

    // Injected by the shell runtime; null when instantiated standalone.
    // The shell binds these to Services.SettingsService / Services.Color
    // so the palette stays reactive without this singleton importing Services.
    property var settingsService: null
    property var colorService: null

    // Recolor from the ColorService palette (wallpaper extraction OR a
    // selected color scheme preset) unless the user is on the legacy
    // built-in palette: adaptation on, or adaptation off with a preset.
    readonly property bool adapt: settingsService
        ? (settingsService.appearance.themeAdaptation !== false
           || String(settingsService.appearance.presetScheme || "") !== "")
        : false

    // Wrap a palette color with an explicit alpha so translucent overlays
    // keep their original compositing while adopting the extracted hue.
    function shade(baseColor, alpha) {
        return Qt.rgba(baseColor.r, baseColor.g, baseColor.b, alpha)
    }

    // Linear RGB blend used to mute light-scheme surfaces toward paper white.
    // Monotonic in lightness so the panel < section < card order is preserved.
    function mix(firstColor, secondColor, ratio) {
        var t = Number(ratio)
        if (!isFinite(t))
            t = 0.5
        t = Math.max(0, Math.min(1, t))
        return Qt.rgba(firstColor.r + (secondColor.r - firstColor.r) * t,
            firstColor.g + (secondColor.g - firstColor.g) * t,
            firstColor.b + (secondColor.b - firstColor.b) * t,
            firstColor.a + (secondColor.a - firstColor.a) * t)
    }

    readonly property color bgDark: adapt && colorService ? colorService.mSurface : "#18171C"
    // Light-scheme bar surface follows the extracted palette the same way
    // bgDark does (Color switches palettes by effective scheme); the fixed
    // value only serves the wallpaper-adaptation opt-out.
    readonly property color bgLight: adapt && colorService ? colorService.mSurface : "#F2F0F5"
    readonly property color modeContainer: adapt && colorService ? shade(colorService.mSurface, 0x24 / 255) : "#241F272B"
    // Edge hairlines, one rule for all of them (popup, menu, tooltip, the mode
    // container): dark draws a white wash because an ink field is the only place
    // white has headroom; on paper the same white lands 1.5..3 dL above its host
    // and the edge is gone (measured +3.2 dL on the light popup, against +14.9 on
    // the dark one). The light scheme draws ink at the same nominal weight, which
    // does the same job in the direction paper has room for.
    readonly property color modeContainerBorder: lightScheme
        ? shade(barIcon, 0x1A / 255)
        : "#0FFFFFFF"
    readonly property color osuPink: adapt && colorService ? colorService.mPrimary : "#FF66AA"
    readonly property color osuGreen: adapt && colorService ? colorService.mTertiary : "#00FFA2"
    // Wave-curtain bands shared by the launcher wave panel and the lock
    // screen reveal. Anchored on the (wallpaper-adapted) osu pink so every
    // wave surface carries the wallpaper hue; the adaptation opt-out keeps
    // the original fixed pinks pixel-identical.
    readonly property var wavePalette: adapt && colorService ? ({
        light4: mix(osuPink, paperWhite, 0.30),
        light3: mix(osuPink, paperWhite, 0.12),
        dark4: mix(osuPink, Qt.rgba(0, 0, 0, 1), 0.25),
        dark3: mix(osuPink, Qt.rgba(0, 0, 0, 1), 0.45)
    }) : ({
        light4: "#F492B8",
        light3: "#E56E97",
        dark4: "#AC3F63",
        dark3: "#75293F"
    })
    readonly property color iconInactive: adapt && colorService ? shade(colorService.mOnSurfaceVariant, 0.72) : "#A0A0A0"
    readonly property color textPrimary: adapt && colorService ? colorService.mOnSurface : "#FFFFFF"
    readonly property color textMuted: adapt && colorService ? colorService.mOnSurfaceVariant : "#B8B4BC"
    // Top-bar secondary text — A+C: brighter muted derived from
    // textPrimary (white/mOnSurface) at 0.82 alpha so 11px subtitles
    // stay readable on bgDark/mSurface without collapsing hierarchy.
    readonly property color barSubtitle: shade(textPrimary, 0.82)
    // Persistent edge separation for 11px secondary lines. A very light
    // outline has to follow the scheme's polarity, not its background: an
    // outline in the surface's own direction (white on a light surface)
    // disappears into the wash it is meant to separate from, so both
    // variants darken/lighten AGAINST the ink instead. The subtitle's
    // resting tone is unchanged — the glyph fill is what the eye reads,
    // the outline only firms up the edge over animated surfaces (spectrum,
    // wallpaper) and busy wallpaper regions.
    readonly property color barSubtitleOutline: lightScheme
        ? Qt.rgba(1, 1, 1, 0.16)
        : Qt.rgba(0, 0, 0, 0.24)
    readonly property color hoverForeground: lightScheme ? barIcon : "#FFFFFF"
    // Interactive feedback inverts with the scheme: light surfaces take a
    // low-alpha ink wash (white washes are invisible there); pressed stays
    // fainter than hover. Active highlight reads as a container tint in
    // light mode instead of a translucent mid-tone patch.
    //
    // The wash is the light scheme's only hover token, and it is one token
    // rather than a tone per host, because an overlay hover is painted over
    // whatever surface its row happens to live on. An opaque tone cannot do
    // that job: the rail IS `settingsRail`, so naming the rail for its own
    // rows painted the highlight in its own background colour and the hover
    // vanished. It also has to be translucent to survive the swap — a
    // `Behavior on color` animates out of `"transparent"` (transparent BLACK),
    // so an opaque light target travels through dark desaturated frames on the
    // way in and the hover reads as a grey block before it resolves. A wash is
    // dark at any alpha and already faint, so the ramp stays next to the host
    // the whole way. Measured over the light rail, the opaque ramp dips to
    // #B7958C at saturation 0.23 against the host's 0.50 and lands on the host;
    // the wash runs monotone #F4C7BB -> #E4BAAF.
    readonly property color lightHoverWash: lightScheme ? shade(barIcon, 0x14 / 255) : "transparent"
    readonly property color hoverFill: lightScheme ? lightHoverWash : "#18FFFFFF"
    readonly property color pressedFill: lightScheme ? shade(barIcon, 0x0A / 255) : "#0FFFFFFF"
    // Bar glyph tint follows the painted bar surface: light scheme tints
    // with the palette's on-surface ink (fallback near-black), dark scheme
    // keeps white, independent of the wallpaper-adaptation opt-out so the
    // shared white-stroke glyph set stays legible on both schemes.
    readonly property bool lightScheme: settingsService ? settingsService.effectiveColorScheme === "light" : false
    readonly property color barIcon: lightScheme
        ? (adapt && colorService ? colorService.mOnSurface : "#1D1B20")
        : "#FFFFFF"
    readonly property color activeFill: adapt && colorService
        ? (lightScheme ? shade(colorService.mPrimaryContainer, 0x99 / 255)
                       : shade(colorService.mTertiary, 0x24 / 255))
        : "#2400FFA2"
    // Single shear driving every bar/popup surface: 0 keeps the whole system
    // upright (orthogonal rectangles, vertical accent rules), a negative value
    // tilts it back into the 14-degree forward-slash cascade.
    readonly property real barSlantShear: 0
    // Stepped cascade tier tints, driven by the active theme hue rather than
    // neutral black/grey.
    readonly property color _barWedgeHue: lightScheme
        ? mix(barIcon, accentColor, 0.28)
        : mix(Qt.darker(bgDark, 1.8), accentColor, 0.14)
    // Widget-level backdrops inside the bar: the stepped cascade behind widget
    // groups and the cradle behind the workspace strip. Widget surfaces, not the
    // bar's own field - off, the bar keeps its fill and the widgets sit on it
    // bare, painting only their hover/selected tints, glyphs and indicators.
    readonly property bool barWidgetBackdropsEnabled: false
    readonly property color barWedgeTier1: barWidgetBackdropsEnabled ? (lightScheme
        ? shade(_barWedgeHue, 0.06)
        : shade(_barWedgeHue, 0.22)) : "transparent"
    readonly property color barWedgeTier2: barWidgetBackdropsEnabled ? (lightScheme
        ? shade(_barWedgeHue, 0.11)
        : shade(_barWedgeHue, 0.40)) : "transparent"
    readonly property color barWedgeTier3: barWidgetBackdropsEnabled ? (lightScheme
        ? shade(_barWedgeHue, 0.16)
        : shade(_barWedgeHue, 0.56)) : "transparent"
    readonly property color barWedgeCradle: barWidgetBackdropsEnabled ? (lightScheme
        ? shade(_barWedgeHue, 0.09)
        : shade(_barWedgeHue, 0.36)) : "transparent"
    readonly property color barInvertedText: adapt && colorService
        ? colorService.mOnPrimary
        : (lightScheme ? paperWhite : "#1A1210")
    readonly property color barWorkspaceInactive: lightScheme
        ? shade(barIcon, 0.65)
        : shade(textPrimary, 0.64)
    // Warm amber accent for battery charging/plugged telemetry, staying
    // harmonious with adapted primary palettes in both schemes.
    readonly property color barPowerAccent: lightScheme
        ? Qt.darker("#E8A91C", 1.55)
        : "#F0C078"
    // Softer secondary level accent (e.g. brightness bar beside volume).
    readonly property color barSecondaryLevel: lightScheme
        ? shade(barIcon, 0.55)
        : mix(accentColor, paperWhite, 0.46)
    readonly property color focusRing: adapt && colorService ? colorService.mPrimary : "#FFF2F8"
    // Beat/tick flash wash: the light a flash pushes its host's own colour with.
    //
    // Both schemes answer with paper, and a mark's flash is one event in both: the
    // strip is lifted toward white while its own hue stays in the result (a green
    // mark goes pale lime, an accent fill goes pale salmon), so the wash and the
    // halo around it are the same family - which is what makes a flash read as one
    // gesture instead of two colours.
    //
    // The light scheme used to take the accent's tint here instead, on the theory
    // that a hue-carrying wash would keep the colour a paper wash spends. Measured
    // against the workspace mark it produced the opposite: the accent's pink over
    // osuGreen lands on #a1ab50, a third hue (olive) that matches neither the mark
    // it is flashing nor the accent the halo is built from, so the strip and its
    // halo read as two unrelated colours, and the strip itself only rose 11 dL.
    // Paper at the mark's own peak (see `markTickPeak`) lifts the same mark to
    // #c4d09a - +34 dL over its resting value, brighter than the dark scheme's own
    // mark flash in absolute terms - and leaves strip and halo one colour family.
    readonly property color flashWash: !adapt || !colorService ? textPrimary
        : (lightScheme ? paperWhite : Qt.lighter(colorService.mPrimary, 2.0))
    // Peak alpha a *selection mark*'s blink paints its wash at (the workspace
    // indicator, the rails, the window-hint mark). The click tier is the wrong size
    // for this event on paper: 0.30 of paper over the light scheme's osuGreen lifts
    // it 11 dL, which is the "the strip does not visibly brighten" half of the
    // problem. 0.55 lifts it 34 dL and still keeps it under the bar field, where a
    // mark has to stay to remain visible at all - paper at 0.75 would put it level
    // with the field and the strip would disappear at the peak of its own flash.
    // Dark keeps the click tier it was tuned at.
    readonly property real markTickPeak: lightScheme ? 0.55 : 0.3
    // Glow-pulse ring: the one mark in the pulse that has to out-read the
    // surface it crosses, so it gets its own token rather than riding on
    // flashWash. A wallpaper palette can be dark enough that a 2x lighten
    // still sits at the bar's own value, and the pulse then reads as a tint
    // of the background instead of light crossing it; blending most of the
    // way to paper white keeps it unmistakable on any dark surface. Light
    // schemes invert the problem — white on paper is invisible — so the ring
    // takes the accent at full strength there instead.
    //
    // Blended from `accentColor`, not the raw palette string: `mix` reads
    // .r/.g/.b/.b off its arguments, and a plain JS string yields undefined,
    // i.e. transparent black.
    readonly property color glowPulseRing: lightScheme
        ? accentColor
        : mix(accentColor, paperWhite, 0.72)
    // Notification entry flash: luminous half-tint of the primary in
    // both schemes — bright with the wallpaper hue. Pastel container
    // tints collapse toward paper-white light cards on low-chroma
    // wallpapers, and full-strength primary reads too heavy; the 50%
    // white blend holds 0.78+ contrast on every measured seed while
    // staying bright. Unbranched so dark, light and fallback agree.
    readonly property color notificationFlash: mix(paperWhite, accentColor, 0.5)
    // Click-flash halo: the light a flash throws outside its own surface.
    //
    // Derived from the wash rather than given its own palette: a flash and the
    // light it throws are one event, and two independently chosen colours read as
    // two - a saturated accent wash under a paper-white halo has no hue in common
    // at all. Both schemes lift the same `baseColor` toward paper, at the distance
    // their own field leaves them.
    //
    // Which direction a halo can travel is decided by what is underneath. Over a
    // dark surface it raises the luminance the eye is watching, so it leans to
    // paper. A light surface offers that same direction and almost no room: the bar
    // field is 75.3 dL and paper white 100, and one pixel out from the host the
    // ramp still holds most of its alpha (measured +9.7 dL at that pixel once the
    // halo is paper). A tint merely brighter than the field cannot show up in the
    // 25 dL that is left: the earlier 0.94-to-paper blend, pulled 0.35 of the way
    // back to the surface, measured +3.2 dL there and read as light only where it
    // crossed a darker neighbour - a white patch on 11.5% of each adjacent
    // workspace cell, and nothing anywhere else.
    //
    // So the light scheme's halo is paper carrying a trace of the flash's hue:
    // enough to tie it to the wash, not enough to spend the contrast that makes it
    // read as light. That ordering is the light scheme's own and is not the dark
    // one's: dark measures body #f3c5b9 over halo #927971 over field #291814, while
    // light measures halo #fbf0ee over field #f8dbd3 over body #dd927f, because
    // there the body is the accent and the field is already paper. What both
    // schemes do agree on is the event: the halo sits above the field it lands on,
    // and the body above its own resting colour.
    //
    // `surfaceColor` is what the light lands on. A halo is translucent paint over
    // that surface, so a colour chosen without it reads as a band of its own
    // floating above the surface - on a tinted bar a near-white ring is exactly
    // that. Given the surface, the halo is pulled toward it, and the light then
    // reads as the surface brightening rather than as white paint. How far is the
    // scheme's own answer for the same reason as above: the dark field has 50 dL of
    // headroom above it, so the light can be pulled most of the way to the surface
    // and still read; the light field has 25 and the same pull would eat it, so it
    // stays at 8%.
    function glowFor(baseColor, surfaceColor) {
        // One gate for every halo host: GlowBleed takes all of its colours from
        // here, so returning transparent is what turns the light off without
        // fighting each host's own opacity or visible.
        if (!root.glowEnabled)
            return "transparent"
        const lit = lightScheme ? mix(baseColor, paperWhite, 0.95)
                                : mix(baseColor, paperWhite, 0.65)
        // A host that does not know its surface passes `"transparent"` - a valid
        // colour object with alpha 0, not a missing argument - so the test has to
        // be on alpha. Testing the value for truthiness let that colour through to
        // the surface branch below, and the halo was mixed out of *transparent
        // black*: a darkened, mostly transparent colour that GlowBleed's shade()
        // then put back to full alpha as an opaque dark ring. On the light scheme
        // that ring is the black halo around every control that had not named its
        // surface (about thirty ClickFlash hosts: bar buttons, the tray, menu rows,
        // notification actions); on the dark scheme the same path landed 15% under
        // the light it was supposed to be, which is why it went unnoticed. No
        // surface means no pull toward one: the light stands on its own.
        if (!surfaceColor || surfaceColor.a <= 0.001)
            return lit
        return mix(surfaceColor, lit, lightScheme ? 0.92 : 0.85)
    }
    // Master switch for every flash halo. Defaults on when there is no settings
    // service, so a standalone theme still paints light.
    readonly property bool glowEnabled: settingsService
        ? settingsService.appearance.flashGlowEnabled !== false
        : true
    readonly property color flashGlow: glowFor(clickFlashWash)
    // How far a halo reaches past its host, in pixels. A host picks a tier by how
    // much room it has, not by taste: a thin bar inside a pill is boxed in, a card
    // has room to spare. The number is the reach on both axes unless the host
    // states the two separately.
    readonly property real glowReachNarrow: 5
    readonly property real glowReach: 8
    readonly property real glowReachWide: 12
    // The surface a bar widget's light lands on: the bar's own field, which is
    // the wallpaper-extracted surface rather than paper.
    readonly property color barSurface: lightScheme ? bgLight : bgDark
    // What a bar widget's tick flash pushes its fill toward.
    //
    // Dark takes the accent's luminous tint (already near paper at 2x); light takes
    // paper itself, and the two answers differ because the thing being lit differs.
    // The fill underneath is the accent in both schemes, and on a light bar the only
    // direction that reads as *light* is up past the field: the bar field sits at
    // 75.3 dL and paper at 100, so a tint lower than paper can end up darker than the
    // field it is supposed to flash above. Measured, the accent's pale tint (blend
    // 0.78 to paper, 71 dL) put the light tick at -37.9 dL against the field at its
    // peak - a beat that darkened the bar - while paper at the same peak lands +16.5
    // and reads as the played part lighting up, which is what the dark scheme's
    // white tick does there. The hue a light flash keeps lives in the surround
    // (`barBeatTrackWash` underneath, `glowFor` around) and in the decay through the
    // accent, not in the peak of a 3px column.
    readonly property color barTickWash: lightScheme ? paperWhite : flashWash
    // The whole-track beat wash under a media progress bar. On a dark bar the beat's
    // light (flashGlow) spills over the unplayed remainder and reads as light; on the
    // light scheme that same near-paper tint is invisible there, so the beat carries
    // its own colour instead and the column tints warm while the played fill goes to
    // paper above it. One event, two values: light on a dark field, colour on a paper
    // one.
    readonly property color barBeatTrackWash: lightScheme
        ? mix(accentColor, paperWhite, 0.72)
        : flashGlow
    // How much of the beat's alpha the fill's own tick is allowed to take. The
    // expression it scales (`beatPulse x clickFlashOpacity x 1.8`) peaks at 0.54,
    // and 0.54 of any wash is capped at 19 + 0.54 x (wash - 19) dL: on the light
    // scheme that ceiling is below the field even for paper, so the fill could never
    // brighten at all. 1.75 puts the light peak at 0.945 - paper over the accent,
    // 16.5 dL above the field - while the dark scheme keeps the 0.54 it was tuned at.
    readonly property real barTickGain: lightScheme ? 1.75 : 1
    // Peak alpha a bar level bar's *value* tick (volume, brightness, bluetooth,
    // network, battery) paints its wash at. Same ceiling as above and the same
    // answer: at the dark-tuned click tier (MotionTokens.clickFlashOpacity, 0.30) the
    // light tick sits at -45.7 dL against the field, i.e. it darkens the bar it is
    // confirming, and even 0.62 only reaches -21.4. 0.945 lands +16.5, the same flare
    // the media beat takes - the two are the same kind of event on the same 3px bar.
    //
    // Restated as a number rather than read off MotionTokens: a module directory's
    // qmldir removes implicit sibling resolution, so this singleton cannot reference
    // that one. The dark value is exactly clickFlashOpacity, so dark hosts are
    // unchanged by it.
    readonly property real barTickPeak: lightScheme ? 0.945 : 0.3
    // Peak alpha the halo may paint with. The light scheme reaches all the way to
    // 1: this is the lightness the halo has to spend, and light has almost none of
    // it - one pixel out the ramp still carries most of this alpha into a field
    // that is only 25 dL from paper. Measured on the indicator's halo, the edge at
    // 1 lands +9.7 dL at 1px and +8.2 at 2px; at 0.85 the same hue gives +8.3 and
    // +6.8, i.e. no margin over the 8 dL a light halo needs to be seen at all.
    // What stops a light halo from painting its own host out is `glowOverlap`, not
    // this.
    readonly property real flashGlowEdge: lightScheme ? 1 : 0.7
    // How far a halo continues under its host's own edge, in pixels. The host's
    // border pixel is a blend of the host and what is behind it, and a light that
    // stops on the geometric edge leaves that pixel blending with an unlit
    // background - a hairline tracing every edge it should be lighting. On the dark
    // scheme the halo is 50..95 dL above the field, so covering that pixel costs
    // nothing visible but the seam it hides. On the light scheme the halo is paper
    // on a paper field and the same overlap does not hide a seam, it paints the
    // host's own edge out: on a 3px bar the outer two columns became halo and the
    // bar kept only its middle column of its own colour.
    //
    // The light scheme therefore takes no overlap at all, and the reason it needs
    // none is the same one that makes an overlap necessary in the dark: what the
    // dark hides is a *dark* hairline between light and field, and in the light
    // scheme both sides of that edge are pale. Measured, the light scheme loses
    // nothing by it - a still frame of the media fill is pixel-identical to the one
    // before this change (AE 0) and its edge columns match its interior to 0.0 dL,
    // and at the beat peak all three of its columns read the same washed body
    // (#dd927f) instead of halo / body / halo. A fractional overlap does not buy
    // the light scheme anything either: 0.35 still painted the left edge column
    // out completely (#fcf4f2 over the accent), because the band's partial pixel
    // rasterises whole.
    readonly property real glowOverlap: lightScheme ? 0 : 0.75
    // Peak opacity of each kind of flash light, stated here once so the four
    // events cannot drift apart. Every host multiplies one of these by its own
    // 0..1 driver - the wash's fade, the beat's decay, the sweep's front.
    //
    // These are event semantics and nothing else: no scheme factor, because the
    // scheme is already answered by the colour and by flashGlowEdge, and folding
    // it in here made the same event paint at 0.9 in one scheme and 0.3 in the
    // other. A click is deliberately the quiet one - it fires constantly, where a
    // beat, a sweep and a card landing are events.
    readonly property real glowPeakClick: 0.55
    readonly property real glowPeakBeat: 1
    readonly property real glowPeakSweep: 1
    readonly property real glowPeakEntry: 1
    // A beat's light, from its pulse. The pulse spends most of its life below 0.5
    // - it spikes and decays - so tracking it directly made the halo half strength
    // for the whole decay. Held at full through the first half and released after,
    // the light reads as the beat settling instead of as a flicker.
    function beatGlow(pulse) {
        const p = Math.max(0, Math.min(1, Number(pulse) || 0))
        return Math.min(1, p * 2) * glowPeakBeat
    }
    // Click-flash tint. A light surface needs the theme colour to read as a
    // blink: a text-coloured veil over it reads as the control dimming.
    readonly property color clickFlashWash: lightScheme ? accentColor : textPrimary
    // The palette's error step, for a refused action. The shell has had no red of
    // its own until now; a failure that only shakes reads as motion, not as no.
    readonly property color errorColor: adapt && colorService ? colorService.mError : "#DA4D27"
    // Its flash tint, built the way the success tint is: half paper, half hue, so
    // an entry flash of either kind carries the same luminosity.
    readonly property color errorFlash: mix(paperWhite, errorColor, 0.5)
    readonly property color divider: adapt && colorService ? shade(colorService.mOutline, 0.28) : "#2E2C32"
    readonly property color popupBackground: adapt && colorService ? shade(colorService.mSurface, 0xF2 / 255) : "#F21D1C22"
    readonly property color popupBorder: lightScheme ? shade(barIcon, 0x2E / 255) : "#24FFFFFF"
    readonly property color osuButtonActive: adapt && colorService ? colorService.mPrimary : "#EB1C60"
    readonly property color osuButtonHover: adapt && colorService ? colorService.mSurfaceContainerHigh : "#333744"
    readonly property color musicBackground: adapt && colorService ? shade(colorService.mSurface, 0xE6 / 255) : "#E612131A"

    // Music page keeps its signature gold as a deliberate second accent;
    // every other accent follows the wallpaper palette.
    // The music page keeps its signature gold as a deliberate second accent; every
    // other accent follows the wallpaper palette. The light scheme darkens it: the
    // gold measures 12.1:1 on the dark music surface and 1.13:1 on the light one,
    // where it reads as a hole in the card instead of as gold. Darkened 1.85x it
    // holds 3.6:1 there and still reads as gold.
    readonly property color musicGold: lightScheme ? Qt.darker("#FFD000", 1.85) : "#FFD000"
    readonly property color musicMuted: adapt && colorService ? shade(colorService.mOnSurfaceVariant, 0.72) : "#A0A0A0"

    // Warm-paper base for light-scheme blends; keeps the wallpaper hue at
    // a fraction of its chroma so text contrast survives vibrant palettes.
    readonly property color paperWhite: "#FFFFFF"
    // Settings surfaces reuse the extracted tonal steps instead of the
    // dedicated violet hierarchy when adaptation is on.
    readonly property color accentColor: adapt && colorService ? colorService.mPrimary : "#765BFF"
    readonly property color settingsAccent: accentColor
    // Inline warning (row footer hints, invalid input). Amber holds 8.6:1 on the
    // dark card but only 1.9:1 on the lifted light one, so the light scheme
    // darkens it 1.6x - 4.4:1 there, still amber.
    readonly property color settingsWarning: lightScheme ? Qt.darker("#E8A91C", 1.6) : "#E8A91C"
    readonly property color settingsControlSurface: adapt && colorService
        ? (lightScheme ? mix(colorService.mSurfaceContainerLow, paperWhite, 0.06) : colorService.mSurfaceContainerLow)
        : "#25222E"
    // The settings ladder, one ordering for both schemes:
    //
    //   rail < control/search < card < panel < section
    //
    // It is the dark scheme's own order (rail 8.0 < card 8.0 < control 8.0 <
    // panel 10.4 < section 17.6 L*), and the light scheme now reproduces it
    // instead of mirroring it (rail 83.8 < control 92.1 < card 93.2 < panel 95.3
    // < section 97.3). `LazerSettingsSection.qml` states the intent in words -
    // "slightly lighter than the row cards, so the category block reads as one
    // surface" - which only the dark scheme used to satisfy; a card floating
    // above its block reads as the more important surface, i.e. as the wrong
    // hierarchy.
    //
    // The light steps are small on purpose: the palette's whole upper range from
    // the rail to paper is 16 L*, so five layers cannot have dark's 10 L* header
    // step. Section-over-panel is the tightest at 2.0 L* and the block frame is
    // therefore quiet; the card-to-control step (1.1 L*) is carried by the
    // control's own border instead, which is why that field keeps one.
    readonly property color settingsPanel: adapt && colorService
        ? (lightScheme ? mix(colorService.mSurface, paperWhite, 0.55) : colorService.mSurface)
        : "#18161D"
    readonly property color settingsSection: adapt && colorService
        ? (lightScheme ? mix(colorService.mSurfaceContainerHigh, paperWhite, 0.84) : colorService.mSurfaceContainerHigh)
        : "#282532"
    readonly property color settingsPanelBorder: "transparent"
    // Title/rail layers: dark scheme darkens the surface 15%; light scheme
    // blends Highest toward the surface so the sidebar anchors without going
    // orange. Fixed fallback serves the adaptation opt-out.
    readonly property color settingsRail: !adapt || !colorService ? "#131217"
        : lightScheme ? mix(colorService.mSurfaceContainerHighest, colorService.mSurface, 0.45)
        : Qt.darker(colorService.mSurface, 1.15)
    readonly property color settingsNavInactive: adapt && colorService
        ? (lightScheme ? shade(colorService.mOnSurfaceVariant, 0.78) : shade(colorService.mOnSurfaceVariant, 0.62))
        : "#8A8795"
    readonly property color settingsSearchSurface: adapt && colorService
        ? (lightScheme ? mix(colorService.mSurfaceContainerLow, paperWhite, 0.06) : colorService.mSurfaceContainerLow)
        : "#201E27"
    readonly property color settingsToggleOff: adapt && colorService
        ? (lightScheme ? settingsRail : colorService.mSurfaceContainerHighest)
        : "#322E3F"
    readonly property color settingsRow: "transparent"
    // Row hover is an OVERLAY (`hovered ? rowHover : "transparent"`), so it is
    // painted over the rail, the search strip, the query card, the category
    // block or the overlay's page band depending on where the row lives. It
    // cannot name one of those tones: on the rail, where `settingsRowHover`
    // used to resolve to `settingsRail` itself, the highlight was its own
    // background and there was nothing to see. Light takes the shared ink
    // wash, which stays visible over every one of those surfaces.
    readonly property color settingsRowHover: lightScheme ? lightHoverWash
        : (adapt && colorService ? colorService.mSurfaceContainerHighest : "#FF363842")
    readonly property color settingsCard: adapt && colorService
        ? (lightScheme ? mix(colorService.mSurfaceContainerLow, paperWhite, 0.20) : colorService.mSurfaceContainerLow)
        : "#221F2B"
    readonly property color settingsCardHover: adapt && colorService
        ? (lightScheme ? settingsRail : colorService.mSurfaceContainerHigh)
        : "#272332"
    // Icon rail on a `settingsCard` body (the notification card's 40px strip).
    //
    // `settingsRail` is derived from the PANEL surface (`Qt.darker(mSurface,
    // 1.15)`), which is the right relation for the settings sidebar. It is the
    // wrong one here: the notification card sits on `settingsCard`, and the
    // generated dark palettes put `surfaceContainerLow` itself BELOW the
    // surface (this session: surface #291814, card #221411), so a rail taken
    // from the panel landed on #241511 - two, one and zero units per channel
    // away from the card, i.e. an invisible strip. Derive the rail from the
    // card it actually sits on, so the step survives whatever direction the
    // palette ladder runs - and a step deeper than the sidebar's 1.15, because
    // this card is already the darker tone and a 40px strip has less room to
    // show an edge. 1.4 measures 5.8% relative luminance against the card,
    // where the settings sidebar's accepted pair measures 5.3%.
    readonly property color notificationRail: adapt && colorService
        ? (lightScheme ? settingsRail : Qt.darker(settingsCard, 1.4))
        : "#131217"
    readonly property color settingsSelected: adapt && colorService ? shade(colorService.mPrimary, 0x40 / 255) : "#40765BFF"
    readonly property real settingsScrimOpacity: 0.6
    readonly property int settingsRadius: 16
    readonly property int settingsSidebarContractedWidth: 70
    readonly property int settingsSidebarExpandedWidth: 170
    readonly property int settingsContentWidth: 400
    readonly property int settingsPanelWidth: 570
    // One notification card width: the transient toast and the history row
    // must measure the same, so both read this token instead of a literal.
    readonly property int notificationCardWidth: 360

    // --- Wave overlay block ladder (wiki header / page / content) ---
    //
    // The overlay paints three full-bleed bands stacked top to bottom: the
    // identity header, the page band, and the content column. Unlike lazer's own
    // panel/sidebar pair (where the rail is DARKER than the body,
    // Background5 under Background4), this ladder runs the other way on
    // purpose — header darkest, content lightest — because that is the osu wiki
    // stack: a near-black masthead, a lifted page bar, and the content column
    // carried on the lightest plane, so the body reads as lifted off the bands
    // above it rather than as a hole cut between them.
    //
    // Monotonic by construction in both schemes: dark mixes toward the raw
    // surface, light toward paper. The content plane stops at the surface so
    // the overlay's own interior cards (settingsCard, settingsCardHover) still
    // sit ABOVE it — three bands plus cards would need a fourth step and there
    // is not one to spend.
    readonly property color overlayHeaderSurface: adapt && colorService
        ? (lightScheme ? mix(colorService.mSurface, paperWhite, 0.26) : Qt.darker(colorService.mSurface, 1.34))
        : "#0B0A0F"
    readonly property color overlaySectionSurface: adapt && colorService
        ? (lightScheme ? mix(colorService.mSurface, paperWhite, 0.60) : Qt.darker(colorService.mSurface, 1.14))
        : "#15131A"
    readonly property color overlayContentSurface: adapt && colorService
        ? (lightScheme ? mix(colorService.mSurface, paperWhite, 0.82) : Qt.darker(colorService.mSurface, 1.02))
        : "#1B1922"

    readonly property int barHeight: 46
    readonly property int bottomRadius: 14
    readonly property int iconSize: 20
    readonly property int targetSize: 32
    readonly property int groupGap: 12
    readonly property int inlineGap: 6

    // osu toolbar widget metrics (ToolbarButton PADDING 3, icon 20 in HEIGHT 40):
    // hairline vertical gutters, square buttons, glyphs at half the live bar height.
    // Color tokens read the services layer, but geometry stays settings-free;
    // the production bar binds barHeightSetting to settings.
    property int barHeightSetting: 48
    readonly property int barWidgetGutter: 3
    readonly property int barLiveHeight:
        Math.max(40, Math.min(64, barHeightSetting))
    readonly property int barWidgetHeight: barLiveHeight - barWidgetGutter * 2
    // One glyph size for the whole bar: stroke icons, app/tray icons, workspace
    // cells and the launcher all read this. (A stroke SVG spends ~2 units of a
    // 24-unit box on margins, so it draws optically a touch lighter than an
    // edge-to-edge app icon at the same size - accepted in exchange for one
    // number.)
    readonly property int barGlyphSize: Math.max(16, Math.round(barLiveHeight * 0.5))
    readonly property real barIndicatorHeight: 3
    readonly property real barIndicatorRadius: barIndicatorHeight / 2

    // The level bar under volume/brightness/bluetooth/network/battery and the
    // workspace indicator all sit on one line. Gap and derived top live here so
    // no widget invents its own +4 while the glyph size changes.
    readonly property int barLevelGap: 3
    readonly property int barLevelTop:
        Math.round((barWidgetHeight + barGlyphSize) / 2) + barLevelGap

    // osu Nub and outlined control tokens shared by settings controls.
    readonly property real nubBorder: 3
    readonly property real nubBorderChecked: 8.5
    readonly property real nubGlowOpacity: 0.45
    readonly property color nubGlowColor: adapt && colorService ? shade(colorService.mPrimary, nubGlowOpacity) : "#66FF66AA"
    readonly property int settingsControlRadius: 5
    readonly property int settingsControlHeight: 40
    readonly property int settingsChoiceHeight: 52
    readonly property int settingsChoiceRadius: 6
    readonly property int settingsControlPadding: 9
    readonly property int settingsRangePadding: 8
    // Settings row card insets, one source for every presentation: the
    // horizontal content padding, the vertical padding above/below a
    // stacked control (the footer's bottom padding reads the same token),
    // and the gap between a control and its footer hint.
    readonly property int settingsRowContentPadding: 12
    readonly property int settingsRowVerticalPadding: 10
    readonly property int settingsFooterGap: 4
    readonly property color settingsTrack: adapt && colorService
        ? (lightScheme ? settingsRail : colorService.mSurfaceContainerHighest)
        : "#2E2A3A"
    // A thumb has to out-read the track it slides on. Dark lifts the accent 1.35x
    // over its dark track (7.6:1); the light track is the lifted rail, so the same
    // lift lands 2.0:1 and the thumb disappears into it. The light scheme darkens
    // the accent instead, 1.15x, for 4.3:1.
    readonly property color settingsSliderThumb: adapt && colorService
        ? (lightScheme ? Qt.darker(colorService.mPrimary, 1.15)
                       : Qt.lighter(colorService.mPrimary, 1.35))
        : "#EBE5FF"
    readonly property color settingsSliderThumbLight: "#EBE5FF"
    readonly property color settingsResetSurface: adapt && colorService ? colorService.mPrimaryContainer : "#302A42"
    readonly property color settingsResetSurfaceHover: adapt && colorService ? Qt.lighter(colorService.mPrimaryContainer, 1.25) : "#403653"
    readonly property color settingsTrackFocus: adapt && colorService ? colorService.mOutline : "#4A4C59"
    readonly property color settingsMenuBackground: adapt && colorService ? shade(colorService.mSurface, 0xF5 / 255) : "#F51D1C22"
    readonly property color settingsMenuBorder: lightScheme ? shade(barIcon, 0x2E / 255) : "#28FFFFFF"
    readonly property color settingsMenuHover: lightScheme ? shade(barIcon, 0x14 / 255) : "#24FFFFFF"
    readonly property color tooltipBackground: adapt && colorService ? shade(colorService.mSurface, 0xF0 / 255) : "#F01B1C22"
    readonly property color tooltipBorder: lightScheme ? shade(barIcon, 0x2E / 255) : "#28FFFFFF"
    readonly property real settingsDisabledAlpha: 0.3
    readonly property int tooltipMaxWidth: 320
    readonly property int dropdownMaxHeight: 200
}
