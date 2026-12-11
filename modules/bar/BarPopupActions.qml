import QtQuick
import QtQuick.Effects
import Qt5Compat.GraphicalEffects
import "../lazerbar"
import "widgets" as ClockWidgets
import "widgets/BatteryMetrics.js" as BatteryMetrics
import "./BarTrayMenuLogic.js" as Logic
import "../lazerbar/NotificationCenterLogic.js" as SectionIcons
import "../../services" as Services

// Content body for volume, brightness, media, notifications, tray and clock.
// Bound via BarPopupHost contentData; intent actionKind/payload drive visible kind.
Item {
    id: root

    property string actionKind: ""
    property var payload: null
    signal dismissRequested()

    // Expanding the panel is the moment a stale list hurts most, so the
    // network body asks the service for a fresh read of the radio. The popup
    // is constructed already bound to its kind, which fires no change signal,
    // so the first read is requested from onCompleted too.
    //
    // The mixer is the only kind whose content depends on a process-backed
    // read, and that read is worthless the moment the panel closes, so opening
    // the kind starts one read plus a bounded poll and closing it stops both.
    // QML allows one handler per property, so both kinds share these.
    onActionKindChanged: {
        if (root.actionKind === "network")
            root.refreshWifi()
        root.syncRoutePolling()
    }
    onPayloadChanged: {
        root.rememberNetworkService()
        if (root.actionKind === "network")
            root.refreshWifi()
        root.syncRoutePolling()
    }
    onVisibleChanged: root.syncRoutePolling()
    Component.onCompleted: {
        root.rememberNetworkService()
        if (root.actionKind === "network")
            root.refreshWifi()
        root.syncRoutePolling()
    }

    // The service this body started polling on, kept so the stop always reaches
    // the same instance even if the payload is swapped mid-flight.
    property var lastPolledVolumeService: null

    function syncRoutePolling() {
        var shouldPoll = visible && root.actionKind === "volume" && !!root.volumeService
        if (shouldPoll) {
            root.stopRoutePolling()
            if (typeof root.volumeService.setRoutePolling === "function") {
                root.volumeService.setRoutePolling(true)
                root.lastPolledVolumeService = root.volumeService
            }
            return
        }
        root.stopRoutePolling()
    }

    // Public because a body cannot observe the host hiding the whole surface:
    // its own `visible` stays true while the popup closes, so a body-side
    // visibility handler alone would leave pactl polling for the life of the
    // shell. The host calls this on close.
    function stopRoutePolling() {
        if (root.lastPolledVolumeService
                && typeof root.lastPolledVolumeService.setRoutePolling === "function")
            root.lastPolledVolumeService.setRoutePolling(false)
        root.lastPolledVolumeService = null
    }

    // The window hint's width is the body's own, because the body is what knows
    // how many columns there are: a workspace with no windows takes no slot, so
    // the panel is one, two or three columns wide. A number kept here as well
    // would be a second answer to the same question, and the two would disagree
    // the moment a neighbour workspace ran empty.
    //
    // The body's own inset has to be added back. It reports the width of its
    // columns, but it is laid out inside `contentColumn`, which insets each side
    // by `contentInset`. Measuring the body and handing that number to the host
    // as the surface width asks the panel to be 540 wide while only 524 of it
    // has room for content - so the right column is drawn past the edge of the
    // surface and clipped. The body must never be told to stretch to fill: it
    // sizes itself from its columns, and a stretched body would just move the
    // clipping to whichever column happened to be narrowest.
    // Volume is wider than the default card because an application mixer row has
    // to hold an app name, a media name, a slider, a percentage and a route chip
    // on one line each - at 260 the names elide to nothing.
    implicitWidth: root.actionKind === "media" ? 420
        : (root.actionKind === "volume" ? 360
            : (root.actionKind === "window-hint"
                ? (windowHintBody.implicitWidth > 0
                    ? windowHintBody.implicitWidth + root.contentInset * 2 : 260)
                : 260))
    implicitHeight: root.actionKind === "context" ? 0 : contentColumn.implicitHeight + 16
    width: implicitWidth
    height: implicitHeight
    visible: root.actionKind !== "context"
    clip: false

    // The horizontal inset the content column applies to itself, named because
    // the window hint's surface width has to account for it (see `implicitWidth`).
    // Declared here rather than in the column so the two cannot drift: a body
    // measured without this term is 16px narrower than the space it is given, and
    // the overflow is clipped rather than reported.
    readonly property int contentInset: 8

    // Live services win over the hover-intent snapshot so the open popup
    // keeps tracking volume and brightness without being rebuilt.
    readonly property var volumeService: payload && payload.volumeService ? payload.volumeService : null
    readonly property var brightnessService: payload && payload.brightnessService ? payload.brightnessService : null
    readonly property real volumeValue: {
        if (root.volumeService && root.volumeService.sinkVolume !== undefined)
            return Math.max(0, Math.min(1, Number(root.volumeService.sinkVolume)))
        if (payload && payload.volume !== undefined && payload.volume !== null)
            return Math.max(0, Math.min(1, Number(payload.volume)))
        return 0.5
    }
    readonly property bool volumeMuted: {
        if (root.volumeService && root.volumeService.sinkMuted !== undefined)
            return !!root.volumeService.sinkMuted
        if (payload && payload.muted !== undefined)
            return !!payload.muted
        return false
    }

    // Device lists and mixer state read live off the injected service, with no
    // snapshot fallback: an empty list means "none right now", and inventing one
    // from the payload would show a device that is not there. Fakes in the test
    // suite simply omit these and the sections render their empty states.
    readonly property var audioSinks: root.volumeService && root.volumeService.sinks !== undefined
        ? (root.volumeService.sinks || []) : []
    readonly property var audioSources: root.volumeService && root.volumeService.sources !== undefined
        ? (root.volumeService.sources || []) : []
    readonly property var audioStreams: root.volumeService && root.volumeService.streams !== undefined
        ? (root.volumeService.streams || []) : []
    readonly property var defaultAudioSinkNode: root.volumeService
        && root.volumeService.defaultSinkNode !== undefined ? root.volumeService.defaultSinkNode : null
    readonly property var defaultAudioSourceNode: root.volumeService
        && root.volumeService.defaultSourceNode !== undefined ? root.volumeService.defaultSourceNode : null

    // Published for the host and the harnesses, matching the `readonly property
    // Item` convention the settings rows use: an id is not reachable from
    // outside the component that declares it.
    readonly property Item volumeContentItem: volumeContent
    readonly property Item volumeScrollItem: volumeScroll
    readonly property Item volumeMasterCardItem: volumeSlider
    readonly property real volumeViewportCap: volumeContent.viewportCap

    // Thin pass-throughs so the mixer component stays free of service imports.
    function streamAppName(stream) {
        if (root.volumeService && typeof root.volumeService.streamAppName === "function")
            return root.volumeService.streamAppName(stream)
        return ""
    }
    function streamMediaName(stream) {
        if (root.volumeService && typeof root.volumeService.streamMediaName === "function")
            return root.volumeService.streamMediaName(stream)
        return ""
    }
    function streamLevel(stream) {
        if (root.volumeService && typeof root.volumeService.streamLevel === "function")
            return root.volumeService.streamLevel(stream)
        return 0
    }
    function streamMuted(stream) {
        if (root.volumeService && typeof root.volumeService.streamMuted === "function")
            return root.volumeService.streamMuted(stream)
        return true
    }
    function streamRouteLabel(stream) {
        if (root.volumeService && typeof root.volumeService.streamRouteLabel === "function")
            return root.volumeService.streamRouteLabel(stream)
        return ""
    }
    function setStreamVolume(stream, value) {
        if (payload && typeof payload.onStreamVolume === "function") {
            payload.onStreamVolume(stream, value)
            return
        }
        if (root.volumeService && typeof root.volumeService.setStreamVolume === "function")
            root.volumeService.setStreamVolume(stream, value)
    }
    function toggleStreamMute(stream) {
        if (payload && typeof payload.onStreamMute === "function") {
            payload.onStreamMute(stream)
            return
        }
        if (root.volumeService && typeof root.volumeService.toggleStreamMute === "function")
            root.volumeService.toggleStreamMute(stream)
    }
    function moveStreamToSink(stream, sink) {
        if (payload && typeof payload.onStreamRoute === "function") {
            payload.onStreamRoute(stream, sink)
            return
        }
        if (root.volumeService && typeof root.volumeService.moveStreamToSink === "function")
            root.volumeService.moveStreamToSink(stream, sink)
    }
    function handleAudioSink(device) {
        if (!device) return
        if (payload && typeof payload.onAudioSink === "function") {
            payload.onAudioSink(device)
            return
        }
        if (root.volumeService && typeof root.volumeService.setAudioSink === "function")
            root.volumeService.setAudioSink(device)
    }
    function handleAudioSource(device) {
        if (!device) return
        if (payload && typeof payload.onAudioSource === "function") {
            payload.onAudioSource(device)
            return
        }
        if (root.volumeService && typeof root.volumeService.setAudioSource === "function")
            root.volumeService.setAudioSource(device)
    }
    readonly property real brightnessValue: {
        if (root.brightnessService && root.brightnessService.brightness !== undefined)
            return Math.max(0, Math.min(1, Number(root.brightnessService.brightness)))
        if (payload && payload.brightness !== undefined && payload.brightness !== null)
            return Math.max(0, Math.min(1, Number(payload.brightness)))
        return 0.8
    }
    readonly property bool notificationDnd: {
        if (payload && payload.dndEnabled !== undefined)
            return !!payload.dndEnabled
        if (payload && payload.notificationService && payload.notificationService.dndEnabled !== undefined)
            return !!payload.notificationService.dndEnabled
        return false
    }
    // Battery keeps tracking the live service so the open popup follows
    // charge changes without being rebuilt; snapshots cover test fakes.
    readonly property var batteryService: payload && payload.batteryService ? payload.batteryService : null
    readonly property bool batteryReady: {
        if (root.batteryService && root.batteryService.ready !== undefined)
            return !!root.batteryService.ready
        if (payload && payload.ready !== undefined)
            return !!payload.ready
        return false
    }
    readonly property int batteryPct: {
        var raw = -1
        if (root.batteryService && root.batteryService.percentage !== undefined)
            raw = Number(root.batteryService.percentage)
        else if (payload && payload.percentage !== undefined && payload.percentage !== null)
            raw = Number(payload.percentage)
        if (!isFinite(raw) || raw < 0)
            return 0
        return Math.max(0, Math.min(100, Math.round(raw)))
    }
    readonly property real batteryLevel: root.batteryPct / 100
    readonly property bool batteryCharging: {
        if (root.batteryService && root.batteryService.charging !== undefined)
            return !!root.batteryService.charging
        if (payload && payload.charging !== undefined)
            return !!payload.charging
        return false
    }
    readonly property bool batteryPluggedIn: {
        if (root.batteryService && root.batteryService.pluggedIn !== undefined)
            return !!root.batteryService.pluggedIn
        if (payload && payload.pluggedIn !== undefined)
            return !!payload.pluggedIn
        return false
    }
    // Service-backed payloads carry the latched full word; an injected
    // service without it simply never reads full.
    readonly property bool batteryFull: {
        if (root.batteryService && root.batteryService.full !== undefined)
            return !!root.batteryService.full
        if (payload && payload.full !== undefined)
            return !!payload.full
        return false
    }
    readonly property bool batteryAttention: {
        if (root.batteryService && (root.batteryService.low !== undefined || root.batteryService.critical !== undefined))
            return !!root.batteryService.low || !!root.batteryService.critical
        if (payload && (payload.low !== undefined || payload.critical !== undefined))
            return !!payload.low || !!payload.critical
        return false
    }
    readonly property real batteryChargeRate: {
        var raw = root.batteryService && root.batteryService.chargeRate !== undefined
            ? Number(root.batteryService.chargeRate)
            : (payload && payload.chargeRate !== undefined ? Number(payload.chargeRate) : 0)
        return isFinite(raw) && raw > 0 ? raw : 0
    }
    readonly property real batteryDischargeRate: {
        var raw = root.batteryService && root.batteryService.dischargeRate !== undefined
            ? Number(root.batteryService.dischargeRate)
            : (payload && payload.dischargeRate !== undefined ? Number(payload.dischargeRate) : 0)
        return isFinite(raw) && raw > 0 ? raw : 0
    }
    readonly property real batteryTimeToEmpty: {
        var raw = root.batteryService && root.batteryService.timeToEmpty !== undefined
            ? Number(root.batteryService.timeToEmpty)
            : (payload && payload.timeToEmpty !== undefined ? Number(payload.timeToEmpty) : 0)
        return isFinite(raw) && raw > 0 ? raw : 0
    }
    readonly property real batteryTimeToFull: {
        var raw = root.batteryService && root.batteryService.timeToFull !== undefined
            ? Number(root.batteryService.timeToFull)
            : (payload && payload.timeToFull !== undefined ? Number(payload.timeToFull) : 0)
        return isFinite(raw) && raw > 0 ? raw : 0
    }
    readonly property bool batteryChargeMode: root.batteryCharging || root.batteryPluggedIn
    readonly property string batteryRateLabel: root.batteryChargeMode
        ? Services.Tr.q("popup.battery.chargeRate") : Services.Tr.q("popup.battery.dischargeRate")
    readonly property string batteryRateText: BatteryMetrics.formatRate(root.batteryChargeMode
        ? root.batteryChargeRate : root.batteryDischargeRate)
    readonly property string batteryTimeLabel: root.batteryChargeMode
        ? Services.Tr.q("popup.battery.timeToFull") : Services.Tr.q("popup.battery.remaining")
    readonly property string batteryTimeText: root.batteryFull
        ? Services.Tr.q("widget.battery.full") : BatteryMetrics.formatDuration(root.batteryChargeMode
            ? root.batteryTimeToFull : root.batteryTimeToEmpty)
    readonly property string batteryStateText: {
        if (!root.batteryReady)
            return Services.Tr.q("common.unknown")
        if (root.batteryCharging)
            return Services.Tr.q("widget.battery.charging")
        if (root.batteryFull)
            return Services.Tr.q("widget.battery.full")
        if (root.batteryPluggedIn)
            return Services.Tr.q("widget.battery.plugged")
        if (root.batteryAttention)
            return Services.Tr.q("widget.battery.low")
        return Services.Tr.q("widget.battery.discharging")
    }
    // Bluetooth/network popups bind the live service through the payload so
    // power, scan, and list state stay fresh while the popup is open.
    readonly property var bluetoothService: payload && payload.bluetoothService ? payload.bluetoothService : null
    readonly property bool btAvailable: {
        if (root.bluetoothService && root.bluetoothService.bluetoothAvailable !== undefined)
            return !!root.bluetoothService.bluetoothAvailable
        if (payload && payload.bluetoothAvailable !== undefined)
            return !!payload.bluetoothAvailable
        return true
    }
    readonly property bool btEnabled: {
        if (root.bluetoothService && root.bluetoothService.enabled !== undefined)
            return !!root.bluetoothService.enabled
        if (payload && payload.enabled !== undefined)
            return !!payload.enabled
        return false
    }
    readonly property bool btScanning: {
        if (root.bluetoothService && root.bluetoothService.scanningActive !== undefined)
            return !!root.bluetoothService.scanningActive
        if (payload && payload.scanningActive !== undefined)
            return !!payload.scanningActive
        return false
    }
    readonly property var btDeviceList: {
        if (!root.bluetoothService || !root.bluetoothService.devices)
            return []
        var vals = root.bluetoothService.devices.values
        if (!vals || !vals.length)
            return []
        // Paired page, same derivation as the sidebar paired section:
        // connected, paired, trusted or blocked.
        // Everything else belongs to the nearby tab, so the two tabs partition
        // the discovered set without overlap.
        var arr = vals.slice().filter(function (device) {
            return device && (device.connected || device.paired || device.trusted || device.blocked)
        })
        arr.sort(function (a, b) {
            var aConn = a && a.connected ? 1 : 0
            var bConn = b && b.connected ? 1 : 0
            if (aConn !== bConn)
                return bConn - aConn
            var aPair = a && (a.paired || a.trusted) ? 1 : 0
            var bPair = b && (b.paired || b.trusted) ? 1 : 0
            if (aPair !== bPair)
                return bPair - aPair
            return String(root.btDeviceName(a)).localeCompare(String(root.btDeviceName(b)))
        })
        return arr.slice(0, 6)
    }
    // Nearby = discovered but not connected, paired, trusted or blocked: the
    // same derivation the sidebar page uses, so the hover page and the full
    // page never disagree about which devices are pairable here.
    readonly property var btNearbyDeviceList: {
        if (!root.bluetoothService || !root.bluetoothService.devices)
            return []
        var vals = root.bluetoothService.devices.values
        if (!vals || !vals.length)
            return []
        var arr = vals.filter(function (device) {
            return device && !device.connected && !device.paired
                && !device.trusted && !device.blocked
        })
        arr.sort(function (a, b) {
            return String(root.btDeviceName(a)).localeCompare(String(root.btDeviceName(b)))
        })
        return arr
    }
    // Paired count for the paired tab's readout (uncapped); the page itself
    // stays capped like the drawer always was.
    readonly property int btPairedDeviceCount: {
        if (!root.bluetoothService || !root.bluetoothService.devices)
            return 0
        var vals = root.bluetoothService.devices.values
        if (!vals)
            return 0
        var count = 0
        for (var i = 0; i < vals.length; i++) {
            var device = vals[i]
            if (device && (device.connected || device.paired || device.trusted || device.blocked))
                count++
        }
        return count
    }
    // The last service a network payload bound. Another kind's payload carries
    // no networkService, so without this the hidden drawers read a dead radio
    // and collapse to zero height — the Wi-Fi list then re-expands on every
    // return from another hover menu.
    property var _lastNetworkService: null
    readonly property var networkService: payload && payload.networkService ? payload.networkService : root._lastNetworkService

    function rememberNetworkService() {
        if (payload && payload.networkService)
            root._lastNetworkService = payload.networkService
    }
    // Segmented-tab glyphs come from the sidebar sections' own icon table, so
    // a hover tab and its sidebar section head always carry the same icon.
    // The table's paths are relative to modules/lazerbar; resolve from there.
    function sectionIconUrl(page, key) {
        return Qt.resolvedUrl("../lazerbar/" + SectionIcons.sectionIconFor(page, key))
    }
    property var pendingWifiNetwork: null
    property string wifiPassword: ""
    // The Wi-Fi password row owns the keyboard while it is open; the popup
    // host reads this to request layer-shell keyboard focus for the surface.
    readonly property bool wantsKeyboard: actionKind === "network" && pendingWifiNetwork !== null
    readonly property bool wifiEnabled: {
        if (root.networkService && root.networkService.wifiEnabled !== undefined)
            return !!root.networkService.wifiEnabled
        if (payload && payload.wifiEnabled !== undefined)
            return !!payload.wifiEnabled
        return false
    }
    readonly property bool wifiConnected: {
        if (root.networkService && root.networkService.wifiConnected !== undefined)
            return !!root.networkService.wifiConnected
        if (payload && payload.wifiConnected !== undefined)
            return !!payload.wifiConnected
        return false
    }
    readonly property bool wifiScanning: {
        if (root.networkService && root.networkService.scanningActive !== undefined)
            return !!root.networkService.scanningActive
        if (payload && payload.scanningActive !== undefined)
            return !!payload.scanningActive
        return false
    }
    readonly property bool wifiConnecting: {
        if (root.networkService && root.networkService.connecting !== undefined)
            return !!root.networkService.connecting
        if (payload && payload.connecting !== undefined)
            return !!payload.connecting
        return false
    }
    // SSID the live attempt is aimed at, so the row itself can say
    // "Connecting…" — the panel no longer carries a centered status line that
    // repeated the connected network's name.
    readonly property string wifiConnectingTo: {
        if (root.networkService && root.networkService.connectingTo !== undefined)
            return String(root.networkService.connectingTo || "")
        if (payload && payload.connectingTo !== undefined)
            return String(payload.connectingTo || "")
        return ""
    }
    readonly property string wifiError: {
        if (root.networkService && root.networkService.lastError !== undefined)
            return String(root.networkService.lastError || "")
        if (payload && payload.lastError !== undefined)
            return String(payload.lastError || "")
        return ""
    }
    // Every visible network, connected first then by signal. The list used to
    // be truncated to six rows, so on a dense urban band most of the visible
    // networks could not be reached at all; the row area is bounded and
    // scrollable instead.
    readonly property var wifiList: {
        var nets = root.networkService ? root.networkService.networks
            : (payload && payload.networks ? payload.networks : null)
        if (!nets)
            return []
        var arr = Object.keys(nets).map(function (key) { return nets[key] })
        arr.sort(function (a, b) {
            var aConn = a && a.connected ? 1 : 0
            var bConn = b && b.connected ? 1 : 0
            if (aConn !== bConn)
                return bConn - aConn
            return (Number(b && b.signal) || 0) - (Number(a && a.signal) || 0)
        })
        return arr
    }
    // SSID the current error belongs to, and whether its stored secret is
    // worth re-entering rather than just reporting another failure.
    readonly property string wifiErrorSsid: root.networkService
        && root.networkService.lastErrorSsid !== undefined
        ? String(root.networkService.lastErrorSsid || "") : ""
    readonly property bool wifiErrorIsSecret: {
        if (root.wifiError === "")
            return false
        if (root.networkService && typeof root.networkService.isCredentialFailure === "function") {
            try { return !!root.networkService.isCredentialFailure(root.wifiError) } catch (e) { return false }
        }
        return root.wifiError === "net.error.incorrectPassword"
    }
    readonly property bool wifiErrorNetworkSaved: {
        if (root.wifiErrorSsid === "" || !root.networkService)
            return false
        var net = root.networkService.networks ? root.networkService.networks[root.wifiErrorSsid] : null
        return !!(net && net.existing)
    }
    readonly property bool ethAvailable: {
        if (root.networkService && root.networkService.ethernetAvailable !== undefined)
            return !!root.networkService.ethernetAvailable
        if (payload && payload.ethAvailable !== undefined)
            return !!payload.ethAvailable
        return false
    }
    readonly property bool ethConnected: {
        if (root.networkService && root.networkService.ethernetConnected !== undefined)
            return !!root.networkService.ethernetConnected
        if (payload && payload.ethConnected !== undefined)
            return !!payload.ethConnected
        return false
    }
    readonly property string ethName: {
        if (root.networkService && root.networkService.activeEthernetConnection !== undefined)
            return String(root.networkService.activeEthernetConnection || "")
        if (payload && payload.ethName !== undefined)
            return String(payload.ethName || "")
        return ""
    }

    // Wired ports, each carrying the saved profiles that belong to it. A wired
    // profile is activated exactly the way a wireless one is — by tapping the
    // row — so the panel shows them as rows rather than as a status card that
    // can only report what is already up.
    readonly property var wiredGroups: {
        var groups = root.networkService && root.networkService.wiredGroups !== undefined
            ? root.networkService.wiredGroups
            : (payload && payload.wiredGroups ? payload.wiredGroups : null)
        return groups || []
    }
    // uuid of the wired profile currently in flight, in either direction.
    readonly property string wiredActivating: {
        if (root.networkService && root.networkService.wiredActivating !== undefined)
            return String(root.networkService.wiredActivating || "")
        if (payload && payload.wiredActivating !== undefined)
            return String(payload.wiredActivating || "")
        return ""
    }
    readonly property string wiredDeactivating: {
        if (root.networkService && root.networkService.wiredDeactivating !== undefined)
            return String(root.networkService.wiredDeactivating || "")
        if (payload && payload.wiredDeactivating !== undefined)
            return String(payload.wiredDeactivating || "")
        return ""
    }
    // The live link's own addressing, for the foot block. Wired wins when it is
    // up: on a machine with both, the wired link is the deliberate one.
    readonly property var linkDetails: {
        var details = root.networkService && root.networkService.linkDetails !== undefined
            ? root.networkService.linkDetails
            : (payload && payload.linkDetails ? payload.linkDetails : null)
        return details || null
    }
    readonly property bool linkDetailsVisible: root.linkDetails !== null
        && String(root.linkDetails.device || "") !== ""
    readonly property int mediaPositionMs: {
        if (payload && payload.mediaControlService && payload.mediaControlService.positionMs !== undefined)
            return Math.max(0, Number(payload.mediaControlService.positionMs))
        if (payload && payload.mediaService && payload.mediaService.positionMs !== undefined)
            return Math.max(0, Number(payload.mediaService.positionMs))
        if (payload && payload.positionMs !== undefined && payload.positionMs !== null)
            return Math.max(0, Number(payload.positionMs))
        return 0
    }
    readonly property int mediaLengthMs: {
        if (payload && payload.mediaControlService && payload.mediaControlService.lengthMs !== undefined)
            return Math.max(0, Number(payload.mediaControlService.lengthMs))
        if (payload && payload.mediaService && payload.mediaService.lengthMs !== undefined)
            return Math.max(0, Number(payload.mediaService.lengthMs))
        if (payload && payload.lengthMs !== undefined && payload.lengthMs !== null)
            return Math.max(0, Number(payload.lengthMs))
        return 0
    }
    readonly property string mediaTitle: {
        if (payload && payload.mediaControlService && payload.mediaControlService.title !== undefined
                && String(payload.mediaControlService.title) !== "")
            return String(payload.mediaControlService.title)
        if (payload && payload.mediaService && payload.mediaService.title !== undefined
                && String(payload.mediaService.title) !== "")
            return String(payload.mediaService.title)
        if (payload && payload.title !== undefined && String(payload.title) !== "")
            return String(payload.title)
        return ""
    }
    readonly property string mediaArtist: {
        if (payload && payload.mediaControlService && payload.mediaControlService.artist !== undefined
                && String(payload.mediaControlService.artist) !== "")
            return String(payload.mediaControlService.artist)
        if (payload && payload.mediaService && payload.mediaService.artist !== undefined
                && String(payload.mediaService.artist) !== "")
            return String(payload.mediaService.artist)
        if (payload && payload.artist !== undefined)
            return String(payload.artist || "")
        return ""
    }
    readonly property string mediaArtUrl: {
        if (payload && payload.mediaControlService && payload.mediaControlService.artUrl !== undefined
                && String(payload.mediaControlService.artUrl) !== "")
            return String(payload.mediaControlService.artUrl)
        if (payload && payload.mediaService && payload.mediaService.artUrl !== undefined
                && String(payload.mediaService.artUrl) !== "")
            return String(payload.mediaService.artUrl)
        if (payload && payload.artUrl !== undefined)
            return String(payload.artUrl || "")
        return ""
    }
    readonly property bool mediaPlaying: {
        if (payload && payload.mediaControlService && payload.mediaControlService.playbackState !== undefined)
            return String(payload.mediaControlService.playbackState) === "playing"
        if (payload && payload.mediaService && payload.mediaService.playbackState !== undefined)
            return String(payload.mediaService.playbackState) === "playing"
        if (payload && payload.playing !== undefined)
            return !!payload.playing
        if (payload && payload.isPlaying !== undefined)
            return !!payload.isPlaying
        return false
    }
    readonly property real mediaProgress: {
        if (root.mediaLengthMs <= 0)
            return 0
        return Math.max(0, Math.min(1, root.mediaPositionMs / root.mediaLengthMs))
    }
    readonly property bool mediaCanSeek: {
        if (payload && payload.mediaControlService && payload.mediaControlService.canSeek !== undefined)
            return !!payload.mediaControlService.canSeek
        if (payload && payload.mediaService && payload.mediaService.canSeek !== undefined)
            return !!payload.mediaService.canSeek
        if (payload && payload.canSeek !== undefined)
            return !!payload.canSeek
        return root.mediaLengthMs > 0
    }
    // Spectrum values flow through the hover payload so this file stays
    // free of direct service imports.
    readonly property var mediaSpectrumService:
        payload && payload.spectrumService ? payload.spectrumService : null
    readonly property var mediaSpectrumValues: {
        if (root.mediaSpectrumService && root.mediaSpectrumService.values !== undefined)
            return root.mediaSpectrumService.values
        if (payload && payload.spectrumValues !== undefined && payload.spectrumValues !== null)
            return payload.spectrumValues
        return []
    }
    // Sweep length for the media popup's own spectrum, derived from the BPM the
    // spectrum service estimates; with no reading yet, the shared beat token.
    readonly property int mediaSpectrumWaveDuration: {
        var bpm = 0
        if (root.mediaSpectrumService && root.mediaSpectrumService.bpm !== undefined)
            bpm = Number(root.mediaSpectrumService.bpm)
        if (isFinite(bpm) && bpm > 0)
            return Math.round(Math.max(240, Math.min(1200, 60000 / bpm)))
        return MotionTokens.beatWave
    }
    readonly property var trayMenuHandle: Logic.menuHandleFromPayload(payload)
    readonly property var trayMenuContent: root.actionKind === "tray-drawer"
        ? trayDrawer.activeTrayMenuContent : trayMenu
    // The drawer's selected-item menu page holds the host open on hover-out,
    // the same way a context menu's subpage stays after its page switch.
    readonly property bool trayHoldOpen: root.actionKind === "tray-drawer"
        && trayDrawer.holdOpen === true

    // Sources the popup can switch between, read live off the media service so
    // the list follows players appearing, changing track and stopping.
    readonly property var mediaService:
        payload && payload.mediaService ? payload.mediaService : null
    readonly property var mediaSourcePlayers: {
        if (!root.mediaService || root.mediaService.playerList === undefined)
            return []
        // playerctld mirrors another player's session instead of being a source
        // of its own, so it never earns a row.
        return (root.mediaService.playerList || []).filter(function(player) {
            return !!player && String(player.dbusName || "").indexOf("playerctld") === -1
        })
    }
    readonly property string mediaActivePlayerKey: {
        if (!root.mediaService || root.mediaService.activePlayerKey === undefined)
            return ""
        return String(root.mediaService.activePlayerKey || "")
    }
    readonly property string mediaPinnedSource:
        root.mediaService && root.mediaService.pinnedSource !== undefined
            ? String(root.mediaService.pinnedSource || "") : ""

    function mediaPlayerKey(player) {
        if (!player || !root.mediaService || typeof root.mediaService.playerKey !== "function")
            return ""
        return String(root.mediaService.playerKey(player) || "")
    }

    function mediaPlayerEntry(player) {
        if (!player || !root.mediaService || typeof root.mediaService.playerEntry !== "function")
            return ""
        return String(root.mediaService.playerEntry(player) || "")
    }

    // A source names its track, or what it is doing when it has none.
    function mediaSourceSummary(player) {
        if (!player)
            return ""
        var title = String(player.trackTitle || "")
        if (title !== "")
            return title
        var state = root.mediaPlaybackStateOf(player)
        return state === "playing" ? Services.Tr.q("media.playing")
            : (state === "paused" ? Services.Tr.q("media.paused") : Services.Tr.q("media.stopped"))
    }

    function mediaPlaybackStateOf(player) {
        if (!player || !root.mediaService || typeof root.mediaService.playerPlaybackState !== "function")
            return "stopped"
        return String(root.mediaService.playerPlaybackState(player) || "stopped")
    }

    // Hand the surface to a source; picking a row always keeps that source on
    // front, so the choice is what the transport below controls.
    function handleMediaSourceSelect(playerKeyValue) {
        if (!root.mediaService || typeof root.mediaService.setActivePlayer !== "function")
            return
        root.mediaService.setActivePlayer(String(playerKeyValue || ""))
    }

    // Pin the source's app to the front, or release it when already pinned.
    function handleMediaSourcePin(playerKeyValue) {
        if (!root.mediaService || typeof root.mediaService.togglePlayerPin !== "function")
            return
        root.mediaService.togglePlayerPin(String(playerKeyValue || ""))
    }

    function formatMediaTime(milliseconds) {
        var seconds = Math.floor(Math.max(0, Number(milliseconds)) / 1000)
        var minutes = Math.floor(seconds / 60)
        seconds %= 60
        return minutes + ":" + (seconds < 10 ? "0" : "") + seconds
    }

    function handleVolumeValue(v) {
        var nv = Math.max(0, Math.min(1, Number(v)))
        if (!isFinite(nv))
            nv = 0
        if (payload && typeof payload.onVolumeChanged === "function") {
            payload.onVolumeChanged(nv)
            return
        }
        if (payload && payload.volumeService && typeof payload.volumeService.setSinkVolume === "function") {
            payload.volumeService.setSinkVolume(nv)
            return
        }
        if (payload && typeof payload.onValueChanged === "function") {
            payload.onValueChanged(nv)
            return
        }
        // Fallback no-op when no injected service; real shell wires payload to
        // VolumeService.setSinkVolume / toggleSinkMute, so no direct import is
        // needed to reach the service.
    }

    function handleToggleMute() {
        if (payload && typeof payload.onToggleMute === "function") {
            payload.onToggleMute()
            return
        }
        if (payload && typeof payload.onToggleRequested === "function") {
            payload.onToggleRequested()
            return
        }
        if (payload && payload.volumeService && typeof payload.volumeService.toggleSinkMute === "function") {
            payload.volumeService.toggleSinkMute()
            return
        }
    }

    function handleBrightnessValue(v) {
        var nv = Math.max(0, Math.min(1, Number(v)))
        if (!isFinite(nv))
            nv = 0
        if (payload && typeof payload.onBrightnessChanged === "function") {
            payload.onBrightnessChanged(nv)
            return
        }
        if (payload && payload.brightnessService && typeof payload.brightnessService.setBrightness === "function") {
            payload.brightnessService.setBrightness(nv)
            return
        }
        if (payload && typeof payload.onValueChanged === "function") {
            payload.onValueChanged(nv)
            return
        }
    }

    function handleMediaPrevious() {
        if (payload && typeof payload.onPrevious === "function") {
            payload.onPrevious()
            return
        }
        if (payload && payload.mediaService && typeof payload.mediaService.previous === "function") {
            payload.mediaService.previous()
            return
        }
    }

    function handleMediaPlayPause() {
        if (payload && typeof payload.onPlayPause === "function") {
            payload.onPlayPause()
            return
        }
        if (payload && payload.mediaService && typeof payload.mediaService.playPause === "function") {
            payload.mediaService.playPause()
            return
        }
    }

    function handleMediaNext() {
        if (payload && typeof payload.onNext === "function") {
            payload.onNext()
            return
        }
        if (payload && payload.mediaService && typeof payload.mediaService.next === "function") {
            payload.mediaService.next()
            return
        }
    }

    function handleMediaSeek(progressValue) {
        var clamped = Math.max(0, Math.min(1, Number(progressValue)))
        if (!isFinite(clamped))
            return
        if (payload && typeof payload.onSeek === "function") {
            payload.onSeek(clamped)
            return
        }
        if (payload && payload.mediaControlService && typeof payload.mediaControlService.seekToProgress === "function") {
            payload.mediaControlService.seekToProgress(clamped)
            return
        }
        if (payload && payload.mediaService && typeof payload.mediaService.setProgress === "function") {
            payload.mediaService.setProgress(clamped)
            return
        }
    }

    function handleToggleDnd() {
        if (payload && typeof payload.onToggleDnd === "function") {
            payload.onToggleDnd()
            return
        }
        if (payload && payload.notificationService && typeof payload.notificationService.dndEnabled !== "undefined") {
            try { payload.notificationService.dndEnabled = !payload.notificationService.dndEnabled } catch (e) {}
            return
        }
    }

    function handleClearNotifications() {
        if (payload && typeof payload.onMarkAllRead === "function") {
            payload.onMarkAllRead()
            return
        }
        if (payload && payload.notificationService && typeof payload.notificationService.markAllRead === "function") {
            payload.notificationService.markAllRead()
            return
        }
    }

    function handleBluetoothPower(enabled) {
        if (payload && typeof payload.onBluetoothPower === "function") {
            payload.onBluetoothPower(!!enabled)
            return
        }
        if (root.bluetoothService && typeof root.bluetoothService.setBluetoothEnabled === "function") {
            try { root.bluetoothService.setBluetoothEnabled(!!enabled) } catch (e) {}
        }
    }

    // Foot refresh, same contract as the network panel's Rescan: one bounded
    // scan rather than a mode the user has to think about switching off. Falls
    // back to the old toggle when the service predates startScan.
    function handleBluetoothRescan() {
        if (payload && typeof payload.onBluetoothRescan === "function") {
            payload.onBluetoothRescan()
            return
        }
        var service = root.bluetoothService
        if (!service)
            return
        if (typeof service.startScan === "function") {
            try { service.startScan() } catch (e) {}
            return
        }
        if (typeof service.setScanActive === "function") {
            try { service.setScanActive(true) } catch (e) {}
        }
    }

    // Stable display name for a bluetooth device object.
    function btDeviceName(device) {
        if (!device)
            return Services.Tr.q("popup.bluetooth.unknownDevice")
        var name = device.name || device.deviceName || ""
        if (name !== "")
            return String(name)
        return String(device.address || Services.Tr.q("popup.bluetooth.unknownDevice"))
    }

    function btDeviceStatus(device) {
        if (!device)
            return ""
        if (device.connected) {
            var pct = root.bluetoothService && typeof root.bluetoothService.deviceBatteryPercent === "function"
                ? root.bluetoothService.deviceBatteryPercent(device) : -1
            // No connected word: the row's trailing check already says it.
            return pct >= 0 ? (pct + "%") : ""
        }
        if (device.paired || device.trusted)
            return Services.Tr.q("popup.bluetooth.paired")
        return Services.Tr.q("common.available")
    }

    // Tap a device row: disconnect when connected, otherwise connect or pair.
    function handleBluetoothDeviceTap(device) {
        if (!device)
            return
        if (payload && typeof payload.onDeviceTap === "function") {
            payload.onDeviceTap(device)
            return
        }
        var service = root.bluetoothService
        if (!service)
            return
        try {
            if (service.canDisconnect && service.canDisconnect(device)) {
                service.disconnectDevice(device)
                return
            }
            if (service.canConnect && service.canConnect(device)) {
                service.connectDeviceWithTrust(device)
                return
            }
            if (service.canPair && service.canPair(device))
                service.pairDevice(device)
        } catch (e) {}
    }

    function handleWifiPower(enabled) {
        if (payload && typeof payload.onWifiPower === "function") {
            payload.onWifiPower(!!enabled)
            return
        }
        if (root.networkService && typeof root.networkService.setWifiEnabled === "function") {
            try { root.networkService.setWifiEnabled(!!enabled) } catch (e) {}
        }
    }

    function handleWifiRescan() {
        if (payload && typeof payload.onRescan === "function") {
            payload.onRescan()
            return
        }
        if (root.networkService && typeof root.networkService.scan === "function") {
            try { root.networkService.scan() } catch (e) {}
        }
    }

    // Re-read the radio when the network popup actually becomes visible. The
    // panel used to render whatever the shell's startup scan had found, so
    // networks that appeared later only showed up after a manual rescan.
    function refreshWifi() {
        var service = root.networkService
        if (!service)
            return
        if (typeof service.refreshForOpen === "function") {
            try { service.refreshForOpen(); return } catch (e) {}
        }
        if (typeof service.scan === "function") {
            try { service.scan() } catch (e) {}
        }
    }

    // A saved profile whose stored secret no longer works: drop the profile so
    // the next tap asks for the password again.
    function handleForgetFailed() {
        var service = root.networkService
        if (!service || root.wifiErrorSsid === "")
            return
        if (typeof service.forget === "function") {
            try { service.forget(root.wifiErrorSsid) } catch (e) {}
        }
        root.pendingWifiNetwork = null
        root.wifiPassword = ""
    }

    // Label a wi-fi network's signal strength.
    function wifiSignalLabel(signal) {
        if (root.networkService && typeof root.networkService.getSignalLabel === "function") {
            try { return String(root.networkService.getSignalLabel(Number(signal) || 0) || "") } catch (e) {}
        }
        var s = Number(signal) || 0
        if (s >= 80) return Services.Tr.q("popup.network.excellent")
        if (s >= 60) return Services.Tr.q("popup.network.good")
        if (s >= 35) return Services.Tr.q("popup.network.fair")
        if (s >= 15) return Services.Tr.q("popup.network.poor")
        return Services.Tr.q("popup.network.weak")
    }

    // A wireless row's right-hand readout: strength as a percentage plus the
    // link rate. The qualitative word alone cannot answer the question a row is
    // actually asked — "is this the 5 GHz band, and what will it give me" — so
    // the numbers lead and the word is only the fallback for a service that
    // reports neither.
    function wifiRowMeta(net) {
        if (!net)
            return ""
        var parts = []
        var signal = parseInt(net.signal, 10)
        if (isFinite(signal) && signal > 0)
            parts.push(signal + "%")
        var rate = net.rate !== undefined && net.rate !== null ? String(net.rate) : ""
        if (rate !== "")
            parts.push(rate)
        if (parts.length === 0)
            return root.wifiSignalLabel(net.signal)
        return parts.join(" · ")
    }

    // A wired profile's second line: the address it will hand out, or the
    // method when it has none yet. A static-IP profile exists precisely to
    // carry an address, so that address has to be readable before it is up.
    function wiredProfileMeta(profile) {
        if (!profile)
            return ""
        var addresses = profile.addresses ? profile.addresses : []
        if (addresses.length > 0)
            return addresses.join(", ")
        if (profile.methodLabel !== undefined)
            return Services.Tr.q(String(profile.methodLabel || ""))
        var method = String(profile.method || "").toLowerCase()
        if (method === "" || method === "auto")
            return Services.Tr.q("popup.network.dhcp")
        if (method === "manual")
            return Services.Tr.q("popup.network.manual")
        return method
    }

    // A port's header state, from the service so the precedence lives in one
    // place. The fallback keeps a service that predates it readable: "No cable"
    // is the answer a present-but-silent port needs, because it separates
    // "nothing plugged in" from "plugged in, nothing activated".
    function wiredPortState(group) {
        if (root.networkService && typeof root.networkService.wiredPortState === "function") {
            try {
                var state = root.networkService.wiredPortState(group)
                // The service answers with an i18n key. Copy rather than mutate:
                // the object it hands back is not necessarily writable, and a
                // failed write inside this try left the raw key on screen.
                if (state)
                    return { text: Services.Tr.q(String(state.text || "")), tone: state.tone, kind: state.kind || "" }
            } catch (e) {}
        }
        if (!group)
            return { text: "", tone: "idle", kind: "" }
        // Same precedence the service uses, so the no-service fallback cannot
        // name a state the service would not.
        if (group.managed === false)
            return { text: Services.Tr.q("net.port.notManaged"), tone: "idle", kind: "notManaged" }
        if (String(group.carrier || "") === "off")
            return { text: Services.Tr.q("popup.network.noCable"), tone: "idle", kind: "noCable" }
        if (group.connected)
            return { text: Services.Tr.q("common.connected"), tone: "active", kind: "connected" }
        var reason = String(group.reason || "")
        if (reason.indexOf("Carrier") !== -1 || reason.indexOf("40 ") === 0)
            return { text: Services.Tr.q("popup.network.noCable"), tone: "idle", kind: "noCable" }
        return { text: Services.Tr.q("common.disconnected"), tone: "idle", kind: "disconnected" }
    }

    function wiredPortStateColor(tone) {
        return tone === "active" ? LazerTheme.osuGreen : LazerTheme.textMuted
    }

    // Port groups are the one list that can grow past what fits, and a machine
    // with several NICs (a laptop plus a USB adapter) reaches that quickly.
    readonly property int wiredMaxVisibleGroups: 3
    readonly property var wiredVisibleGroups: root.wiredGroups.length > 0
        ? root.wiredGroups.slice(0, wiredMaxVisibleGroups) : []

    // Tap a wired profile row: the running one goes down, anything else comes
    // up. Routed through the service so it can pre-flight the port's carrier
    // instead of leaving an activation queued inside NetworkManager.
    function handleWiredProfileTap(profile) {
        if (!profile || !profile.uuid)
            return
        if (payload && typeof payload.onWiredToggle === "function") {
            payload.onWiredToggle(String(profile.uuid))
            return
        }
        var service = root.networkService
        if (!service)
            return
        if (typeof service.toggleWiredProfile === "function") {
            try { service.toggleWiredProfile(String(profile.uuid)) } catch (e) {}
            return
        }
        // A service without the combined entry point still gets the direction
        // the row is asking for.
        try {
            if (profile.active && typeof service.disconnectWired === "function")
                service.disconnectWired(String(profile.uuid))
            else if (typeof service.activateWired === "function")
                service.activateWired(String(profile.uuid))
        } catch (e) {}
    }

    // Tap a network row: disconnect the active one, otherwise connect.
    // An unsaved secured network collects its password first; a saved one
    // whose stored secret was rejected comes back through the same row instead
    // of failing forever on the stale profile.
    function handleNetworkTap(network) {
        if (!network || !network.ssid)
            return
        if (payload && typeof payload.onConnect === "function") {
            payload.onConnect(String(network.ssid))
            return
        }
        var service = root.networkService
        if (!service)
            return
        var ssid = String(network.ssid)
        try {
            if (network.connected && typeof service.disconnect === "function") {
                service.disconnect(ssid)
            } else if (typeof service.needsPasswordFor === "function"
                    && service.needsPasswordFor(ssid)) {
                root.pendingWifiNetwork = network
                root.wifiPassword = ""
                wifiPasswordInput.forceActiveFocus()
            } else if (!network.existing && service.isSecured
                    && service.isSecured(String(network.security || "--"))) {
                root.pendingWifiNetwork = network
                root.wifiPassword = ""
                wifiPasswordInput.forceActiveFocus()
            } else if (typeof service.connect === "function") {
                service.connect(ssid, "", false, String(network.security || ""))
            }
        } catch (e) {}
    }

    function cancelWifiPassword() {
        root.pendingWifiNetwork = null
        root.wifiPassword = ""
        wifiPasswordInput.focus = false
    }

    function submitWifiPassword() {
        var network = root.pendingWifiNetwork
        if (!network || !root.wifiPassword || !root.networkService || root.wifiConnecting)
            return
        root.networkService.connect(String(network.ssid), root.wifiPassword, false,
            String(network.security || "wpa-psk"))
        root.cancelWifiPassword()
    }

    function handleTrayActivate() {
        if (payload && typeof payload.onActivate === "function") {
            payload.onActivate()
            return
        }
        if (payload && payload.trayModel && typeof payload.trayModel.activate === "function") {
            payload.trayModel.activate()
            return
        }
        if (payload && typeof payload.activate === "function") {
            payload.activate()
            return
        }
        try {
            if (payload && payload.trayItem && typeof payload.trayItem.activate === "function")
                payload.trayItem.activate()
        } catch (e) {}
    }

    function handleTraySecondary() {
        if (payload && typeof payload.onSecondaryActivate === "function") {
            payload.onSecondaryActivate()
            return
        }
        if (payload && typeof payload.onSecondary === "function") {
            payload.onSecondary()
            return
        }
        if (payload && payload.trayModel && typeof payload.trayModel.secondaryActivate === "function") {
            payload.trayModel.secondaryActivate()
            return
        }
        if (payload && typeof payload.secondaryActivate === "function") {
            payload.secondaryActivate()
            return
        }
        try {
            if (payload && payload.trayItem && typeof payload.trayItem.secondaryActivate === "function")
                payload.trayItem.secondaryActivate()
        } catch (e) {}
    }

    function handleTrayMenuDismiss() {
        if (payload && typeof payload.onDismiss === "function")
            payload.onDismiss()
        root.dismissRequested()
    }

    // A window hint activation is forwarded to the intent's callback rather
    // than run here: this body stays free of Quickshell so the component suite
    // can still instantiate it, and the bar keeps ownership of the niri
    // round-trip. The hint is a hold-to-see surface, so an activation
    // deliberately leaves the menu open - mod is still held and the refreshed
    // snapshot is the confirmation.
    function handleHintWindow(windowId) {
        var target = String(windowId || "").trim()
        if (target === "")
            return
        if (payload && typeof payload.onHintWindow === "function")
            payload.onHintWindow(target)
    }

    // Root content container; always visible when actionKind is known.
    Column {
        id: contentColumn
        objectName: "actionsRoot"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: root.contentInset
        anchors.rightMargin: (root.actionKind === "tray" || root.actionKind === "tray-drawer") ? 0 : root.contentInset
        anchors.topMargin: 8
        spacing: 8
        visible: true

        // Volume content: pinned master slider + mute, a sharp osu!lazer
        // segmented tab bar switching Output / Input / Applications with
        // single-clock drawer slide + height interpolation.
        Item {
            id: volumeContent
            objectName: "volumeContent"
            width: parent.width
            height: volumeRootColumn.implicitHeight
            visible: root.actionKind === "volume"
            readonly property real viewportCap: 540
            readonly property real listViewportCap: 340
            property string activeTab: "output"
            property string _outgoingTab: ""
            property real _tabFromHeight: 0
            property bool _tabSwapActive: false
            property real tabSlideProgress: 1
            property int tabSlideSign: 1
            readonly property real tabSlideDistance: Math.max(volumeScroll.width, 260)
            readonly property int activeTabIndex: tabIndexOf(activeTab)
            readonly property var tabModel: [
                { key: "output", label: Services.Tr.q("popup.audio.output"), count: root.audioSinks.length, icon: root.sectionIconUrl("audio", "output") },
                { key: "input", label: Services.Tr.q("popup.audio.input"), count: root.audioSources.length, icon: root.sectionIconUrl("audio", "input") },
                { key: "apps", label: Services.Tr.q("popup.audio.applications"), count: root.audioStreams.length, icon: root.sectionIconUrl("audio", "apps") }
            ]

            function tabIndexOf(key) {
                return key === "input" ? 1 : (key === "apps" ? 2 : 0)
            }

            function naturalTabContentHeight(key) {
                if (key === "input") return inputDeviceList.implicitHeight
                if (key === "apps") return audioMixer.implicitHeight
                return outputDeviceList.implicitHeight
            }

            readonly property real activeTabContentHeight: naturalTabContentHeight(activeTab)
            readonly property real activeTabViewportHeight: Math.min(activeTabContentHeight, listViewportCap)
            readonly property real tabClipHeight: !_tabSwapActive
                ? activeTabViewportHeight
                : _tabFromHeight + (activeTabViewportHeight - _tabFromHeight) * tabSlideProgress

            function tabVisible(key) {
                return activeTab === key || _outgoingTab === key
            }

            function tabX(key) {
                if (activeTab === key)
                    return tabSlideSign * tabSlideDistance * (1 - tabSlideProgress)
                if (_outgoingTab === key)
                    return -tabSlideSign * tabSlideDistance * tabSlideProgress
                return 0
            }

            function tabOpacity(key) {
                if (activeTab === key) return tabSlideProgress
                if (_outgoingTab === key) return 1 - tabSlideProgress
                return 0
            }

            function switchTab(nextKey) {
                if (nextKey === activeTab && _outgoingTab === "")
                    return
                if (tabSlideProgress < 1) {
                    volumeTabMotion.stop()
                    tabSlideProgress = 1
                }
                _tabFromHeight = volumeScroll.height
                tabSlideSign = tabIndexOf(nextKey) >= tabIndexOf(activeTab) ? 1 : -1
                volumeScroll.contentY = 0
                if (MotionTokens.reducedMotion) {
                    _tabSwapActive = false
                    _outgoingTab = ""
                    activeTab = nextKey
                    tabSlideProgress = 1
                    if (nextKey !== "apps")
                        audioMixer.resetRoutePickerImmediate()
                    return
                }
                _tabSwapActive = true
                tabSlideProgress = 0
                _outgoingTab = activeTab
                activeTab = nextKey
                volumeTabMotion.restart()
            }

            onVisibleChanged: {
                if (!visible) {
                    volumeTabMotion.stop()
                    _outgoingTab = ""
                    _tabSwapActive = false
                    tabSlideProgress = 1
                    audioMixer.resetRoutePickerImmediate()
                }
            }

            NumberAnimation {
                id: volumeTabMotion
                target: volumeContent
                property: "tabSlideProgress"
                from: 0
                to: 1
                duration: MotionTokens.reducedMotion ? 0 : MotionTokens.slow
                easing.type: Easing.OutCubic
                onFinished: {
                    if (volumeContent.tabSlideProgress >= 1) {
                        volumeContent._outgoingTab = ""
                        volumeContent._tabSwapActive = false
                        if (volumeContent.activeTab !== "apps")
                            audioMixer.resetRoutePickerImmediate()
                    }
                }
            }

            Column {
                id: volumeRootColumn
                width: parent.width
                spacing: 8

                // Master level and mute stay pinned above the segmented list.
                BarPopupSlider {
                    id: volumeSlider
                    objectName: "volumeSlider"
                    width: parent.width
                    value: root.volumeValue
                    muted: root.volumeMuted
                    label: Services.Tr.q("widget.volume")
                    showMute: true
                    onValueCommitted: function(v) { root.handleVolumeValue(v) }
                    onToggleRequested: root.handleToggleMute()
                }

                // Sharp segmented tab strip with a sliding accent bar underneath.
                Item {
                    id: volumeTabBar
                    objectName: "volumeTabBar"
                    width: parent.width
                    height: 30
                    readonly property real tabWidth: width / 3

                    // Bottom hairline separating tabs from the active list.
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: LazerTheme.divider
                        opacity: 0.7
                    }

                    Repeater {
                        model: volumeContent.tabModel

                        delegate: Item {
                            id: volumeTab

                            required property var modelData
                            required property int index

                            readonly property bool selected: volumeContent.activeTab === modelData.key

                            objectName: "volumeTab_" + modelData.key
                            x: index * volumeTabBar.tabWidth
                            width: volumeTabBar.tabWidth
                            height: volumeTabBar.height

                            // Square hover wash under inactive tabs.
                            Rectangle {
                                anchors.fill: parent
                                radius: 0
                                color: tabHover.hovered && !volumeTab.selected
                                    ? LazerTheme.settingsRowHover
                                    : LazerTheme.shade(LazerTheme.settingsRowHover, 0)

                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }

                            Row {
                                anchors.centerIn: parent
                                spacing: 4

                                BarIcon {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 14
                                    height: 14
                                    source: volumeTab.modelData.icon
                                    tint: volumeTab.selected || tabHover.hovered ? LazerTheme.accentColor : LazerTheme.textMuted
                                }

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: volumeTab.modelData.label
                                    color: volumeTab.selected || tabHover.hovered
                                        ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                                    font.pixelSize: 11
                                    font.bold: volumeTab.selected

                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: volumeTab.modelData.count > 0
                                    text: String(volumeTab.modelData.count)
                                    color: volumeTab.selected ? LazerTheme.accentColor : LazerTheme.textMuted
                                    font.family: Services.SettingsService.monoFontFamily
                                    font.pixelSize: Math.round(10 * Services.SettingsService.monoFontScale)
                                    font.bold: volumeTab.selected

                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }
                            }

                            ClickFlash {
                                id: tabFlash
                                anchors.fill: parent
                                radius: 0
                                surfaceColor: LazerTheme.popupBackground
                            }

                            HoverHandler { id: tabHover }
                            TapHandler {
                                onTapped: {
                                    tabFlash.restart()
                                    volumeContent.switchTab(volumeTab.modelData.key)
                                }
                            }
                        }
                    }

                    // Sliding accent strip marking the active tab.
                    Rectangle {
                        id: volumeTabIndicator
                        objectName: "volumeTabIndicator"
                        y: volumeTabBar.height - height
                        x: volumeContent.activeTabIndex * volumeTabBar.tabWidth + 10
                        width: Math.max(16, volumeTabBar.tabWidth - 20)
                        height: LazerTheme.barIndicatorHeight
                        radius: LazerTheme.barIndicatorRadius
                        color: LazerTheme.accentColor

                        Behavior on x {
                            enabled: !MotionTokens.reducedMotion
                            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                        }
                    }
                }

                // Single bounded scroll body whose height interpolates with the drawer slide.
                Flickable {
                    id: volumeScroll
                    objectName: "volumeScroll"
                    width: parent.width
                    height: volumeContent.tabClipHeight
                    contentWidth: width
                    contentHeight: volumeContent.activeTabContentHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    interactive: !volumeContent._tabSwapActive && contentHeight > height
                    flickDeceleration: 4000
                    maximumFlickVelocity: 200

                    Item {
                        id: volumeColumn
                        objectName: "volumeColumn"
                        width: volumeScroll.width
                        height: Math.max(volumeScroll.height, volumeScroll.contentHeight)

                        // Output devices. Tapping a row makes it the default sink.
                        BarAudioDeviceList {
                            id: outputDeviceList
                            objectName: "outputDeviceList"
                            width: parent.width
                            y: 0
                            x: volumeContent.tabX("output")
                            opacity: volumeContent.tabOpacity("output")
                            sectionTitle: Services.Tr.q("popup.audio.output")
                            showHeader: false
                            maxVisibleRows: 0
                            sectionVisible: true
                            visible: volumeContent.tabVisible("output")
                            enabled: volumeContent.activeTab === "output"
                            devices: root.audioSinks
                            currentDevice: root.defaultAudioSinkNode
                            emptyText: Services.Tr.q("popup.audio.noOutputDevices")
                            onDeviceActivated: function (device) { root.handleAudioSink(device) }
                        }

                        // Input devices, same component so the two pickers cannot
                        // drift apart in row metrics or selection treatment.
                        BarAudioDeviceList {
                            id: inputDeviceList
                            objectName: "inputDeviceList"
                            width: parent.width
                            y: 0
                            x: volumeContent.tabX("input")
                            opacity: volumeContent.tabOpacity("input")
                            sectionTitle: Services.Tr.q("popup.audio.input")
                            showHeader: false
                            maxVisibleRows: 0
                            sectionVisible: true
                            visible: volumeContent.tabVisible("input")
                            enabled: volumeContent.activeTab === "input"
                            devices: root.audioSources
                            currentDevice: root.defaultAudioSourceNode
                            emptyText: Services.Tr.q("popup.audio.noInputDevices")
                            onDeviceActivated: function (device) { root.handleAudioSource(device) }
                        }

                        // Per-application mixer: level, mute and output route.
                        BarAudioMixer {
                            id: audioMixer
                            objectName: "audioMixer"
                            width: parent.width
                            y: 0
                            x: volumeContent.tabX("apps")
                            opacity: volumeContent.tabOpacity("apps")
                            showHeader: false
                            maxVisibleRows: 0
                            visible: volumeContent.tabVisible("apps")
                            enabled: volumeContent.activeTab === "apps"
                            streams: root.audioStreams
                            sinks: root.audioSinks
                            defaultSink: root.defaultAudioSinkNode
                            appNameOf: function (stream) { return root.streamAppName(stream) }
                            mediaNameOf: function (stream) { return root.streamMediaName(stream) }
                            levelOf: function (stream) { return root.streamLevel(stream) }
                            mutedOf: function (stream) { return root.streamMuted(stream) }
                            routeLabelOf: function (stream) { return root.streamRouteLabel(stream) }
                            streamVolumeSink: function (stream, value) { root.setStreamVolume(stream, value) }
                            streamMuteSink: function (stream) { root.toggleStreamMute(stream) }
                            routeMoveSink: function (stream, sink) { root.moveStreamToSink(stream, sink) }
                        }
                    }
                }
            }
        }

        // Brightness content reuses the same settings slider card without mute.
        Item {
            id: brightnessContent
            objectName: "brightnessContent"
            width: parent.width
            height: brightnessSlider.height
            visible: root.actionKind === "brightness"

            BarPopupSlider {
                id: brightnessSlider
                objectName: "brightnessSlider"
                width: parent.width
                value: root.brightnessValue
                muted: false
                label: Services.Tr.q("widget.brightness")
                showMute: false
                onValueCommitted: function(v) { root.handleBrightnessValue(v) }
            }
        }

        // Clock content: live rolling HH:MM:SS plus the month calendar.
        // The card ticks on its own timer; reset the viewed month on open
        // so every hover starts at today like the old popup did.
        Item {
            id: clockContent
            objectName: "clockContent"
            width: parent.width
            height: clockPopup.height
            visible: root.actionKind === "clock"
            onVisibleChanged: {
                if (visible)
                    clockPopup.resetView()
            }

            ClockWidgets.ClockPopupContent {
                id: clockPopup
                objectName: "clockPopup"
                width: parent.width
            }
        }

        // Media content: large cover left, title/artist plus icon transport
        // right, draggable progress and spectrum along the bottom.
        Item {
            id: mediaContent
            objectName: "mediaContent"
            width: parent.width
            height: mediaColumn.height + 16
            visible: root.actionKind === "media"

            // Scrub preview while dragging so the fill tracks the pointer
            // instead of lagging one service round-trip behind.
            property bool scrubbing: false
            property real scrubValue: 0
            readonly property real effectiveProgress:
                mediaContent.scrubbing ? mediaContent.scrubValue : root.mediaProgress

            // Card hosts the whole media surface.
            Rectangle {
                objectName: "mediaCard"
                anchors.fill: parent
                radius: 6
                color: mediaCardHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
            }
            HoverHandler { id: mediaCardHover; blocking: false }

            Column {
                id: mediaColumn
                objectName: "mediaColumn"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 8
                spacing: 8

                // Top: 14-degree slanted cover art beside track identity and spectrum.
                Row {
                    width: parent.width
                    spacing: 10

                    // Slanted parallelogram cover art echoing the S1 top bar's Media pill.
                    Item {
                        id: mediaCoverFrame
                        objectName: "mediaCoverFrame"
                        readonly property int coverHeight: 100
                        readonly property int slantDx: Math.round(coverHeight * Math.abs(LazerTheme.barSlantShear))
                        readonly property string maskUrl: {
                            var w = width
                            var h = height
                            var dx = slantDx
                            var pts = dx + ",0 " + w + ",0 " + (w - dx) + "," + h + " 0," + h
                            return "data:image/svg+xml;utf8," + encodeURIComponent(
                                '<svg xmlns="http://www.w3.org/2000/svg" width="' + w + '" height="' + h
                                + '" viewBox="0 0 ' + w + ' ' + h + '"><polygon points="' + pts + '" fill="#ffffff"/></svg>')
                        }
                        width: coverHeight + slantDx
                        height: coverHeight

                        // Slanted track placeholder behind/without artwork.
                        Rectangle {
                            id: mediaCoverBackdrop
                            x: mediaCoverFrame.slantDx / 2
                            width: mediaCoverFrame.coverHeight
                            height: mediaCoverFrame.coverHeight
                            radius: 0
                            antialiasing: true
                            color: LazerTheme.settingsTrack
                            transform: Matrix4x4 {
                                matrix: Qt.matrix4x4(
                                    1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * mediaCoverBackdrop.height / 2,
                                    0, 1, 0, 0,
                                    0, 0, 1, 0,
                                    0, 0, 0, 1)
                            }
                        }

                        Image {
                            id: mediaCoverImage
                            objectName: "mediaCoverImage"
                            anchors.fill: parent
                            source: root.mediaArtUrl
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            visible: false
                            readonly property bool hasArt: root.mediaArtUrl !== "" && status !== Image.Error
                        }

                        Image {
                            id: mediaCoverMask
                            anchors.fill: parent
                            source: mediaCoverFrame.maskUrl
                            sourceSize: Qt.size(mediaCoverFrame.width, mediaCoverFrame.height)
                            visible: false
                            smooth: true
                        }

                        OpacityMask {
                            anchors.fill: parent
                            source: mediaCoverImage
                            maskSource: mediaCoverMask
                            visible: mediaCoverImage.hasArt
                            opacity: visible ? 1 : 0

                            Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
                        }

                        Text {
                            objectName: "mediaCoverFallback"
                            anchors.centerIn: parent
                            text: "\u266B"
                            visible: !mediaCoverImage.hasArt
                            color: LazerTheme.textMuted
                            font.pixelSize: 32
                        }
                    }

                    // Track identity over the spectrum; transport controls
                    // live in the bottom row under the progress bar.
                    Item {
                        width: parent.width - mediaCoverFrame.width - 10
                        height: mediaCoverFrame.height

                        Text {
                            id: mediaTitleItem
                            objectName: "mediaTitleText"
                            width: parent.width
                            text: root.mediaTitle !== "" ? root.mediaTitle : Services.Tr.q("popup.media.unknownTitle")
                            color: LazerTheme.textPrimary
                            font.pixelSize: 13
                            font.bold: true
                            elide: Text.ElideRight
                            maximumLineCount: 2
                            wrapMode: Text.NoWrap
                        }

                        Text {
                            objectName: "mediaArtistText"
                            anchors.top: mediaTitleItem.bottom
                            anchors.topMargin: 2
                            width: parent.width
                            text: root.mediaArtist !== "" ? root.mediaArtist : Services.Tr.q("popup.media.unknownArtist")
                            color: LazerTheme.textMuted
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            maximumLineCount: 1
                            wrapMode: Text.NoWrap
                        }

                        // Spectrum fills the cover's right flank instead of
                        // costing a full strip between cover and progress.
                        DockzoneSpectrum {
                            id: mediaSpectrum
                            objectName: "mediaSpectrum"
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 40
                            values: root.mediaSpectrumValues
                            barColor: LazerTheme.lightScheme
                                ? Qt.rgba(LazerTheme.accentColor.r, LazerTheme.accentColor.g,
                                    LazerTheme.accentColor.b, 0.58)
                                : LazerTheme.accentColor
                            waveColor: LazerTheme.flashWash
                            waveStrength: LazerTheme.lightScheme ? 1.0 : 0.55
                            waveDuration: root.mediaSpectrumWaveDuration
                        }
                    }
                }

                // Draggable seek bar with a generous hit area.
                Item {
                    id: mediaSeekArea
                    objectName: "mediaSeekArea"
                    width: parent.width
                    height: 20
                    enabled: root.mediaCanSeek

                    function seekFromX(x) {
                        var ratio = Math.max(0, Math.min(1, Number(x) / Math.max(1, width)))
                        if (!isFinite(ratio))
                            return
                        mediaContent.scrubbing = true
                        mediaContent.scrubValue = ratio
                    }

                    Rectangle {
                        objectName: "mediaProgressTrack"
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width
                        height: 4
                        radius: 2
                        antialiasing: true
                        color: Qt.rgba(1, 1, 1, 0.14)
                        clip: true

                        Rectangle {
                            objectName: "mediaProgressFill"
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: parent.width * mediaContent.effectiveProgress
                            radius: 2
                            color: LazerTheme.accentColor

                            Behavior on width {
                                enabled: !MotionTokens.reducedMotion && !mediaContent.scrubbing
                                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuad }
                            }
                        }
                    }

                    // Crisp 14-degree slanted playhead marker.
                    Rectangle {
                        id: mediaProgressThumb
                        objectName: "mediaProgressThumb"
                        width: 4
                        height: 12
                        radius: 2
                        antialiasing: true
                        x: Math.max(2, Math.min(mediaSeekArea.width - width - 2,
                            mediaSeekArea.width * mediaContent.effectiveProgress - width / 2))
                        anchors.verticalCenter: parent.verticalCenter
                        color: LazerTheme.settingsSliderThumb
                        visible: root.mediaCanSeek
                        transform: Matrix4x4 {
                            matrix: Qt.matrix4x4(
                                1, LazerTheme.barSlantShear, 0, -LazerTheme.barSlantShear * mediaProgressThumb.height / 2,
                                0, 1, 0, 0,
                                0, 0, 1, 0,
                                0, 0, 0, 1)
                        }
                    }

                    MouseArea {
                        objectName: "mediaProgressTap"
                        anchors.fill: parent
                        enabled: root.mediaCanSeek
                        hoverEnabled: true
                        cursorShape: root.mediaCanSeek ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onPressed: mouse => mediaSeekArea.seekFromX(mouse.x)
                        onPositionChanged: mouse => {
                            if (pressed)
                                mediaSeekArea.seekFromX(mouse.x)
                        }
                        onReleased: mouse => {
                            mediaSeekArea.seekFromX(mouse.x)
                            root.handleMediaSeek(mediaContent.scrubValue)
                            mediaContent.scrubbing = false
                        }
                    }
                }

                // Bottom row: current/total time with icon transport between.
                Item {
                    width: parent.width
                    height: 32

                    Text {
                        objectName: "mediaPositionText"
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.formatMediaTime(
                            mediaContent.scrubbing
                                ? mediaContent.scrubValue * root.mediaLengthMs
                                : root.mediaPositionMs)
                        color: LazerTheme.textMuted
                        font.pixelSize: 10
                    }

                    Text {
                        objectName: "mediaLengthText"
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.formatMediaTime(root.mediaLengthMs)
                        color: LazerTheme.textMuted
                        font.pixelSize: 10
                    }

                    // Sharp icon transport buttons.
                    Row {
                        anchors.centerIn: parent
                        spacing: 6

                        IconButton {
                            id: mediaPrevButton
                            objectName: "mediaPrevButton"
                            implicitWidth: 34
                            implicitHeight: 28
                            width: 34
                            height: 28
                            source: Qt.resolvedUrl("../lazerbar/icons/previous.svg")
                            accessibleName: Services.Tr.q("popup.media.previousTrack")
                            onClicked: root.handleMediaPrevious()
                        }

                        IconButton {
                            id: mediaPlayPauseButton
                            objectName: "mediaPlayPauseButton"
                            active: root.mediaPlaying
                            activeColor: LazerTheme.accentColor
                            implicitWidth: 34
                            implicitHeight: 28
                            width: 34
                            height: 28
                            source: root.mediaPlaying
                                ? Qt.resolvedUrl("../lazerbar/icons/pause.svg")
                                : Qt.resolvedUrl("../lazerbar/icons/play.svg")
                            accessibleName: root.mediaPlaying ? Services.Tr.q("popup.media.pause") : Services.Tr.q("popup.media.play")
                            onClicked: root.handleMediaPlayPause()
                        }

                        IconButton {
                            id: mediaNextButton
                            objectName: "mediaNextButton"
                            implicitWidth: 34
                            implicitHeight: 28
                            width: 34
                            height: 28
                            source: Qt.resolvedUrl("../lazerbar/icons/next.svg")
                            accessibleName: Services.Tr.q("popup.media.nextTrack")
                            onClicked: root.handleMediaNext()
                        }
                    }
                }

                // Sources: every MPRIS player, so a second media can take the
                // surface and the transport from the one on screen.
                Column {
                    id: mediaSourcesColumn
                    objectName: "mediaSourcesColumn"
                    width: parent.width
                    spacing: 2
                    visible: mediaSourcesRepeater.count > 1

                    Repeater {
                        id: mediaSourcesRepeater
                        model: root.mediaSourcePlayers

                        // One switchable source: player identity and its track.
                        Rectangle {
                            id: mediaSourceRow
                            required property var modelData
                            objectName: "mediaSourceRow"
                            readonly property string sourceKey: root.mediaPlayerKey(mediaSourceRow.modelData)
                            readonly property string sourceEntry: root.mediaPlayerEntry(mediaSourceRow.modelData)
                            readonly property bool sourceActive: sourceKey !== ""
                                && sourceKey === root.mediaActivePlayerKey
                            readonly property bool sourcePinned: sourceEntry !== ""
                                && sourceEntry === root.mediaPinnedSource
                            width: mediaSourcesColumn.width
                            height: 26
                            radius: 6
                            clip: true
                            color: sourceActive
                                ? LazerTheme.settingsSelected
                                : (sourceHover.hovered ? LazerTheme.hoverFill
                                    : LazerTheme.shade(LazerTheme.hoverFill, 0))

                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                            // Click face: the row minus its pin control, so
                            // pinning never doubles as selecting.
                            Item {
                                id: mediaSourceFace
                                anchors.left: parent.left
                                anchors.right: mediaSourcePin.left
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom

                                TapHandler {
                                    objectName: "mediaSourceTap"
                                    gesturePolicy: TapHandler.ReleaseWithinBounds
                                    onTapped: {
                                        mediaSourceFlash.restart()
                                        root.handleMediaSourceSelect(mediaSourceRow.sourceKey)
                                    }
                                }
                            }

                            Text {
                                id: mediaSourceName
                                anchors.left: parent.left
                                anchors.leftMargin: 13
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.min(parent.width * 0.4, 128)
                                text: mediaSourceRow.modelData.identity
                                    || mediaSourceRow.modelData.desktopEntry || ""
                                color: LazerTheme.textPrimary
                                font.pixelSize: 11
                                font.bold: true
                                elide: Text.ElideRight
                                maximumLineCount: 1
                                wrapMode: Text.NoWrap
                            }

                            Text {
                                anchors.left: mediaSourceName.right
                                anchors.leftMargin: 8
                                anchors.right: mediaSourcePin.left
                                anchors.rightMargin: 6
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.mediaSourceSummary(mediaSourceRow.modelData)
                                color: LazerTheme.textMuted
                                font.pixelSize: 10
                                elide: Text.ElideRight
                                maximumLineCount: 1
                                wrapMode: Text.NoWrap
                            }

                            // Pin control: keeps this app on front when other
                            // media starts, and releases it again.
                            IconButton {
                                id: mediaSourcePin
                                objectName: "mediaSourcePin"
                                anchors.right: parent.right
                                anchors.rightMargin: 2
                                anchors.verticalCenter: parent.verticalCenter
                                implicitWidth: 24
                                implicitHeight: 24
                                width: 24
                                height: 24
                                source: Qt.resolvedUrl("../lazerbar/icons/pin.svg")
                                active: mediaSourceRow.sourcePinned
                                activeColor: LazerTheme.settingsAccent
                                accessibleName: mediaSourceRow.sourcePinned
                                    ? Services.Tr.q("popup.media.unpinSource")
                                    : Services.Tr.q("popup.media.pinSource")
                                onClicked: root.handleMediaSourcePin(mediaSourceRow.sourceKey)
                            }

                            ClickFlash {
                                id: mediaSourceFlash
                                anchors.fill: parent
                                radius: mediaSourceRow.radius
                                surfaceColor: LazerTheme.settingsCard
                            }

                            HoverHandler { id: sourceHover }
                        }
                    }
                }
            }

            // Beat-driven wavefront sweeps the popup spectrum like the pill.
            Connections {
                target: root.mediaSpectrumService
                ignoreUnknownSignals: true
                function onBeat() { mediaSpectrum.triggerWave() }
            }
        }

        // Notifications content: DND toggle and clear.
        Item {
            id: notificationsContent
            objectName: "notificationsContent"
            width: parent.width
            height: notificationsColumn.height
            visible: root.actionKind === "notifications"

            // The DND row's own list gap separates it from the clear button.
            Column {
                id: notificationsColumn
                width: parent.width
                spacing: 0

                // DND is the volume mute row: a settings card with the toggle
                // on the right; the label names the setting, not its state.
                LazerSettingsRow {
                    id: dndRow
                    objectName: "notificationDndRow"
                    width: parent.width
                    labelText: Services.Tr.q("settings.dnd")
                    currentValue: root.notificationDnd

                    LazerSettingsToggle {
                        id: dndToggle
                        objectName: "notificationDndButton"
                        checked: root.notificationDnd
                        onToggled: root.handleToggleDnd()
                    }
                }

                // Clear is a settings action button under the DND card.
                LazerSettingsActionButton {
                    objectName: "notificationClearButton"
                    width: parent.width
                    iconSource: Qt.resolvedUrl("../lazerbar/icons/check.svg")
                    labelText: Services.Tr.q("common.clearNotifications")
                    onActivated: root.handleClearNotifications()
                }
            }
        }

        // Battery content: percentage, power metrics, state, and level bar.
        Item {
            id: batteryContent
            objectName: "batteryContent"
            width: parent.width
            height: lidRow.y + lidRow.height
            visible: root.actionKind === "battery"

            readonly property color statusColor: root.batteryChargeMode
                ? LazerTheme.barPowerAccent
                : (root.batteryAttention ? LazerTheme.errorColor : LazerTheme.accentColor)
            readonly property bool showRateRow: !(root.batteryFull && root.batteryChargeRate <= 0)
            // A full pack has no time-to-full left to estimate.
            readonly property bool showTimeRow: !root.batteryFull
            readonly property bool showTelemetryRows: showRateRow || showTimeRow
            readonly property string monoFamily: Services.SettingsService.monoFontFamily
            readonly property real monoScale: Services.SettingsService.monoFontScale

            // Static telemetry card holding the readout, level bar, and power estimates.
            Rectangle {
                id: batteryCard
                objectName: "batteryCard"
                width: parent.width
                height: batteryCardColumn.implicitHeight + 24
                radius: 6
                color: LazerTheme.settingsCard

                Column {
                    id: batteryCardColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 12
                    spacing: 10

                    // Primary percentage on the left, state anchor on the right.
                    Item {
                        width: parent.width
                        height: 28

                        Text {
                            objectName: "batteryPctText"
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            text: root.batteryReady ? root.batteryPct + "%" : "—"
                            color: root.batteryChargeMode ? LazerTheme.barPowerAccent
                                : (root.batteryAttention ? LazerTheme.errorColor : LazerTheme.textPrimary)
                            font.family: batteryContent.monoFamily
                            font.pixelSize: Math.round(24 * batteryContent.monoScale)
                            font.bold: true

                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }

                        // Status mark and label share the right anchor.
                        Row {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 6

                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: !root.batteryFull
                                width: 3
                                height: 11
                                radius: 1.5
                                color: batteryContent.statusColor
                                opacity: root.batteryReady ? 1 : 0.4

                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                Behavior on opacity { NumberAnimation { duration: MotionTokens.fast } }
                            }

                            Text {
                                objectName: "batteryStateText"
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.batteryStateText
                                color: root.batteryChargeMode ? LazerTheme.barPowerAccent
                                    : (root.batteryAttention ? LazerTheme.errorColor : LazerTheme.textMuted)
                                font.pixelSize: 11
                                font.weight: Font.DemiBold

                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }
                        }
                    }

                    // Charge level bar on the theme track token so light and dark both read.
                    Rectangle {
                        objectName: "batteryLevelTrack"
                        width: parent.width
                        height: 6
                        radius: 3
                        antialiasing: true
                        color: LazerTheme.settingsTrack
                        clip: true

                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                        Rectangle {
                            objectName: "batteryLevelFill"
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: parent.width * root.batteryLevel
                            radius: 3
                            color: batteryContent.statusColor

                            Behavior on width {
                                enabled: !MotionTokens.reducedMotion
                                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                            }
                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }
                    }

                    // Subtle divider between the level overview and live telemetry rows.
                    Rectangle {
                        width: parent.width
                        height: batteryContent.showTelemetryRows ? 1 : 0
                        visible: batteryContent.showTelemetryRows
                        color: LazerTheme.divider
                        opacity: 0.7
                    }

                    // Compact monospace telemetry rows.
                    Column {
                        width: parent.width
                        visible: batteryContent.showTelemetryRows
                        spacing: 4

                        Item {
                            id: batteryRateRow
                            objectName: "batteryRateRow"
                            width: parent.width
                            height: batteryContent.showRateRow ? 16 : 0
                            visible: batteryContent.showRateRow

                            Text {
                                objectName: "batteryRateLabelText"
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.batteryRateLabel
                                color: LazerTheme.textMuted
                                font.pixelSize: 10
                            }

                            Text {
                                objectName: "batteryRateValueText"
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.batteryReady ? root.batteryRateText : "—"
                                color: LazerTheme.textPrimary
                                font.family: batteryContent.monoFamily
                                font.pixelSize: Math.round(10 * batteryContent.monoScale)
                            }
                        }

                        Item {
                            id: batteryTimeRow
                            objectName: "batteryTimeRow"
                            width: parent.width
                            height: batteryContent.showTimeRow ? 16 : 0
                            visible: batteryContent.showTimeRow

                            Text {
                                objectName: "batteryTimeLabelText"
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.batteryTimeLabel
                                color: LazerTheme.textMuted
                                font.pixelSize: 10
                            }

                            Text {
                                objectName: "batteryTimeValueText"
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: root.batteryReady ? root.batteryTimeText : "—"
                                color: LazerTheme.textPrimary
                                font.family: batteryContent.monoFamily
                                font.pixelSize: Math.round(10 * batteryContent.monoScale)
                            }
                        }
                    }
                }
            }

            // Lid policy: two lines, because the switch's promise and its price
            // are different facts - the system stays awake, and only the screen
            // goes dark - and the settings row has room for one of them. Not a
            // LazerSettingsRow for that reason, but the same card, radius, hover
            // edge and capsule, so it still reads as a setting.
            Rectangle {
                id: lidRow
                objectName: "batteryLidRow"
                anchors.top: batteryCard.bottom
                anchors.topMargin: 8
                width: parent.width
                height: 48
                radius: 6
                color: lidRowHover.hovered ? LazerTheme.settingsCardHover : LazerTheme.settingsCard
                opacity: Services.LidService.available ? 1 : MotionTokens.disabledOpacity
                border.width: lidRowHover.hovered && Services.LidService.available ? 1.5 : 0
                border.color: LazerTheme.settingsAccent

                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                Behavior on border.width { NumberAnimation { duration: MotionTokens.fast } }
                Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }
                HoverHandler { id: lidRowHover; blocking: false }

                Column {
                    anchors.left: parent.left
                    anchors.leftMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(0, parent.width - 12 - 12 - lidToggle.width - 12)
                    spacing: 1

                    Text {
                        id: lidRowTitle
                        width: parent.width
                        text: Services.Tr.q("popup.battery.keepAwake")
                        color: LazerTheme.textPrimary
                        font.pixelSize: 12
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }

                    Text {
                        width: parent.width
                        text: Services.Tr.q("popup.battery.lidScreenOff")
                        color: LazerTheme.textMuted
                        font.pixelSize: 10
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }
                }

                LazerSettingsToggle {
                    id: lidToggle
                    objectName: "batteryLidToggle"
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    checked: Services.LidService.enabled
                    enabled: Services.LidService.available
                    accessibleName: Services.Tr.q("popup.battery.keepAwake")
                    onToggled: function(value) { Services.LidService.setEnabled(value) }
                }
            }
        }

        // Bluetooth content: power toggle with a smoothly expanding device
        // drawer. Inside the drawer, segmented Paired/Nearby tabs swap pages
        // the same way the volume panel's Output/Input/Apps tabs do, so nothing
        // escapes the popup surface.
        Item {
            id: bluetoothContent
            objectName: "bluetoothContent"
            width: parent.width
            height: btBodyDrawer.y + btBodyDrawer.height
            visible: root.actionKind === "bluetooth"

            onVisibleChanged: {
                if (!visible)
                    bluetoothContent.resetBtTabImmediate()
            }

            // Segmented tabs, the volume panel's Output/Input/Apps shape:
            // "devices" lists paired/connected first, "nearby" is pairable
            // discoveries only. One slide clock drives page x/opacity and the
            // page-host height interpolation together.
            property string activeBtTab: "devices"
            property string _outgoingBtTab: ""
            property real _btTabFromHeight: 0
            property bool _btTabSwapActive: false
            property real btTabSlideProgress: 1
            property int btTabSlideSign: 1
            readonly property real btTabSlideDistance: Math.max(btPageHost.width, 260)
            readonly property int activeBtTabIndex: bluetoothContent.btTabIndexOf(bluetoothContent.activeBtTab)
            readonly property var btTabModel: [
                { key: "devices", label: Services.Tr.q("popup.bluetooth.pairedDevices"), count: root.btPairedDeviceCount, icon: root.sectionIconUrl("bluetooth", "paired") },
                { key: "nearby", label: Services.Tr.q("popup.bluetooth.nearbyDevices"), count: root.btNearbyDeviceList.length, icon: root.sectionIconUrl("bluetooth", "nearby") }
            ]

            function btTabIndexOf(key) {
                return key === "nearby" ? 1 : 0
            }

            function btTabContentHeight(key) {
                return key === "nearby" ? btNearbyColumn.implicitHeight : btMainColumn.implicitHeight
            }

            readonly property real activeBtTabHeight: bluetoothContent.btTabContentHeight(bluetoothContent.activeBtTab)
            readonly property real btPageClipHeight: !bluetoothContent._btTabSwapActive
                ? bluetoothContent.activeBtTabHeight
                : bluetoothContent._btTabFromHeight
                    + (bluetoothContent.activeBtTabHeight - bluetoothContent._btTabFromHeight) * bluetoothContent.btTabSlideProgress

            function btTabVisible(key) {
                return bluetoothContent.activeBtTab === key || bluetoothContent._outgoingBtTab === key
            }

            function btTabX(key) {
                if (bluetoothContent.activeBtTab === key)
                    return bluetoothContent.btTabSlideSign * bluetoothContent.btTabSlideDistance * (1 - bluetoothContent.btTabSlideProgress)
                if (bluetoothContent._outgoingBtTab === key)
                    return -bluetoothContent.btTabSlideSign * bluetoothContent.btTabSlideDistance * bluetoothContent.btTabSlideProgress
                return 0
            }

            function btTabOpacity(key) {
                if (bluetoothContent.activeBtTab === key)
                    return bluetoothContent.btTabSlideProgress
                if (bluetoothContent._outgoingBtTab === key)
                    return 1 - bluetoothContent.btTabSlideProgress
                return 0
            }

            function switchBtTab(nextKey) {
                if (nextKey === bluetoothContent.activeBtTab && bluetoothContent._outgoingBtTab === "")
                    return
                if (bluetoothContent.btTabSlideProgress < 1) {
                    btTabMotion.stop()
                    bluetoothContent.btTabSlideProgress = 1
                }
                bluetoothContent._btTabFromHeight = bluetoothContent.btPageClipHeight
                bluetoothContent.btTabSlideSign = bluetoothContent.btTabIndexOf(nextKey) >= bluetoothContent.btTabIndexOf(bluetoothContent.activeBtTab) ? 1 : -1
                if (nextKey === "nearby" && !root.btScanning)
                    root.handleBluetoothRescan()
                if (MotionTokens.reducedMotion) {
                    bluetoothContent._btTabSwapActive = false
                    bluetoothContent._outgoingBtTab = ""
                    bluetoothContent.activeBtTab = nextKey
                    bluetoothContent.btTabSlideProgress = 1
                    return
                }
                bluetoothContent._btTabSwapActive = true
                bluetoothContent.btTabSlideProgress = 0
                bluetoothContent._outgoingBtTab = bluetoothContent.activeBtTab
                bluetoothContent.activeBtTab = nextKey
                btTabMotion.restart()
            }

            function resetBtTabImmediate() {
                btTabMotion.stop()
                bluetoothContent._outgoingBtTab = ""
                bluetoothContent._btTabSwapActive = false
                bluetoothContent.activeBtTab = "devices"
                bluetoothContent.btTabSlideProgress = 1
            }

            LazerSettingsRow {
                id: btPowerRow
                objectName: "btPowerRow"
                width: parent.width
                labelText: Services.Tr.q("widget.bluetooth")
                currentValue: root.btEnabled

                LazerSettingsToggle {
                    id: btPowerToggle
                    objectName: "btPowerToggle"
                    checked: root.btEnabled
                    onToggled: function(next) { root.handleBluetoothPower(next) }
                }
            }

            Text {
                id: btNoAdapterText
                width: parent.width
                y: btPowerRow.height + 8
                height: visible ? implicitHeight : 0
                horizontalAlignment: Text.AlignHCenter
                visible: !root.btAvailable
                text: Services.Tr.q("cc.bluetooth.noAdapter")
                color: LazerTheme.textMuted
                font.pixelSize: 11
            }

            // Clipped drawer smoothly expands and collapses when Bluetooth turns on/off
            // or when scanned devices arrive.
            Item {
                id: btBodyDrawer
                objectName: "btBodyDrawer"
                width: parent.width
                y: btPowerRow.height + (btNoAdapterText.visible ? btNoAdapterText.height + 8 : 0)
                readonly property bool open: root.btAvailable && root.btEnabled
                readonly property real targetHeight: open ? btPageHost.y + btPageHost.height : 0

                onOpenChanged: {
                    if (!open)
                        bluetoothContent.resetBtTabImmediate()
                }
                height: targetHeight
                visible: open || height > 0.5
                clip: true

                // Tab swaps drive the height off the slide clock directly; the
                // drawer Behavior only owns open/close and list growth.
                Behavior on height {
                    enabled: !MotionTokens.reducedMotion && !bluetoothContent._btTabSwapActive
                    NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                }

                // Segmented tab bar: Paired devices / Nearby, with the sliding
                // accent strip marking the active tab, as on the volume panel.
                Item {
                    id: btTabBar
                    objectName: "btTabBar"
                    y: 8
                    width: parent.width
                    height: 30
                    opacity: btBodyDrawer.targetHeight > 0
                        ? Math.min(1, btBodyDrawer.height / Math.min(btBodyDrawer.targetHeight, 48))
                        : Math.min(1, btBodyDrawer.height / 48)
                    readonly property real tabWidth: width / 2

                    // Bottom hairline separating tabs from the active list.
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: LazerTheme.divider
                        opacity: 0.7
                    }

                    Repeater {
                        model: bluetoothContent.btTabModel

                        delegate: Item {
                            id: btTab

                            required property var modelData
                            required property int index

                            readonly property bool selected: bluetoothContent.activeBtTab === modelData.key

                            objectName: "btTab_" + modelData.key
                            x: index * btTabBar.tabWidth
                            width: btTabBar.tabWidth
                            height: btTabBar.height

                            // Square hover wash under inactive tabs.
                            Rectangle {
                                anchors.fill: parent
                                radius: 0
                                color: btTabHover.hovered && !btTab.selected
                                    ? LazerTheme.settingsRowHover
                                    : LazerTheme.shade(LazerTheme.settingsRowHover, 0)

                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }

                            Row {
                                anchors.centerIn: parent
                                spacing: 4

                                BarIcon {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 14
                                    height: 14
                                    source: btTab.modelData.icon
                                    tint: btTab.selected || btTabHover.hovered ? LazerTheme.accentColor : LazerTheme.textMuted
                                }

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: btTab.modelData.label
                                    color: btTab.selected || btTabHover.hovered
                                        ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                                    font.pixelSize: 11
                                    font.bold: btTab.selected

                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: btTab.modelData.count > 0
                                    text: String(btTab.modelData.count)
                                    color: btTab.selected ? LazerTheme.accentColor : LazerTheme.textMuted
                                    font.family: Services.SettingsService.monoFontFamily
                                    font.pixelSize: Math.round(10 * Services.SettingsService.monoFontScale)
                                    font.bold: btTab.selected

                                    Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                                }
                            }

                            ClickFlash {
                                id: btTabFlash
                                anchors.fill: parent
                                radius: 0
                                surfaceColor: LazerTheme.popupBackground
                            }

                            HoverHandler { id: btTabHover }
                            TapHandler {
                                onTapped: {
                                    btTabFlash.restart()
                                    bluetoothContent.switchBtTab(btTab.modelData.key)
                                }
                            }
                        }
                    }

                    // Sliding accent strip marking the active tab.
                    Rectangle {
                        id: btTabIndicator
                        objectName: "btTabIndicator"
                        y: btTabBar.height - height
                        x: bluetoothContent.activeBtTabIndex * btTabBar.tabWidth + 10
                        width: Math.max(16, btTabBar.tabWidth - 20)
                        height: LazerTheme.barIndicatorHeight
                        radius: LazerTheme.barIndicatorRadius
                        color: LazerTheme.accentColor

                        Behavior on x {
                            enabled: !MotionTokens.reducedMotion
                            NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                        }
                    }
                }

                // Page host: one page at a time, height following the slide clock.
                Item {
                    id: btPageHost
                    objectName: "btPageHost"
                    y: btTabBar.y + btTabBar.height + 8
                    width: parent.width
                    height: bluetoothContent.btPageClipHeight
                    clip: true
                    opacity: btBodyDrawer.targetHeight > 0
                        ? Math.min(1, btBodyDrawer.height / Math.min(btBodyDrawer.targetHeight, 48))
                        : Math.min(1, btBodyDrawer.height / 48)

                    NumberAnimation {
                        id: btTabMotion
                        target: bluetoothContent
                        property: "btTabSlideProgress"
                        from: 0
                        to: 1
                        duration: MotionTokens.reducedMotion ? 0 : MotionTokens.slow
                        easing.type: Easing.OutCubic
                        onFinished: {
                            if (bluetoothContent.btTabSlideProgress >= 1) {
                                bluetoothContent._outgoingBtTab = ""
                                bluetoothContent._btTabSwapActive = false
                            }
                        }
                    }

                    // Devices page: paired/connected list and rescan foot.
                    Item {
                        id: btMainPage
                        objectName: "btMainPage"
                        width: btPageHost.width
                        height: btMainColumn.implicitHeight
                        x: bluetoothContent.btTabX("devices")
                        opacity: bluetoothContent.btTabOpacity("devices")
                        visible: bluetoothContent.btTabVisible("devices")
                        enabled: bluetoothContent.activeBtTab === "devices"

                        Column {
                            id: btMainColumn
                            objectName: "btColumn"
                            width: parent.width
                            spacing: 8

                            // Empty-state line, and a claim about results rather than about
                            // progress: "no devices found" would be a claim about a search
                            // that has not finished, so a live scan states the fact here
                            // instead.
                            Text {
                                objectName: "btEmptyText"
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                visible: root.btAvailable && root.btEnabled
                                    && root.btDeviceList.length === 0
                                text: root.btScanning ? Services.Tr.q("common.scanning") : Services.Tr.q("popup.bluetooth.noDevices")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }

                            Repeater {
                                id: btRepeater
                                model: root.btAvailable && root.btEnabled ? root.btDeviceList : []

                                delegate: LazerSelectableRow {
                                    id: btDeviceRow

                                    required property var modelData
                                    required property int index

                                    objectName: "btDeviceRow" + index
                                    width: btMainColumn.width
                                    height: 36
                                    selected: !!(btDeviceRow.modelData && btDeviceRow.modelData.connected)
                                    labelText: root.btDeviceName(btDeviceRow.modelData)
                                    stateText: root.btDeviceStatus(btDeviceRow.modelData)
                                    stateColor: btDeviceRow.selected ? LazerTheme.settingsAccent : LazerTheme.textMuted
                                    onActivated: root.handleBluetoothDeviceTap(btDeviceRow.modelData)
                                }
                            }

                            // Foot refresh, the same shape and contract as the network
                            // panel's: the list is the content, the refresh action reads as
                            // the foot, and the ring that rides the label is the only
                            // report of scan progress in the panel.
                            LazerSettingsActionButton {
                                objectName: "btRescanButton"
                                width: parent.width
                                visible: root.btAvailable && root.btEnabled
                                iconSource: Qt.resolvedUrl("../lazerbar/icons/search.svg")
                                labelText: root.btScanning ? Services.Tr.q("common.scanning") : Services.Tr.q("common.scanDevices")
                                busy: root.btScanning
                                onActivated: root.handleBluetoothRescan()
                            }
                        }
                    }

                    // Nearby page: pairable list and rescan foot.
                    Item {
                        id: btNearbyPage
                        objectName: "btNearbyPage"
                        width: btPageHost.width
                        height: btNearbyColumn.implicitHeight
                        x: bluetoothContent.btTabX("nearby")
                        opacity: bluetoothContent.btTabOpacity("nearby")
                        visible: bluetoothContent.btTabVisible("nearby")
                        enabled: bluetoothContent.activeBtTab === "nearby"

                        Column {
                            id: btNearbyColumn
                            objectName: "btNearbyColumn"
                            width: parent.width
                            spacing: 8

                            // Same empty-state contract as the main page: a live
                            // scan states progress, a finished one states the result.
                            Text {
                                objectName: "btNearbyEmptyText"
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                visible: root.btAvailable && root.btEnabled
                                    && root.btNearbyDeviceList.length === 0
                                text: root.btScanning ? Services.Tr.q("common.scanning") : Services.Tr.q("popup.bluetooth.noDevices")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }

                            Repeater {
                                id: btNearbyRepeater
                                model: root.btAvailable && root.btEnabled ? root.btNearbyDeviceList.slice(0, 6) : []

                                delegate: LazerSelectableRow {
                                    id: btNearbyRow

                                    required property var modelData
                                    required property int index

                                    objectName: "btNearbyRow" + index
                                    width: btNearbyColumn.width
                                    height: 36
                                    labelText: root.btDeviceName(btNearbyRow.modelData)
                                    stateText: root.btDeviceStatus(btNearbyRow.modelData)
                                    stateColor: LazerTheme.textMuted
                                    onActivated: root.handleBluetoothDeviceTap(btNearbyRow.modelData)
                                }
                            }

                            LazerSettingsActionButton {
                                objectName: "btNearbyRescanButton"
                                width: parent.width
                                visible: root.btAvailable && root.btEnabled
                                iconSource: Qt.resolvedUrl("../lazerbar/icons/search.svg")
                                labelText: root.btScanning ? Services.Tr.q("common.scanning") : Services.Tr.q("common.scanDevices")
                                busy: root.btScanning
                                onActivated: root.handleBluetoothRescan()
                            }
                        }
                    }
                }
            }
        }

        // Network content: redesigned live link card + conditional Wi-Fi / Wired
        // segmented drawer tabs + smooth Wi-Fi list expand/collapse.
        Item {
            id: networkContent
            objectName: "networkContent"
            width: parent.width
            height: networkPageHost.y + networkPageHost.height
            visible: root.actionKind === "network"

            readonly property string monoFamily: Services.SettingsService.monoFontFamily
            readonly property real monoScale: Services.SettingsService.monoFontScale
            readonly property bool hasWired: root.wiredVisibleGroups.length > 0
            property string activeTab: "wifi"
            property string _outgoingTab: ""
            property real _tabFromHeight: 0
            property bool _tabSwapActive: false
            property real tabSlideProgress: 1
            property int tabSlideSign: 1
            readonly property real tabSlideDistance: Math.max(networkPageHost.width, 260)
            readonly property int activeTabIndex: activeTab === "wired" && hasWired ? 1 : 0
            readonly property var tabModel: [
                { key: "wifi", label: Services.Tr.q("popup.network.title"), count: root.wifiEnabled ? root.wifiList.length : 0, icon: root.sectionIconUrl("network", "wifi") },
                { key: "wired", label: Services.Tr.q("common.wired"), count: root.wiredVisibleGroups.length, icon: root.sectionIconUrl("network", "wired") }
            ]

            // Row metrics for the bounded network list.
            readonly property int wifiRowHeight: 36
            readonly property int wifiRowGap: 6
            readonly property int wifiMaxVisibleRows: 5
            readonly property int wifiListContentHeight: root.wifiList.length > 0
                ? root.wifiList.length * wifiRowHeight
                    + (root.wifiList.length - 1) * wifiRowGap
                : 0
            readonly property int wifiListViewportHeight: Math.min(wifiListContentHeight,
                wifiMaxVisibleRows * wifiRowHeight + (wifiMaxVisibleRows - 1) * wifiRowGap)

            readonly property real activeTabHeight: activeTab === "wired" && hasWired
                ? wiredPage.implicitHeight : wifiPage.height
            readonly property real pageClipHeight: !_tabSwapActive
                ? activeTabHeight
                : _tabFromHeight + (activeTabHeight - _tabFromHeight) * tabSlideProgress

            function tabIndexOf(key) { return key === "wired" ? 1 : 0 }
            function tabVisible(key) {
                if (key === "wired" && !hasWired) return false
                return activeTab === key || _outgoingTab === key
            }
            function tabX(key) {
                if (activeTab === key)
                    return tabSlideSign * tabSlideDistance * (1 - tabSlideProgress)
                if (_outgoingTab === key)
                    return -tabSlideSign * tabSlideDistance * tabSlideProgress
                return 0
            }
            function tabOpacity(key) {
                if (activeTab === key) return tabSlideProgress
                if (_outgoingTab === key) return 1 - tabSlideProgress
                return 0
            }
            function switchTab(nextKey) {
                if (nextKey === "wired" && !hasWired) return
                if (nextKey === activeTab && _outgoingTab === "") return
                if (tabSlideProgress < 1) {
                    networkTabMotion.stop()
                    tabSlideProgress = 1
                }
                _tabFromHeight = networkPageHost.height
                tabSlideSign = tabIndexOf(nextKey) >= tabIndexOf(activeTab) ? 1 : -1
                if (MotionTokens.reducedMotion) {
                    _tabSwapActive = false
                    _outgoingTab = ""
                    activeTab = nextKey
                    tabSlideProgress = 1
                    return
                }
                _tabSwapActive = true
                tabSlideProgress = 0
                _outgoingTab = activeTab
                activeTab = nextKey
                networkTabMotion.restart()
            }

            onHasWiredChanged: {
                if (!hasWired && activeTab === "wired") {
                    networkTabMotion.stop()
                    _outgoingTab = ""
                    _tabSwapActive = false
                    tabSlideProgress = 1
                    activeTab = "wifi"
                }
            }
            onVisibleChanged: {
                if (!visible) {
                    networkTabMotion.stop()
                    _outgoingTab = ""
                    _tabSwapActive = false
                    tabSlideProgress = 1
                }
            }

            NumberAnimation {
                id: networkTabMotion
                target: networkContent
                property: "tabSlideProgress"
                from: 0
                to: 1
                duration: MotionTokens.reducedMotion ? 0 : MotionTokens.slow
                easing.type: Easing.OutCubic
                onFinished: {
                    if (networkContent.tabSlideProgress >= 1) {
                        networkContent._outgoingTab = ""
                        networkContent._tabSwapActive = false
                    }
                }
            }

            // Smoothly collapsing/expanding container for the active link's addressing.
            Item {
                id: linkDetailsDrawer
                width: parent.width
                y: 0
                readonly property real targetHeight: root.linkDetailsVisible ? linkDetails.height + 8 : 0
                height: targetHeight
                visible: root.linkDetailsVisible || height > 0.5
                clip: true

                Behavior on height {
                    enabled: !MotionTokens.reducedMotion
                    NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                }

                Rectangle {
                    id: linkDetails
                    objectName: "linkDetails"
                    width: parent.width
                    height: linkDetailsColumn.implicitHeight + 20
                    radius: 6
                    color: LazerTheme.settingsCard
                    opacity: linkDetailsDrawer.targetHeight > 0
                        ? Math.min(1, linkDetailsDrawer.height / Math.min(linkDetailsDrawer.targetHeight, 48))
                        : Math.min(1, linkDetailsDrawer.height / 48)

                    Column {
                        id: linkDetailsColumn
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 6

                        // Interface identity on the left, live link status on the right.
                        Item {
                            width: parent.width
                            height: 16

                            Row {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 6

                                Text {
                                    id: linkDetailsCaption
                                    objectName: "linkDetailsCaption"
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Math.min(implicitWidth, linkDetailsColumn.width - 76)
                                    text: String((root.linkDetails || {}).device || "")
                                    color: LazerTheme.textPrimary
                                    font.family: networkContent.monoFamily
                                    font.pixelSize: Math.round(11 * networkContent.monoScale)
                                    font.bold: true
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                }
                            }

                            // Connected reads as the ethernet icon, not a word.
                            Item {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                width: 14
                                height: 14

                                Image {
                                    id: linkConnectedSource
                                    anchors.fill: parent
                                    source: Qt.resolvedUrl("../lazerbar/icons/ethernet.svg")
                                    fillMode: Image.PreserveAspectFit
                                    visible: false
                                }

                                MultiEffect {
                                    anchors.fill: linkConnectedSource
                                    source: linkConnectedSource
                                    colorization: 1
                                    colorizationColor: LazerTheme.osuGreen
                                }
                            }
                        }

                        Rectangle {
                            width: parent.width
                            height: 1
                            color: LazerTheme.divider
                            opacity: 0.7
                        }

                        // Compact monospace addressing rows matching the battery card contract.
                        Column {
                            width: parent.width
                            spacing: 3

                            Item {
                                id: linkIpRow
                                objectName: "linkIpRow"
                                width: parent.width
                                height: 15

                                Text {
                                    id: linkIpLabelText
                                    objectName: "linkIpLabelText"
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Services.Tr.q("popup.network.ipAddress")
                                    color: LazerTheme.textMuted
                                    font.pixelSize: 10
                                }

                                Text {
                                    objectName: "linkIpValueText"
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: linkIpLabelText.right
                                    anchors.leftMargin: 8
                                    horizontalAlignment: Text.AlignRight
                                    text: String((root.linkDetails || {}).ip4 || "") || "—"
                                    color: LazerTheme.textPrimary
                                    font.family: networkContent.monoFamily
                                    font.pixelSize: Math.round(10 * networkContent.monoScale)
                                    elide: Text.ElideLeft
                                    maximumLineCount: 1
                                }
                            }

                            Item {
                                id: linkGatewayRow
                                objectName: "linkGatewayRow"
                                width: parent.width
                                height: 15

                                Text {
                                    id: linkGatewayLabelText
                                    objectName: "linkGatewayLabelText"
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Services.Tr.q("popup.network.gateway")
                                    color: LazerTheme.textMuted
                                    font.pixelSize: 10
                                }

                                Text {
                                    objectName: "linkGatewayValueText"
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: linkGatewayLabelText.right
                                    anchors.leftMargin: 8
                                    horizontalAlignment: Text.AlignRight
                                    text: String((root.linkDetails || {}).gateway || "") || "—"
                                    color: LazerTheme.textPrimary
                                    font.family: networkContent.monoFamily
                                    font.pixelSize: Math.round(10 * networkContent.monoScale)
                                    elide: Text.ElideLeft
                                    maximumLineCount: 1
                                }
                            }

                            Item {
                                id: linkDnsRow
                                objectName: "linkDnsRow"
                                width: parent.width
                                height: 15

                                Text {
                                    id: linkDnsLabelText
                                    objectName: "linkDnsLabelText"
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: Services.Tr.q("popup.network.dns")
                                    color: LazerTheme.textMuted
                                    font.pixelSize: 10
                                }

                                Text {
                                    objectName: "linkDnsValueText"
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: linkDnsLabelText.right
                                    anchors.leftMargin: 8
                                    horizontalAlignment: Text.AlignRight
                                    text: {
                                        var dns = (root.linkDetails || {}).dns
                                        if (!dns || dns.length === 0)
                                            return "—"
                                        return dns.join(", ")
                                    }
                                    color: LazerTheme.textPrimary
                                    font.family: networkContent.monoFamily
                                    font.pixelSize: Math.round(10 * networkContent.monoScale)
                                    elide: Text.ElideLeft
                                    maximumLineCount: 1
                                }
                            }
                        }
                    }
                }
            }

            // Conditional Wi-Fi / Wired segmented tab bar, hidden when no wired ports exist.
            Item {
                id: networkTabBar
                objectName: "networkTabBar"
                width: parent.width
                y: linkDetailsDrawer.height
                height: networkContent.hasWired ? 30 : 0
                visible: networkContent.hasWired
                readonly property real tabWidth: width / 2

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: LazerTheme.divider
                    opacity: 0.7
                }

                Repeater {
                    model: networkContent.tabModel

                    delegate: Item {
                        id: netTab

                        required property var modelData
                        required property int index

                        readonly property bool selected: networkContent.activeTab === modelData.key

                        objectName: "networkTab_" + modelData.key
                        x: index * networkTabBar.tabWidth
                        width: networkTabBar.tabWidth
                        height: networkTabBar.height

                        Rectangle {
                            anchors.fill: parent
                            radius: 0
                            color: netTabHover.hovered && !netTab.selected
                                ? LazerTheme.settingsRowHover
                                : LazerTheme.shade(LazerTheme.settingsRowHover, 0)

                            Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                        }

                        Row {
                            anchors.centerIn: parent
                            spacing: 4

                            BarIcon {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 14
                                height: 14
                                source: netTab.modelData.icon
                                tint: netTab.selected || netTabHover.hovered ? LazerTheme.accentColor : LazerTheme.textMuted
                            }

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: netTab.modelData.label
                                color: netTab.selected || netTabHover.hovered
                                    ? LazerTheme.textPrimary : LazerTheme.settingsNavInactive
                                font.pixelSize: 11
                                font.bold: netTab.selected

                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: netTab.modelData.count > 0
                                text: String(netTab.modelData.count)
                                color: netTab.selected ? LazerTheme.accentColor : LazerTheme.textMuted
                                font.family: networkContent.monoFamily
                                font.pixelSize: Math.round(10 * networkContent.monoScale)
                                font.bold: netTab.selected

                                Behavior on color { ColorAnimation { duration: MotionTokens.fast } }
                            }
                        }

                        ClickFlash {
                            id: netTabFlash
                            anchors.fill: parent
                            radius: 0
                            surfaceColor: LazerTheme.popupBackground
                        }

                        HoverHandler { id: netTabHover }
                        TapHandler {
                            onTapped: {
                                netTabFlash.restart()
                                networkContent.switchTab(netTab.modelData.key)
                            }
                        }
                    }
                }

                Rectangle {
                    id: networkTabIndicator
                    objectName: "networkTabIndicator"
                    y: networkTabBar.height - height
                    x: networkContent.activeTabIndex * networkTabBar.tabWidth + 10
                    width: Math.max(16, networkTabBar.tabWidth - 20)
                    height: LazerTheme.barIndicatorHeight
                    radius: LazerTheme.barIndicatorRadius
                    color: LazerTheme.accentColor

                    Behavior on x {
                        enabled: !MotionTokens.reducedMotion
                        NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                    }
                }
            }

            // Clipped drawer host sliding between Wi-Fi and Wired pages.
            Item {
                id: networkPageHost
                objectName: "networkPageHost"
                width: parent.width
                y: linkDetailsDrawer.height + (networkContent.hasWired ? networkTabBar.height + 8 : 0)
                height: networkContent.pageClipHeight
                clip: true

                // Wi-Fi page: power toggle, errors/password prompt, and smooth list drawer.
                Item {
                    id: wifiPage
                    objectName: "wifiColumn"
                    width: networkPageHost.width
                    height: wifiBodyDrawer.y + wifiBodyDrawer.height
                    y: 0
                    x: networkContent.tabX("wifi")
                    opacity: networkContent.tabOpacity("wifi")
                    visible: networkContent.tabVisible("wifi")
                    enabled: networkContent.activeTab === "wifi"

                    Column {
                        id: wifiHeaderColumn
                        width: parent.width
                        spacing: 8

                        LazerSettingsRow {
                            id: wifiPowerRow
                            objectName: "wifiPowerRow"
                            width: parent.width
                            labelText: Services.Tr.q("popup.network.title")
                            currentValue: root.wifiEnabled

                            LazerSettingsToggle {
                                id: wifiPowerToggle
                                objectName: "wifiPowerToggle"
                                checked: root.wifiEnabled
                                onToggled: function(next) { root.handleWifiPower(next) }
                            }
                        }

                        Text {
                            objectName: "wifiErrorText"
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            visible: root.wifiError !== ""
                            height: root.wifiError === "" ? 0
                                : (root.wifiErrorIsSecret && root.wifiErrorNetworkSaved ? 30 : 24)
                            text: Services.Tr.q(root.wifiError)
                            color: LazerTheme.errorColor
                            font.pixelSize: 10
                            wrapMode: Text.Wrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                            verticalAlignment: Text.AlignVCenter
                        }

                        // A saved profile with a rejected secret cannot recover on its
                        // own; forgetting it is the only way back to a password prompt.
                        LazerSettingsActionButton {
                            objectName: "wifiForgetButton"
                            width: parent.width
                            height: visible ? implicitHeight : 0
                            visible: root.wifiError !== "" && root.wifiErrorIsSecret
                                && root.wifiErrorNetworkSaved
                            danger: true
                            labelText: Services.Tr.q("popup.network.forgetAndRetry")
                            onActivated: root.handleForgetFailed()
                        }

                        // Collect credentials only for an unsaved secured network.
                        Rectangle {
                            id: wifiPasswordPanel
                            objectName: "wifiPasswordPanel"
                            width: parent.width
                            readonly property bool promptOpen: root.pendingWifiNetwork !== null
                            height: promptOpen ? 48 : 0
                            visible: promptOpen || height > 0.5
                            radius: 5
                            color: LazerTheme.settingsControlSurface
                            border.width: wifiPasswordInput.activeFocus ? 2 : 1
                            border.color: wifiPasswordInput.activeFocus
                                ? LazerTheme.focusRing : LazerTheme.divider
                            clip: true

                            readonly property real revealProgress:
                                Math.max(0, Math.min(1, height / 48))

                            Behavior on height {
                                enabled: !MotionTokens.reducedMotion
                                NumberAnimation { duration: MotionTokens.medium; easing.type: Easing.OutQuint }
                            }
                            Behavior on border.width {
                                NumberAnimation { duration: MotionTokens.fast; easing.type: Easing.OutQuint }
                            }
                            Behavior on border.color { ColorAnimation { duration: MotionTokens.fast } }

                            Item {
                                id: wifiPasswordContents
                                anchors.fill: parent
                                opacity: wifiPasswordPanel.revealProgress
                                y: MotionTokens.reducedMotion
                                    ? 0 : (1 - wifiPasswordPanel.revealProgress) * 8

                                Item {
                                    id: wifiPasswordGlyphSlot
                                    anchors.left: parent.left
                                    anchors.leftMargin: 16
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 18
                                    height: 18

                                    Image {
                                        id: wifiPasswordGlyphSource
                                        anchors.fill: parent
                                        source: Qt.resolvedUrl("../lazerbar/icons/lock.svg")
                                        fillMode: Image.PreserveAspectFit
                                        visible: false
                                    }

                                    MultiEffect {
                                        anchors.fill: wifiPasswordGlyphSource
                                        source: wifiPasswordGlyphSource
                                        colorization: 1
                                        colorizationColor: LazerTheme.settingsAccent
                                    }
                                }

                                OsuPasswordField {
                                    id: wifiPasswordInput
                                    objectName: "wifiPasswordInput"
                                    anchors.left: wifiPasswordGlyphSlot.right
                                    anchors.leftMargin: 12
                                    anchors.right: wifiPasswordConnect.left
                                    anchors.rightMargin: 8
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: 32
                                    text: root.wifiPassword
                                    clip: true
                                    caretColor: LazerTheme.textPrimary

                                    onTextChanged: root.wifiPassword = text
                                    Keys.onReturnPressed: root.submitWifiPassword()
                                    Keys.onEnterPressed: root.submitWifiPassword()
                                }

                                Text {
                                    anchors.left: wifiPasswordInput.left
                                    anchors.verticalCenter: wifiPasswordInput.verticalCenter
                                    readonly property bool shouldShow:
                                        root.wifiPassword === "" && !wifiPasswordInput.activeFocus
                                    visible: opacity > 0
                                    opacity: shouldShow ? 1 : 0
                                    text: Services.Tr.q("popup.network.password")
                                    color: LazerTheme.textMuted
                                    font.pixelSize: 11

                                    Behavior on opacity {
                                        enabled: !MotionTokens.reducedMotion
                                        NumberAnimation { duration: MotionTokens.placeholderFade; easing.type: Easing.OutQuad }
                                    }
                                }

                                LazerSettingsActionButton {
                                    id: wifiPasswordConnect
                                    objectName: "wifiPasswordConnect"
                                    anchors.right: wifiPasswordCancel.left
                                    anchors.rightMargin: 2
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 32
                                    height: 32
                                    enabled: root.wifiPassword !== ""
                                    iconSource: Qt.resolvedUrl("../lazerbar/icons/check.svg")
                                    iconSize: 16
                                    iconColor: LazerTheme.osuGreen
                                    onActivated: root.submitWifiPassword()
                                }

                                LazerSettingsActionButton {
                                    id: wifiPasswordCancel
                                    objectName: "wifiPasswordCancel"
                                    anchors.right: parent.right
                                    anchors.rightMargin: 8
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 32
                                    height: 32
                                    iconSource: Qt.resolvedUrl("../lazerbar/icons/close.svg")
                                    iconSize: 16
                                    iconColor: LazerTheme.textMuted
                                    onActivated: root.cancelWifiPassword()
                                }
                            }
                        }
                    }

                    // Clipped drawer smoothly expands and collapses the Wi-Fi list and rescan footer.
                    Item {
                        id: wifiBodyDrawer
                        objectName: "wifiBodyDrawer"
                        width: parent.width
                        y: wifiHeaderColumn.implicitHeight
                        readonly property bool open: root.wifiEnabled
                        readonly property real targetHeight: open ? wifiBodyColumn.implicitHeight + 8 : 0
                        height: targetHeight
                        visible: open || height > 0.5
                        clip: true

                        Behavior on height {
                            enabled: !MotionTokens.reducedMotion
                            NumberAnimation { duration: MotionTokens.slow; easing.type: Easing.OutCubic }
                        }

                        Column {
                            id: wifiBodyColumn
                            y: 8
                            width: parent.width
                            spacing: 8
                            opacity: wifiBodyDrawer.targetHeight > 0
                                ? Math.min(1, wifiBodyDrawer.height / Math.min(wifiBodyDrawer.targetHeight, 48))
                                : Math.min(1, wifiBodyDrawer.height / 48)

                            Text {
                                objectName: "wifiEmptyText"
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                visible: root.wifiEnabled && root.wifiList.length === 0
                                text: root.wifiScanning
                                    ? Services.Tr.q("common.scanning")
                                    : Services.Tr.q("cc.network.noNetworks")
                                color: LazerTheme.textMuted
                                font.pixelSize: 11
                            }

                            // Bounded, scrollable row area.
                            ListView {
                                id: wifiListView
                                objectName: "wifiListView"
                                width: parent.width
                                height: root.wifiEnabled ? networkContent.wifiListViewportHeight : 0
                                visible: root.wifiEnabled && count > 0
                                model: root.wifiEnabled ? root.wifiList : []
                                spacing: networkContent.wifiRowGap
                                clip: true
                                boundsBehavior: Flickable.StopAtBounds
                                interactive: networkContent.wifiListContentHeight > height
                                cacheBuffer: height * 2
                                flickDeceleration: 4000
                                maximumFlickVelocity: 200

                                delegate: LazerSelectableRow {
                                    id: wifiNetRow

                                    required property var modelData
                                    required property int index

                                    objectName: "wifiNetRow" + wifiNetRow.index
                                    width: wifiListView.width
                                    height: networkContent.wifiRowHeight
                                    selected: !!(wifiNetRow.modelData && wifiNetRow.modelData.connected)
                                    labelText: wifiNetRow.modelData ? String(wifiNetRow.modelData.ssid || "") : ""
                                    stateText: {
                                        var data = wifiNetRow.modelData
                                        if (!data) return ""
                                        if (root.wifiConnecting
                                                && root.wifiConnectingTo === String(data.ssid || ""))
                                            return Services.Tr.q("common.connecting")
                                        return root.wifiRowMeta(data)
                                    }
                                    stateFontFamily: networkContent.monoFamily
                                    stateColor: wifiNetRow.modelData && wifiNetRow.modelData.connected
                                        ? LazerTheme.osuGreen
                                        : (root.wifiConnecting
                                            && root.wifiConnectingTo === String((wifiNetRow.modelData || {}).ssid || "")
                                            ? LazerTheme.settingsAccent : LazerTheme.textMuted)
                                    onActivated: root.handleNetworkTap(wifiNetRow.modelData)
                                }
                            }

                            LazerSettingsActionButton {
                                objectName: "wifiRescanButton"
                                width: parent.width
                                visible: root.wifiEnabled
                                iconSource: Qt.resolvedUrl("../lazerbar/icons/search.svg")
                                labelText: {
                                    if (root.wifiConnecting) return Services.Tr.q("common.connecting")
                                    if (root.wifiScanning) return Services.Tr.q("common.scanning")
                                    return Services.Tr.q("common.scanDevices")
                                }
                                busy: root.wifiScanning || root.wifiConnecting
                                ringActive: root.wifiScanning && !root.wifiConnecting
                                onActivated: root.handleWifiRescan()
                            }
                        }
                    }
                }

                // Wired page: one card per interface listing its saved profiles.
                Column {
                    id: wiredPage
                    objectName: "wiredPage"
                    width: networkPageHost.width
                    spacing: 8
                    y: 0
                    x: networkContent.tabX("wired")
                    opacity: networkContent.tabOpacity("wired")
                    visible: networkContent.tabVisible("wired")
                    enabled: networkContent.activeTab === "wired"

                    Repeater {
                        id: wiredGroupRepeater
                        objectName: "wiredGroupRepeater"
                        model: root.wiredVisibleGroups

                        delegate: Rectangle {
                            id: wiredGroupCard

                            required property var modelData
                            required property int index

                            objectName: "wiredGroupCard" + wiredGroupCard.index
                            width: wiredPage.width
                            height: wiredGroupColumn.height + 8
                            radius: 6
                            color: LazerTheme.settingsCard

                            Column {
                                id: wiredGroupColumn

                                y: 8
                                width: parent.width
                                spacing: 4

                                Item {
                                    id: wiredPortHeader
                                    objectName: "wiredPortHeader" + wiredGroupCard.index
                                    width: parent.width
                                    height: 16
                                    property string stateKind: root.wiredPortState(wiredGroupCard.modelData).kind || ""

                                    Text {
                                        id: wiredPortNameText
                                        objectName: "wiredPortNameText" + wiredGroupCard.index
                                        anchors.left: parent.left
                                        anchors.leftMargin: 10
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: parent.width - 20
                                            - ((wiredPortHeader.stateKind === "connected" || wiredPortHeader.stateKind === "noCable") ? 24 : 96)
                                        text: String(wiredGroupCard.modelData.device || "") !== ""
                                            ? String(wiredGroupCard.modelData.device)
                                            : Services.Tr.q("popup.network.otherProfiles")
                                        color: LazerTheme.textPrimary
                                        font.family: networkContent.monoFamily
                                        font.pixelSize: Math.round(11 * networkContent.monoScale)
                                        font.bold: true
                                        elide: Text.ElideRight
                                        maximumLineCount: 1
                                    }

                                    Text {
                                        id: wiredPortStateText
                                        objectName: "wiredPortStateText" + wiredGroupCard.index
                                        anchors.right: parent.right
                                        anchors.rightMargin: 10
                                        anchors.verticalCenter: parent.verticalCenter
                                        visible: wiredPortHeader.stateKind !== "connected" && wiredPortHeader.stateKind !== "noCable"
                                        text: root.wiredPortState(wiredGroupCard.modelData).text
                                        color: root.wiredPortStateColor(
                                            root.wiredPortState(wiredGroupCard.modelData).tone)
                                        font.pixelSize: 10
                                    }

                                    // Connected reads as the ethernet icon, not a word.
                                    Item {
                                        anchors.right: parent.right
                                        anchors.rightMargin: 10
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 14
                                        height: 14
                                        visible: wiredPortHeader.stateKind === "connected"

                                        Image {
                                            id: wiredPortConnectedSource
                                            anchors.fill: parent
                                            source: Qt.resolvedUrl("../lazerbar/icons/ethernet.svg")
                                            fillMode: Image.PreserveAspectFit
                                            visible: false
                                        }

                                        MultiEffect {
                                            anchors.fill: wiredPortConnectedSource
                                            source: wiredPortConnectedSource
                                            colorization: 1
                                            colorizationColor: LazerTheme.osuGreen
                                        }
                                    }

                                    // No cable reads as the plug-off icon, not a word.
                                    Item {
                                        anchors.right: parent.right
                                        anchors.rightMargin: 10
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 14
                                        height: 14
                                        visible: wiredPortHeader.stateKind === "noCable"

                                        Image {
                                            id: wiredPortNoCableSource
                                            anchors.fill: parent
                                            source: Qt.resolvedUrl("../lazerbar/icons/plug-off.svg")
                                            fillMode: Image.PreserveAspectFit
                                            visible: false
                                        }

                                        MultiEffect {
                                            anchors.fill: wiredPortNoCableSource
                                            source: wiredPortNoCableSource
                                            colorization: 1
                                            colorizationColor: LazerTheme.textMuted
                                        }
                                    }
                                }

                                Repeater {
                                    id: wiredProfileRepeater
                                    model: wiredGroupCard.modelData.profiles || []

                                    delegate: Rectangle {
                                        id: wiredProfileRow

                                        required property var modelData
                                        required property int index
                                        readonly property bool active: wiredProfileRow.modelData.active === true
                                        readonly property bool busy: root.wiredActivating
                                                === String(wiredProfileRow.modelData.uuid || "")
                                            || root.wiredDeactivating
                                                === String(wiredProfileRow.modelData.uuid || "")

                                        objectName: "wiredProfileRow" + wiredGroupCard.index
                                            + "_" + wiredProfileRow.index
                                        width: wiredGroupColumn.width
                                        height: 36
                                        radius: 6
                                        color: wiredProfileRow.active
                                            ? LazerTheme.settingsSelected
                                            : (wiredProfileHover.hovered
                                                ? LazerTheme.settingsCardHover : LazerTheme.shade(LazerTheme.settingsCardHover, 0))

                                        Behavior on color { ColorAnimation { duration: MotionTokens.fast } }

                                        Item {
                                            id: wiredProfileTextBlock
                                            anchors.left: parent.left
                                            anchors.leftMargin: 10
                                            anchors.right: wiredProfileRightCluster.left
                                            anchors.rightMargin: 6
                                            anchors.verticalCenter: parent.verticalCenter
                                            height: 26

                                            Text {
                                                id: wiredProfileNameText
                                                objectName: "wiredProfileNameText"
                                                    + wiredGroupCard.index + "_" + wiredProfileRow.index
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                height: 14
                                                text: String(wiredProfileRow.modelData.name || "")
                                                color: LazerTheme.textPrimary
                                                font.pixelSize: 11
                                                font.bold: true
                                                elide: Text.ElideRight
                                                maximumLineCount: 1
                                            }

                                            Text {
                                                id: wiredProfileMetaText
                                                objectName: "wiredProfileMetaText"
                                                    + wiredGroupCard.index + "_" + wiredProfileRow.index
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.top: wiredProfileNameText.bottom
                                                height: 12
                                                text: root.wiredProfileMeta(wiredProfileRow.modelData)
                                                color: LazerTheme.textMuted
                                                font.family: networkContent.monoFamily
                                                font.pixelSize: Math.round(9 * networkContent.monoScale)
                                                elide: Text.ElideRight
                                                maximumLineCount: 1
                                            }
                                        }

                                        // Trailing cluster: busy word, disconnect
                                        // icon, selection check. No connect word:
                                        // connecting is the tap action, not a state.
                                        Row {
                                            id: wiredProfileRightCluster
                                            anchors.right: parent.right
                                            anchors.rightMargin: 10
                                            anchors.verticalCenter: parent.verticalCenter
                                            spacing: 6

                                            Text {
                                                id: wiredProfileStateText
                                                objectName: "wiredProfileStateText"
                                                    + wiredGroupCard.index + "_" + wiredProfileRow.index
                                                width: wiredProfileRow.busy ? implicitWidth : 0
                                                text: {
                                                    var uuid = String(wiredProfileRow.modelData.uuid || "")
                                                    if (root.wiredActivating === uuid)
                                                        return Services.Tr.q("common.connecting")
                                                    if (root.wiredDeactivating === uuid)
                                                        return Services.Tr.q("popup.network.disconnecting")
                                                    return ""
                                                }
                                                color: LazerTheme.settingsAccent
                                                font.pixelSize: 10
                                            }

                                            Item {
                                                width: (wiredProfileRow.active && !wiredProfileRow.busy) ? 14 : 0
                                                height: 14

                                                Image {
                                                    id: wiredDisconnectSource
                                                    anchors.fill: parent
                                                    source: Qt.resolvedUrl("../lazerbar/icons/unplug.svg")
                                                    fillMode: Image.PreserveAspectFit
                                                    visible: false
                                                }

                                                MultiEffect {
                                                    anchors.fill: wiredDisconnectSource
                                                    source: wiredDisconnectSource
                                                    colorization: 1
                                                    colorizationColor: LazerTheme.osuGreen
                                                }
                                            }

                                            Item {
                                                width: wiredProfileRow.active ? 14 : 0
                                                height: 14

                                                Image {
                                                    id: wiredCheckSource
                                                    anchors.fill: parent
                                                    source: Qt.resolvedUrl("../lazerbar/icons/check.svg")
                                                    fillMode: Image.PreserveAspectFit
                                                    visible: false
                                                }

                                                MultiEffect {
                                                    anchors.fill: wiredCheckSource
                                                    source: wiredCheckSource
                                                    colorization: 1
                                                    colorizationColor: LazerTheme.settingsAccent
                                                }
                                            }
                                        }

                                        ClickFlash {
                                            id: wiredProfileFlash
                                            anchors.fill: parent
                                            radius: 6
                                            surfaceColor: LazerTheme.settingsCard
                                        }

                                        HoverHandler { id: wiredProfileHover }
                                        TapHandler {
                                            objectName: "wiredProfileTap"
                                                + wiredGroupCard.index + "_" + wiredProfileRow.index
                                            gesturePolicy: TapHandler.ReleaseWithinBounds
                                            enabled: !wiredProfileRow.busy
                                            onTapped: {
                                                wiredProfileFlash.restart()
                                                root.handleWiredProfileTap(wiredProfileRow.modelData)
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // Tray content renders the native menu supplied by the tray item.
        // Cover the contentColumn's 8px outer margin so the primary menu's
        // dark face has no blue surround, while the second level still
        // reveals over the blue section behind the popup.
        Item {
            id: trayContent
            objectName: "trayContent"
            width: parent.width
            height: visible ? trayMenu.implicitHeight : 0
            visible: root.actionKind === "tray"
            // The submenu belongs to this menu instance: retract it when
            // the intent moves on instead of leaving it stale.
            onVisibleChanged: {
                if (!visible) {
                    trayMenu.closeSubmenu()
                    trayMenu.forgetCursor()
                }
            }

            Rectangle {
                objectName: "trayContentBackground"
                x: -8
                y: -8
                width: trayMenu.primaryMenuWidth + 16
                height: parent.height + 16
                color: LazerTheme.settingsSection
                clip: true
                visible: root.actionKind === "tray"
            }

            // Native menu rows own their own hover and activation behavior.
            BarTrayMenuContent {
                id: trayMenu
                width: parent.width
                menuHandle: root.trayMenuHandle
                trayItem: root.payload && root.payload.trayItem ? root.payload.trayItem : null
                entries: root.payload && root.payload.entries !== undefined
                        ? root.payload.entries : null
                useStubEntries: !!(root.payload && root.payload.useStubEntries)
                onDismissRequested: root.handleTrayMenuDismiss()
            }
        }

        // Folded tray drawer: lists hidden/elided tray items with pin toggles
        // and slides in-place to an item's native D-Bus menu.
        Item {
            id: trayDrawerContent
            objectName: "trayDrawerContent"
            width: parent.width
            height: visible ? trayDrawer.implicitHeight : 0
            visible: root.actionKind === "tray-drawer"
            onVisibleChanged: {
                if (!visible) {
                    trayDrawer.resetToList()
                }
            }

            Rectangle {
                objectName: "trayDrawerBackground"
                x: -8
                y: -8
                width: trayDrawer.primaryMenuWidth + 16
                height: parent.height + 16
                color: LazerTheme.settingsSection
                clip: true
                visible: root.actionKind === "tray-drawer"
            }

            BarTrayDrawerContent {
                id: trayDrawer
                width: parent.width
                payload: root.actionKind === "tray-drawer" ? root.payload : null
                onDismissRequested: root.handleTrayMenuDismiss()
            }
        }

        // Mod-key window hint: the active workspace's windows, clickable to
        // focus, with the neighbouring workspaces either side of it. The snapshot
        // travels on the intent payload so a refresh while mod is held updates the
        // rows in place.
        Item {
            id: windowHintContent
            objectName: "windowHintContent"
            // The body's own measured width, not the full column: the panel is
            // exactly as wide as its columns, and letting it fill would stretch
            // the last one instead of leaving the panel the size it asked for.
            width: windowHintBody.implicitWidth
            height: windowHintBody.implicitHeight
            visible: root.actionKind === "window-hint"

            BarWindowHintContent {
                id: windowHintBody
                objectName: "windowHintBody"
                // The active workspace's band has to reach to `bandInset` from the
                // SURFACE, which is further out than this body's own edge. Declared
                // here because `contentInset` is this component's number, not the
                // body's - the body cannot know how far its host inset it.
                surfaceInset: root.contentInset
                hint: root.payload ? root.payload.hint : null
                onWindowActivated: windowId => root.handleHintWindow(windowId)
            }
        }

        // Fallback for unknown kinds keeps a visible placeholder.
        Rectangle {
            id: fallbackContent
            objectName: "fallbackContent"
            width: parent.width
            height: 32
            radius: 6
            color: LazerTheme.settingsCard
            visible: root.actionKind !== "volume" && root.actionKind !== "brightness" && root.actionKind !== "media" && root.actionKind !== "notifications" && root.actionKind !== "tray" && root.actionKind !== "tray-drawer" && root.actionKind !== "battery" && root.actionKind !== "bluetooth" && root.actionKind !== "network" && root.actionKind !== "clock" && root.actionKind !== "window-hint" && root.actionKind !== ""

            Text {
                anchors.centerIn: parent
                text: root.actionKind === "" ? Services.Tr.q("popup.noAction") : root.actionKind
                color: LazerTheme.textMuted
                font.pixelSize: 11
            }
        }
    }
}
