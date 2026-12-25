pragma Singleton

import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Services.UPower
import "./" as Services
import "battery/BatteryLogic.js" as BatteryLogic

// Expose the primary laptop battery as compact bar-friendly state plus
// on-demand UPower health metrics and charge history samples for the sidebar.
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
    readonly property real timeToFull: root.ready && root.charging
        ? root.getTimeEstimate(root.primaryDevice, "timeToFull") : 0
    readonly property bool low: root.ready && !root.charging && !root.pluggedIn && root.percentage <= 20 && root.percentage > 10
    readonly property bool critical: root.ready && !root.charging && !root.pluggedIn && root.percentage <= 10

    // Detailed UPower health info & charge history (populated on demand by sidebar).
    readonly property var healthInfo: _healthInfo
    property var _healthInfo: ({
        vendor: "", model: "", technology: "",
        energy: 0, energyFull: 0, energyFullDesign: 0,
        capacity: 0, voltage: 0, voltageMinDesign: 0,
        cycles: -1, chargeThresholdSupported: false
    })
    readonly property var historyPoints: _historyPoints
    property var _historyPoints: []
    property int historySpanSeconds: 86400
    property bool historyLoading: false
    property string _upowerDevicePath: ""

    // Charge limiting through UPower: firmware conservation on IdeaPad-class
    // machines, daemon-managed thresholds elsewhere. The Quickshell UPower
    // wrapper exposes none of these, so they are read back over busctl and
    // the UI always shows the daemon's word, never a guess.
    property bool chargeThresholdSupported: false
    property int chargeThresholdSettingsSupported: 0
    property bool chargeThresholdEnabled: false
    property int chargeStartThreshold: 0
    property int chargeEndThreshold: 0
    // User-chosen charge ceiling (0 = off), persisted in power settings.
    // Machines whose firmware exposes no settable thresholds get the
    // ceiling emulated by _applyChargeLimitManagement toggling the
    // firmware limit at the crossing points.
    readonly property int chargeLimitPercent: Services.SettingsService && Services.SettingsService.power
        ? BatteryLogic.clampChargeLimit(Services.SettingsService.power.chargeLimitPercent) : 0
    readonly property bool chargeScheduleEnabled: Services.SettingsService && Services.SettingsService.power
        ? Services.SettingsService.power.chargeScheduleEnabled === true : false
    readonly property string chargeScheduleStart: Services.SettingsService && Services.SettingsService.power
        ? BatteryLogic.normalizeScheduleTime(Services.SettingsService.power.chargeScheduleStart, "22:00") : "22:00"
    readonly property string chargeScheduleEnd: Services.SettingsService && Services.SettingsService.power
        ? BatteryLogic.normalizeScheduleTime(Services.SettingsService.power.chargeScheduleEnd, "07:00") : "07:00"
    property int _scheduleClockTick: 0
    readonly property bool chargeScheduleInWindow: {
        root._scheduleClockTick
        if (!root.chargeScheduleEnabled)
            return false
        var s = BatteryLogic.parseScheduleMinutes(root.chargeScheduleStart)
        var e = BatteryLogic.parseScheduleMinutes(root.chargeScheduleEnd)
        if (s < 0 || e < 0 || s === e)
            return false
        var d = new Date()
        return BatteryLogic.isInChargeScheduleWindow(d.getHours() * 60 + d.getMinutes(), s, e)
    }
    property bool _scheduleAppliedThreshold: false
    property bool powerProfileAvailable: false
    property string powerProfile: ""
    readonly property var cEnvironment: ({ "LC_ALL": "C", "LANG": "C" })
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

    Component.onCompleted: {
        root.refreshChargeThreshold()
        root.refreshPowerProfile()
    }

    onReadyChanged: root._updateFullLatch()
    onPercentageChanged: {
        root._updateFullLatch()
        root._applyChargeLimitManagement()
    }
    onOnAcPowerChanged: root._updateFullLatch()
    onPrimaryDeviceChanged: {
        root._updateFullLatch()
        // The startup read can lose the race against device enumeration
        // (no native path yet, nothing to read); retry once a device lands
        // so the charge-limit rows do not stay hidden until the next open.
        root.refreshChargeThreshold()
    }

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

    // --- Health & History via UPower / busctl ---

    function refreshDetails() {
        if (!root.available)
            return
        root.refreshChargeThreshold()
        if (root._upowerDevicePath === "") {
            if (!upowerEnumProcess.running)
                upowerEnumProcess.running = true
            return
        }
        root._startInfoAndHistory()
    }

    function setHistorySpan(spanSeconds) {
        var next = Math.max(3600, Math.round(Number(spanSeconds) || 86400))
        if (root.historySpanSeconds === next && root._historyPoints.length > 0)
            return
        root.historySpanSeconds = next
        if (root._upowerDevicePath === "") {
            root.refreshDetails()
            return
        }
        root._startHistoryFetch()
    }

    function _startInfoAndHistory() {
        if (root._upowerDevicePath === "")
            return
        if (!upowerInfoProcess.running) {
            upowerInfoProcess.command = ["upower", "-i", root._upowerDevicePath]
            Qt.callLater(function () {
                if (!upowerInfoProcess.running)
                    upowerInfoProcess.running = true
            })
        }
        root._startHistoryFetch()
    }

    function _chargeThresholdPath() {
        if (root._upowerDevicePath !== "")
            return root._upowerDevicePath
        var native = root.primaryDevice ? String(root.primaryDevice.nativePath || "") : ""
        return /^[A-Za-z0-9][A-Za-z0-9_-]*$/.test(native)
            ? "/org/freedesktop/UPower/devices/battery_" + native : ""
    }

    function refreshChargeThreshold() {
        var path = root._chargeThresholdPath()
        if (path === "" || chargeThresholdReadProcess.running)
            return
        chargeThresholdReadProcess.command = [
            "busctl", "--system", "get-property",
            "org.freedesktop.UPower", path, "org.freedesktop.UPower.Device",
            "ChargeThresholdSupported", "ChargeThresholdSettingsSupported",
            "ChargeThresholdEnabled", "ChargeEndThreshold", "ChargeStartThreshold"
        ]
        chargeThresholdReadProcess.running = true
    }

    // The only write path: ask the daemon (polkit lets the active session do
    // this without a password prompt), then re-read what it reports back.
    function setChargeThresholdEnabled(enabled) {
        if (!root.chargeThresholdSupported || chargeThresholdSetProcess.running)
            return
        var path = root._chargeThresholdPath()
        if (path === "")
            return
        chargeThresholdSetProcess.command = [
            "busctl", "--system", "call",
            "org.freedesktop.UPower", path, "org.freedesktop.UPower.Device",
            "EnableChargeThreshold", "b", enabled ? "true" : "false"
        ]
        chargeThresholdSetProcess.running = true
    }

    function setChargeLimitPercent(percent) {
        if (!Services.SettingsService || !Services.SettingsService.power)
            return
        var next = BatteryLogic.clampChargeLimit(percent)
        if (Services.SettingsService.power.chargeLimitPercent !== next) {
            Services.SettingsService.power.chargeLimitPercent = next
            Services.SettingsService.save()
        }
        root._applyChargeLimitManagement()
    }

    function setChargeSchedule(enabled, startTime, endTime) {
        if (!Services.SettingsService || !Services.SettingsService.power)
            return
        var nextEnabled = enabled === true
        var nextStart = BatteryLogic.normalizeScheduleTime(startTime, root.chargeScheduleStart)
        var nextEnd = BatteryLogic.normalizeScheduleTime(endTime, root.chargeScheduleEnd)
        var changed = Services.SettingsService.power.chargeScheduleEnabled !== nextEnabled
            || Services.SettingsService.power.chargeScheduleStart !== nextStart
            || Services.SettingsService.power.chargeScheduleEnd !== nextEnd
        if (changed) {
            Services.SettingsService.power.chargeScheduleEnabled = nextEnabled
            Services.SettingsService.power.chargeScheduleStart = nextStart
            Services.SettingsService.power.chargeScheduleEnd = nextEnd
            Services.SettingsService.save()
        }
        root._scheduleClockTick += 1
        root._applyChargeLimitManagement()
    }

    function refreshPowerProfile() {
        if (!powerProfileReadProcess.running)
            powerProfileReadProcess.running = true
    }

    function setPowerProfile(profile) {
        var next = String(profile || "")
        if (next !== "power-saver" && next !== "balanced" && next !== "performance")
            return
        if (powerProfileSetProcess.running)
            return
        powerProfileSetProcess.command = [
            "busctl", "--system", "set-property",
            "net.hadess.PowerProfiles", "/net/hadess/PowerProfiles",
            "net.hadess.PowerProfiles", "ActiveProfile", "s", next
        ]
        powerProfileSetProcess.running = true
    }

    // Emulated ceiling and scheduled smart charging for firmware-only machines:
    // inside the scheduled window, enforce either custom ceiling or firmware
    // conservation; outside the window, release the threshold to allow full charge.
    function _applyChargeLimitManagement() {
        if (!root.chargeThresholdSupported || !root.ready)
            return
        var s = BatteryLogic.parseScheduleMinutes(root.chargeScheduleStart)
        var e = BatteryLogic.parseScheduleMinutes(root.chargeScheduleEnd)
        var schedValid = root.chargeScheduleEnabled && s >= 0 && e >= 0 && s !== e
        if (schedValid) {
            if (root.chargeScheduleInWindow) {
                if (root.chargeLimitPercent > 0) {
                    var action = BatteryLogic.chargeLimitAction(root.percentage, root.chargeLimitPercent, root.chargeThresholdEnabled)
                    if (action === "enable") {
                        root._scheduleAppliedThreshold = true
                        root.setChargeThresholdEnabled(true)
                    } else if (action === "disable") {
                        root._scheduleAppliedThreshold = false
                        root.setChargeThresholdEnabled(false)
                    }
                } else if (!root.chargeThresholdEnabled) {
                    root._scheduleAppliedThreshold = true
                    root.setChargeThresholdEnabled(true)
                }
            } else {
                if (root.chargeThresholdEnabled) {
                    root._scheduleAppliedThreshold = false
                    root.setChargeThresholdEnabled(false)
                }
            }
            return
        }
        if (root._scheduleAppliedThreshold && root.chargeLimitPercent <= 0) {
            root._scheduleAppliedThreshold = false
            if (root.chargeThresholdEnabled)
                root.setChargeThresholdEnabled(false)
            return
        }
        if (root.chargeLimitPercent <= 0)
            return
        var action2 = BatteryLogic.chargeLimitAction(root.percentage, root.chargeLimitPercent, root.chargeThresholdEnabled)
        if (action2 === "enable")
            root.setChargeThresholdEnabled(true)
        else if (action2 === "disable")
            root.setChargeThresholdEnabled(false)
    }

    function _startHistoryFetch() {
        if (root._upowerDevicePath === "" || upowerHistoryProcess.running)
            return
        root.historyLoading = true
        var span = String(root.historySpanSeconds)
        var res = root.historySpanSeconds >= 172800 ? "80" : "60"
        upowerHistoryProcess.command = [
            "busctl", "--system", "call",
            "org.freedesktop.UPower", root._upowerDevicePath,
            "org.freedesktop.UPower.Device", "GetHistory",
            "suu", "charge", span, res
        ]
        Qt.callLater(function () {
            if (!upowerHistoryProcess.running)
                upowerHistoryProcess.running = true
        })
    }

    Process {
        id: upowerEnumProcess
        running: false
        environment: root.cEnvironment
        command: ["upower", "-e"]
        stdout: StdioCollector {
            onStreamFinished: {
                var lines = text.split("\n")
                for (var i = 0; i < lines.length; i++) {
                    var p = lines[i].trim()
                    if (p.indexOf("/battery_") !== -1) {
                        root._upowerDevicePath = p
                        Qt.callLater(root.refreshChargeThreshold)
                        Qt.callLater(root._startInfoAndHistory)
                        return
                    }
                }
            }
        }
        stderr: StdioCollector {}
    }

    Process {
        id: upowerInfoProcess
        running: false
        environment: root.cEnvironment
        command: ["true"]
        stdout: StdioCollector {
            onStreamFinished: {
                if (text.trim())
                    root._healthInfo = BatteryLogic.parseUpowerInfo(text)
            }
        }
        stderr: StdioCollector {}
    }

    Process {
        id: upowerHistoryProcess
        running: false
        environment: root.cEnvironment
        command: ["true"]
        stdout: StdioCollector {
            onStreamFinished: {
                root._historyPoints = BatteryLogic.parseUpowerHistory(text)
                root.historyLoading = false
            }
        }
        stderr: StdioCollector {
            onStreamFinished: {
                if (text.trim())
                    root.historyLoading = false
            }
        }
        onExited: root.historyLoading = false
    }

    Process {
        id: chargeThresholdReadProcess
        running: false
        environment: root.cEnvironment
        command: ["true"]
        stdout: StdioCollector {
            onStreamFinished: {
                if (!text.trim())
                    return
                var parsed = BatteryLogic.parseChargeThresholdProperties(text)
                root.chargeThresholdSupported = parsed.supported
                root.chargeThresholdSettingsSupported = parsed.settingsSupported
                root.chargeThresholdEnabled = parsed.enabled
                root.chargeEndThreshold = parsed.endThreshold
                root.chargeStartThreshold = parsed.startThreshold
                root._applyChargeLimitManagement()
            }
        }
        stderr: StdioCollector {}
    }

    Process {
        id: chargeThresholdSetProcess
        running: false
        environment: root.cEnvironment
        command: ["true"]
        stderr: SplitParser {
            onRead: line => console.warn("BatteryService: charge threshold:", String(line).trim())
        }
        onExited: root.refreshChargeThreshold()
    }

    Process {
        id: powerProfileReadProcess
        running: false
        environment: root.cEnvironment
        command: [
            "busctl", "--system", "get-property",
            "net.hadess.PowerProfiles", "/net/hadess/PowerProfiles",
            "net.hadess.PowerProfiles", "ActiveProfile"
        ]
        stdout: StdioCollector {
            onStreamFinished: {
                var m = /"([^"]+)"/.exec(String(text || ""))
                if (m && m[1]) {
                    root.powerProfileAvailable = true
                    root.powerProfile = m[1]
                } else {
                    root.powerProfileAvailable = false
                    root.powerProfile = ""
                }
            }
        }
        stderr: StdioCollector {}
    }

    Process {
        id: powerProfileSetProcess
        running: false
        environment: root.cEnvironment
        command: ["true"]
        stderr: SplitParser {
            onRead: line => console.warn("BatteryService: power profile:", String(line).trim())
        }
        onExited: root.refreshPowerProfile()
    }

    Timer {
        interval: 30000
        repeat: true
        running: true
        onTriggered: {
            root._scheduleClockTick += 1
            root._applyChargeLimitManagement()
            root.refreshPowerProfile()
        }
    }
}
