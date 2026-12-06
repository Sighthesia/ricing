import QtQuick
import "../lazerbar"
import "../../services" as Services

// Settings-panel slider row, optionally followed by a mute toggle row.
Item {
    id: root

    property real value: 0.5
    property bool muted: false
    property string label: ""
    property bool showMute: true

    signal valueCommitted(real value)
    signal toggleRequested()

    readonly property real clampedValue: Math.max(0, Math.min(1, Number(root.value) || 0))
    readonly property bool effectiveMuted: !!root.muted
    // Last discrete step that already flashed; -1 until first paint.
    property int _lastFlashStep: -1
    readonly property alias sliderRow: sliderRow
    readonly property alias sliderControl: sliderControl
    readonly property alias muteRow: muteRow
    readonly property alias muteToggle: muteToggle

    implicitWidth: 244
    implicitHeight: sliderRow.height + (root.showMute ? muteRow.height : 0)
    width: implicitWidth
    height: implicitHeight

    // Volume or brightness value uses the same split settings slider card.
    LazerSettingsRow {
        id: sliderRow
        objectName: "sliderRow"
        width: parent.width
        sharp: true
        labelText: root.label
        currentValue: Math.round(root.clampedValue * 100)

        LazerSettingsSlider {
            id: sliderControl
            objectName: "sliderControl"
            sharp: true
            from: 0
            to: 100
            stepSize: 1
            suffix: "%"
            value: Math.round(root.clampedValue * 100)
            onValueModified: function(next) {
                // Record the emitted step so the service echo of our own
                // drag does not flash a second time.
                root._lastFlashStep = Math.round(Number(next))
                root.valueCommitted(Math.max(0, Math.min(1, Number(next) / 100)))
            }
        }
    }

    // Mute stays a settings toggle card so volume matches the panel language.
    LazerSettingsRow {
        id: muteRow
        objectName: "sliderMuteRow"
        width: parent.width
        y: sliderRow.height
        visible: root.showMute
        height: root.showMute ? implicitHeight + listGap : 0
        sharp: true
        labelText: Services.Tr.q("popup.audio.mute")
        currentValue: root.effectiveMuted

        LazerSettingsToggle {
            id: muteToggle
            objectName: "sliderMuteButton"
            sharp: true
            checked: root.effectiveMuted
            onToggled: root.toggleRequested()
        }
    }

    // Flash discrete steps arriving from live service follow (wheel on the
    // bar icon, media keys, other clients) through the same shared tick
    // feedback; init and repeats stay silent.
    onClampedValueChanged: root._noteLiveStep()
    Component.onCompleted: root._lastFlashStep = Math.round(root.clampedValue * 100)

    function _noteLiveStep() {
        var step = Math.round(root.clampedValue * 100)
        if (root._lastFlashStep < 0) {
            root._lastFlashStep = step
            return
        }
        if (step === root._lastFlashStep)
            return
        root._lastFlashStep = step
        sliderControl.restartFlash()
    }
}
