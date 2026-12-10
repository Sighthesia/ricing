import QtQuick
import ".."
import "../../lazerbar"
import "../../../services" as Services
import "BatteryLevel.js" as BatteryLevel
import "BatteryMetrics.js" as BatteryMetrics

// Square battery: a single icon whose fill bucket shows the charge level.
BarPill {
    id: root

    // Widget identity contract filled by the layout loader.
    property string widgetId: ""
    property string instanceKey: ""
    property string section: ""
    property string screenName: ""

    readonly property var widgetSettings: Services.SettingsService.widgetSettingsObject("battery", root.instanceKey)
    readonly property bool showStateLabel: widgetSettings ? widgetSettings.showStateLabel !== false : true

    readonly property bool available: Services.BatteryService.available
    readonly property bool ready: Services.BatteryService.ready
    readonly property int percentage: Services.BatteryService.percentage
    readonly property real level: root.ready ? Math.max(0, Math.min(1, root.percentage / 100)) : 0
    // Last discrete step that already flashed; -1 until first paint.
    property int _lastFlashStep: -1
    readonly property bool charging: Services.BatteryService.charging
    readonly property bool full: Services.BatteryService.full
    readonly property bool pluggedIn: Services.BatteryService.pluggedIn
    readonly property bool low: Services.BatteryService.low
    readonly property bool critical: Services.BatteryService.critical
    readonly property string iconFile: BatteryLevel.iconFileFor(root.percentage, root.ready && root.available)
    // Charging reads warm amber, low/critical read pink, otherwise the accent fill.
    readonly property color stateColor: root.charging || root.pluggedIn ? LazerTheme.barPowerAccent
        : (root.low || root.critical ? LazerTheme.errorColor : LazerTheme.accentColor)
    readonly property string monoFamily: Services.SettingsService.monoFontFamily
    readonly property real monoScale: Services.SettingsService.monoFontScale
    readonly property string primaryPowerText: root.ready ? (root.percentage + "%") : "--%"
    // Both lines are bounded by construction (a percentage and a five-character
    // signed duration), but the pill sizes itself from them: a locale's state
    // word or a longer duration should shorten the line, never widen the bar.
    readonly property int readoutMaxWidth: 64
    // Time, never wattage: the bar answers "how long have I got" and "how long
    // until full", and the sign carries the direction (+ to full, - to empty).
    // A rate is a popup's reading - it needs a decimal to mean anything.
    readonly property string secondaryPowerText: {
        if (!root.ready) return "--"
        if (root.charging) {
            const ttf = Number(Services.BatteryService.timeToFull) || 0
            return ttf > 0 ? BatteryMetrics.formatSignedDurationCompact(ttf, "+") : "CHG"
        }
        if (root.full)
            return "FULL"
        if (root.pluggedIn) {
            // On AC but momentarily not Charging (the pending-charge top-up
            // cycle): the service now passes time-to-full through on AC
            // power, so an estimate the daemon computed still shows as a
            // duration instead of the bare AC word.
            const ttf = Number(Services.BatteryService.timeToFull) || 0
            return ttf > 0 ? BatteryMetrics.formatSignedDurationCompact(ttf, "+") : "AC"
        }
        // UPower reports seconds; a raw number here read as five digits once it
        // passed 9999. The bar's slot takes the compact signed form.
        const tte = Number(Services.BatteryService.timeToEmpty) || 0
        return tte > 0 ? BatteryMetrics.formatSignedDurationCompact(tte, "-") : "BAT"
    }
    readonly property string stateLabel: {
        if (!root.ready) return ""
        if (root.charging) return Services.Tr.q("widget.battery.charging")
        if (root.full) return Services.Tr.q("widget.battery.full")
        if (root.pluggedIn) return Services.Tr.q("widget.battery.plugged")
        if (root.critical) return Services.Tr.q("widget.battery.critical")
        if (root.low) return Services.Tr.q("widget.battery.low")
        return ""
    }

    // Opt-in hover intent for BarPopupHost.
    hoverIntentEnabled: true

    implicitWidth: contentRow.implicitWidth + 10
    implicitHeight: LazerTheme.barWidgetHeight

    Behavior on implicitWidth {
        enabled: !MotionTokens.reducedMotion
        NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuad }
    }

    Component.onCompleted: {
        if (root.instanceKey !== "")
            Services.SettingsService.ensureWidgetSettings("battery", root.instanceKey)
    }

    // Build hover intent payload for the two-layer popup.
    function buildHoverIntent() {
        var centerX = 0
        try { centerX = root.mapToGlobal(root.width / 2, root.height / 2).x } catch (e) {
            try { centerX = root.mapToItem(null, root.width / 2, 0).x } catch (e2) { centerX = 0 }
        }
        if (!isFinite(centerX)) centerX = 0
        // A ready battery is fully described by the card below (percentage,
        // state, rates), so the header adds nothing and stays silent. Only the
        // states the card cannot name - no battery, not readable yet - are said
        // here, where they are the one line that explains the empty card.
        var summaryText = ""
        if (!root.available)
            summaryText = Services.Tr.q("widget.battery.none")
        else if (!root.ready)
            summaryText = Services.Tr.q("common.unknown")
        return {
            widgetId: root.widgetId,
            instanceKey: root.instanceKey,
            screenName: root.screenName,
            title: Services.Tr.q("widget.battery"),
            iconSource: Qt.resolvedUrl(root.iconFile),
            tintIcon: true,
            summary: summaryText,
            actionKind: "battery",
            anchorX: centerX,
            payload: {
                batteryService: Services.BatteryService,
                percentage: root.percentage,
                ready: root.ready,
                charging: root.charging,
                full: root.full,
                pluggedIn: root.pluggedIn,
                low: root.low,
                critical: root.critical,
                chargeRate: Services.BatteryService.chargeRate,
                dischargeRate: Services.BatteryService.dischargeRate,
                timeToEmpty: Services.BatteryService.timeToEmpty,
                timeToFull: Services.BatteryService.timeToFull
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

    // Flash the bottom charge bar once per discrete step, mirroring slider ticks.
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

    // Power telemetry instrument: icon, 14-degree slanted charge bar, and two-line readout.
    Row {
        id: contentRow

        anchors.centerIn: parent
        spacing: 7

        BarIcon {
            id: batteryIcon

            anchors.verticalCenter: parent.verticalCenter
            width: LazerTheme.barGlyphSize
            height: LazerTheme.barGlyphSize
            source: Qt.resolvedUrl(root.iconFile)
            opacity: !root.available || !root.ready ? 0.35 : 0.92

            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
        }

        // Slanted vertical charge bar matching Media and Network.
        Rectangle {
            id: batteryTrack

            anchors.verticalCenter: parent.verticalCenter
            width: 3
            height: 24
            radius: 1.5
            antialiasing: true
            color: LazerTheme.shade(LazerTheme.barIcon, 0.16)
            clip: false
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4(
                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * batteryTrack.height / 2,
                    0, 1, 0, 0,
                    0, 0, 1, 0,
                    0, 0, 0, 1)
            }

            Rectangle {
                id: batteryFill
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: parent.height * root.level
                radius: 1.5
                color: root.ready ? root.stateColor : "transparent"

                Behavior on height {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuad }
                }
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }

            // Tick wash follows the travelled fill; non-interactive visual layer.
            ClickFlash {
                id: levelFlash
                followItem: batteryFill
                radius: 1.5
                glowSpread: 7
                surfaceColor: LazerTheme.barSurface
                color: LazerTheme.barTickWash
                washPeak: LazerTheme.barTickPeak

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }
        }

        Column {
            anchors.verticalCenter: parent.verticalCenter
            spacing: 1

            // The bolt marks "the cable is in", not "current is flowing": the two
            // are indistinguishable at a glance otherwise, and a plug that has
            // finished still says the machine is on power. The pack icon stays a
            // pack so the level it draws is readable on its own.
            Row {
                spacing: 2

                Text {
                    id: primaryLabel

                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, root.readoutMaxWidth)
                    text: root.primaryPowerText
                    color: (root.charging || root.pluggedIn) ? LazerTheme.barPowerAccent
                        : (root.low || root.critical ? LazerTheme.errorColor : LazerTheme.textPrimary)
                    font.family: root.monoFamily
                    font.pixelSize: Math.round(11 * root.monoScale)
                    font.bold: true
                    elide: Text.ElideRight
                    maximumLineCount: 1

                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                }

                BarIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.verticalCenterOffset: -1
                    width: 9
                    height: 9
                    visible: root.charging || root.pluggedIn
                    source: Qt.resolvedUrl("../icons/power-bolt.svg")
                    tint: LazerTheme.barPowerAccent
                }
            }

            Text {
                width: Math.min(implicitWidth, root.readoutMaxWidth)
                text: root.secondaryPowerText
                color: LazerTheme.barSubtitle
                style: Text.Outline
                styleColor: LazerTheme.barSubtitleOutline
                font.family: root.monoFamily
                // 10, the one subtitle size the clock date, the network rates,
                // the media artist and the active-window app name all read.
                font.pixelSize: Math.round(10 * root.monoScale)
                elide: Text.ElideRight
                maximumLineCount: 1

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }
        }
    }
}
