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
    property int _lastFlashStep: -1

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    implicitWidth: Math.max(34, LazerTheme.barWidgetHeight - 4)
    implicitHeight: LazerTheme.barWidgetHeight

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
        anchors.centerIn: parent
        spacing: 5

        BarIcon {
            id: brightnessIcon

            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(15, LazerTheme.barStrokeGlyphSize - 4)
            height: Math.max(15, LazerTheme.barStrokeGlyphSize - 4)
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
    }
}
