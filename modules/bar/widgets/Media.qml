import QtQuick
import Qt5Compat.GraphicalEffects
import Quickshell
import ".."
import "../../lazerbar"
import "../../../services" as Services
import "../../../services/WidgetSettingsRegistry.js" as WidgetSettingsRegistry

// Compact now-playing pill; lyrics take priority over raw titles. The pill
// grows with its content up to a cap, the translucent album cover sits in a
// square region centered on the music glyph, and an over-long primary line
// marquee-scrolls instead of being cut short. Lyric changes fade in while the
// outgoing line falls away like OsuTextField's delete ghosts. An audio
// spectrum (PipeWire via cava) renders as a sharp mirrored bar field behind
// the content when the track is playing.
BarPill {
    id: root

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""

    readonly property bool hasMedia: Services.MediaControlService.hasMedia
    readonly property bool playing: Services.MediaControlService.playbackState === "playing"
    readonly property string primaryText:
        Services.MediaControlService.showCompactLyric
                ? Services.MediaControlService.compactPrimaryLyric
                : Services.MediaControlService.title
    // The sub-line is never empty while a player exists: a track with no artist
    // metadata names the player instead. Both lines are permanent (see the
    // Column below), so a blank slot would read as a hole rather than a state.
    readonly property string secondaryText: {
        if (!root.hasMedia)
            return ""
        if (Services.MediaControlService.showCompactLyric) {
            var artist = Services.MediaControlService.artist
            var title = Services.MediaControlService.title
            if (artist !== "")
                return title !== "" ? artist + " - " + title : artist
            return Services.MediaControlService.playerName || ""
        }
        var a = Services.MediaControlService.artist
        return a !== "" ? a : (Services.MediaControlService.playerName || "")
    }
    // Width cap where dynamic growth stops and the title starts scrolling.
    readonly property int maxTextWidth: 300
    // Inset album cover leaving balanced top/bottom breathing room.
    readonly property int coverSize: Math.max(26, LazerTheme.barWidgetHeight - 8)
    // Avoid inheriting previous cover when current track reports empty art.
    readonly property bool hasCoverArt: {
        if (Services.MediaControlService.artUrl === "")
            return false
        // If an MPRIS player is active, require its raw trackArtUrl to be non-empty;
        // otherwise a cached fallback would keep showing previous track's art.
        if (Services.MediaService.hasPlayer) {
            var p = Services.MediaService.activePlayer
            var raw = p ? String(p.trackArtUrl || "").trim() : ""
            if (raw !== "")
                return true
            // No MPRIS art: the merged control art is already vetted (lyric
            // art, cached music cover, or blank) — trust it while the lyric
            // session is the visible source instead of requiring an exact
            // Netease URL match that cached covers can never satisfy.
            if (Services.NeteaseWebLyricsService.playbackState === "playing")
                return true
            // Otherwise only show Netease art when it belongs to current lyric session.
            return Services.NeteaseWebLyricsService.artUrl !== ""
                && Services.MediaControlService.artUrl === Services.NeteaseWebLyricsService.artUrl
        }
        return Services.MediaControlService.artUrl !== ""
    }

    property string trackedPrimaryText: ""
    property string trackedSecondaryText: ""
    property string trackedArtUrl: ""
    // In-flight cover crossfade: the incoming URL and the revision that owns
    // it, so a superseding switch invalidates the previous transition.
    property string _pendingCoverUrl: ""
    property int _pendingCoverRevision: 0
    property int _coverTransitionRevision: 0

    // Spectrum registration — mirrors the old bar spectrum integration.
    readonly property string spectrumComponentId: "media:" + (root.instanceKey !== "" ? root.instanceKey : (root.widgetId !== "" ? root.widgetId : root.screenName))
    readonly property var mediaSettings: Services.SettingsService.widgetSettingsObject("media", root.instanceKey)
    // Resident while the pill exists: the spectrum survives pause and player
    // close instead of tearing down with playback state.
    readonly property bool needsSpectrum: !MotionTokens.reducedMotion
        && (root.mediaSettings ? root.mediaSettings.showAudioSpectrum !== false : true)
    // Floors for pill so a short title cannot collapse the widget. Tunable
    // per instance via the media widget's minWidth setting; falls back to
    // the registry default and clamps so a bad config value cannot explode
    // or invert the floor.
    readonly property int minPillWidth: {
        var fallback = WidgetSettingsRegistry.defaults("media").minWidth
        if (typeof fallback !== "number" || !isFinite(fallback))
            fallback = 140
        var raw = root.mediaSettings ? root.mediaSettings.minWidth : fallback
        if (raw === null || raw === undefined || raw === "")
            raw = fallback
        var value = Number(raw)
        if (!isFinite(value))
            value = fallback
        return Math.max(0, Math.min(600, Math.round(value)))
    }
    visible: hasMedia
    // The pill is exactly as wide as its CURRENT content: the falling glyphs
    // are ghosts outside the layout, so the surface can take the incoming
    // track's width on the frame the switch starts and let the neighbouring
    // widgets slide over whatever is still dropping. Reserving the outgoing
    // width instead kept the pill wide after the exit had finished, and its
    // release was a visible jump.
    // One drop distance for both lines.
    //
    // osu drops a removed glyph by that glyph's own drawable height
    // (FallingDownContainer's DrawSize.Y), and a text box only ever has ONE
    // font size - so "every character falls the same distance" is a
    // consequence of one size, not a separate rule. Two lines at two sizes
    // have to share the number explicitly, or the 11px line visibly falls
    // less than the 12px one for a reason osu never had.
    //
    // Derived from the two pixel sizes rather than from the labels' own
    // ids: those are declared further down this file, and a binding here
    // would evaluate before they exist.
    // Font family and scale come from the appearance settings, resolved by the
    // service: both lines are prose (a title, an artist), so they follow the UI
    // font rather than the bar's monospace subtitle stack.
    readonly property string uiFamily: Services.SettingsService.uiFontFamily
    readonly property real uiScale: Services.SettingsService.uiFontScale
    readonly property int titlePixelSize: Math.round(12 * root.uiScale)
    readonly property int subtitlePixelSize: Math.round(11 * root.uiScale)

    TextMetrics {
        id: dropProbe
        // The TALLER of the two lines (the title), which is the line whose
        // glyph box osu would be measuring.
        font.family: root.uiFamily
        font.pixelSize: root.titlePixelSize
        text: "Ag"
    }
    readonly property real lineFallDistance: Math.ceil(dropProbe.height)
    // Space between the two lines; the 1px a Column used to apply as spacing.
    readonly property real lineGap: 1
    TextMetrics {
        id: subProbe
        font.family: root.uiFamily
        font.pixelSize: root.subtitlePixelSize
        text: "Ag"
    }
    readonly property real subLineHeight: Math.ceil(subProbe.height)
    // Box-band top of the second line in a centred two-line pair — the same
    // figure the clock date and the network rates align their second lines to,
    // so all the bar's two-line widgets share one band.
    readonly property real secondLineBoxTop:
        (LazerTheme.barWidgetHeight - (2 * subLineHeight + lineGap)) / 2
        + subLineHeight + lineGap

    // Measure the pill's slots even while the bar withholds it: a widget whose
    // width reads zero once hidden would look like it fits, and the fit would
    // put it back on the next frame - a section that never settles.
    implicitWidth: hasMedia ? Math.max(root.minPillWidth, contentRow.implicitWidth + 20) : 0
    // Clip the pill to its own box. The exemption that used to be here (off
    // while a line was retiring) let the pill's own text and surface paint over
    // its neighbours, which is a worse artefact than a shortened drop.
    clip: true
    // Smooth width morph like the legacy media pill: growth/shrink eases
    // instead of snapping when lyric lengths change.
    Behavior on implicitWidth {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
    }
    hoverable: hasMedia

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: hasMedia

    onClicked: Services.MediaService.playPause()

    // Build hover intent payload for the two-layer popup.
    function buildHoverIntent() {
        var centerX = 0
        try { centerX = root.mapToGlobal(root.width / 2, root.height / 2).x } catch (e) {
            try { centerX = root.mapToItem(null, root.width / 2, 0).x } catch (e2) { centerX = 0 }
        }
        if (!isFinite(centerX)) centerX = 0
        var titleText = Services.MediaControlService.title || Services.MediaService.title || Services.Tr.q("widget.media")
        if (titleText === "") titleText = Services.Tr.q("widget.media")
        var artistText = Services.MediaControlService.artist || Services.MediaService.artist || Services.MediaService.playerName || ""
        // No second line: the card body already carries the state - the
        // transport glyph, and the source row's own state word when the
        // player has no track title to show instead.
        var stateText = ""
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            screenName: root.screenName,
            title: Services.Tr.q("widget.media"),
            iconSource: Qt.resolvedUrl("../../lazerbar/icons/music.svg"),
            tintIcon: true,
            summary: stateText,
            actionKind: "media",
            anchorX: centerX,
            payload: {
                title: titleText,
                artist: artistText,
                mediaControlService: Services.MediaControlService,
                mediaService: Services.MediaService,
                spectrumService: Services.SpectrumService,
                onPrevious: function() { Services.MediaService.previous() },
                onPlayPause: function() { Services.MediaService.playPause() },
                onNext: function() { Services.MediaService.next() },
                onSeek: function(progress) { Services.MediaControlService.seekToProgress(progress) }
            }
        }
    }

    onHoveredChanged: {
        if (hovered) popupRequested(buildHoverIntent())
        else popupCloseRequested()
    }

    // Update anchor while the bar layout moves.
    onXChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())
    onWidthChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())

    function syncSpectrumRegistration() {
        if (root.needsSpectrum)
            Services.SpectrumService.registerComponent(root.spectrumComponentId)
        else
            Services.SpectrumService.unregisterComponent(root.spectrumComponentId)
    }

    Component.onCompleted: {
        root.trackedPrimaryText = root.primaryText
        root.trackedSecondaryText = root.secondaryText
        root.trackedArtUrl = Services.MediaControlService.artUrl
        // Ensure widget defaults exist so showAudioSpectrum can be toggled later.
        if (root.instanceKey !== "")
            Services.SettingsService.ensureWidgetSettings("media", root.instanceKey)
        syncSpectrumRegistration()
    }
    Component.onDestruction: {
        Services.SpectrumService.unregisterComponent(root.spectrumComponentId)
    }
    onNeedsSpectrumChanged: syncSpectrumRegistration()

    onPrimaryTextChanged: {
        if (root.trackedPrimaryText === "" || root.trackedPrimaryText === root.primaryText) {
            root.trackedPrimaryText = root.primaryText
            return
        }
        const oldText = root.trackedPrimaryText
        root.trackedPrimaryText = root.primaryText
        // Island-style width morph: hold the outgoing line's visible width
        // until the scan transition finishes retiring its ghosts, so the
        // pill grows first and settles afterwards instead of shrinking
        // under the falling characters.
        // Shared per-character contract: staggered falling ghost exit plus
        // left-to-right fade-in entrance, living in MarqueeLabel.
        titleMarquee.transitionFrom(oldText, root.primaryText)
    }

    onSecondaryTextChanged: {
        if (MotionTokens.reducedMotion) {
            root.trackedSecondaryText = root.secondaryText
            return
        }
        if (root.trackedSecondaryText === root.secondaryText) {
            return
        }
        const oldSec = root.trackedSecondaryText
        root.trackedSecondaryText = root.secondaryText
        subtitleMarquee.transitionFrom(oldSec, root.secondaryText)
    }

    // Cover transition mirrors ActiveWindow's icon crossfade: retain the
    // outgoing cover until the incoming one is Ready, then crossfade both
    // layers explicitly. The revision guard supersedes a stale transition
    // when tracks switch in rapid succession; every non-transition path
    // settles the incoming cover at full opacity immediately.
    // Browser MPRIS exporters write rotating temp files and delete the
    // previous track's file when the next cover is published, so reloading
    // an outgoing temp URL can only fail (and logs a Cannot-open warning).
    // Such covers are not retained for the crossfade; the incoming cover
    // still fades in once Ready, with the glyph suppressed meanwhile.
    function _isVolatileCoverUrl(url) {
        return url !== "" && url.indexOf("-mpris/") !== -1
    }

    function _startPendingCoverCrossfade(revision) {
        if (root._pendingCoverRevision !== revision
                || root._pendingCoverUrl === ""
                || root._pendingCoverUrl !== root.trackedArtUrl
                || coverImage.status !== Image.Ready)
            return
        root._pendingCoverUrl = ""
        coverCrossfade.restart()
    }

    Connections {
        target: Services.MediaControlService
        function onArtUrlChanged() {
            const oldUrl = root.trackedArtUrl
            const newUrl = Services.MediaControlService.artUrl
            root.trackedArtUrl = newUrl
            const revision = ++root._coverTransitionRevision
            root._pendingCoverUrl = ""
            root._pendingCoverRevision = revision
            coverCrossfade.stop()

            if (MotionTokens.reducedMotion || oldUrl === "" || oldUrl === newUrl || newUrl === "") {
                coverPrevImage.source = ""
                coverPrevImage.opacity = 0
                coverImage.opacity = newUrl === "" ? 0 : 1
                return
            }

            coverPrevImage.source = root._isVolatileCoverUrl(oldUrl) ? "" : oldUrl
            coverPrevImage.opacity = 1
            coverImage.opacity = 0
            root._pendingCoverUrl = newUrl
            if (coverImage.status === Image.Ready)
                Qt.callLater(() => root._startPendingCoverCrossfade(revision))
        }
    }

    WheelHandler {
        objectName: "mediaWheelHandler"
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: event => {
            if (event.angleDelta.y > 0) Services.MediaService.next()
            else if (event.angleDelta.y < 0) Services.MediaService.previous()
            event.accepted = true
        }
    }

    Row {
        id: contentRow

        anchors.left: parent.left
        anchors.leftMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        spacing: 8

        // Cover region: slightly rounded square masked via OpacityMask
        // (Rectangle clip is rectangular, not rounded); the music glyph only
        // shows when no cover art is usable so it can never bleed through.
        Rectangle {
            id: coverContainer

            anchors.verticalCenter: parent.verticalCenter
            width: root.coverSize
            height: root.coverSize
            radius: 4
            color: "transparent"
            layer.enabled: root.hasCoverArt
                && (coverImage.status === Image.Ready || coverPrevImage.status === Image.Ready)
            layer.effect: OpacityMask {
                maskSource: Rectangle {
                    width: coverContainer.width
                    height: coverContainer.height
                    radius: coverContainer.radius
                }
            }

            // Outgoing cover retained until the incoming one is Ready.
            // Synchronous loading keeps this short-lived layer off the
            // long-lived async pixmap reader: its source was just decoded
            // as the previous primary cover, so a cache hit returns ready
            // immediately, and a deleted temp file errors out hidden.
            Image {
                id: coverPrevImage

                anchors.fill: parent
                fillMode: Image.PreserveAspectCrop
                asynchronous: false
                visible: root.hasCoverArt && status === Image.Ready && opacity > 0.01
                opacity: 0
            }

            // Incoming cover; opacity is owned by the crossfade handler and
            // coverCrossfade, never bound, so no assignment can strand it.
            Image {
                id: coverImage

                anchors.fill: parent
                source: Services.MediaControlService.artUrl
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                visible: root.hasCoverArt && status === Image.Ready

                onStatusChanged: {
                    if (status === Image.Error)
                        Services.MediaService.reportArtLoadFailure(source)
                    else if (status === Image.Ready)
                        root._startPendingCoverCrossfade(root._pendingCoverRevision)
                }
            }

            // Explicit two-layer crossfade, mirroring ActiveWindow's icon
            // transition; starts only once the incoming cover is Ready.
            ParallelAnimation {
                id: coverCrossfade

                NumberAnimation {
                    target: coverPrevImage
                    property: "opacity"
                    from: 1
                    to: 0
                    duration: MotionTokens.medium
                    easing.type: Easing.OutQuad
                }
                NumberAnimation {
                    target: coverImage
                    property: "opacity"
                    from: 0
                    to: 1
                    duration: MotionTokens.medium
                    easing.type: Easing.OutQuad
                }
                onFinished: {
                    coverPrevImage.source = ""
                    coverPrevImage.opacity = 0
                }
            }

            // Music glyph only appears when there is no usable cover art and
            // no retained or incoming cover covers the slot: showing it
            // during the incoming cover's load would flash it every switch.
            // Scheme-aware (dark in light mode, white in dark mode).
            BarIcon {
                anchors.centerIn: parent
                width: LazerTheme.barGlyphSize
                height: LazerTheme.barGlyphSize
                 source: Qt.resolvedUrl("../../lazerbar/icons/music.svg")
                visible: !root.hasCoverArt
                    || (!coverImage.visible && !coverPrevImage.visible && root._pendingCoverUrl === "")
                opacity: visible ? (root.playing ? 0.95 : 0.5) : 0

                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
            }
        }

        // Slanted vertical playback progress matched to the cover's vertical span.
        Rectangle {
            id: mediaProgressTrack

            anchors.verticalCenter: parent.verticalCenter
            width: 3
            height: root.coverSize
            radius: 1.5
            antialiasing: true
            color: LazerTheme.shade(LazerTheme.barIcon, 0.14)
            // Open, so the fill's halo can leave the 3px track. The fill is
            // never wider or taller than the track, so nothing else spills.
            clip: false
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * mediaProgressTrack.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            // Beat flash across the whole track (reads mostly on the
            // unplayed remainder); sits under the played fill overlay.
            //
            // Light thrown by a beat on the dark scheme, colour carried by one on the
            // light scheme - see `barBeatTrackWash`. On a paper field the beat's light
            // is invisible over the remainder, so it tints it instead while the fill
            // above goes to paper: the column reads warm with a hot played part,
            // which is the same anatomy the dark scheme has (white core, warm spill)
            // with the two tiers' colours swapped to the ones each field can show.
            Rectangle {
                anchors.fill: parent
                color: LazerTheme.barBeatTrackWash
                opacity: MotionTokens.reducedMotion
                    ? 0
                    : Services.SpectrumService.beatPulse * MotionTokens.clickFlashOpacity * 1.6
                visible: opacity > 0.01

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: parent.height * Services.MediaControlService.progress
                radius: 1.5
                color: LazerTheme.accentColor

                // Halo thrown by the same beat that lights the fill. Every other
                // halo in the shell takes `flashGlow`, and this one took a wash
                // token instead: over a light pill that wash is *darker* than the
                // surface, so the beat looked like a smudge beside the bar while
                // the spectrum's own sweep, which uses `flashGlow`, read as light.
                //
                // Its reach is bounded by the pill's own clip: the track is
                // centred in the pill, so half the difference between the two is
                // all the room the light has above and below before the pill cuts
                // it off.
                GlowBleed {
                    anchors.fill: parent
                    // The light of the fill's own colour, so the bar and its halo
                    // are one event.
                    glowColor: LazerTheme.glowFor(LazerTheme.accentColor, LazerTheme.barSurface)
                    // The bar is 3px wide and the pill clips it: up and down the
                    // reach is whatever room the track leaves in the pill, and
                    // across it there is room to spare. A vertical light needs the
                    // second the more, so the two axes are stated separately.
                    // The narrow tier across, and whatever room the pill leaves up
                    // and down: a 3px column reads as a band under a wide bloom, and
                    // anything past the pill's own margin would be cut square.
                    spreadX: LazerTheme.glowReachNarrow
                    spreadY: Math.max(0, (LazerTheme.barWidgetHeight - mediaProgressTrack.height) / 2)
                    surfaceRadius: 1.5
                    edgeAlpha: LazerTheme.flashGlowEdge
                    opacity: MotionTokens.reducedMotion
                        ? 0
                        : LazerTheme.beatGlow(Services.SpectrumService.beatPulse)
                    visible: opacity > 0.01

                    Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
                }

                // Beat flash: brightness pulse riding the shared beatPulse
                // decay, so the bar blinks once per detected beat.
                //
                // The peak alpha is what decides whether this reads at all, and it is
                // the light view of the whole event: at the dark-tuned 0.54 the wash
                // can never lift the fill above the bar field (`barTickGain` records
                // the arithmetic), so the light scheme runs it up to 0.945 and the
                // fill reaches paper while the whole-track wash below it carries the
                // hue. The played part ends up the brightest thing in its column, the
                // same relationship the dark scheme's white tick has to its field.
                Rectangle {
                    anchors.fill: parent
                    radius: 1.5
                    color: LazerTheme.barTickWash
                    opacity: MotionTokens.reducedMotion
                        ? 0
                        : Math.min(1, Services.SpectrumService.beatPulse * MotionTokens.clickFlashOpacity
                                            * 1.8 * LazerTheme.barTickGain)
                    visible: opacity > 0.01

                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                    Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
                }

                Behavior on height {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.barFillSettle; easing.type: Easing.OutQuad }
                }
            }
        }

        // Absolutely positioned lines, not a Column: a positioner fixes paint
        // order by declaration and ignores `z`, and the title's drop passes
        // through the sub-line's band. See the same note on the active-window
        // widget.
        Item {
            id: textColumn

            // The subtitle line must sit on the same second-line band the clock
            // date and the network down rate use (LazerTheme-based, see the
            // clock), not "wherever this column centres": the title's 12px
            // probe height differs from the clock's strip box, so centring the
            // column drifts this line off the shared band.
            //
            // Minus `contentRow.y` because this y is the ROW's coordinate space,
            // not the widget's: the row is shorter than the pill and centred in
            // it, so a band measured from the widget top would land low by that
            // row offset.
            y: root.secondLineBoxTop - contentRow.y - root.lineFallDistance - root.lineGap
            width: Math.max(titleMarquee.implicitWidth, subtitleMarquee.implicitWidth)
            // Line heights come from the shared probe, not from the labels:
            // a binding that reads a child id can evaluate before that child
            // has a size, which zeroes the block.
            height: root.lineFallDistance + root.lineGap + root.subLineHeight

            // Primary line grows with content; once past the cap it clips
            // and marquee-scrolls (static elide under reduced motion). Ghosts
            // ride the label's unclipped overlay so they can fall past the pill.
            MarqueeLabel {
                id: titleMarquee

                text: root.primaryText
                // Both lines fall the same distance - see the note on the
                // active-window widget: osu's per-glyph drop height is one
                // number because a text box has one font size.
                fallDistanceOverride: root.lineFallDistance
                y: 0
                maxWidth: root.maxTextWidth
                textColor: LazerTheme.textPrimary
                fontFamily: root.uiFamily
                pixelSize: root.titlePixelSize
                bold: true
            }

            // Sub-line follows the same contract: scroll instead of ellipsis.
            //
            // Permanent slot, like the active-window widget's: its height is the
            // font's own line height and never collapses, so the title above it
            // cannot be re-centred by a track whose artist field is empty. Only
            // the text changes, and that runs the shared scan transition.
            MarqueeLabel {
                id: subtitleMarquee

                text: root.secondaryText
                fallDistanceOverride: root.lineFallDistance
                y: root.lineFallDistance + root.lineGap
                height: subtitleMarquee.lineHeight
                maxWidth: root.maxTextWidth
                textColor: LazerTheme.barSubtitle
                fontFamily: root.uiFamily
                pixelSize: root.subtitlePixelSize
                // Persistent edge separation for the 11px line: the outline
                // no longer waits for live spectrum bars, so the subtitle
                // reads the same over a paused pill, a wallpaper behind it,
                // and a beat-driven bar field. Tone and fill stay untouched.
                textStyle: Text.Outline
                textStyleColor: LazerTheme.barSubtitleOutline
            }
        }
    }

    // Spectrum backdrop — left edge aligns exactly with the text column and
    // width tracks it while the words are wider than the pill floor, but it
    // never drops below what the minimum-width floor leaves of the pill's
    // text region (right inner padding 6), so a short title cannot starve
    // the bar field. Fades out when cava reports idle so the resting pill
    // stays clean.
    Item {
        id: spectrumBand

        x: contentRow.x + textColumn.x
        width: Math.max(textColumn.width, root.minPillWidth - x - 6)
        anchors.top: parent.top
        anchors.topMargin: 3
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 3
        z: -1
        visible: root.needsSpectrum && width > 0 && height > 0 && (opacity > 0.01 || !Services.SpectrumService.isIdle)
        clip: true
        opacity: Services.SpectrumService.isIdle ? 0 : 1

        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        // Continuous width morph together with the pill: lyric length changes
        // animate instead of snapping, so both the overall field and each
        // bar's slot continuously interpolate rather than popping.
        Behavior on width {
            enabled: !MotionTokens.reducedMotion
            NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
        }

        function triggerWave() {
            spectrumBars.triggerWave()
        }

        DockzoneSpectrum {
            id: spectrumBars

            anchors.fill: parent
            values: Services.SpectrumService.values
            // Soften bar opacity slightly so artist/subtitle text stays legible over live bars.
            barColor: LazerTheme.lightScheme
                ? Qt.rgba(LazerTheme.accentColor.r, LazerTheme.accentColor.g, LazerTheme.accentColor.b, 0.54)
                : Qt.rgba(LazerTheme.accentColor.r, LazerTheme.accentColor.g, LazerTheme.accentColor.b, 0.72)
            // The wavefront mixes bars toward the flash wash in both schemes;
            // dark softens the sweep so the 2x glow core doesn't blow out.
            waveColor: LazerTheme.flashWash
            glowSurface: LazerTheme.barSurface
            waveStrength: LazerTheme.lightScheme ? 1.0 : 0.55
            // One sweep per beat, derived from the BPM the service estimates:
            // the front hits the far edge just as the next beat fires the next
            // wave.
            waveDuration: Services.SpectrumService.bpm > 0
                ? Math.round(Math.max(240, Math.min(1200, 60000 / Services.SpectrumService.bpm)))
                : MotionTokens.beatWave
        }
    }

    // Each detected beat launches a highlight front sweeping the spectrum
    // from its left edge, like a sound wave travelling through the bars.
    Connections {
        target: Services.SpectrumService

        function onBeat() {
            spectrumBand.triggerWave()
        }
    }

    // Incoming lyric fades in per character and the outgoing line falls
    // away per character — the shared contract lives in MarqueeLabel and
    // runs from onPrimaryTextChanged via transitionFrom.
}
