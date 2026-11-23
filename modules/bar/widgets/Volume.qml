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
    // Last discrete step that already flashed; -1 until first paint.
    property int _lastFlashStep: -1

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    onClicked: Services.VolumeService.toggleSinkMute()

    implicitWidth: LazerTheme.barWidgetHeight
    implicitHeight: LazerTheme.barWidgetHeight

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

    // Flash the bottom level bar once per discrete step, mirroring slider ticks.
    onLevelChanged: root._noteLiveStep()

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

    // Icon stays vertically centered; progress sits directly below it.
    // Scheme-aware glyph (dark in light mode, white in dark mode).
    BarIcon {
        id: volumeIcon

        anchors.centerIn: parent
        width: LazerTheme.barStrokeGlyphSize
        height: LazerTheme.barStrokeGlyphSize
        source: Qt.resolvedUrl("../icons/volume.svg")
        opacity: root.muted ? 0.4 : 0.9

        Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
    }

    // Rounded horizontal level bar below the icon, replacing the percentage text.
    Rectangle {
        id: volumeTrack

        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: volumeIcon.bottom
        anchors.topMargin: LazerTheme.barLevelGap
        width: LazerTheme.barWidgetHeight - 16
        height: LazerTheme.barIndicatorHeight
        radius: LazerTheme.barIndicatorRadius
        color: LazerTheme.shade(LazerTheme.barIcon, 0.14)
        // Open, so the fill's halo can leave the track; the fill
        // never exceeds it, so nothing else spills.
        clip: false

        Rectangle {
            id: volumeFill
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: parent.width * root.level
            radius: LazerTheme.barIndicatorRadius
            color: root.muted ? Qt.rgba(LazerTheme.accentColor.r, LazerTheme.accentColor.g, LazerTheme.accentColor.b, 0.35) : LazerTheme.accentColor

            Behavior on width {
                enabled: !MotionTokens.reducedMotion
                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
            }
            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }

        // Tick wash follows the travelled fill; non-interactive visual layer.
        ClickFlash {
            id: levelFlash
            followItem: volumeFill
            radius: LazerTheme.barIndicatorRadius
            // A 3px bar reads as a blob under the default reach; this keeps the
            // light a rim on the bar while still giving it width - on a light
            // field the area is what makes a faint light perceptible.
            glowSpread: 7
            surfaceColor: LazerTheme.barSurface
            color: LazerTheme.barTickWash
            washPeak: LazerTheme.barTickPeak

            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
        }
    }
}
