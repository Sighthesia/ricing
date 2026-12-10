pragma Singleton

import QtQuick
import Quickshell
import Quickshell.Services.UPower

// Expose the primary laptop battery as compact bar-friendly state.
Singleton {
    id: root

    readonly property var laptopBatteries: UPower.devices && UPower.devices.values
        ? UPower.devices.values.filter(device => device && device.isLaptopBattery)
        : []
    readonly property var primaryDevice: UPower.displayDevice && UPower.displayDevice.isPresent
        ? UPower.displayDevice
        : (root.laptopBatteries.length > 0 ? root.laptopBatteries[0] : null)
    readonly property bool available: !!root.primaryDevice && root.isDevicePresent(root.primaryDevice)
    readonly property bool ready: !!root.primaryDevice && root.isDeviceReady(root.primaryDevice)
    readonly property int percentage: root.ready ? root.getPercentage(root.primaryDevice) : 0
    // AC presence is the daemon's system-level OnBattery, not the pack state:
    // Charging/FullyCharged/PendingCharge cycle at the top of charge while
    // the cable never moves.
    readonly property bool onAcPower: root.ready && !UPower.onBattery
    // Latched at 100% on AC and held until 98% or off AC (see _updateFullLatch),
    // so the top-up cycle cannot flip the bar between CHG and FULL.
    property bool _fullLatched: false
    readonly property bool full: root.ready && root._fullLatched
    readonly property bool charging: root.ready && root.isCharging(root.primaryDevice) && !root.full
    readonly property bool pluggedIn: root.ready && root.onAcPower && !root.charging
    // UPower reports positive changeRate while charging and negative while discharging.
    readonly property real chargeRate: root.ready ? root.getChargeRate(root.primaryDevice) : 0
    readonly property real dischargeRate: root.ready ? root.getDischargeRate(root.primaryDevice) : 0
    readonly property real timeToEmpty: root.ready && !root.charging && !root.pluggedIn
        ? root.getTimeEstimate(root.primaryDevice, "timeToEmpty") : 0
    // On AC power, not only while the EC reports Charging: the top-of-charge
    // cycle parks in PendingCharge still on AC, and the popup's charge-mode
    // readout (charge rate + time to full) must not blank out there. UPower
    // itself reports 0 when it has no estimate, so this only passes through
    // a value the daemon actually computed.
    readonly property real timeToFull: root.ready && root.onAcPower
        ? root.getTimeEstimate(root.primaryDevice, "timeToFull") : 0
    readonly property bool low: root.ready && !root.charging && !root.pluggedIn && root.percentage <= 20 && root.percentage > 10
    readonly property bool critical: root.ready && !root.charging && !root.pluggedIn && root.percentage <= 10
    readonly property string iconText: {
        if (!root.available)
            return ""
        if (!root.ready)
            return "?"
        if (root.charging)
            return "CHG"
        if (root.full)
            return "FULL"
        if (root.pluggedIn)
            return "AC"
        return "BAT"
    }

    onReadyChanged: root._updateFullLatch()
    onPercentageChanged: root._updateFullLatch()
    onOnAcPowerChanged: root._updateFullLatch()
    onPrimaryDeviceChanged: root._updateFullLatch()

    // Raw pack-state changes drive the full latch between percentage steps.
    Connections {
        target: root.primaryDevice

        function onStateChanged() { root._updateFullLatch() }
    }

    function isDevicePresent(device) {
        if (!device)
            return false

        if (device.isPresent !== undefined)
            return device.isPresent === true

        return device.ready === true && device.percentage !== undefined
    }

    function isDeviceReady(device) {
        return root.isDevicePresent(device) && device.ready === true && device.percentage !== undefined
    }

    function getPercentage(device) {
        if (!device || device.percentage === undefined)
            return 0

        return Math.round(device.percentage * 100)
    }

    function getChangeRate(device) {
        if (!device || device.changeRate === undefined)
            return 0

        var value = Number(device.changeRate)
        return isFinite(value) ? value : 0
    }

    function getChargeRate(device) {
        return Math.max(0, root.getChangeRate(device))
    }

    function getDischargeRate(device) {
        return Math.max(0, -root.getChangeRate(device))
    }

    function getTimeEstimate(device, propertyName) {
        if (!device || device[propertyName] === undefined)
            return 0

        var value = Number(device[propertyName])
        return isFinite(value) && value > 0 ? value : 0
    }

    function isCharging(device) {
        return !!device && device.state === UPowerDeviceState.Charging
    }

    // Full is a latch, not a state read: at 100% the EC cycles
    // Charging -> FullyCharged -> PendingCharge as it tops the pack up, and
    // each raw state used to surface as its own word. Enter at 100% on AC,
    // leave at 98% or off AC, and hold the word in between.
    function _updateFullLatch() {
        var device = root.primaryDevice
        if (!root.ready || !device) {
            root._fullLatched = false
            return
        }
        if (device.state === UPowerDeviceState.Discharging || UPower.onBattery
                || root.percentage <= 98) {
            root._fullLatched = false
            return
        }
        if (root.percentage >= 100
                && (device.state === UPowerDeviceState.Charging
                    || device.state === UPowerDeviceState.FullyCharged
                    || device.state === UPowerDeviceState.PendingCharge))
            root._fullLatched = true
    }
}
