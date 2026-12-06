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

    function buildHoverIntent() {
        var centerX = 0
        try { centerX = root.mapToGlobal(root.width / 2, root.height / 2).x } catch (e) {
            try { centerX = root.mapToItem(null, root.width / 2, 0).x } catch (e2) { centerX = 0 }
        }
        if (!isFinite(centerX)) centerX = 0
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            screenName: root.screenName,
            title: Services.Tr.q("widget.calendar"),
            iconSource: Qt.resolvedUrl("../../lazerbar/icons/clock.svg"),
            tintIcon: true,
            summary: root.dateText,
            actionKind: "clock",
            anchorX: centerX,
            payload: null
        }
    }

    readonly property real slantLineShift: Math.round(
        (root.dateLineHeight + root.clockLineGap + root.timePixelSize * 0.25)
        * Math.abs(LazerTheme.barSlantShear))
    readonly property bool hugRight: root.section === "right"
    readonly property int leftPad: root.hugRight ? 6 : 4
    readonly property int rightPad: root.hugRight ? 0 : 4

    implicitWidth: Math.max(
        timeSlotWidth,
        showDate ? (dateTextWidth + (root.hugRight ? root.slantLineShift : 0)) : 0)
        + root.leftPad + root.rightPad
    implicitHeight: LazerTheme.barWidgetHeight
    readonly property real timeSlotWidth: useRollingDigits ? rollingTime.implicitWidth : timeLabel.implicitWidth
    readonly property real dateTextWidth: dateLabel.implicitWidth

    // Poll every second so minute flips land on time; cheap for two labels.
    Timer {
        interval: 1000
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: root.now = new Date()
    }

    // Slanted hover surface matching the rest of the bar pills.
    Rectangle {
        id: clockHoverSurface
        anchors.fill: parent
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

    Item {
        id: clockColumn

        // The two line BOXES centre on the widget (the same geometry the media
        // pill and the network rates use: two line boxes + the shared gap,
        // centred), so the date line's box lands exactly on the neighbours'
        // second-line band and their inks line up row for row. When sitting on
        // the right section, both lines hug the right-edge 14-degree slash
        // parallel to its contour.
        readonly property real timeY: (parent.height - rollingTime.height - dateLabel.height) / 2
        readonly property real dateY: root.secondLineBoxTop

        anchors.fill: parent

        // Time line: rolling digit strips with the flip transition, paced by
        // the ported clock flip tokens (old 300ms x 8/4/1, OutCubic).
        // `showSeconds` gains and loses two digit strips once an hour; the
        // strips' own implicit width is what animates that reflow (see
        // RollingClockTime.secondsReveal), so the bar eases wider instead of
        // snapping.
        RollingClockTime {
            id: rollingTime

            x: root.hugRight
                ? Math.max(root.leftPad, parent.width - root.rightPad - implicitWidth)
                : (parent.width - implicitWidth) / 2
            y: clockColumn.timeY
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

            x: root.hugRight
                ? Math.max(root.leftPad, parent.width - root.rightPad - implicitWidth)
                : (parent.width - implicitWidth) / 2
            y: clockColumn.timeY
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
        // The family is the one deliberate difference: a date is digits, and
        // keeping it monospace lines its digit grid up with the monospace time
        // directly above it. Those other subtitles are prose (an artist, an app
        // name) and use the UI font. Do not "unify" this without also deciding
        // what happens to that alignment.
        Text {
            id: dateLabel

            x: root.hugRight
                ? Math.max(root.leftPad, parent.width - root.rightPad - root.slantLineShift - implicitWidth)
                : (parent.width - implicitWidth) / 2
            y: clockColumn.dateY
            visible: root.showDate
            text: root.dateText
            color: LazerTheme.barSubtitle
            style: Text.Outline
            styleColor: LazerTheme.barSubtitleOutline
            font.family: root.monoFamily
            font.pixelSize: root.datePixelSize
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

    // Update anchor while the bar layout moves.
    onXChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())
    onWidthChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())

}
