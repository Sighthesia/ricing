import QtQuick
import ".."
import "../../lazerbar"
import "../../../services" as Services

// Square brightness: wheel steps, level shown as rounded horizontal bar below icon.
BarPill {
    id: root

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""

    readonly property real level: Math.max(0, Math.min(1, Services.BrightnessService.brightness))
    // Last discrete step that already flashed; -1 until first paint.
    readonly property int percent: Math.round(root.level * 100)
    // The screen this bar sits on, named by niri; the backlight device stands in
    // when niri has not answered for that connector (the bar can outlive an
    // OutputsChanged).
    readonly property string deviceLabel: {
        const screen = Services.NiriService.outputLabel(root.screenName)
        return screen !== "" ? screen : Services.BrightnessService.deviceLabel
    }
    readonly property var widgetSettings: Services.SettingsService.widgetSettingsObject("brightness", root.instanceKey)
    // What the pill's readout does, from the widget's own settings: folded away,
    // attached for good, or revealed for a moment after a step. Transient is the
    // shipped default, for the same reason as the volume pill's: this widget is
    // content-sized, so a number that stayed put would reflow the bar on every
    // wheel tick.
    readonly property string levelReadout: {
        const mode = root.widgetSettings ? String(root.widgetSettings.levelReadout || "") : ""
        return mode === "always" || mode === "off" ? mode : "transient"
    }
    property bool readoutRevealed: false
    readonly property bool readoutShown: root.levelReadout === "always"
        || (root.levelReadout === "transient" && root.readoutRevealed)
    property int _lastFlashStep: -1

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    // The square at rest is this pill's identity, so it is the floor rather than
    // the width itself: a revealed readout grows the pill, a folded one leaves
    // the same 42px square every neighbour expects.
    implicitWidth: Math.max(LazerTheme.barWidgetHeight, contentRow.implicitWidth + 10)
    implicitHeight: LazerTheme.barWidgetHeight

    Behavior on implicitWidth {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
    }

    // Build hover intent payload for the two-layer popup.
    function buildHoverIntent() {
        var centerX = 0
        try { centerX = root.mapToGlobal(root.width / 2, root.height / 2).x } catch (e) {
            try { centerX = root.mapToItem(null, root.width / 2, 0).x } catch (e2) { centerX = 0 }
        }
        if (!isFinite(centerX)) centerX = 0
        // No second line: the panel body opens with the slider row, which
        // already reads "Brightness 80%". Restating the percentage here printed
        // the same number twice inside one 200px panel.
        var summaryText = ""
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            screenName: root.screenName,
            title: Services.Tr.q("widget.brightness"),
            iconSource: Qt.resolvedUrl("../icons/brightness.svg"),
            tintIcon: true,
            summary: summaryText,
            actionKind: "brightness",
            anchorX: centerX,
            payload: {
                brightness: Services.BrightnessService.brightness,
                brightnessService: Services.BrightnessService,
                onBrightnessChanged: function(v) { Services.BrightnessService.setBrightness(v) }
            }
        }
    }

    onHoveredChanged: {
        if (hovered) popupRequested(buildHoverIntent())
        else popupCloseRequested()
    }

    onXChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())
    onWidthChanged: if (hovered) popupAnchorUpdate(buildHoverIntent())

    // Flash the bottom level bar once per discrete step, mirroring slider ticks.
    onLevelChanged: {
        root._noteLiveStep()
        root._revealReadout()
    }

    function _revealReadout() {
        // The first frames after a shell start are the service resolving its
        // backlight, not a change anyone made.
        if (!root._readoutArmed || root.levelReadout !== "transient")
            return
        root.readoutRevealed = true
        readoutHold.restart()
    }

    property bool _readoutArmed: false

    Timer {
        id: readoutArm

        interval: 800
        repeat: false
        running: true
        onTriggered: root._readoutArmed = true
    }

    Timer {
        id: readoutHold

        interval: 2400
        repeat: false
        onTriggered: root.readoutRevealed = false
    }

    function _noteLiveStep() {
        var step = Math.round(root.level * 100)
        if (root._lastFlashStep < 0) {
            root._lastFlashStep = step
            return
        }
        if (step === root._lastFlashStep)
            return
        root._lastFlashStep = step
        if (!MotionTokens.reducedMotion) {
            levelFlash.restart()
            // The bar plays the shell's glow pulse for the same discrete step
            // the level bar flashes for, starting under this control.
            const origin = root.barGlowOrigin()
            if (origin)
                Services.RipplePulseService.trigger(root.screenName, origin.x, origin.y)
        }
    }

    WheelHandler {
        objectName: "brightnessWheelHandler"
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: event => {
            var step = Number(Services.SettingsService.controls.brightnessStep) || 0.05
            var delta = event.angleDelta.y > 0 ? step : -step
            Services.BrightnessService.setBrightness(
                Math.max(0, Math.min(1, Services.BrightnessService.brightness + delta)))
            event.accepted = true
        }
    }

    // Compact icon paired with a 14-degree slanted vertical brightness bar.
    Row {
        id: contentRow

        anchors.centerIn: parent
        spacing: 5

        BarIcon {
            id: brightnessIcon

            anchors.verticalCenter: parent.verticalCenter
            width: LazerTheme.barGlyphSize
            height: LazerTheme.barGlyphSize
            source: Qt.resolvedUrl("../icons/brightness.svg")
            opacity: 0.92
        }

        Rectangle {
            id: brightnessTrack

            anchors.verticalCenter: parent.verticalCenter
            width: 2.5
            height: 20
            radius: 1.25
            antialiasing: true
            color: LazerTheme.shade(LazerTheme.barIcon, 0.16)
            clip: false
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * brightnessTrack.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Rectangle {
                id: brightnessFill
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: parent.height * root.level
                radius: 1.25
                color: LazerTheme.barSecondaryLevel

                Behavior on height {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                }
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            // Tick wash follows the travelled fill; non-interactive visual layer.
            ClickFlash {
                id: levelFlash
                followItem: brightnessFill
                radius: 1.25
                glowSpread: 7
                surfaceColor: LazerTheme.barSurface
                color: LazerTheme.barTickWash
                washPeak: LazerTheme.barTickPeak

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        // Level, revealed to the right of the bar. The width animates rather than
        // swapping: the pill is content-sized, so a hard cut would jump the whole
        // bar sideways for a frame, and the clip keeps the number from spilling
        // while that width is still opening.
        Item {
            id: readoutGroup

            anchors.verticalCenter: parent.verticalCenter
            width: root.readoutShown ? readoutColumn.implicitWidth : 0
            height: readoutColumn.implicitHeight
            clip: true
            visible: width > 0.1
            opacity: root.readoutShown ? 1 : 0

            Behavior on width {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
            }
            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }

            Column {
                id: readoutColumn

                anchors.verticalCenter: parent.verticalCenter
                spacing: 1

                Text {
                    id: percentLine

                    text: root.percent + "%"
                    color: LazerTheme.textPrimary
                    font.family: Services.SettingsService.monoFontFamily
                    font.pixelSize: Math.round(11 * Services.SettingsService.monoFontScale)
                    font.bold: true
                }

                // The screen it applies to, scrolling past the cap like every other
                // second line in the bar; never narrower than the percentage.
                MarqueeLabel {
                    text: root.deviceLabel
                    visible: root.deviceLabel !== ""
                    maxWidth: Math.max(46, percentLine.implicitWidth)
                    textColor: LazerTheme.barSubtitle
                    textStyle: Text.Outline
                    textStyleColor: LazerTheme.barSubtitleOutline
                    fontFamily: Services.SettingsService.monoFontFamily
                    pixelSize: Math.round(10 * Services.SettingsService.monoFontScale)
                }
            }
        }
    }
}
