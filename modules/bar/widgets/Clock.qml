import QtQuick
import "../../lazerbar"
import "../../../services" as Services
import "../../../services/WidgetSettingsRegistry.js" as WidgetSettingsRegistry

// Two-line clock driven by the clock widget's registry defaults. The time
// line uses the pre-lazer rolling-digit strips so digits flip on change;
// the date line stays static text. RollingClockTime resolves as a sibling
// member of Afloat.BarWidgets (see qmldir): no self directory import, which
// quickshell's module interceptor cannot serve deterministically. Hover
// publishes a calendar intent to the shared popup host (live HH:MM:SS plus
// month grid).
Item {
    id: root

    // Hover intent publication for the shared popup host.
    signal popupRequested(var intent)
    signal popupCloseRequested()
    signal popupAnchorUpdate(var intent)

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""
    readonly property bool hovered: clockHover.hovered

    readonly property var defaults: WidgetSettingsRegistry.defaults("clock")
    // Font family and scale come from the appearance settings, resolved by the
    // service. The time and the date share one family: the date is digits, and
    // a monospace grid is what lines it up under the monospace time.
    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale
    // Time type size shared by both renderers; the date keeps the bar's
    // subtitle size below it. Both follow the monospace scale.
    readonly property int timePixelSize: Math.round(16 * root.monoScale)
    readonly property int datePixelSize: Math.round(10 * root.monoScale)
    // Ink-to-ink gap between the time and date lines, matching Media's
    // title/subtitle pair so every two-line bar widget shares one spacing.
    readonly property real clockLineGap: 1
    // Height of one secondary line box (the scaled subtitle size), shared with
    // the media/network second lines so their bands can be computed against it.
    readonly property real dateLineHeight: Math.ceil(subtitleMetrics.height)
    // Box-band top of the second line in a centered two-line pair: the same
    // geometry the media pill and the network rates use (two line boxes + the
    // shared gap, centred in the widget).
    readonly property real secondLineBoxTop:
        (LazerTheme.barWidgetHeight - (2 * root.dateLineHeight + root.clockLineGap)) / 2
        + root.dateLineHeight + root.clockLineGap
    FontMetrics {
        id: subtitleMetrics
        font.family: root.monoFamily
        font.pixelSize: root.datePixelSize
    }
    readonly property bool showDate: defaults.showDate !== false
    readonly property string formatParts:
        typeof defaults.timeFormat === "string" ? defaults.timeFormat : "yyyy.MM.dd|HH:mm"
    readonly property string timeFormat: {
        var parts = root.formatParts.split("|")
        return parts.length > 1 ? parts[1] : "HH:mm"
    }
    readonly property string dateFormat: {
        var parts = root.formatParts.split("|")
        return parts.length > 0 ? parts[0] : "yyyy.MM.dd"
    }
    property date now: new Date()
    readonly property string timeText: Qt.formatTime(root.now, root.timeFormat)
    // A user format may name the weekday ("dddd"), so the locale is the
    // interface language rather than whatever the process inherited.
    readonly property string dateText: root.now.toLocaleString(
        Qt.locale(Services.Tr.qtLocaleName), root.dateFormat)
    // Rolling strips only model HH:mm[:ss]; fall back to static text for
    // exotic formats, otherwise show the seconds pair when configured.
    readonly property bool useRollingDigits: root.timeFormat === "HH:mm" || root.timeFormat === "hh:mm"
        || root.timeFormat === "HH:mm:ss" || root.timeFormat === "hh:mm:ss"
    // The configured format asks for seconds outright, or the clock is sitting
    // in the top-of-hour window and lends the seconds pair to those minutes.
    readonly property bool showSeconds: root.timeFormat.indexOf("s") >= 0 || root.topOfHour
    // Top-of-hour window: the minute the hour turns in and the minute before
    // it, so the second the hour changes is visible without the seconds pair
    // being resident all day. Derived from the ticked `now` rather than a
    // timer of its own, so it opens and closes on the same frame the minute
    // flips. A format without seconds cannot lend them, and a format that
    // never rolls digits has no strips to widen, so the window only applies
    // to the rolling HH:mm forms.
    readonly property bool topOfHour: root.useRollingDigits && root.timeFormat.indexOf("s") < 0
        && (root.now.getMinutes() === 0 || root.now.getMinutes() === 59)
    // Small second-hand dial shown at the date line's left edge while the
    // clock is precise to the second. Sized to the subtitle glyphs it sits
    // beside, so the date line keeps one height with or without it.
    readonly property bool showSecondDial: root.showSeconds && root.showDate
    readonly property real secondDialSize: Math.max(8, Math.round(10 * root.monoScale))
    readonly property real secondDialGap: 4
    readonly property real secondDialSlotWidth: root.secondDialSize + root.secondDialGap
    // The hand's angle is cumulative, never wrapped: a binding to
    // seconds * 6 would spin backwards through the whole dial at each
    // minute turn, so each tick only adds the seconds elapsed since the
    // previous one (modulo a minute, which keeps the dial reading true
    // after a suspend) and the hand keeps turning the same way forever.
    // Plain values, not bindings: the angle must accumulate imperatively,
    // and a binding on it would reset it on every tick.
    property int handSecond: 0
    property real secondHandAngle: 0
    property bool handReady: false

    Component.onCompleted: {
        root.handSecond = root.now.getSeconds()
        root.secondHandAngle = root.handSecond * 6
        Qt.callLater(function() { root.handReady = true })
    }

    function syncSecondHand() {
        var second = root.now.getSeconds()
        var delta = (second - root.handSecond + 60) % 60
        if (delta === 0)
            return
        root.handSecond = second
        root.secondHandAngle += delta * 6
    }

    onNowChanged: root.syncSecondHand()

    function buildHoverIntent() {
        var centerX = 0
        try { centerX = root.mapToGlobal(root.width / 2, root.height / 2).x } catch (e) {
            try { centerX = root.mapToItem(null, root.width / 2, 0).x } catch (e2) { centerX = 0 }
        }
        if (!isFinite(centerX)) centerX = 0
        // No second line: the body's hero card prints the same date line, and
        // the pill already shows it under the time.
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            screenName: root.screenName,
            title: Services.Tr.q("widget.calendar"),
            iconSource: Qt.resolvedUrl("../../lazerbar/icons/clock.svg"),
            tintIcon: true,
            summary: "",
            actionKind: "clock",
            anchorX: centerX,
            payload: null
        }
    }

    readonly property real slantSurfaceHeight: Math.max(16, height - 4)
    readonly property real slantInset: Math.ceil(Math.abs(LazerTheme.barSlantShear) * slantSurfaceHeight / 2)
    implicitWidth: Math.max(timeSlotWidth, showDate ? dateTextWidth : 0) + 10
    implicitHeight: LazerTheme.barWidgetHeight
    readonly property real timeSlotWidth: useRollingDigits ? rollingTime.implicitWidth : timeLabel.implicitWidth
    // The dial slot is measured at its target width, like the rolling
    // seconds pair: the slot's own width animates the reveal, and the
    // measured width has to track it while the dial is still leaving.
    readonly property real dateTextWidth: dateLabel.implicitWidth + secondDialSlot.implicitWidth

    // Poll every second so minute flips land on time; cheap for two labels.
    Timer {
        interval: 1000
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: root.now = new Date()
    }

    // Slanted hover surface inset by shear overhang so SectionRow never clips it.
    Rectangle {
        id: clockHoverSurface
        x: root.slantInset
        y: 2
        width: Math.max(0, parent.width - root.slantInset * 2)
        height: root.slantSurfaceHeight
        visible: width > 0.5
        z: -1
        radius: 0
        antialiasing: true
        color: root.hovered ? LazerTheme.hoverFill : LazerTheme.shade(LazerTheme.hoverFill, 0)
        transform: Matrix4x4 {
            matrix: Qt.matrix4x4(
                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * clockHoverSurface.height / 2,
                0, 1, 0, 0,
                0, 0, 1, 0,
                0, 0, 0, 1)
        }

        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
    }

    Column {
        id: clockColumn

        // The two line BOXES keep the shared second-line band (the same geometry
        // the media pill and the network rates use: two line boxes + the shared
        // gap), so the date's ink lines up row for row with its neighbours. The
        // block is flush right instead of centred: the clock sits at the bar's
        // right end, where a ragged left edge reads as part of the edge and a
        // ragged right one reads as a gap. The spacing then only has to place the
        // date box on that band; the rolling strip's overscan and the date's font
        // metrics are absorbed by the strip box, which is taller than the time
        // glyphs it shows.
        x: parent.width - width - 5
        y: (parent.height - rollingTime.height - dateLabel.height) / 2
        spacing: root.secondLineBoxTop - y - rollingTime.height

        // Time line: rolling digit strips with the flip transition, paced by
        // the ported clock flip tokens (old 300ms x 8/4/1, OutCubic).
        // `showSeconds` gains and loses two digit strips once an hour; the
        // strips' own implicit width is what animates that reflow (see
        // RollingClockTime.secondsReveal), so the bar eases wider instead of
        // snapping.
        RollingClockTime {
            id: rollingTime

            anchors.right: parent.right
            visible: root.useRollingDigits
            currentTime: root.now
            showSeconds: root.showSeconds
            digitPixelSize: root.timePixelSize
            digitFontFamily: root.monoFamily
            digitWeight: Font.Bold
            digitColor: LazerTheme.textPrimary
            mutedDigitColor: LazerTheme.textMuted
            separatorColor: LazerTheme.textPrimary
            hourTransitionDuration: MotionTokens.clockHourFlip
            minuteTransitionDuration: MotionTokens.clockMinuteFlip
            secondTransitionDuration: MotionTokens.clockSecondFlip
            transitionEasing: MotionTokens.clockFlipEasing
        }

        Text {
            id: timeLabel

            anchors.right: parent.right
            visible: !root.useRollingDigits
            text: root.timeText
            color: LazerTheme.textPrimary
            font.family: root.monoFamily
            font.pixelSize: root.timePixelSize
            font.bold: true
        }

        // Secondary line: same size, tone and persistent outline as every other
        // bar subtitle (Media's artist, the active-window app name, the network
        // rates), so a two-line widget reads as one contract over any background.
        //
        // Monospace, like the bar's other readings (the battery line, the
        // network rates, the device name) - which is also what lines the date's
        // digit grid up with the monospace time directly above it. The prose
        // subtitles (an artist, an app name) stay on the UI font.
        // Date row: the second-hand dial (while seconds are shown) pinned
        // to the left edge of the clock column, so its left edge lines up
        // with the time line's, while the date text stays pinned right.
        // The dial's slot collapses to zero when seconds are not shown,
        // so the date keeps its exact old place either way.
        Item {
            id: dateRow

            anchors.left: parent.left
            anchors.right: parent.right
            visible: root.showDate
            implicitWidth: dateLabel.implicitWidth + secondDialSlot.implicitWidth
            height: Math.max(root.dateLineHeight, dateLabel.implicitHeight)

            // Dial slot: collapsing reveal box, clipped like the rolling
            // seconds pair, so the dial wipes in instead of the date text
            // jumping sideways when seconds appear or leave.
            Item {
                id: secondDialSlot

                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                implicitWidth: root.showSecondDial ? root.secondDialSlotWidth : 0
                width: implicitWidth
                height: root.dateLineHeight
                clip: true

                Behavior on implicitWidth {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
                }

                // Second-hand dial: subtitle-toned ring, accent hand paced
                // with the rolling seconds digits (one 300ms flip a second).
                Item {
                    id: secondDial

                    anchors.verticalCenter: parent.verticalCenter
                    width: root.secondDialSize
                    height: root.secondDialSize

                    Rectangle {
                        anchors.fill: parent
                        radius: width / 2
                        color: LazerTheme.shade(LazerTheme.barSubtitle, 0)
                        border.width: 1
                        border.color: LazerTheme.barSubtitle
                        antialiasing: true
                    }

                    Rectangle {
                        id: secondHand

                        width: 1
                        height: Math.max(2, parent.height / 2 - 1)
                        x: (parent.width - width) / 2
                        y: parent.height / 2 - height
                        transformOrigin: Item.Bottom
                        rotation: root.secondHandAngle
                        color: LazerTheme.accentColor

                        Behavior on rotation {
                            enabled: !MotionTokens.reducedMotion && root.handReady
                            NumberAnimation {
                                duration: MotionTokens.clockSecondFlip
                                easing.type: MotionTokens.clockFlipEasing
                            }
                        }
                    }

                    Rectangle {
                        width: 2.5
                        height: 2.5
                        radius: width / 2
                        anchors.centerIn: parent
                        color: LazerTheme.accentColor
                    }
                }
            }

            Text {
                id: dateLabel

                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: root.dateText
                color: LazerTheme.barSubtitle
                style: Text.Outline
                styleColor: LazerTheme.barSubtitleOutline
                font.family: root.monoFamily
                font.pixelSize: root.datePixelSize
            }
        }

        FontMetrics {
            id: dateFont

            font.family: dateLabel.font.family
            font.pixelSize: dateLabel.font.pixelSize
            font.weight: dateLabel.font.weight
        }

        // Widest date glyph set, so the measured ink top covers every numeral.
        TextMetrics {
            id: dateInk

            font.family: dateLabel.font.family
            font.pixelSize: dateLabel.font.pixelSize
            font.weight: dateLabel.font.weight
            text: "0123456789."
        }
    }

    // Passive hover observation; HoverHandler never consumes pointer input.
    HoverHandler {
        id: clockHover
        // Cover the bar's `barWidgetGutter` strips above and below the widget;
        // hovering them is hovering the bar, and used to close the popup.
        margin: LazerTheme.barWidgetGutter
        onHoveredChanged: {
            if (hovered) popupRequested(buildHoverIntent())
            else popupCloseRequested()
        }
    }

    // Left-click opens or toggles the Calendar & World Clocks sidebar page.
    TapHandler {
        acceptedButtons: Qt.LeftButton
        onTapped: NotificationCenterBridge.requestOpen(root.screenName, root, "calendar")
    }

    // Update anchor while the bar layout moves.
    onXChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())
    onWidthChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())

}
