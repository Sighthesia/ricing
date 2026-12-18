pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Io
import "./" as Services
import "launcher"
import "launcher/LauncherAdapters.js" as LauncherAdapters
import "launcher/LauncherCategories.js" as LauncherCategories

// Standalone launcher entry point: owns the niri keybind IPC surface and
// re-exposes the LauncherSession state machine. Launcher visibility, query,
// mode, results, and execution outcomes live entirely in this service; no
// Island state is read or written.
Singleton {
    id: root

    readonly property bool _perfTraceEnabled: (Quickshell.env("AFLOAT_PERF_TRACE") || "").trim() === "1"

    function _perf(label, values) {
        if (!root._perfTraceEnabled)
            return
        var suffix = ""
        var fields = values || ({})
        for (var key in fields)
            suffix += " " + key + "=" + String(fields[key])
        console.log("[afloat:perf] " + label + " t=" + Date.now() + suffix)
    }

    // Gap between result batches. Batches no longer paint as they arrive
    // (refreshes collect until complete), so this now only paces mapping
    // turns against the loading ring's frames: short enough that a ring
    // quarter-turn never waits long between steps, long enough that a
    // step's mapping does not saturate the loop back to back. Not a
    // motion token: this paces a data pipeline, not an animation.
    readonly property int batchInterval: 4
    // One step per tick, queued rather than replaced: a visible list and a
    // background read (the clipboard metadata merge) can stream at the same
    // time, and a shared slot would starve whichever arrived second.
    property var _batchQueue: []
    Timer {
        id: batchTimer
        interval: root.batchInterval
        repeat: false
        onTriggered: {
            var step = root._batchQueue.shift()
            if (typeof step === "function")
                step()
            if (root._batchQueue.length > 0)
                batchTimer.restart()
        }
    }

    // Batch scheduler handed to the adapters: they call done() with the first
    // slice synchronously and hand the rest here, so one mapping batch per
    // frame and no frame is ever blown by the whole set at once.
    function _scheduleBatch(step) {
        _batchQueue.push(step)
        batchTimer.restart()
    }

    // Foreground priority for the clipboard's background work (metadata counts,
    // content signatures). Those queues exist to enrich a history that is
    // already on screen, so an open session holds them off rather than letting
    // them compete with the frame the user is waiting on.
    Timer {
        id: foregroundHoldTimer
        interval: 400
        repeat: false
        onTriggered: session.setForegroundBusy(false)
    }
    Connections {
        target: session
        function onVisibleChanged() { root._syncForegroundGate() }
        function onModeChanged() { root._syncForegroundGate() }
        function onLoadingMoreChanged() { root._syncForegroundGate() }
    }

    function _syncForegroundGate() {
        var busy = session.visible
                && session.mode === "clipboard"
                && (session.loading || session.loadingMore)
        root._holdForeground(busy)
    }

    function _holdForeground(busy) {
        var backend = Services.ClipboardService
        if (!backend || typeof backend.setForegroundBusy !== "function")
            return
        backend.setForegroundBusy(busy)
        if (busy)
            foregroundHoldTimer.restart()
        else
            foregroundHoldTimer.stop()
    }

    // Production data-source adapters installed on the session seam: real
    // desktop-entry applications, cliphist clipboard history, and niri
    // shortcut binds. Unavailable sources resolve to explicit errors.
    // Category classifiers travel with the adapters so every pooled item
    // carries the id the chip bar filters on: desktop Categories for apps,
    // content heuristics for clipboard, and the parser's own bind category
    // for shortcuts (which needs no resolver).
    readonly property var _adapters: LauncherAdapters.createAdapters({
        appsSource: DesktopEntries.applications,
        launchCounts: Services.LaunchCountService,
        clipboardBackend: Services.ClipboardService,
        shortcutsBackend: Services.NiriShortcutService,
        iconResolver: function(name) {
            var iconName = String(name || "")
            if (!iconName)
                return ""
            // "afloat:<glyph>" names one of the shell's own SVGs, so the
            // builtin command rows do not depend on the user's icon theme
            // carrying a power/suspend glyph at all.
            if (iconName.indexOf("afloat:") === 0)
                return Qt.resolvedUrl("../modules/lazerbar/icons/" + iconName.slice(7) + ".svg")
            // Return an unchecked `image://icon/...` URL (not the checked
            // iconPath form, which can miss user themes like Papirus) and add
            // an explicit provider fallback so missing icons render the theme's
            // default executable icon instead of a broken/black block.
            return "image://icon/" + iconName + "?fallback=application-x-executable"
        },
        appCategoryResolver: LauncherCategories.appCategoryOf,
        clipCategoryResolver: LauncherCategories.clipCategoryOf,
        commands: LauncherAdapters.builtinCommands(),
        schedule: function(step) { root._scheduleBatch(step) },
        ipcHelperPath: Quickshell.shellDir + "/scripts/afloat-ipc",
        actionRunner: root._runShortcutAction
    })

    // Quickshell populates the desktop-entry model lazily; holding a live
    // binding keeps the scan materialized so launcher queries see entries.
    readonly property int _desktopEntryCount: DesktopEntries.applications.values.length

    // Each pull sees both the current desktop entries and the launch counts.
    // Consume all outstanding notifications before the pull. Later changes
    // rearm the timers, including changes that arrive during mapping.
    function _refreshAppsSnapshot() {
        entryScanLeadingTimer.stop()
        entryScanRefreshTimer.stop()
        rankingRevalidateTimer.stop()
        session.revalidatePool()
    }

    // A burst gets one leading pull. Keep a trailing pass for changes that
    // arrive after that pull, without repeating it for an unchanged snapshot.
    Timer {
        id: entryScanLeadingTimer
        interval: 120
        repeat: false
        onTriggered: root._refreshAppsSnapshot()
    }
    Timer {
        id: entryScanRefreshTimer
        interval: 400
        repeat: false
        onTriggered: root._refreshAppsSnapshot()
    }
    on_DesktopEntryCountChanged: {
        if (!entryScanLeadingTimer.running)
            entryScanLeadingTimer.restart()
        entryScanRefreshTimer.restart()
        if (!session.visible && session.displayPool.length === 0)
            // DesktopEntries emits once per entry. Prime after the burst,
            // not from a snapshot containing only the first application.
            Qt.callLater(session.primeApps)
    }

    // Launch-count changes - a just-recorded launch or the persisted maps
    // landing - must re-rank the pooled apps list. recordLaunch runs before
    // the post-launch close, so refreshing directly on the signal would
    // supersede the close completion and strand the surface open; a short
    // coalescing timer fires strictly after that synchronous settle.
    Timer {
        id: rankingRevalidateTimer
        interval: 300
        repeat: false
        onTriggered: root._refreshAppsSnapshot()
    }
    Connections {
        target: Services.LaunchCountService
        function onCountsChanged() { rankingRevalidateTimer.restart() }
        function onLastAtChanged() { rankingRevalidateTimer.restart() }
        function onPersistenceReady() { rankingRevalidateTimer.restart() }
    }

    // Quickshell-free session core (kept separate so it loads standalone).
    LauncherSession {
        id: session
        _adapters: root._adapters
        clipboardService: Services.ClipboardService
        perfTrace: function(label, values) { root._perf("launcher." + label, values) }
    }

    // Observable session state.
    readonly property alias visible: session.visible
    // Clipboard thumbnail decoding passthrough for result rows.
    function decodeThumbnail(id, mime, callback) { return session.decodeThumbnail(id, mime, callback) }
    // Tiered decode for the preview pane ("pane") versus a result row ("row").
    function decodeThumbnailTier(id, mime, tier, callback) {
        return session.decodeThumbnailTier(id, mime, tier, callback)
    }
    // Cached path for a tier, without asking for a decode.
    function thumbnailPath(id, tier) { return session.thumbnailPath(id, tier) }
    // Full-content clipboard preview decode passthrough for the preview pane.
    signal textPreviewDecoded(string id, string content)
    function requestTextPreview(id) { return session.requestTextPreview(id) }
    // Clipboard metadata-merge relay: surfaces bind this signal name on the
    // service object, so it must be re-emitted here like the preview relay.
    signal clipboardMetadataMerged()
    Connections {
        target: session
        function onTextPreviewDecoded(id, content) { root.textPreviewDecoded(id, content) }
        function onClipboardMetadataMerged() { root.clipboardMetadataMerged() }
    }
    property alias query: session.query
    readonly property alias mode: session.mode
    // Active category chip; "" is the unfiltered "All" chip.
    property alias category: session.category
    // Published chip counts for the current pool and query; the page builds
    // its chip bar from this, so it must be re-exposed like category itself.
    readonly property alias categorySummary: session.categorySummary
    // Mode the current summary was published for; the page keys its
    // shortcuts freeze on this, so it must be re-exposed like the summary.
    readonly property alias summaryMode: session.summaryMode
    // Mode the pooled rows belong to; the page gates list paint on it so a
    // retained previous-mode pool never flashes under a new mode.
    readonly property alias poolMode: session.poolMode
    property alias results: session.results
    // Stable per-mode pool the surface renders; text filtering is local.
    property alias displayPool: session.displayPool
    readonly property alias loading: session.loading
    // True while result batches are still streaming in behind the footer
    // spinner; the first batch has already cleared `loading`.
    readonly property alias loadingMore: session.loadingMore
    readonly property alias error: session.error
    readonly property alias selectedIndex: session.selectedIndex

    // Completion callback of the most recently started shortcut action.
    property var _shortcutDone: null

    // Pass display data only. The child returns a row id, never an argv or
    // a confirmation policy. Resolve it again against this host's catalog.
    function nativeCommandCatalog() {
        return JSON.stringify(LauncherAdapters.builtinCommands().map((raw, i) => {
            const item = LauncherAdapters.commandItem(raw, i, null)
            return [item.id, raw.icon.slice(7), item.displayName, item.category,
                    Services.Tr.q(item.displayName), Services.Tr.q(item.description), item.searchText]
        }))
    }
    function nativeConfirmationAction(id) {
        const raw = LauncherAdapters.builtinCommands().find(entry => entry.id === id)
        return raw && raw.requiresConfirmation === true
            && ["logout", "reboot", "shutdown"].includes(raw.sessionAction)
            ? raw.sessionAction : ""
    }
    signal nativeSessionAction(string actionId, bool requiresConfirmation)
    function activateNativeCommand(id) {
        const raw = LauncherAdapters.builtinCommands().find(entry => entry.id === id)
        if (!raw || !Services.NativeBridge.active)
            return
        const item = LauncherAdapters.commandItem(raw, 0, null)
        if (item.sessionAction) {
            nativeSessionAction(item.sessionAction, item.requiresConfirmation)
        } else {
            root._adapters.apps.execute(item, result => {
                if (!result.ok)
                    console.warn("[launcher] command failed", id, result.error)
            })
        }
    }

    function classic() {
        Services.NativeBridge.send("hide")
        session.open()
    }
    function open() {
        if (!session.visible && Services.NativeBridge.send("open"))
            return true
        root._perf("launcher.open.request", { visible: session.visible })
        return session.open()
    }
    function close() {
        if (!session.visible && Services.NativeBridge.send("close"))
            return true
        return session.close()
    }
    function toggle() {
        if (!session.visible && Services.NativeBridge.send("toggle"))
            return true
        root._perf("launcher.toggle.request", { visible: session.visible })
        return session.toggle()
    }
    function refresh() { return session.refresh() }
    function selectNext() { return session.selectNext() }
    function selectPrevious() { return session.selectPrevious() }
    function executeSelected() { return session.executeSelected() }
    function execute(item) { return session.execute(item) }
    function openClipboard() {
        if (!session.visible && Services.NativeBridge.send("openClipboard"))
            return true
        root._perf("launcher.openClipboard.request", { visible: session.visible })
        return session.openClipboard()
    }
    function openShortcuts() {
        if (!session.visible && Services.NativeBridge.send("openShortcuts"))
            return true
        return session.openShortcuts()
    }
    function primeApps() { return session.primeApps() }
    function perfTrace(label, values) {
        root._perf("launcher." + label, values)
    }

    // Runs one shortcut-action command at a time through a dedicated process
    // and reports its exit outcome; overlapping runs are rejected so outcomes
    // stay paired with their requests.
    function _runShortcutAction(argv, done) {
        if (typeof done !== "function")
            return
        if (!argv || !argv.length) {
            done({ ok: false, error: "no command given" })
            return
        }
        if (_shortcutProc.running || _shortcutDone) {
            done({ ok: false, error: "another action is still running" })
            return
        }
        _shortcutDone = done
        var command = []
        for (var index = 0; index < argv.length; index++)
            command.push(String(argv[index]))
        _shortcutProc.command = command
        _shortcutProc.running = true
    }

    // Which chrome the wave overlay wears: "blocks" (the osu wiki three-band
    // stack — masthead, page bar, content) or "rail" (masthead, collapsible
    // vertical navigation, content).
    //
    // Both are kept as first-class code paths because the choice is a judgement
    // call the source cannot settle: the rail spends width on navigation and
    // gives the height back, the page bar does the opposite, and which reads
    // better depends on the display and on habit.
    //
    // "rail" is the default because on this desktop it reads better: the
    // launcher is the one surface where the eye is already scanning a vertical
    // list, and there a mode switch costing 44px of height costs more than the
    // 170px of width the rail takes — with the collapsed rail costing less
    // still. AFLOAT_LAUNCHER_CHROME=blocks names the other one, and `chrome()`
    // flips it live, so both can be compared against the same open session
    // without restarting the shell.
    property string chromeLayout: (Quickshell.env("AFLOAT_LAUNCHER_CHROME") || "rail").trim() === "blocks"
            ? "blocks" : "rail"

    function toggleChrome() {
        root.chromeLayout = root.chromeLayout === "rail" ? "blocks" : "rail"
        // Printed rather than returned: Quickshell rejects a non-void IPC
        // handler and calls it with no receiver, so a returning `chrome()`
        // would look like a silent no-op.
        console.log("[launcher] chrome layout ->", root.chromeLayout)
    }

    // Sidebar rail collapse state, persisted across restarts. Toggles are
    // human-scale rare, so it persists immediately like launch counts
    // rather than through a debounced queue.
    property bool railExpanded: true
    property bool _railAdopted: false
    // While a managed native panel holds the launcher.json write lease it
    // merges railExpanded itself (preserving unknown keys); Quick keeps the
    // live property in sync from rail:0/1 but does not overwrite the file.
    property bool railExternalWriter: false

    function _adoptRailState(text) {
        if (root._railAdopted)
            return
        var expanded = true
        try {
            if (text) {
                var parsed = JSON.parse(String(text))
                if (parsed && typeof parsed.railExpanded === "boolean")
                    expanded = parsed.railExpanded
            }
        } catch (err) {
            console.warn("LauncherService: unreadable launcher.json:", err)
            return
        }
        root._railAdopted = true
        root.railExpanded = expanded
    }

    onRailExpandedChanged: {
        if (root._railAdopted && !root.railExternalWriter)
            railStateFile.setText(JSON.stringify({ railExpanded: root.railExpanded }))
    }

    FileView {
        id: railStateFile
        path: Quickshell.statePath("launcher.json")
        blockLoading: true
        watchChanges: false
        onLoaded: root._adoptRailState(railStateFile.text())
        onLoadFailed: error => {
            if (error !== FileViewError.FileNotFound) {
                console.warn("LauncherService: failed to load launcher.json:", error)
                return
            }
            // Materialize defaults so only the very first boot logs the
            // missing file; later restarts read it back cleanly.
            railStateFile.setText(JSON.stringify({ railExpanded: root.railExpanded }))
            root._adoptRailState("")
        }
    }

    // IPC surface for the launcher entry and niri keybind integration.
    IpcHandler {
        target: "launcher"
        function classic() { root.classic() }
        function toggle() {
            root._perf("launcher.ipc.toggle", {})
            root.toggle()
        }
        function openClipboard() {
            root._perf("launcher.ipc.openClipboard", {})
            root.openClipboard()
        }
        function openShortcuts() { root.openShortcuts() }
        function chrome() { root.toggleChrome() }
        // On-demand pool health probe for the disappearing-icons class:
        // `scripts/afloat-ipc launcher iconStats` prints the pooled mode,
        // pool size and empty-icon count, which tells a poisoned pool apart
        // from a wedged image pipeline (healthy pool, blank rows).
        function iconStats() {
            var pool = session.displayPool || []
            var emptyTotal = 0
            var sample = []
            for (var i = 0; i < pool.length; i++) {
                var item = pool[i]
                var icon = item && item.icon != null ? String(item.icon) : ""
                if (!icon.length) {
                    emptyTotal++
                    if (sample.length < 10)
                        sample.push(item && item.id != null ? String(item.id) : "?")
                }
            }
            console.log("[launcher][iconstats] mode=" + session.mode
                        + " pooledMode=" + session._pooledMode
                        + " pool=" + pool.length
                        + " emptyIcon=" + emptyTotal
                        + " sample=" + JSON.stringify(sample))
        }
    }

    Process {
        id: _shortcutProc
        command: []
        running: false
        stdout: StdioCollector {}
        stderr: StdioCollector {}
        onExited: exitCode => {
            var done = root._shortcutDone
            root._shortcutDone = null
            if (typeof done !== "function")
                return
            if (exitCode === 0)
                done({ ok: true })
            else
                done({ ok: false, error: "action exited with code " + exitCode })
        }
    }
}
