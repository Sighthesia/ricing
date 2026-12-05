import QtQuick
import QtQuick.Effects
import Quickshell
import Quickshell.Widgets
import ".."
import "../../lazerbar"
import "../../../services" as Services

// Focused window icon with a two-line readout: window title on top,
// application name underneath, mirroring the Media pill's text column.
Item {
    id: root

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""

    readonly property var widgetSettings: Services.SettingsService.widgetSettingsObject("active-window", root.instanceKey)
    readonly property bool showIcon: widgetSettings ? widgetSettings.showIcon !== false : true
    readonly property int maxTitleWidth: widgetSettings && widgetSettings.maxTitleWidth ? widgetSettings.maxTitleWidth : 200
    readonly property int maxWidth: widgetSettings && widgetSettings.maxWidth ? widgetSettings.maxWidth : 240
    readonly property string desktopLabel: widgetSettings && widgetSettings.desktopLabel && String(widgetSettings.desktopLabel).length > 0 ? String(widgetSettings.desktopLabel) : Services.Tr.q("widget.activeWindow.desktop")
    readonly property string displayTitle:
        Services.NiriService.activeTitle.length > 0 ? Services.NiriService.activeTitle : root.desktopLabel
    readonly property string activeAppId: Services.NiriService.activeAppId
    readonly property bool hasWindow: Services.NiriService.activeTitle.length > 0 && root.activeAppId.length > 0
    // Friendly app label: collapse reverse-DNS ids ("org.mozilla.firefox")
    // down to their final segment so the sub-line reads like Media's artist.
    //
    // An empty workspace is not an empty sub-line: the two lines are always
    // both present, so the desk state says what is on screen (the compositor)
    // instead of leaving a hole. That is also what makes the pair hold a fixed
    // height - see the Column below.
    readonly property string displayAppName: {
        if (!root.hasWindow)
            return Services.Tr.q("widget.activeWindow.compositor")
        var id = root.activeAppId
        var dot = id.lastIndexOf(".")
        return dot >= 0 && dot < id.length - 1 ? id.substring(dot + 1) : id
    }
    // Keep the icon input on the same complete-window snapshot used by the
    // legacy ActiveWindow implementation; workspace activation can otherwise
    // expose a transient empty activeAppId before windows are reloaded.
    property string currentAppId: ""
    readonly property string iconSource: root.currentAppId.length > 0 ? Services.WindowHintService.iconPathForApp(root.currentAppId) : ""
    readonly property string fallbackIconSource: Quickshell.iconPath("application-x-executable")
    // The icon SLOT is permanent (like the two text lines): an empty workspace
    // shows a compositor glyph instead of collapsing the slot and sliding the
    // title left. `hasIcon` therefore answers "is the slot shown", and
    // `hasAppIcon` answers "is there a real window icon to draw in it".
    readonly property bool hasIcon: root.showIcon
    readonly property bool hasAppIcon: root.hasWindow
        && root.currentAppId.length > 0 && root.iconSource !== ""
    property string trackedIconSource: ""
    property string outgoingIconSource: ""
    property int iconTransitionRevision: 0

    // The title the label actually RENDERS. It is deliberately NOT bound to
    // `displayTitle`: niri reports "no window" for a frame or two in the middle
    // of a workspace switch, so a direct binding painted the desktop label,
    // then repainted the previous window's title when the window snapshot came
    // back, and then painted the desktop label again when the hold expired -
    // three visible states where the user should see one transition. The
    // transition code below is the only writer, and it decides when the text
    // moves.
    property string shownTitle: ""
    // The sub-line's counterpart of `shownTitle`, for the same reason.
    property string shownAppName: ""
    // Tracks the last choreographed title so the first render never plays
    // the exit/enter transition for content that was never visible.
    property string trackedTitle: ""
    property string trackedAppName: ""
    // Coalesce a transient desktop fallback during workspace switches:
    // Niri briefly reports no active window while the workspace animates,
    // so displayTitle flicks window -> desktop -> next window. Holding
    // the desktop for one scan gap avoids a full desktop flash that
    // would clear the outgoing window's falling ghosts.
    property string _pendingDesktopPrev: ""
    Timer {
        id: desktopHold
        interval: 120
        onTriggered: {
            if (root.displayTitle !== root.desktopLabel || root._pendingDesktopPrev === "")
                return
            var prev = root._pendingDesktopPrev
            root._pendingDesktopPrev = ""
            root.trackedTitle = root.displayTitle
            root.shownTitle = root.displayTitle
            titleText.transitionFrom(prev, root.displayTitle)
        }
    }

    property string _pendingDesktopAppPrev: ""
    Timer {
        id: desktopAppHold
        interval: 120
        onTriggered: {
            // The desk state is a label now ("Niri"), not an empty string, so
            // the guard asks whether a window is still absent rather than
            // whether the text is empty.
            if (root.hasWindow || root._pendingDesktopAppPrev === "")
                return
            var prev = root._pendingDesktopAppPrev
            root._pendingDesktopAppPrev = ""
            root.trackedAppName = root.displayAppName
            root.shownAppName = root.displayAppName
            appNameText.transitionFrom(prev, root.displayAppName)
        }
    }

    // Width floor held by the outgoing title while its scan transition
    // retires, the same contract Media's pill uses: the widget grows to fit
    // the wider of old/new first and settles to the incoming width only after
    // The widget is exactly as wide as its CURRENT content. There is no hold
    // for the outgoing title: the falling glyphs are ghosts that leave the
    // layout, so the row is free to take the incoming title's width on the
    // frame the switch starts and let the neighbours slide over whatever is
    // still dropping. Reserving the old width instead kept the widget wide
    // after the exit had finished, and the release was a visible jump.
    // One drop distance for both lines.
    //
    // osu drops a removed glyph by that glyph's own drawable height
    // (FallingDownContainer's DrawSize.Y), and a text box only ever has ONE
    // font size - so "every character falls the same distance" is a
    // consequence of one size, not a separate rule. Two lines at two sizes
    // have to share the number explicitly, or the 10px line visibly falls
    // less than the 12px one for a reason osu never had.
    //
    // Derived from the two pixel sizes rather than from the labels' own
    // ids: those are declared further down this file, and a binding here
    // would evaluate before they exist.
    // Font family and scale come from the appearance settings, resolved by the
    // service: both lines are prose (a window title, an app name), so they
    // follow the UI font rather than the bar's monospace subtitle stack.
    readonly property string uiFamily: Services.SettingsService.uiFontFamily
    readonly property real uiScale: Services.SettingsService.uiFontScale
    readonly property int titlePixelSize: Math.round(12 * root.uiScale)
    readonly property int subtitlePixelSize: Math.round(10 * root.uiScale)

    TextMetrics {
        id: dropProbe
        // The TALLER of the two lines (the title), which is the line whose
        // glyph box osu would be measuring.
        font.family: root.uiFamily
        font.pixelSize: root.titlePixelSize
        text: "Ag"
    }
    readonly property real lineFallDistance: Math.ceil(dropProbe.height)
    // Space between the two lines; the same 1px the Column used to apply as
    // `spacing`, now applied by hand because the lines are positioned.
    readonly property real lineGap: 1
    // The sub-line's own height, measured from its own pixel size rather than
    // read off the label (child ids are not reliably sized when the parent's
    // bindings first evaluate).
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

    implicitWidth: Math.min(contentRow.implicitWidth + 12, root.maxWidth)
    implicitHeight: LazerTheme.barWidgetHeight
    // Clip the widget to its own box. The exemption that used to be here (off
    // while a line was retiring) let the widget's own text and surface paint
    // over its neighbours, which is a worse artefact than a shortened drop.
    clip: true

    Component.onCompleted: {
        root.shownTitle = root.displayTitle
        root.shownAppName = root.displayAppName
        root.trackedTitle = root.displayTitle
        root.trackedAppName = root.displayAppName
        root.syncFocusedWindow()
        root.trackedIconSource = root.iconSource
        incomingIcon.source = root.iconSource
    }

    function syncFocusedWindow() {
        root.currentAppId = root.activeAppId
    }

    Connections {
        target: Services.NiriService

        function onWindowsUpdated() {
            Qt.callLater(root.syncFocusedWindow)
        }
    }

    function syncIcon() {
        const oldSource = root.trackedIconSource
        const newSource = root.iconSource
        if (oldSource === newSource)
            return
        root.trackedIconSource = newSource
        const transitionRevision = ++root.iconTransitionRevision

        if (MotionTokens.reducedMotion || oldSource === "" || newSource === "") {
            iconCrossfade.stop()
            root.outgoingIconSource = ""
            outgoingIcon.opacity = 0
            incomingIcon.source = newSource
            incomingIcon.opacity = newSource === "" ? 0 : 1
            return
        }

        // Match Media's cover transition: retain the old layer while the new
        // layer is prepared, then crossfade both layers on the next turn.
        root.outgoingIconSource = oldSource
        outgoingIcon.opacity = 1
        incomingIcon.source = newSource
        incomingIcon.opacity = 0
        Qt.callLater(() => {
            if (root.trackedIconSource !== newSource
                    || root.iconTransitionRevision !== transitionRevision)
                return
            iconCrossfade.restart()
        })
    }

    onIconSourceChanged: syncIcon()
    onHasIconChanged: syncIcon()

    onDisplayTitleChanged: {
        var previous = root.trackedTitle
        if (previous === "" || root.displayTitle === previous) {
            // A pending desktop hold would now be stale.
            if (desktopHold.running) {
                desktopHold.stop()
                root._pendingDesktopPrev = ""
            }
            root.trackedTitle = root.displayTitle
            root.shownTitle = root.displayTitle
            return
        }
        // Window -> desktop: hold briefly to see if a new window follows
        // within the switch animation. This prevents the desktop label
        // from stealing the outgoing ghosts mid-flight.
        if (root.displayTitle === root.desktopLabel) {
            root._pendingDesktopPrev = previous
            desktopHold.restart()
            return
        }
        // Desktop was held and a new window arrived: skip desktop entirely
        // and animate directly from the original window to the new one.
        if (desktopHold.running) {
            desktopHold.stop()
            var coalescedPrev = root._pendingDesktopPrev !== "" ? root._pendingDesktopPrev : previous
            root._pendingDesktopPrev = ""
            root.trackedTitle = root.displayTitle
            root.shownTitle = root.displayTitle
            titleText.transitionFrom(coalescedPrev, root.displayTitle)
            return
        }
        root._pendingDesktopPrev = ""
        root.trackedTitle = root.displayTitle
        root.shownTitle = root.displayTitle
        // Per-char fade-in entrance plus staggered falling ghost exit,
        // reusing the media pill's main-line contract via MarqueeLabel.
        titleText.transitionFrom(previous, root.displayTitle)
    }

    onDisplayAppNameChanged: {
        if (MotionTokens.reducedMotion) {
            if (desktopAppHold.running) {
                desktopAppHold.stop()
                root._pendingDesktopAppPrev = ""
            }
            root.trackedAppName = root.displayAppName
            root.shownAppName = root.displayAppName
            return
        }
        var prevApp = root.trackedAppName
        if (root.displayAppName === prevApp) {
            if (desktopAppHold.running) {
                desktopAppHold.stop()
                root._pendingDesktopAppPrev = ""
            }
            return
        }
        // App -> desktop (empty): hold briefly to see if a new window follows
        // within the workspace switch animation, avoiding an intermediate
        // empty flash that would clear the outgoing app's falling ghosts.
        if (!root.hasWindow) {
            root._pendingDesktopAppPrev = prevApp
            desktopAppHold.restart()
            return
        }
        // Desktop was held and a new app arrived: coalesce directly from
        // the original app to the new one, skipping the empty intermediate.
        if (desktopAppHold.running) {
            desktopAppHold.stop()
            var coalescedPrev = root._pendingDesktopAppPrev !== "" ? root._pendingDesktopAppPrev : prevApp
            root._pendingDesktopAppPrev = ""
            root.trackedAppName = root.displayAppName
            root.shownAppName = root.displayAppName
            appNameText.transitionFrom(coalescedPrev, root.displayAppName)
            return
        }
        root.trackedAppName = root.displayAppName
        root.shownAppName = root.displayAppName
        appNameText.transitionFrom(prevApp, root.displayAppName)
    }

    // Smooth width morph: title changes ease instead of snapping, so the
    // Row layout smoothly pushes neighboring widgets aside.
    Behavior on implicitWidth {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
    }

    Row {
        id: contentRow

        anchors.verticalCenter: parent.verticalCenter
        anchors.left: parent.left
        anchors.leftMargin: 4
        // The icon follows `hasIcon` on the frame it changes, so the title
        // slides left into place as the switch starts rather than after the
        // scan retires. The falling glyphs are ghosts outside the layout, so
        // this reflow does not disturb them.
        spacing: 8

        move: Transition { NumberAnimation { properties: "x"; duration: MotionTokens.medium; easing.type: Easing.OutQuad } }
        Behavior on spacing { NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad } }
        Behavior on y { NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad } }

        // Tray-sized app icon using the legacy directional switch animation.
        Item {
            id: iconContainer

            anchors.verticalCenter: parent.verticalCenter
            width: root.hasIcon ? LazerTheme.barStrokeGlyphSize : 0
            height: LazerTheme.barStrokeGlyphSize
            opacity: root.hasIcon ? 1 : 0

            Behavior on width { NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad } }
            Behavior on opacity { NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad } }

            // Desk state: no window, so the slot carries the compositor glyph
            // instead of an application icon. Same white source + MultiEffect
            // tint recipe the identity rail uses.
            Item {
                id: deskGlyphSlot

                anchors.fill: parent
                opacity: root.hasAppIcon ? 0 : 1
                Behavior on opacity { NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad } }

                Image {
                    id: deskGlyphSource

                    anchors.fill: parent
                    // niri's own mark (docs/wiki/logo/niri-icon-smol.svg,
                    // CC BY-SA, filtered shadow layers stripped, fills
                    // flattened to white for the tint below).
                    source: Qt.resolvedUrl("../../lazerbar/icons/niri.svg")
                    fillMode: Image.PreserveAspectFit
                    visible: false
                }

                MultiEffect {
                    anchors.fill: deskGlyphSource
                    source: deskGlyphSource
                    colorization: 1
                    colorizationColor: LazerTheme.barIcon
                }
            }

            IconImage {
                id: outgoingIcon

                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width
                height: parent.height
                source: root.outgoingIconSource
                // Keep the short-lived transition layer off the long-lived
                // async pixmap reader, which can lose icons after churn.
                asynchronous: false
                visible: root.hasAppIcon && root.outgoingIconSource !== "" && opacity > 0.01
                opacity: 0
                onStatusChanged: {
                    if (status === Image.Error && source !== "" && source !== root.fallbackIconSource)
                        source = root.fallbackIconSource
                }
            }

            IconImage {
                id: incomingIcon

                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width
                height: parent.height
                source: ""
                // Synchronous loading keeps both crossfade layers stable
                // during long-running window churn.
                asynchronous: false
                visible: root.hasAppIcon
                opacity: 1
                onStatusChanged: {
                    if (status === Image.Error && source !== "" && source !== root.fallbackIconSource)
                        source = root.fallbackIconSource
                }
            }

            // Explicitly run the same two-layer opacity crossfade as Media.
            ParallelAnimation {
                id: iconCrossfade

                NumberAnimation {
                    target: outgoingIcon
                    property: "opacity"
                    from: 1
                    to: 0
                    duration: MotionTokens.medium
                    easing.type: Easing.OutQuad
                }
                NumberAnimation {
                    target: incomingIcon
                    property: "opacity"
                    from: 0
                    to: 1
                    duration: MotionTokens.medium
                    easing.type: Easing.OutQuad
                }
                onFinished: root.outgoingIconSource = ""
            }
        }

        // Slanted vertical accent bar matching Media, Battery, and Network.
        Rectangle {
            id: accentSlash

            anchors.verticalCenter: parent.verticalCenter
            width: LazerTheme.barIndicatorHeight
            height: Math.max(20, LazerTheme.barGlyphSize + 2)
            radius: LazerTheme.barIndicatorRadius
            antialiasing: true
            color: LazerTheme.accentColor
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * accentSlash.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Two absolutely positioned lines, NOT a Column.
        //
        // A positioner decides paint order from declaration order and ignores
        // `z` entirely (measured: a sibling with z=1 still painted below the
        // one declared after it). That mattered here because the title's drop
        // lands inside the sub-line's band - the lines are 1px apart and a line
        // height is 16px - so the sub-line covered the title's exit and the
        // title's transition read as barely there while the sub-line's, which
        // falls into empty space, read clearly. Positioning them by hand is what
        // lets the title's ghosts out-rank the sub-line.
        Item {
            id: textColumn

            // The sub-line must sit on the same second-line band the clock date
            // and the network down rate use (LazerTheme-based), not wherever
            // this column centres — see the same note on the media widget.
            // Minus `contentRow.y`: this y lives in the row's coordinate space
            // and the row is shorter than the pill, so a band measured from the
            // widget top would land low by that offset.
            y: root.secondLineBoxTop - contentRow.y - root.lineFallDistance - root.lineGap
            width: Math.max(titleText.implicitWidth, appNameText.implicitWidth)
            // Line heights come from the shared probe, not from the labels:
            // a binding that reads a child id can evaluate before that child
            // has a size, which zeroes the block.
            height: root.lineFallDistance + root.lineGap + root.subLineHeight

            // Primary line grows with content; once past the cap it clips
            // and marquee-scrolls instead of being elided short.
            MarqueeLabel {
                id: titleText

                y: 0
                text: root.shownTitle
                // Both lines fall the SAME distance. osu's mask drops a glyph
                // by that glyph's own drawable height, and a text box only ever
                // has one font size - so osu's "same distance for every
                // character" is a consequence of one size, not a choice against
                // it. Two lines at two sizes need the shared number spelled out,
                // or the 10px line appears to fall less than the 12px one.
                fallDistanceOverride: root.lineFallDistance
                textColor: LazerTheme.textPrimary
                maxWidth: root.maxTitleWidth
                fontFamily: root.uiFamily
                pixelSize: root.titlePixelSize
                bold: true
            }

            // Sub-line shows the application name like Media's artist line.
            //
            // The two lines are PERMANENT: this one always occupies its height
            // and only its text changes. It used to collapse to zero when the
            // app name emptied (an empty workspace), which had two costs - the
            // Column re-centred, so the title jumped half a line, and the
            // collapse itself was a hard cut because the height only released
            // after the whole scan retired. Holding the slot means the title
            // never moves and the sub-line never has to animate away: its ink
            // is replaced by the next sub-line text, which is the same
            // transition the title already runs.
            //
            // The slot height is FIXED, derived from the line's own font, not
            // measured: `implicitHeight` is 0 for empty text, and a measured
            // value would dip through 0 for a frame during a text swap, which
            // is exactly the reflow this is here to prevent.
            MarqueeLabel {
                id: appNameText

                y: root.lineFallDistance + root.lineGap
                text: root.shownAppName
                fallDistanceOverride: root.lineFallDistance
                height: appNameText.lineHeight
                maxWidth: root.maxTitleWidth
                textColor: LazerTheme.barSubtitle
                fontFamily: root.uiFamily
                pixelSize: root.subtitlePixelSize
                // Same persistent secondary-line outline as Media's artist
                // line, so every 10px bar subtitle reads with one edge
                // contract instead of per-widget improvisation.
                textStyle: Text.Outline
                textStyleColor: LazerTheme.barSubtitleOutline
            }
        }
    }
}
