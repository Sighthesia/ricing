import QtQuick
import ".."
import "../../lazerbar"
import "../../../services" as Services

// Square output volume: click mutes, wheel steps, level shown as rounded horizontal bar below icon.
BarPill {
    id: root

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""

    readonly property bool muted: Services.VolumeService.sinkMuted
    readonly property real level: root.muted ? 0 : Math.max(0, Math.min(1, Services.VolumeService.sinkVolume))
    readonly property int percent: Math.round(Math.max(0, Math.min(1, Services.VolumeService.sinkVolume)) * 100)
    readonly property string sinkLabel: Services.VolumeService.sinkLabel
    readonly property var widgetSettings: Services.SettingsService.widgetSettingsObject("volume", root.instanceKey)
    // What the pill's device readout does, from the widget's own settings: folded
    // away, attached for good, or revealed for a moment after a change. Transient
    // is the shipped default - a name that stayed put would reflow the bar on
    // every volume tick.
    readonly property string deviceReadout: {
        const mode = root.widgetSettings ? String(root.widgetSettings.deviceReadout || "") : ""
        return mode === "always" || mode === "off" ? mode : "transient"
    }
    property bool readoutRevealed: false
    // Nothing to name means nothing to say: with no default sink the label is
    // empty and the level is zero, so the readout would only be a "0%".
    readonly property bool readoutShown: root.sinkLabel !== ""
        && (root.deviceReadout === "always"
            || (root.deviceReadout === "transient" && root.readoutRevealed))
    // Last discrete step that already flashed; -1 until first paint.
    property int _lastFlashStep: -1

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    onClicked: NotificationCenterBridge.requestOpen(root.screenName, root, "audio")
    onMiddleClicked: Services.VolumeService.toggleSinkMute()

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
        // No second line: the body opens with the master slider ("Volume 80%"),
        // whose mute row and output list already carry the same level and the
        // current device. The header states only which widget this is.
        var summaryText = ""
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            screenName: root.screenName,
            title: Services.Tr.q("widget.volume"),
            iconSource: Qt.resolvedUrl("../icons/volume.svg"),
            tintIcon: true,
            summary: summaryText,
            actionKind: "volume",
            anchorX: centerX,
            payload: {
                screenName: root.screenName,
                volume: Services.VolumeService.sinkVolume,
                muted: Services.VolumeService.sinkMuted,
                volumeService: Services.VolumeService,
                onVolumeChanged: function(v) { Services.VolumeService.setSinkVolume(v) },
                onToggleMute: function() { Services.VolumeService.toggleSinkMute() }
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

    // Flash the bottom level bar once per discrete step, mirroring slider ticks,
    // and put the readout up for the same change: both are answers to "what just
    // happened to the volume".
    onLevelChanged: {
        root._noteLiveStep()
        root._revealReadout()
    }
    onMutedChanged: root._revealReadout()
    // Another output taking over is the one change the level cannot announce.
    onSinkLabelChanged: root._revealReadout()

    function _revealReadout() {
        // The first frames after a shell start are the service resolving the sink
        // and its level, not a change anyone made; arming a beat later keeps that
        // discovery from widening the bar on every boot.
        if (!root._readoutArmed || root.deviceReadout !== "transient" || root.sinkLabel === "")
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
        objectName: "volumeWheelHandler"
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: event => {
            var step = Number(Services.SettingsService.controls.volumeStep) || 0.05
            var delta = event.angleDelta.y > 0 ? step : -step
            var next = Math.max(0, Math.min(1, Services.VolumeService.sinkVolume + delta))
            Services.VolumeService.setSinkVolume(next)
            event.accepted = true
        }
    }

    // Compact icon, a 14-degree slanted vertical volume bar, and the device
    // readout to its right.
    Row {
        id: contentRow

        anchors.centerIn: parent
        spacing: 5

        BarIcon {
            id: volumeIcon

            anchors.verticalCenter: parent.verticalCenter
            width: LazerTheme.barGlyphSize
            height: LazerTheme.barGlyphSize
            source: Qt.resolvedUrl("../icons/volume.svg")
            opacity: root.muted ? 0.4 : 0.92

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }

        Rectangle {
            id: volumeTrack

            anchors.verticalCenter: parent.verticalCenter
            width: 2.5
            height: 20
            radius: 1.25
            antialiasing: true
            color: LazerTheme.shade(LazerTheme.barIcon, 0.16)
            clip: false
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * volumeTrack.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Rectangle {
                id: volumeFill
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: parent.height * root.level
                radius: 1.25
                color: root.muted ? Qt.rgba(LazerTheme.accentColor.r, LazerTheme.accentColor.g, LazerTheme.accentColor.b, 0.35) : LazerTheme.accentColor

                Behavior on height {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                }
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            // Tick wash follows the travelled fill; non-interactive visual layer.
            ClickFlash {
                id: levelFlash
                followItem: volumeFill
                radius: 1.25
                glowSpread: 7
                surfaceColor: LazerTheme.barSurface
                color: LazerTheme.barTickWash
                washPeak: LazerTheme.barTickPeak

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        // Level and output, revealed to the right of the bar. The width animates
        // rather than swapping: the pill is content-sized, so a hard cut would
        // jump the whole bar sideways for a frame, and the clip is what keeps
        // the two lines from spilling while that width is still opening.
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
                    color: root.muted ? LazerTheme.textMuted : LazerTheme.textPrimary
                    font.family: Services.SettingsService.monoFontFamily
                    font.pixelSize: Math.round(11 * Services.SettingsService.monoFontScale)
                    font.bold: true

                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                // Scrolls like the bluetooth device name and the notification's
                // message: an output name like "Ryzen HD Audio Controller
                // Speaker" never fits, and a cut name says less than a moving one.
                MarqueeLabel {
                    text: root.sinkLabel
                    // Never narrower than the percentage above it.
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
