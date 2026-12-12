pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Services.Pipewire
import "volume/VolumeLogic.js" as VolumeLogic
import "." as Services

// Pipewire audio state: device lists (output + input), the default
// sink/source volume and mute control, playback & capture mixers,
// hardware ports, and sound card profiles.
Singleton {
    id: root

    readonly property real maxBoostVolume: 1.5

    property PwObjectTracker _tracker: PwObjectTracker {
        objects: [Pipewire.defaultAudioSink, Pipewire.defaultAudioSource]
    }

    // --- Sink (speaker) ---
    readonly property bool sinkMuted: Pipewire.defaultAudioSink ? Pipewire.defaultAudioSink.audio.muted : false
    readonly property real sinkVolume: Pipewire.defaultAudioSink ? Pipewire.defaultAudioSink.audio.volume : 0
    readonly property var defaultSinkNode: Pipewire.defaultAudioSink
    readonly property var defaultSourceNode: Pipewire.defaultAudioSource

    readonly property string sinkLabel: {
        const node = Pipewire.defaultAudioSink
        if (!node)
            return ""
        const description = node.description == null ? "" : String(node.description).trim()
        if (description !== "")
            return description
        const nickname = node.nickname == null ? "" : String(node.nickname).trim()
        return nickname !== "" ? nickname : String(node.name || "")
    }

    function setSinkVolume(volume: real) {
        if (!Pipewire.defaultAudioSink) return
        Pipewire.defaultAudioSink.audio.volume = Math.max(0.0, Math.min(root.maxBoostVolume, volume))
        if (Pipewire.defaultAudioSink.audio.muted)
            Pipewire.defaultAudioSink.audio.muted = false
    }

    function toggleSinkMute() {
        if (Pipewire.defaultAudioSink)
            Pipewire.defaultAudioSink.audio.muted = !Pipewire.defaultAudioSink.audio.muted
    }

    // --- Source (mic) ---
    readonly property bool sourceMuted: Pipewire.defaultAudioSource ? Pipewire.defaultAudioSource.audio.muted : false
    readonly property real sourceVolume: Pipewire.defaultAudioSource ? Pipewire.defaultAudioSource.audio.volume : 0

    function setSourceVolume(volume: real) {
        if (!Pipewire.defaultAudioSource) return
        Pipewire.defaultAudioSource.audio.volume = Math.max(0.0, Math.min(root.maxBoostVolume, volume))
        if (Pipewire.defaultAudioSource.audio.muted)
            Pipewire.defaultAudioSource.audio.muted = false
    }

    function toggleSourceMute() {
        if (Pipewire.defaultAudioSource)
            Pipewire.defaultAudioSource.audio.muted = !Pipewire.defaultAudioSource.audio.muted
    }

    // --- Device enumeration (hardware sinks/sources, excluding streams) ---
    readonly property var sinks: Pipewire.ready ? _filterDevices(true) : []
    readonly property var sources: Pipewire.ready ? _filterDevices(false) : []

    function _filterDevices(wantSinks) {
        if (!Pipewire.nodes || !Pipewire.nodes.values) return []
        return Pipewire.nodes.values.filter(function (node) {
            if (!node || node.isStream) return false
            var name = node.name || ""
            var mediaName = (node.properties && node.properties["media.name"]) || ""
            if (name === "quickshell" || mediaName === "quickshell") return false
            if (wantSinks) return node.isSink === true
            return node.audio != null && !node.isSink
        })
    }

    // A removed PipeWire node can disappear before both list bindings settle.
    // Keep live nodes tracked even when a sibling list still has a stale entry.
    function _trackedNodes(first, second) {
        return (first || []).concat(second || []).filter(node => Qt.isQtObject(node))
    }

    property PwObjectTracker _deviceTracker: PwObjectTracker {
        objects: root._trackedNodes(root.sinks, root.sources)
    }

    // --- Application mixers (playback sink-inputs & capture source-outputs) ---
    readonly property var streams: Pipewire.ready ? _filterStreams(true) : []
    readonly property var captureStreams: Pipewire.ready ? _filterStreams(false) : []

    function _filterStreams(playback) {
        if (!Pipewire.nodes || !Pipewire.nodes.values) return []
        var filtered = []
        for (var index = 0; index < Pipewire.nodes.values.length; index += 1) {
            var node = Pipewire.nodes.values[index]
            var match = playback ? VolumeLogic.isPlaybackStream(node) : VolumeLogic.isCaptureStream(node)
            if (!match) continue
            if (VolumeLogic.isShellStream(node)) continue
            filtered.push(node)
        }
        return filtered
    }

    property PwObjectTracker _streamTracker: PwObjectTracker {
        objects: root._trackedNodes(root.streams, root.captureStreams)
    }

    function streamAppName(stream) { return VolumeLogic.streamAppName(stream) }
    function streamMediaName(stream) { return VolumeLogic.streamMediaName(stream) }
    function streamIconName(stream) { return VolumeLogic.streamIconName(stream) }
    function streamLevel(stream, maxLevel) { return VolumeLogic.streamLevel(stream, maxLevel) }
    function streamMuted(stream) { return VolumeLogic.streamMuted(stream) }

    function setStreamVolume(stream, volume) {
        if (!stream || !stream.audio) return
        var next = Math.max(0, Math.min(root.maxBoostVolume, Number(volume)))
        if (!isFinite(next)) return
        stream.audio.volume = next
        if (stream.audio.muted)
            stream.audio.muted = false
    }

    function toggleStreamMute(stream) {
        if (!stream || !stream.audio) return
        stream.audio.muted = !stream.audio.muted
    }

    // --- Stream routing, device ports & sound card profiles (atomic pactl snapshot) ---
    readonly property var streamRoutes: _streamRoutes
    property var _streamRoutes: null
    readonly property bool streamRoutesReady: _streamRoutes !== null

    readonly property var captureRoutes: _captureRoutes
    property var _captureRoutes: null

    readonly property var sinkPorts: _sinkPorts
    property var _sinkPorts: ({})

    readonly property var sourcePorts: _sourcePorts
    property var _sourcePorts: ({})

    readonly property var cards: _cards
    property var _cards: []

    readonly property var cEnvironment: ({ "LC_ALL": "C", "LANG": "C" })

    // Read all 5 JSON documents in one invocation so index joins stay atomic.
    Process {
        id: routeScanProcess
        running: false
        environment: root.cEnvironment
        command: ["sh", "-c",
            "pactl -f json list sink-inputs 2>/dev/null; "
            + "printf '\\n" + VolumeLogic.ROUTE_SECTION_MARKER + "\\n'; "
            + "pactl -f json list sinks 2>/dev/null; "
            + "printf '\\n" + VolumeLogic.ROUTE_SECTION_MARKER + "\\n'; "
            + "pactl -f json list source-outputs 2>/dev/null; "
            + "printf '\\n" + VolumeLogic.ROUTE_SECTION_MARKER + "\\n'; "
            + "pactl -f json list sources 2>/dev/null; "
            + "printf '\\n" + VolumeLogic.ROUTE_SECTION_MARKER + "\\n'; "
            + "pactl -f json list cards 2>/dev/null"]
        stdout: StdioCollector {
            onStreamFinished: root._applyRouteScan(text)
        }
        stderr: StdioCollector {
            onStreamFinished: {
                if (!text.trim())
                    return
                console.warn("[Volume] route scan stderr:", text.trim().slice(0, 200))
            }
        }
    }

    function _applyRouteScan(stdout) {
        var sections = VolumeLogic.splitSections(stdout)
        if (!sections) {
            console.warn("[Volume] route scan unparsable, keeping previous table")
            return
        }
        var routes = VolumeLogic.parseStreamRoutes(sections.sinkInputs, sections.sinks)
        if (routes)
            root._streamRoutes = routes
        var capRoutes = VolumeLogic.parseCaptureRoutes(sections.sourceOutputs, sections.sources)
        if (capRoutes)
            root._captureRoutes = capRoutes
        var sPorts = VolumeLogic.parseDevicePorts(sections.sinks)
        if (sPorts)
            root._sinkPorts = sPorts
        var srcPorts = VolumeLogic.parseDevicePorts(sections.sources)
        if (srcPorts)
            root._sourcePorts = srcPorts
        var parsedCards = VolumeLogic.parseCards(sections.cards)
        if (parsedCards)
            root._cards = parsedCards
    }

    function refreshStreamRoutes() {
        if (!Pipewire.ready) return
        if (routeScanProcess.running) return
        routeScanProcess.running = true
    }

    // Serialized pactl mutation queue (move stream, switch card profile, switch port).
    property var _actionQueue: []
    property var _activeActionArgs: []

    function _enqueuePactlAction(args) {
        if (!args || args.length === 0 || !Pipewire.ready) return
        var nextQueue = root._actionQueue.slice(0)
        nextQueue.push(args)
        root._actionQueue = nextQueue
        Qt.callLater(root._drainActionQueue)
    }

    function _drainActionQueue() {
        if (pactlActionProcess.running || root._actionQueue.length === 0) return
        var nextQueue = root._actionQueue.slice(0)
        var job = nextQueue.shift()
        root._actionQueue = nextQueue
        root._activeActionArgs = job
        pactlActionProcess.command = job
        Qt.callLater(function () {
            if (!pactlActionProcess.running)
                pactlActionProcess.running = true
        })
    }

    Process {
        id: pactlActionProcess
        running: false
        environment: root.cEnvironment
        command: ["pactl", "info"]
        onExited: function (code) {
            if (code !== 0)
                console.warn("[Volume] pactl action failed", code, JSON.stringify(root._activeActionArgs))
            Qt.callLater(root.refreshStreamRoutes)
            Qt.callLater(root._drainActionQueue)
        }
    }

    function moveStreamToSink(stream, sinkNode) {
        if (!stream || !sinkNode || !Pipewire.ready) return
        var entry = VolumeLogic.routeFor(root._streamRoutes, stream.id)
        if (!entry) return
        var sinkName = sinkNode.name == null ? "" : String(sinkNode.name)
        if (sinkName === "" || sinkName === entry.sinkName) return
        root._enqueuePactlAction(["pactl", "move-sink-input", String(entry.pulseIndex), sinkName])
    }

    function moveCaptureStreamToSource(stream, sourceNode) {
        if (!stream || !sourceNode || !Pipewire.ready) return
        var entry = VolumeLogic.routeFor(root._captureRoutes, stream.id)
        if (!entry) return
        var sourceName = sourceNode.name == null ? "" : String(sourceNode.name)
        if (sourceName === "" || sourceName === entry.sourceName) return
        root._enqueuePactlAction(["pactl", "move-source-output", String(entry.pulseIndex), sourceName])
    }

    function setCardProfile(cardName, profileName) {
        var card = VolumeLogic.text(cardName)
        var profile = VolumeLogic.text(profileName)
        if (card === "" || profile === "") return
        root._enqueuePactlAction(["pactl", "set-card-profile", card, profile])
    }

    function setSinkPort(sinkName, portName) {
        var sink = VolumeLogic.text(sinkName)
        var port = VolumeLogic.text(portName)
        if (sink === "" || port === "") return
        root._enqueuePactlAction(["pactl", "set-sink-port", sink, port])
    }

    function setSourcePort(sourceName, portName) {
        var source = VolumeLogic.text(sourceName)
        var port = VolumeLogic.text(portName)
        if (source === "" || port === "") return
        root._enqueuePactlAction(["pactl", "set-source-port", source, port])
    }

    property Timer routePollTimer: Timer {
        interval: 1500
        repeat: true
        running: false
        onTriggered: root.refreshStreamRoutes()
    }

    function setRoutePolling(enabled) {
        if (enabled) {
            root.refreshStreamRoutes()
            if (!routePollTimer.running)
                routePollTimer.restart()
            return
        }
        if (routePollTimer.running)
            routePollTimer.stop()
    }

    function streamRouteLabel(stream) {
        var entry = VolumeLogic.routeFor(root._streamRoutes, stream ? stream.id : null)
        if (!entry) return ""
        return VolumeLogic.sinkLabel(entry.sinkName, root.sinks)
    }

    function captureRouteLabel(stream) {
        var entry = VolumeLogic.routeFor(root._captureRoutes, stream ? stream.id : null)
        if (!entry) return ""
        return VolumeLogic.sinkLabel(entry.sourceName, root.sources)
    }

    function portsForSink(sinkNode) {
        if (!sinkNode || !sinkNode.name) return null
        return root._sinkPorts[String(sinkNode.name)] || null
    }

    function portsForSource(sourceNode) {
        if (!sourceNode || !sourceNode.name) return null
        return root._sourcePorts[String(sourceNode.name)] || null
    }

    function isDefaultSink(node) {
        return !!node && !!Pipewire.defaultAudioSink && node.id === Pipewire.defaultAudioSink.id
    }

    function isDefaultSource(node) {
        return !!node && !!Pipewire.defaultAudioSource && node.id === Pipewire.defaultAudioSource.id
    }

    function setAudioSink(node) {
        if (!Pipewire.ready || !node) return
        Pipewire.preferredDefaultAudioSink = node
        console.info("[Volume] setAudioSink", node.name || node.description)
    }

    function setAudioSource(node) {
        if (!Pipewire.ready || !node) return
        Pipewire.preferredDefaultAudioSource = node
        console.info("[Volume] setAudioSource", node.name || node.description)
    }

    function deviceLabel(node) {
        if (!node) return ""
        var desc = node.description
        if (desc && String(desc).trim() !== "") return desc
        return node.name || "Device"
    }

    // IPC surface for niri keybind integration (keyboard step caps at 100%).
    property IpcHandler ipc: IpcHandler {
        target: "VolumeService"
        function setSinkVolume(volume: real) {
            root.setSinkVolume(Math.min(1.0, root.sinkVolume + volume))
        }
        function stepVolumeUp() {
            root.setSinkVolume(Math.min(1.0, root.sinkVolume + Services.SettingsService.controls.volumeStep))
        }
        function stepVolumeDown() {
            root.setSinkVolume(root.sinkVolume - Services.SettingsService.controls.volumeStep)
        }
        function toggleSinkMute() { root.toggleSinkMute() }
        function toggleSourceMute() { root.toggleSourceMute() }
    }
}
