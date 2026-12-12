pragma Singleton

import QtQuick
import Quickshell
import Quickshell.Io
import "./" as Services

// Lid policy: closing the lid darkens the screen instead of suspending the
// machine.
//
// logind owns lid handling and its default (HandleLidSwitch=suspend) acts before
// any shell code could react, so the switch has two halves:
//
//  - while it is on, an unprivileged handle-lid-switch inhibitor is held, which
//    blocks logind's suspend action and nothing else. Releasing it (turning the
//    switch off, or this process dying) returns the machine to logind's own
//    handling without a config file or a root-owned drop-in;
//  - the screen is turned off here, because nothing else does it. niri blanks the
//    laptop panel on lid close only when an external monitor is attached (the
//    docked case, where the desk display takes over); with no external display it
//    leaves the panel on.
//
// One long-lived reader polls the ACPI lid switch once a second and drives niri's
// DPMS actions. logind knows the same state but only as a D-Bus property, which
// this process cannot subscribe to without a second helper; /proc is the source
// logind reads anyway. The reader is a single `sh` loop rather than a process per
// tick: the poll is cheap only if it forks nothing, and /proc/acpi has no event
// source to watch.
//
// No re-darkening while the lid stays closed: niri powers monitors back on at the
// next input event, and a display woken that way belongs to whatever woke it.
Singleton {
    id: root

    // A lid exists only on a machine with the ACPI button; desktops keep the
    // row visible but disabled rather than offering a switch with no effect.
    readonly property bool available: root._available
    readonly property bool lidClosed: root._lidClosed
    readonly property bool enabled: Services.SettingsService && Services.SettingsService.power
        ? Services.SettingsService.power.lidScreenOff === true
        : false

    // Whether this service is the reason the screens are dark. Restore is gated
    // on it so a shell restart never wakes a display the user put to sleep.
    property bool _darkened: false
    // First read only reports; it must not fire an action, or a shell start with
    // the lid open would power the screens back on after an idle DPMS-off.
    property bool _lidKnown: false
    property bool _available: false
    property bool _lidClosed: false

    function setEnabled(value) {
        if (!Services.SettingsService || !Services.SettingsService.power)
            return
        const next = value === true
        if (Services.SettingsService.power.lidScreenOff === next)
            return
        Services.SettingsService.power.lidScreenOff = next
        Services.SettingsService.save()
    }

    // Same scriptable surface as the other device services, so the switch can be
    // flipped without a pointer (and so a probe has a way in).
    property IpcHandler ipc: IpcHandler {
        target: "LidService"
        function setLidScreenOff(enabled: bool) { root.setEnabled(enabled) }
        function lidScreenOff(): bool { return root.enabled }
    }

    // Force the singleton into existence at shell start. A reference from the
    // battery popup alone would leave the lid policy unloaded until that popup
    // was opened for the first time.
    function ensureInstalled() {}

    onEnabledChanged: root.apply()
    onAvailableChanged: root.apply()

    function apply() {
        if (!root.enabled || !root.available || !root._lidKnown) {
            root.restoreScreens()
            return
        }

        if (!root._lidClosed) {
            root.restoreScreens()
            return
        }

        // Docked: an external output is the desk's display, and logind's own
        // docked default is the same verdict. Turning it off would take the
        // desk away from the user, so probe before darkening.
        root.outputProbe.running = true
    }

    function _receiveLidState(line) {
        const value = String(line).trim()
        if (value === "NO_LID") {
            root._noLid = true
            root._available = false
            return
        }
        if (value !== "open" && value !== "closed")
            return
        root._available = true
        const closed = value === "closed"
        if (root._lidKnown && closed === root._lidClosed)
            return
        root._lidKnown = true
        root._lidClosed = closed
        root.apply()
    }

    function _receiveOutputs(line) {
        let external = true
        try {
            const parsed = JSON.parse(String(line).trim())
            external = false
            for (const name in parsed || {}) {
                if (!root._isInternalOutput(name)) {
                    external = true
                    break
                }
            }
        } catch (e) {
            // A failed probe must not darken a desk display it could not see.
            external = true
        }

        if (!root.enabled || !root._lidClosed) {
            root.restoreScreens()
            return
        }
        if (external) {
            root.restoreScreens()
            return
        }
        root.darkenScreens()
    }

    function _isInternalOutput(name) {
        const connector = String(name || "").toLowerCase()
        return connector.startsWith("edp") || connector.startsWith("lvds")
            || connector.startsWith("dsi")
    }

    function darkenScreens() {
        if (root._darkened)
            return
        root._darkened = true
        root.powerOff.running = true
    }

    function restoreScreens() {
        if (!root._darkened)
            return
        root._darkened = false
        root.powerOn.running = true
    }

    // A docked lid that loses its external output must darken without waiting
    // for the lid to be opened and closed again.
    Connections {
        target: Services.NiriService
        function onOutputSizesChanged() {
            if (root.enabled && root._lidClosed)
                root.outputProbe.running = true
        }
    }

    // Holds logind off the lid for as long as the switch is on. The command runs
    // forever; Quickshell stops it when the binding goes false, which releases
    // the inhibitor.
    //
    // A killed shell does not always take its children with it, and an orphaned
    // `sleep` keeps the lid blocked forever - so every start first clears the
    // inhibitors a previous instance left behind, and only then may the new one
    // run. The pattern is anchored to this service's own command line so it can
    // never match an unrelated inhibit.
    property Process staleInhibitors: Process {
        running: true
        command: ["pkill", "-f",
                  "^(/usr)?/bin/systemd-inhibit .*--why=Afloat: lid closes the screen instead of suspending"]
        onExited: root._staleCleared = true
    }

    property bool _staleCleared: false

    // The inhibitor is supposed to run forever, but a bound `running` never
    // re-fires once the process has exited: one transient death (reload churn,
    // a stray kill)
    // left logind unblocked until the switch was toggled by hand. An
    // unexpected exit is therefore logged and restarted after a beat; an
    // intentional stop fails the gate check and stays down.
    property int _inhibitorEpoch: 0

    property Process inhibitor: Process {
        running: root.enabled && root.available && root._staleCleared
            && root._inhibitorEpoch >= 0
        command: ["systemd-inhibit", "--what=handle-lid-switch", "--mode=block",
                  "--why=Afloat: lid closes the screen instead of suspending",
                  "sleep", "infinity"]
        stderr: SplitParser {
            onRead: line => console.warn("LidService: lid inhibitor:", String(line).trim())
        }
        onExited: (exitCode) => {
            if (!root.enabled || !root.available || !root._staleCleared)
                return
            console.warn("LidService: lid inhibitor exited, exitCode =", exitCode,
                         "- restarting")
            root._inhibitorRestart.start()
        }
    }

    property Timer _inhibitorRestart: Timer {
        interval: 2000
        onTriggered: root._inhibitorEpoch++
    }

    // The reader gets the same treatment: its death is quieter (the screen
    // simply stays on), but just as permanent without a restart. A machine
    // with no lid reports NO_LID and exits on purpose, which must not loop.
    property bool _noLid: false
    property int _readerEpoch: 0

    property Timer _readerRestart: Timer {
        interval: 2000
        onTriggered: root._readerEpoch++
    }

    // One reader, one read per second. `read` and `printf` are shell builtins,
    // so the loop forks nothing while it polls.
    property Process lidReader: Process {
        running: !root._noLid && root._readerEpoch >= 0
        command: ["sh", "-c",
            "f=$(ls /proc/acpi/button/lid/*/state 2>/dev/null | head -n 1); "
            + "if [ -z \"$f\" ]; then printf 'NO_LID\\n'; exit 0; fi; "
            + "while :; do read -r _ state < \"$f\" || state=unknown; "
            + "printf '%s\\n' \"${state:-unknown}\"; sleep 1; done"]
        stdout: SplitParser {
            onRead: line => root._receiveLidState(line)
        }
        onExited: (exitCode) => {
            if (root._noLid)
                return
            console.warn("LidService: lid reader exited, exitCode =", exitCode,
                         "- restarting")
            root._readerRestart.start()
        }
    }

    property Process outputProbe: Process {
        command: ["niri", "msg", "-j", "outputs"]
        stdout: SplitParser {
            onRead: line => root._receiveOutputs(line)
        }
    }

    property Process powerOff: Process {
        command: ["niri", "msg", "action", "power-off-monitors"]
        onExited: (exitCode) => {
            if (exitCode === 0)
                return
            root._darkened = false
            console.warn("LidService: power-off-monitors failed, exitCode =", exitCode)
        }
    }

    property Process powerOn: Process {
        command: ["niri", "msg", "action", "power-on-monitors"]
        onExited: (exitCode) => {
            if (exitCode !== 0)
                console.warn("LidService: power-on-monitors failed, exitCode =", exitCode)
        }
    }
}
