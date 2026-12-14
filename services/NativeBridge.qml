pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Io
import "./" as Services

// The existing shell owns the session. The optional child owns at most one
// display and cannot acquire the notification name or the session lock.
Singleton {
    id: root

    // A checkout-local install can opt in without changing the compositor's
    // qs -c afloat entry. The selector is data, never a command or a path.
    property FileView localMode: FileView {
        path: Quickshell.shellDir + "/Afloat/Native/mode"
        blockLoading: true
        printErrors: false
        watchChanges: true
        onFileChanged: reload()
    }
    readonly property bool installed: !Quickshell.env("AFLOAT_NATIVE_MODE")
        && localMode.loaded && localMode.text().trim() === "launcher"
    readonly property string executable: installed
        ? Quickshell.shellDir + "/Afloat/Native/afloat-native"
        : Quickshell.env("AFLOAT_NATIVE_EXECUTABLE") || ""
    readonly property bool desktop: Quickshell.env("AFLOAT_NATIVE_MODE") === "desktop"
    readonly property bool configured: executable.startsWith("/")
        && (installed || desktop || Quickshell.env("AFLOAT_NATIVE_MODE") === "launcher")
    property bool enabled: configured
    property bool allowed: false
    property bool yielded: false
    property bool mounted: false
    property bool stopping: false
    property int missed: 0
    property string bell: ""
    readonly property bool preferred: enabled && configured && Quickshell.screens.length === 1
    readonly property bool wanted: preferred && allowed
    readonly property bool barActive: desktop && yielded && child.running
    readonly property bool active: wanted && mounted && child.running && !stopping
    signal hostRequest(string action)

    function send(command) {
        if (!active)
            return false
        child.write(command + "\n")
        return true
    }
    function syncBell() {
        if (barActive && bell)
            send("bell:" + bell)
    }
    function reconcile() {
        if (!wanted) {
            if (child.running && !stopping) {
                stopping = true
                child.signal(15)
            }
            return
        }
        if (!child.running && !stopping) {
            missed = 0
            child.running = true
        }
    }
    onWantedChanged: Qt.callLater(root.reconcile)
    onBellChanged: syncBell()

    // Signed reservation mirrors TopBar's edge and floating margin. Snapshot
    // each opening, not every animation frame. Quick remains the state writer.
    readonly property int reservation: {
        if (!active || desktop)
            return 0
        const bar = Services.SettingsService.bar
        const height = Math.max(40, Math.min(64, Number(bar.height) || 48))
        const gap = bar.floating ? Math.max(0, Math.min(24, Number(bar.floatingMargin) || 0)) : 0
        return (bar.position === "bottom" ? -1 : 1) * (height + gap)
    }
    onReservationChanged: {
        if (reservation)
            send("inset:" + reservation)
    }
    readonly property string rail: active ? (Services.LauncherService.railExpanded ? "1" : "0") : ""
    onRailChanged: {
        if (rail)
            send("rail:" + rail)
    }

    // Match the existing launcher without introducing a second cache writer.
    // Reading the maps only while active keeps the stock path lazy.
    readonly property string ranks: {
        if (!active)
            return ""
        const counts = Services.LaunchCountService.counts
        const dates = Services.LaunchCountService.lastAt
        const result = Object.create(null)
        for (const key of Object.keys(counts))
            result[key] = [counts[key], dates[key] || 0]
        return JSON.stringify(result)
    }
    onRanksChanged: {
        if (ranks)
            send("ranks:" + ranks)
    }

    // A complete line is a lifecycle event or a named host action, never
    // user text. The child waits for our acknowledgement before mapping.
    property Process child: Process {
        id: child
        command: [root.executable, root.desktop ? "--managed-shell" : "--managed-launcher"]
        environment: root.installed ? ({ AFLOAT_LAB_ICONS: Quickshell.shellDir + "/modules/lazerbar/icons" }) : ({})
        stdinEnabled: true
        stdout: SplitParser {
            onRead: line => {
                if (!root.wanted || root.stopping)
                    return
                if (line === "ready") {
                    root.yielded = true
                    Qt.callLater(() => {
                        if (root.wanted && child.running && root.yielded && !root.stopping)
                            child.write("+")
                    })
                } else if (line === "mounted") {
                    root.mounted = true
                    root.syncBell()
                    console.info("[native] mounted", root.desktop ? "desktop" : "launcher")
                } else if (line === "pong") {
                    root.missed = 0
                } else if (root.active && (line === "rail:0" || line === "rail:1")) {
                    Services.LauncherService.railExpanded = line === "rail:1"
                } else if (root.active && line.startsWith("launched:")) {
                    Services.LaunchCountService.recordLaunch(decodeURIComponent(line.slice(9)))
                } else if (root.active && ["settings", "notifications", "dnd", "opening", "classic"].indexOf(line) >= 0) {
                    root.hostRequest(line)
                }
            }
        }
        onExited: (code, status) => {
            const unexpected = !root.stopping
            root.yielded = false
            root.mounted = false
            root.stopping = false
            if (unexpected)
                root.enabled = false
            console.info("[native] Quick restored", code, status)
            Qt.callLater(root.reconcile)
        }
    }

    // Bound recovery from a hung renderer. A failed child stays off until
    // explicitly retried instead of oscillating between two bars.
    property Timer watchdog: Timer {
        running: child.running
        interval: 2500
        repeat: true
        onTriggered: {
            if (++root.missed > 3) {
                root.enabled = false
                child.signal(9)
            } else if (root.mounted) {
                root.send("ping")
            }
        }
    }

    // Session-local rollback. Nothing here writes settings or login files.
    property IpcHandler ipc: IpcHandler {
        target: "native"
        function stop() { root.enabled = false }
        function start() { root.enabled = root.configured; Qt.callLater(root.reconcile) }
        function status(): string {
            return !root.active ? "quick" : root.desktop ? "desktop" : "launcher"
        }
    }
}
