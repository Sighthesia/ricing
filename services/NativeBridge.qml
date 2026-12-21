pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Io
import "./" as Services
import "NativePreferences.js" as Preferences
import "../modules/bar/HintTitle.js" as HintTitle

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
    property int generation: 0
    property bool receipts: false
    property bool bluetoothCapable: false
    property bool bluetoothRequested: false
    property bool multiOutputCapable: false
    property int sent: 0
    property int acknowledged: 0
    property string bell: ""
    // Multi-output handoff stays guarded behind explicit capability negotiation:
    // legacy children without `multi-output` are refused before yielding so
    // Quick retains every screen's bar.
    readonly property bool screenCountSupported: Quickshell.screens.length === 1
        || (Quickshell.screens.length > 1 && (!yielded || multiOutputCapable))
    onScreenCountSupportedChanged: {
        if (!screenCountSupported && yielded && !multiOutputCapable)
            enabled = false
    }
    readonly property bool preferred: enabled && configured && screenCountSupported
    readonly property bool wanted: preferred && allowed
    readonly property bool barActive: desktop && yielded && child.running
    readonly property bool active: wanted && mounted && child.running && !stopping
    signal hostRequest(string action)

    function send(command) {
        if (!active)
            return false
        const prefix = receipts ? (++sent + ":") : ""
        child.write(prefix + command + "\n")
        return true
    }
    function receipt(line) {
        const parts = line.split(":")
        const revision = Number(parts[2])
        if (!receipts || parts.length !== 3 || Number(parts[1]) !== generation
                || !Number.isInteger(revision) || revision <= acknowledged || revision > sent) {
            console.warn("[native] ignored stale or invalid receipt")
            return
        }
        acknowledged = revision
        if (parts[0] === "reject")
            console.warn("[native] rejected revision", revision)
        else if (revision === 1)
            console.info("[native] first receipt", generation)
    }
    function syncBell() {
        if (barActive && bell)
            send("bell:" + bell)
    }
    // Managed desktop only: the child asks for the bar's link once it has
    // mounted, and receives three integers, never a device name or address.
    // The binding deduplicates, so an unchanged reading is never resent and a
    // reconnect is answered only after the new child subscribes again.
    readonly property string bluetoothSnapshot: {
        if (!barActive || !bluetoothCapable || !bluetoothRequested)
            return ""
        const service = Services.BluetoothService
        const state = !service.bluetoothAvailable ? 0 : (service.enabled ? 2 : 1)
        // Match the original gauge: powered without RSSI is full.
        const percent = service.signalPercentFor(service.signalDevice)
        const strength = state !== 2 ? 0 : (percent === null ? 100 : percent)
        const charge = state === 2 && service.deviceBatteryAvailable
            ? Math.round(service.deviceBatteryLevel * 100) : -1
        return state + ":" + strength + ":" + charge
    }
    onBluetoothSnapshotChanged: {
        if (bluetoothSnapshot)
            send("bt:" + bluetoothSnapshot)
    }

    // Publish only enabled IDs in Quick's normalized order. Drop intermediate
    // snapshots when settings and layout bindings change in the same turn.
    property bool barLayoutRequested: false
    property bool barFullscreenRequested: false
    property bool barDevicesRequested: false
    property bool barHintRequested: false
    property bool barNoticesRequested: false
    property bool barCalendarRequested: false
    property bool barMediaRequested: false
    property bool wallpaperRequested: false
    property bool paletteRequested: false
    property bool configLeaseActive: false
    // Per-domain config handoff (config-lease:2): settings.json and layout.json.
    property bool configLeaseV2: false
    property bool settingsLeaseActive: false
    property bool layoutLeaseActive: false
    property bool _pendingSettingsGrant: false
    property bool _pendingLayoutGrant: false
    property int _pendingSettingsTries: 0
    property int _pendingLayoutTries: 0
    property Timer _settingsGrantTimer: Timer {
        interval: 50
        repeat: true
        onTriggered: root.tryGrantFileLease("settings")
    }
    property Timer _layoutGrantTimer: Timer {
        interval: 50
        repeat: true
        onTriggered: root.tryGrantFileLease("layout")
    }
    property bool _noticeHoldActive: false
    property var hostPinnedOutputs: ({})
    function setHostPinned(screenName, pinned) {
        const name = screenName == null ? "" : String(screenName)
        if (!name)
            return
        const value = pinned === true
        if (!!hostPinnedOutputs[name] === value && Object.prototype.hasOwnProperty.call(hostPinnedOutputs, name))
            return
        const next = Object.assign({}, hostPinnedOutputs)
        next[name] = value
        hostPinnedOutputs = next
    }
    function clearHostPinned(screenName) {
        const name = screenName == null ? "" : String(screenName)
        if (!name || !Object.prototype.hasOwnProperty.call(hostPinnedOutputs, name))
            return
        const next = Object.assign({}, hostPinnedOutputs)
        delete next[name]
        hostPinnedOutputs = next
    }
    readonly property string barFullscreen: {
        if (!active || !desktop || !barFullscreenRequested || !Services.SettingsService.settingsReady)
            return ""
        const verdicts = Services.NiriService.fullscreenOutputs || ({})
        const pinned = root.hostPinnedOutputs || ({})
        const outputs = ({})
        for (let i = 0; i < Quickshell.screens.length; i++) {
            const screen = Quickshell.screens[i]
            const name = screen ? String(screen.name || "") : ""
            if (!name)
                continue
            outputs[name] = {
                fullscreen: verdicts[name] === true,
                pinned: pinned[name] === true
            }
        }
        return JSON.stringify({
            enabled: Services.SettingsService.bar.autoHideFullscreen === true,
            outputs: outputs
        })
    }
    onBarFullscreenChanged: Qt.callLater(publishBarFullscreen)
    function publishBarFullscreen() {
        if (!barFullscreen)
            return
        const line = "bar-fullscreen:" + barFullscreen
        if (line.length > 65536) {
            console.warn("[native] oversized bar fullscreen snapshot ignored")
            return
        }
        send(line)
    }

    // Coalesced read-only device snapshot for managed bar popups (no secrets).
    readonly property string barDevices: {
        if (!active || !desktop || !barDevicesRequested || !Services.SettingsService.settingsReady)
            return ""
        const br = Services.BrightnessService
        const bat = Services.BatteryService
        const lid = Services.LidService
        const net = Services.NetworkService
        const bt = Services.BluetoothService
        const step = Math.max(1, Math.min(25, Math.round((Number(Services.SettingsService.controls.brightnessStep) || 0.05) * 100)))
        const wifiList = []
        let activeSsid = ""
        let wifiSignal = 0
        if (net && net.networks) {
            const values = Object.values(net.networks)
            values.sort((a, b) => ((b && b.connected ? 1 : 0) - (a && a.connected ? 1 : 0))
                || ((Number(b && b.signal) || 0) - (Number(a && a.signal) || 0)))
            for (let i = 0; i < values.length; i++) {
                const w = values[i]
                if (!w || !w.ssid)
                    continue
                if (w.connected && !activeSsid) {
                    activeSsid = String(w.ssid)
                    wifiSignal = Math.round(Number(w.signal) || 0)
                }
                if (wifiList.length < 12) {
                    wifiList.push({
                        ssid: String(w.ssid),
                        signal: Math.round(Number(w.signal) || 0),
                        connected: w.connected === true,
                        secured: w.secured === true || !!w.security,
                        saved: w.existing === true || w.saved === true
                    })
                }
            }
        }
        const btDevices = []
        if (bt && bt.devices && bt.devices.values) {
            const raw = Array.from(bt.devices.values).filter(d => d && (d.connected || d.paired || d.name))
            raw.sort((a, b) => ((b.connected ? 1 : 0) - (a.connected ? 1 : 0))
                || ((b.paired ? 1 : 0) - (a.paired ? 1 : 0)))
            for (let i = 0; i < raw.length && btDevices.length < 12; i++) {
                const d = raw[i]
                const addr = String(d.address || "")
                if (!addr)
                    continue
                const pct = bt.deviceBatteryPercent ? bt.deviceBatteryPercent(d) : -1
                btDevices.push({
                    address: addr,
                    name: String(d.name || d.deviceName || addr),
                    connected: d.connected === true,
                    paired: d.paired === true,
                    busy: bt.isDeviceBusy ? bt.isDeviceBusy(d) === true : false,
                    battery: pct !== null && pct !== undefined && isFinite(Number(pct)) ? Math.round(Number(pct)) : -1
                })
            }
        }
        const linkIp = net && net.linkDetails && net.linkDetails.ip ? String(net.linkDetails.ip) : ""
        return JSON.stringify({
            brightness: {
                available: !!(br && (br.deviceLabel !== "" || br.brightness >= 0)),
                percent: br ? Math.round(Math.max(0, Math.min(1, Number(br.brightness) || 0)) * 100) : -1,
                step: step,
                device: br ? String(br.deviceLabel || "") : ""
            },
            battery: {
                available: !!(bat && bat.available),
                ready: !!(bat && bat.ready),
                percent: bat && bat.ready ? Math.round(Number(bat.percentage) || 0) : -1,
                charging: !!(bat && bat.charging),
                full: !!(bat && bat.full),
                pluggedIn: !!(bat && bat.pluggedIn),
                low: !!(bat && bat.low),
                critical: !!(bat && bat.critical),
                rateW: bat && bat.ready ? Number(bat.charging ? bat.chargeRate : bat.dischargeRate) || 0 : 0,
                timeSec: bat && bat.ready ? Math.round(Number(bat.charging ? bat.timeToFull : bat.timeToEmpty) || 0) : 0,
                lidAvailable: !!(lid && lid.available),
                lidEnabled: !!(lid && lid.enabled)
            },
            network: {
                wifiAvailable: !!(net && net.wifiAvailable),
                wifiEnabled: !!(net && net.wifiEnabled),
                wifiConnected: !!(net && net.wifiConnected),
                ethernetAvailable: !!(net && net.ethernetAvailable),
                ethernetConnected: !!(net && net.ethernetConnected),
                connecting: !!(net && net.connecting),
                scanning: !!(net && net.scanningActive),
                signal: wifiSignal,
                ethernetName: net ? String(net.activeEthernetConnection || "") : "",
                activeSsid: activeSsid,
                connectingTo: net ? String(net.connectingTo || "") : "",
                ip: linkIp,
                networks: wifiList
            },
            bluetooth: {
                available: !!(bt && bt.bluetoothAvailable),
                enabled: !!(bt && bt.enabled),
                scanning: !!(bt && bt.scanningActive),
                devices: btDevices
            }
        })
    }
    onBarDevicesChanged: Qt.callLater(publishBarDevices)
    function publishBarDevices() {
        if (!barDevices)
            return
        const line = "bar-devices:" + barDevices
        if (line.length > 65536) {
            console.warn("[native] oversized bar devices snapshot ignored")
            return
        }
        send(line)
    }

    // Coalesced hold-Super window hint snapshot for Native Flyout.
    readonly property string barHint: {
        if (!active || !desktop || !barHintRequested)
            return ""
        const held = Services.WindowHintService.hintHeld === true
        if (!held)
            return JSON.stringify({ held: false })
        const hint = Services.WindowHintService.activeHint || ({})
        const title = HintTitle.title(
            hint.bindLabel,
            hint.bindIsNavigational === true,
            hint.workspaceIndex,
            function(key, args) { return Services.Tr.q(key, args) },
            {
                overview: "hint.overview",
                overviewIndexed: "hint.overviewIndexed",
                actionIndexed: "hint.actionIndexed",
                workspaceLabel: "hint.workspaceLabel"
            })
        const wins = []
        const src = hint.windows || []
        for (let i = 0; i < src.length && wins.length < 12; i++) {
            const w = src[i]
            if (!w)
                continue
            wins.push({
                id: String(w.windowId || ""),
                title: String(w.title || ""),
                appId: String(w.appId || ""),
                icon: String(w.icon || ""),
                focused: w.isFocused === true
            })
        }
        return JSON.stringify({
            held: true,
            workspaceIndex: Number(hint.workspaceIndex || -1),
            bindToken: Number(hint.bindToken || 0),
            title: String(title || ""),
            summary: String(hint.bindSequence || ""),
            prevCount: (hint.previousWindows || []).length,
            nextCount: (hint.nextWindows || []).length,
            windows: wins
        })
    }
    onBarHintChanged: Qt.callLater(publishBarHint)
    function publishBarHint() {
        if (!barHint)
            return
        const line = "bar-hint:" + barHint
        if (line.length > 65536) {
            console.warn("[native] oversized bar hint snapshot ignored")
            return
        }
        send(line)
    }

    // Coalesced read-only notification snapshot (active toasts + history) for
    // Native ToastStack & Notification Center while Quick keeps D-Bus ownership.
    readonly property string barNotices: {
        if (!active || !desktop || !barNoticesRequested)
            return ""
        const svc = Services.NotificationService
        const _rev = svc.historyRevision
        const _pCount = svc.popupList ? svc.popupList.count : 0
        const _hCount = svc.historyList ? svc.historyList.count : 0
        const _unread = svc.unreadCount
        const dnd = svc.dndEnabled === true
        const pos = String(svc.notificationPosition || "top-right")
        const popupMap = ({})
        for (let i = 0; i < _pCount; i++) {
            const p = svc.popupList.get(i)
            if (!p)
                continue
            const key = String(p.notifId)
            let acts = []
            if (p.actionsJson) {
                try {
                    const parsed = JSON.parse(String(p.actionsJson))
                    if (Array.isArray(parsed)) {
                        for (let j = 0; j < parsed.length && acts.length < 6; j++) {
                            const a = parsed[j]
                            if (a && a.identifier && a.text)
                                acts.push({ id: String(a.identifier), label: String(a.text) })
                        }
                    }
                } catch (e) {}
            }
            popupMap[key] = {
                key: key,
                app: String(p.appName || ""),
                summary: String(p.summary || ""),
                body: String(p.body || ""),
                icon: String(p.icon || ""),
                urgency: Number(p.urgency || 1),
                timestamp: Number(p.timestamp || 0),
                actions: acts
            }
        }
        const items = []
        const seen = ({})
        const limit = Math.min(_hCount, 40)
        for (let i = 0; i < limit; i++) {
            const h = svc.historyList.get(i)
            if (!h)
                continue
            const key = String(h.notifId)
            seen[key] = true
            const live = popupMap[key] || null
            let acts = live ? live.actions : []
            if (!acts.length && h.actionsText) {
                try {
                    const parsed = JSON.parse(String(h.actionsText))
                    if (Array.isArray(parsed)) {
                        for (let j = 0; j < parsed.length && acts.length < 6; j++) {
                            const a = parsed[j]
                            if (a && a.identifier && a.text)
                                acts.push({ id: String(a.identifier), label: String(a.text) })
                        }
                    }
                } catch (e) {}
            }
            items.push({
                key: key,
                app: String(h.appName || ""),
                summary: String(h.summary || ""),
                body: String(h.body || ""),
                icon: String(h.icon || ""),
                urgency: Number(h.urgency || 1),
                unread: h.read !== true,
                sticky: h.sticky === true,
                popup: live !== null,
                timestamp: Number(h.timestamp || 0),
                actions: acts
            })
        }
        for (const key in popupMap) {
            if (seen[key] || items.length >= 48)
                continue
            const live = popupMap[key]
            items.push({
                key: live.key,
                app: live.app,
                summary: live.summary,
                body: live.body,
                icon: live.icon,
                urgency: live.urgency,
                unread: true,
                sticky: false,
                popup: true,
                timestamp: live.timestamp,
                actions: live.actions
            })
        }
        return JSON.stringify({ dnd: dnd, position: pos, items: items })
    }
    onBarNoticesChanged: Qt.callLater(publishBarNotices)
    function publishBarNotices() {
        if (!barNotices)
            return
        const line = "bar-notices:" + barNotices
        if (line.length > 65536) {
            console.warn("[native] oversized bar notices snapshot ignored")
            return
        }
        send(line)
    }
    function setNoticeHold(held) {
        const next = held === true
        if (next === _noticeHoldActive)
            return
        _noticeHoldActive = next
        if (next)
            Services.NotificationService.holdPopups()
        else
            Services.NotificationService.releasePopups()
    }
    property Connections _noticeExpiryBridge: Connections {
        target: Services.NotificationService
        function onPopupCloseRequested(notifId) {
            if (root.barActive && root.barNoticesRequested)
                Services.NotificationService.dismissPopup(notifId)
        }
    }
    function handleNoticeIntent(line) {
        const svc = Services.NotificationService
        if (line === "notice-mark-read") {
            svc.markAllRead()
        } else if (line === "notice-clear") {
            svc.clearHistory()
        } else if (line === "notice-dnd:0" || line === "notice-dnd:1") {
            Services.SettingsService.notifications.dnd = line.endsWith("1")
            Services.SettingsService.save()
        } else if (line === "notice-hold:0" || line === "notice-hold:1") {
            root.setNoticeHold(line.endsWith("1"))
        } else if (line.startsWith("notice-dismiss:")) {
            try { svc.dismissPopup(decodeURIComponent(line.slice(15))) } catch (e) {}
        } else if (line.startsWith("notice-remove:")) {
            try { svc.removeHistory(decodeURIComponent(line.slice(14))) } catch (e) {}
        } else if (line.startsWith("notice-pin:")) {
            try { svc.toggleSticky(decodeURIComponent(line.slice(11))) } catch (e) {}
        } else if (line.startsWith("notice-invoke:")) {
            const rest = line.slice(14)
            const sep = rest.indexOf(":")
            if (sep > 0) {
                try {
                    const key = decodeURIComponent(rest.slice(0, sep))
                    const act = decodeURIComponent(rest.slice(sep + 1))
                    if (!svc.invokePopupAction(key, act))
                        svc.invokeSyntheticAction(key, act)
                } catch (e) {}
            }
        }
    }

    // Coalesced low-frequency calendar, world clock and weather snapshot.
    readonly property string barCalendar: {
        if (!active || !desktop || !barCalendarRequested)
            return ""
        const cal = Services.CalendarService
        const wx = Services.WeatherService
        const _evRev = cal.eventsRevision
        const _clRev = cal.clocksRevision
        const _ttRev = cal.ticktickRevision
        const rawEvents = cal.allEvents || []
        const events = []
        for (let i = 0; i < rawEvents.length && events.length < 120; i++) {
            const ev = rawEvents[i]
            if (!ev || !ev.dateKey || !ev.title)
                continue
            events.push({
                id: String(ev.id || ""),
                date: String(ev.dateKey),
                title: String(ev.title),
                time: String(ev.time || ""),
                done: ev.done === true
            })
        }
        const rawZones = cal.worldClockZones || []
        const zones = []
        for (let i = 0; i < rawZones.length && zones.length < 6; i++) {
            if (rawZones[i])
                zones.push(String(rawZones[i]))
        }
        return JSON.stringify({
            weather: {
                available: wx.available === true,
                stale: wx.isStale === true,
                temperature: isFinite(Number(wx.temperature)) ? Number(wx.temperature) : 0,
                condition: String(wx.condition || ""),
                location: String(wx.location || "")
            },
            zones: zones,
            events: events
        })
    }
    onBarCalendarChanged: Qt.callLater(publishBarCalendar)
    function publishBarCalendar() {
        if (!barCalendar)
            return
        const line = "bar-calendar:" + barCalendar
        if (line.length > 65536) {
            console.warn("[native] oversized bar calendar snapshot ignored")
            return
        }
        send(line)
    }

    // Coalesced read-only managed media snapshot: metadata, cover fallback and
    // current/next lyric lines only. Progress stays on native/media.cpp so no
    // per-second IPC is sent while a track plays.
    readonly property string barMedia: {
        if (!active || !desktop || !barMediaRequested)
            return ""
        const mc = Services.MediaControlService
        const ms = Services.MediaService
        const lx = Services.NeteaseWebLyricsService
        if (!mc.hasMedia)
            return JSON.stringify({ present: false })
        const url = String(mc.artUrl || "").trim()
        let artPath = ""
        if (url.startsWith("/") && !/[\x00-\x1f]/.test(url)) {
            artPath = url
        } else if (url.startsWith("file://")) {
            try {
                const decoded = decodeURIComponent(url.slice(7))
                if (decoded.startsWith("/") && !/[\x00-\x1f]/.test(decoded))
                    artPath = decoded
            } catch (e) {}
        }
        let source = String(mc.playerName || "")
        if (!source && lx.active)
            source = "netease-web"
        return JSON.stringify({
            present: true,
            playing: mc.playbackState === "playing",
            title: String(mc.title || ""),
            artist: String(mc.artist || ""),
            album: String(ms.album || ""),
            artPath: artPath,
            lyricLine: String(mc.displayPrimaryLyric || ""),
            nextLyricLine: String(mc.displayNextLyric || ""),
            sourceIdentity: source,
            canGoPrevious: mc.canGoPrevious === true,
            canTogglePlayback: mc.canTogglePlayback === true,
            canGoNext: mc.canGoNext === true
        })
    }
    onBarMediaChanged: Qt.callLater(publishBarMedia)
    function publishBarMedia() {
        if (!barMedia)
            return
        const line = "bar-media:" + barMedia
        if (line.length > 65536) {
            console.warn("[native] oversized bar media snapshot ignored")
            return
        }
        send(line)
    }

    // Managed desktop only: the child requests the wallpaper source once it
    // has mounted and is ready to take over the background layer. The
    // snapshot is read-only state (path and validated fill mode); Quick keeps
    // owning settings.json and stays the only settings writer.
    readonly property string wallpaper: {
        if (!barActive || !wallpaperRequested || !Services.SettingsService.settingsReady)
            return ""
        const appearance = Services.SettingsService.appearance
        const rawMode = String(appearance.wallpaperMode || "crop")
        const mode = ["crop", "fit", "stretch", "tile", "center"].indexOf(rawMode) >= 0 ? rawMode : "crop"
        return JSON.stringify({ path: String(appearance.wallpaperPath || ""), mode: mode })
    }
    onWallpaperChanged: Qt.callLater(publishWallpaper)
    function publishWallpaper() {
        if (!wallpaper)
            return
        const line = "wallpaper:" + wallpaper
        if (line.length > 65536) {
            console.warn("[native] oversized wallpaper snapshot ignored")
            return
        }
        send(line)
    }
    // Managed desktop only: the child reads the active Material palette the
    // same way shell.qml's look payload derives from LazerTheme. Tokens are
    // the 18 Color.qml fields in snake_case order plus light/adapt flags,
    // coalesced across Color's 300ms transition so only the settled palette is
    // sent. Old children never subscribe; old hosts never send the line.
    function _paletteByte(value) {
        const n = Math.max(0, Math.min(255, Math.round(Number(value) * 255)))
        return (n < 16 ? "0" : "") + n.toString(16)
    }
    function _paletteHex(color) {
        return _paletteByte(color.r) + _paletteByte(color.g) + _paletteByte(color.b) + _paletteByte(color.a)
    }
    readonly property string nativePalette: {
        if (!active || !desktop || !paletteRequested || !Services.SettingsService.settingsReady)
            return ""
        const c = Services.Color
        const s = Services.SettingsService
        const appearance = s.appearance
        const adapt = appearance.themeAdaptation !== false || String(appearance.presetScheme || "") !== ""
        const light = s.effectiveColorScheme === "light"
        const tokens = [c.mPrimary, c.mOnPrimary, c.mSecondary, c.mOnSecondary, c.mTertiary, c.mOnTertiary,
            c.mError, c.mOnError, c.mSurface, c.mOnSurface, c.mSurfaceVariant, c.mOnSurfaceVariant,
            c.mPrimaryContainer, c.mSurfaceContainerLow, c.mSurfaceContainerHigh, c.mSurfaceContainerHighest,
            c.mOutline, c.mShadow]
        let out = (light ? "1" : "0") + (adapt ? "1" : "0")
        for (let i = 0; i < tokens.length; i++)
            out += root._paletteHex(tokens[i])
        return out
    }
    property Timer paletteDebounce: Timer {
        interval: 120
        onTriggered: root.publishNativePalette()
    }
    onNativePaletteChanged: {
        if (nativePalette)
            root.paletteDebounce.restart()
        else
            root.paletteDebounce.stop()
    }
    function publishNativePalette() {
        const payload = root.nativePalette
        if (!payload)
            return
        if (!/^[01][01][0-9a-f]{144}$/.test(payload)) {
            console.warn("[native] invalid palette snapshot ignored")
            return
        }
        send("palette:" + payload)
    }
    function handleBarContextAction(spec) {
        const parts = spec.split(":")
        if (parts.length !== 3)
            return
        const action = parts[0]
        const sectionIdx = Number(parts[1])
        const widgetIdx = Number(parts[2])
        if (action === "layout-mode") {
            Services.BarLayoutService.toggleSettingsMode()
            return
        }
        if (action === "shell-settings") {
            root.hostRequest("settings")
            return
        }
        const names = ["left", "center", "right"]
        if (!Number.isInteger(sectionIdx) || sectionIdx < 0 || sectionIdx >= names.length)
            return
        const secName = names[sectionIdx]
        const list = Services.BarLayoutService.sectionWidgets(secName)
        if (!Number.isInteger(widgetIdx) || widgetIdx < 0 || widgetIdx >= list.length)
            return
        const entry = list[widgetIdx]
        if (!entry || !entry.instanceKey)
            return
        if (action === "remove") {
            Services.BarLayoutService.removeWidget(entry.instanceKey)
        } else if (action === "move-left" && widgetIdx > 0) {
            Services.BarLayoutService.moveWidget(entry.instanceKey, secName, widgetIdx - 1)
        } else if (action === "move-right" && widgetIdx + 1 < list.length) {
            Services.BarLayoutService.moveWidget(entry.instanceKey, secName, widgetIdx + 1)
        } else if (action === "move-section") {
            const nextSec = names[(sectionIdx + 1) % names.length]
            const nextList = Services.BarLayoutService.sectionWidgets(nextSec)
            Services.BarLayoutService.moveWidget(entry.instanceKey, nextSec, nextList.length)
        }
    }
    readonly property string barLayout: {
        if (!active || !desktop || !barLayoutRequested || !Services.SettingsService.settingsReady
                || !Services.BarLayoutService.layoutReady)
            return ""
        const bar = Services.SettingsService.bar
        const appearance = Services.SettingsService.appearance
        // Bind widgetSettingsRevision & widgetInstanceSettings so both in-process
        // settings changes and external file reloads re-publish immediately.
        const _wsRev = Services.SettingsService.widgetSettingsRevision
        const _wsInst = Services.SettingsService.widgetInstanceSettings
        const firstKey = id => {
            const list = Services.BarLayoutService.widgets || []
            for (let i = 0; i < list.length; i++) {
                if (list[i] && list[i].enabled !== false && list[i].id === id && list[i].instanceKey)
                    return String(list[i].instanceKey)
            }
            return id + ":0"
        }
        const clockCfg = Services.SettingsService.widgetSettingsObject("clock", firstKey("clock")) || ({})
        const activeCfg = Services.SettingsService.widgetSettingsObject("active-window", firstKey("active-window")) || ({})
        const batteryCfg = Services.SettingsService.widgetSettingsObject("battery", firstKey("battery")) || ({})
        const brightCfg = Services.SettingsService.widgetSettingsObject("brightness", firstKey("brightness")) || ({})
        const mediaCfg = Services.SettingsService.widgetSettingsObject("media", firstKey("media")) || ({})
        const rawReadout = String(brightCfg.levelReadout || "always")
        const brightnessReadout = (rawReadout === "always" || rawReadout === "transient" || rawReadout === "off")
            ? rawReadout : "always"
        let rawMediaMinWidth = mediaCfg.minWidth
        if (rawMediaMinWidth === null || rawMediaMinWidth === undefined || rawMediaMinWidth === "")
            rawMediaMinWidth = 180
        const mediaMinWidthNumber = Number(rawMediaMinWidth)
        const mediaMinWidth = isFinite(mediaMinWidthNumber)
            ? Math.max(0, Math.min(600, Math.round(mediaMinWidthNumber))) : 180
        const ids = section => Services.BarLayoutService.sectionWidgets(section).map(entry => entry.id)
        return JSON.stringify({
            height: Math.max(40, Math.min(64, Number(bar.height) || 48)),
            bottom: bar.position === "bottom",
            floating: bar.floating === true,
            margin: bar.floating ? Math.max(0, Math.min(24, Number(bar.floatingMargin) || 0)) : 0,
            cornerRadius: appearance.screenRoundedCorners === false
                ? 0 : Math.max(0, Math.min(64, Math.round(Number(appearance.screenCornerRadius) || 0))),
            opacity: Math.max(0.35, Math.min(1, Number(appearance.panelOpacity) || 0.9)),
            seconds: String(clockCfg.timeFormat || "").indexOf("ss") >= 0,
            showDate: clockCfg.showDate !== false,
            showActiveIcon: activeCfg.showIcon !== false,
            activeMaxWidth: Math.max(120, Math.min(480, Math.round(Number(activeCfg.maxWidth) || 240))),
            showBatteryState: batteryCfg.showStateLabel !== false,
            brightnessReadout: brightnessReadout,
            showAudioSpectrum: mediaCfg.showAudioSpectrum !== false,
            mediaMinWidth: mediaMinWidth,
            sections: [ids("left"), ids("center"), ids("right")]
        })
    }
    onBarLayoutChanged: Qt.callLater(publishBarLayout)
    function publishBarLayout() {
        if (!barLayout)
            return
        const line = "bar-layout:" + barLayout
        // Known IDs are ASCII. Never strand an old layout on a discarded line.
        if (line.length > 65536 || /[^ -~]/.test(line)) {
            console.warn("[native] unsupported bar layout; restoring Quick")
            enabled = false
            return
        }
        send(line)
    }
    function stopGrant(domain) {
        if (domain === "settings") {
            root._settingsGrantTimer.stop()
            root._pendingSettingsGrant = false
            root._pendingSettingsTries = 0
        } else {
            root._layoutGrantTimer.stop()
            root._pendingLayoutGrant = false
            root._pendingLayoutTries = 0
        }
    }
    function tryGrantFileLease(domain) {
        if (!root.active || !root.mounted) {
            root.stopGrant(domain)
            return
        }
        if (domain === "settings") {
            if (root.settingsLeaseActive || !root._pendingSettingsGrant) {
                root.stopGrant(domain)
                return
            }
            if (Services.SettingsService.pauseFileWriter()) {
                root.stopGrant(domain)
                root.settingsLeaseActive = true
                console.info("[native] config lease granted settings", root.generation)
                root.send("config-lease:2:granted:settings")
                return
            }
            if (!Services.SettingsService.settingsReady || ++root._pendingSettingsTries > 10) {
                root.stopGrant(domain)
                console.info("[native] config lease denied settings", root.generation)
                root.send("config-lease:2:denied:settings")
            }
        } else if (domain === "layout") {
            if (root.layoutLeaseActive || !root._pendingLayoutGrant) {
                root.stopGrant(domain)
                return
            }
            if (Services.BarLayoutService.pauseFileWriter()) {
                root.stopGrant(domain)
                root.layoutLeaseActive = true
                console.info("[native] config lease granted layout", root.generation)
                root.send("config-lease:2:granted:layout")
                return
            }
            if (!Services.BarLayoutService.layoutReady || ++root._pendingLayoutTries > 10) {
                root.stopGrant(domain)
                console.info("[native] config lease denied layout", root.generation)
                root.send("config-lease:2:denied:layout")
            }
        }
    }
    function acquireFileLease(domain) {
        if (!root.active || !root.mounted || !root.configLeaseV2)
            return
        if (domain === "settings") {
            if (root.settingsLeaseActive) {
                root.send("config-lease:2:granted:settings")
                return
            }
            if (root._pendingSettingsGrant)
                return
            if (Services.SettingsService.pauseFileWriter()) {
                root.settingsLeaseActive = true
                console.info("[native] config lease granted settings", root.generation)
                root.send("config-lease:2:granted:settings")
                return
            }
            if (!Services.SettingsService.settingsReady) {
                console.info("[native] config lease denied settings", root.generation)
                root.send("config-lease:2:denied:settings")
                return
            }
            root._pendingSettingsGrant = true
            root._pendingSettingsTries = 0
            root._settingsGrantTimer.restart()
        } else if (domain === "layout") {
            if (root.layoutLeaseActive) {
                root.send("config-lease:2:granted:layout")
                return
            }
            if (root._pendingLayoutGrant)
                return
            if (Services.BarLayoutService.pauseFileWriter()) {
                root.layoutLeaseActive = true
                console.info("[native] config lease granted layout", root.generation)
                root.send("config-lease:2:granted:layout")
                return
            }
            if (!Services.BarLayoutService.layoutReady) {
                console.info("[native] config lease denied layout", root.generation)
                root.send("config-lease:2:denied:layout")
                return
            }
            root._pendingLayoutGrant = true
            root._pendingLayoutTries = 0
            root._layoutGrantTimer.restart()
        }
    }
    function releaseFileLease(domain) {
        if (domain === "settings") {
            root.stopGrant(domain)
            if (!root.settingsLeaseActive)
                return
            root.settingsLeaseActive = false
            Services.SettingsService.resumeFileWriter()
            console.info("[native] config lease released settings", root.generation)
        } else if (domain === "layout") {
            root.stopGrant(domain)
            if (!root.layoutLeaseActive)
                return
            root.layoutLeaseActive = false
            Services.BarLayoutService.resumeFileWriter()
            console.info("[native] config lease released layout", root.generation)
        }
    }
    function cancelFileLease(domain) {
        if (domain === "settings" && root._pendingSettingsGrant) {
            root.stopGrant(domain)
            console.info("[native] config lease cancelled settings", root.generation)
            return
        }
        if (domain === "layout" && root._pendingLayoutGrant) {
            root.stopGrant(domain)
            console.info("[native] config lease cancelled layout", root.generation)
            return
        }
        root.releaseFileLease(domain)
    }
    function releaseConfigLease() {
        root.releaseFileLease("settings")
        root.releaseFileLease("layout")
        if (!configLeaseActive)
            return
        configLeaseActive = false
        Services.LauncherService.railExternalWriter = false
        console.info("[native] config lease released", generation)
    }
    function reconcile() {
        if (!wanted) {
            releaseConfigLease()
            if (child.running && !stopping) {
                stopping = true
                child.signal(15)
            }
            return
        }
        if (!child.running && !stopping) {
            releaseConfigLease()
            missed = 0
            generation++
            coverCapable = false
            commandCatalogRequested = false
            bluetoothCapable = false
            bluetoothRequested = false
            multiOutputCapable = false
            barLayoutRequested = false
            barFullscreenRequested = false
            barDevicesRequested = false
            barHintRequested = false
            barNoticesRequested = false
            barCalendarRequested = false
            barMediaRequested = false
            wallpaperRequested = false
            paletteRequested = false
            configLeaseActive = false
            configLeaseV2 = false
            settingsLeaseActive = false
            layoutLeaseActive = false
            _pendingSettingsGrant = false
            _pendingLayoutGrant = false
            setNoticeHold(false)
            preferencesRequested = false
            preferencesExpanded = false
            fontsRequested = false
            publishedPreferences = null
            receipts = false
            sent = 0
            acknowledged = 0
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

    // Project only the controls the native child can display. Font discovery
    // waits for the first real settings opening, never the launcher hot path.
    property bool preferencesRequested: false
    // `prefs:2` opts into the expanded page set; `prefs:1` keeps the legacy
    // three-page projection so an older child still parses the snapshot.
    property bool preferencesExpanded: false
    property bool fontsRequested: false
    property int preferenceRevision: 0
    property var preferenceColors: null
    property var publishedPreferences: null
    readonly property var preferences: active && preferencesRequested && preferenceColors && Services.SettingsService.settingsReady
        ? Preferences.project(Services.SettingsService, Services.Tr, fontsRequested ? Services.FontService : ({}),
                              preferenceColors, preferencesExpanded) : null
    onPreferencesChanged: Qt.callLater(publishPreferences)
    function publishPreferences() {
        if (!preferences)
            return
        publishedPreferences = preferences
        const view = JSON.stringify(publishedPreferences, (key, data) => key === "values" ? undefined : data)
        send("prefs:" + (++preferenceRevision) + ":" + view)
    }
    function adjustPreference(line) {
        const match = /^adjust:([0-9]+):([0-9]+):(-1|[0-9]+)$/.exec(line)
        if (!match || !preferences || preferences !== publishedPreferences || Number(match[1]) !== preferenceRevision
                || !Preferences.apply(Services.SettingsService, preferences, Number(match[2]), Number(match[3]))) {
            console.warn("[native] ignored stale or unavailable preference")
            Qt.callLater(publishPreferences)
            return
        }
        console.info("[native] preference applied", match[2])
        Qt.callLater(publishPreferences)
    }
    function editPreference(line) {
        const match = /^edit:([0-9]+):([0-9]+):(.*)$/.exec(line)
        let ok = false
        if (match && preferences && preferences === publishedPreferences && Number(match[1]) === preferenceRevision
                && match[3].length <= 12288) {
            try {
                ok = Preferences.commitText(Services.SettingsService, Services.WallpaperService,
                        Services.LocationService, preferences, Number(match[2]), decodeURIComponent(match[3]))
            } catch (error) {
                ok = false
            }
        }
        console.info("[native] text commit", ok ? "accepted" : "rejected")
        Qt.callLater(publishPreferences)
    }

    // Old children do not request a catalog. Keep their control protocol
    // intact, and refresh translations when the user changes language.
    property bool commandCatalogRequested: false
    readonly property string commandCatalog: active && commandCatalogRequested
        ? Services.LauncherService.nativeCommandCatalog() : ""
    onCommandCatalogChanged: {
        if (commandCatalog)
            send("commands:" + commandCatalog)
    }

    // Arm just this opening. Consume the reply before entering the service.
    property bool coverCapable: false
    property string question: ""
    property string armedQuestion: ""
    property string runningQuestion: ""
    property Timer armDelay: Timer {
        interval: 250
        onTriggered: {
            if (!root.active || !root.question)
                return
            root.armedQuestion = root.question
            root.send("armed:" + root.question)
        }
    }
    function withdraw() {
        armDelay.stop()
        question = ""
        armedQuestion = ""
        runningQuestion = ""
    }
    onActiveChanged: { if (!active) withdraw() }
    function ask(token) {
        withdraw()
        if (!coverCapable || !commandCatalogRequested || !/^cmd-[a-z]+:[0-9]+$/.test(token)
                || !Services.LauncherService.nativeConfirmationAction(token.split(":")[0]))
            return
        question = token
        armDelay.restart()
    }
    function answer(token) {
        if (!token || token !== armedQuestion || token !== question)
            return
        armedQuestion = ""
        const action = Services.LauncherService.nativeConfirmationAction(token.split(":")[0])
        runningQuestion = token
        if (!action || !Services.SessionService.execute(action))
            finishQuestion(false)
    }
    function finishQuestion(ok) {
        send((ok ? "completed:" : "refused:") + runningQuestion)
        withdraw()
    }
    // Ignore completions after dismissal and unrelated session requests.
    property Connections sessionReply: Connections {
        target: Services.SessionService
        function onActionFinished(actionId, success, message) {
            if (root.runningQuestion && root.runningQuestion === root.question
                    && Services.LauncherService.nativeConfirmationAction(root.question.split(":")[0]) === actionId)
                root.finishQuestion(success)
        }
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
                if (line.startsWith("hello:")) {
                    // Capabilities after `hello:1:ordered-receipts` are additive.
                    // A child without `multi-output` must never yield Quick on
                    // multi-screen desktops.
                    const parts = line.split(":")
                    const validHeader = parts.length >= 3 && parts[1] === "1" && parts[2] === "ordered-receipts"
                    const extras = parts.slice(3)
                    const knownExtras = extras.every(cap => cap === "bluetooth" || cap === "multi-output")
                    if (!validHeader || !knownExtras || root.yielded) {
                        console.warn("[native] incompatible bridge; keeping Quick")
                        root.enabled = false
                        return
                    }
                    const supportsMulti = extras.indexOf("multi-output") >= 0
                    if (Quickshell.screens.length > 1 && !supportsMulti) {
                        console.warn("[native] child lacks multi-output support; keeping Quick")
                        root.enabled = false
                        return
                    }
                    root.receipts = true
                    root.bluetoothCapable = extras.indexOf("bluetooth") >= 0
                    root.multiOutputCapable = supportsMulti
                } else if (line === "ready") {
                    if (Quickshell.screens.length > 1 && !root.multiOutputCapable) {
                        console.warn("[native] legacy child lacks multi-output support; keeping Quick")
                        root.enabled = false
                        return
                    }
                    root.yielded = true
                    const current = root.generation
                    Qt.callLater(() => {
                        if (root.wanted && child.running && root.yielded && !root.stopping && current === root.generation)
                            child.write(root.receipts ? "+v1:" + current + "\n" : "+")
                    })
                } else if (line === "mounted" && root.yielded) {
                    // active rebinds reservation, rail, ranks and shell.qml's
                    // look. Never replay actions from a previous generation.
                    root.mounted = true
                    root.syncBell()
                    console.info("[native] mounted", root.desktop ? "desktop" : "launcher",
                                 root.receipts ? "v1" : "legacy", root.generation)
                } else if (root.mounted && root.desktop && line === "bar-layout:1") {
                    // Only the managed bar may subscribe, and only after it has
                    // mounted. The subscription is also the capability signal
                    // for the dynamic Bluetooth link the layout may enable.
                    if (!root.barLayoutRequested) {
                        root.barLayoutRequested = true
                        root.bluetoothCapable = true
                        console.info("[native] bar layout subscribed", root.generation)
                    }
                } else if (root.mounted && root.desktop && line === "bar-fullscreen:1") {
                    if (!root.barFullscreenRequested) {
                        root.barFullscreenRequested = true
                        console.info("[native] bar fullscreen subscribed", root.generation)
                    }
                } else if (root.mounted && root.desktop && line === "bar-devices:1") {
                    if (!root.barDevicesRequested) {
                        root.barDevicesRequested = true
                        console.info("[native] bar devices subscribed", root.generation)
                    }
                } else if (root.mounted && root.desktop && line === "bar-hint:1") {
                    if (!root.barHintRequested) {
                        root.barHintRequested = true
                        console.info("[native] bar hint subscribed", root.generation)
                    }
                } else if (root.mounted && root.desktop && line === "bar-notices:1") {
                    if (!root.barNoticesRequested) {
                        root.barNoticesRequested = true
                        console.info("[native] bar notices subscribed", root.generation)
                    }
                } else if (root.mounted && root.desktop && line === "bar-calendar:1") {
                    if (!root.barCalendarRequested) {
                        root.barCalendarRequested = true
                        console.info("[native] bar calendar subscribed", root.generation)
                    }
                } else if (root.mounted && root.desktop && line === "bar-media:1") {
                    if (!root.barMediaRequested) {
                        root.barMediaRequested = true
                        console.info("[native] bar media subscribed", root.generation)
                    }
                } else if (root.mounted && root.desktop && line === "wallpaper:1") {
                    if (!root.wallpaperRequested) {
                        root.wallpaperRequested = true
                        console.info("[native] wallpaper subscribed", root.generation)
                    }
                } else if (root.mounted && root.desktop && line === "palette:1") {
                    if (!root.paletteRequested) {
                        root.paletteRequested = true
                        console.info("[native] palette subscribed", root.generation)
                    }
                } else if (root.mounted && line === "config-lease:1") {
                    if (!root.configLeaseActive && root.active) {
                        root.configLeaseActive = true
                        Services.LauncherService.railExternalWriter = true
                        console.info("[native] config lease granted", root.generation)
                        root.send("config-lease:1")
                    }
                } else if (root.mounted && line === "config-lease:2") {
                    if (!root.configLeaseV2 && root.active) {
                        root.configLeaseV2 = true
                        console.info("[native] config lease v2 ready", root.generation)
                        root.send("config-lease:2:ready")
                    }
                } else if (root.mounted && root.configLeaseV2 && line === "config-lease:2:acquire:settings") {
                    root.acquireFileLease("settings")
                } else if (root.mounted && root.configLeaseV2 && line === "config-lease:2:acquire:layout") {
                    root.acquireFileLease("layout")
                } else if (root.mounted && root.configLeaseV2 && line === "config-lease:2:release:settings") {
                    root.releaseFileLease("settings")
                } else if (root.mounted && root.configLeaseV2 && line === "config-lease:2:release:layout") {
                    root.releaseFileLease("layout")
                } else if (root.mounted && root.configLeaseV2 && line === "config-lease:2:cancel:settings") {
                    root.cancelFileLease("settings")
                } else if (root.mounted && root.configLeaseV2 && line === "config-lease:2:cancel:layout") {
                    root.cancelFileLease("layout")
                } else if (root.mounted && line === "bluetooth:1") {
                    // One subscription per mount. A reconnect gets nothing
                    // replayed until the new child asks again.
                    if (root.bluetoothCapable && !root.bluetoothRequested) {
                        root.bluetoothRequested = true
                        console.info("[native] bluetooth subscribed", root.generation)
                    }
                } else if (root.mounted && root.bluetoothCapable && line === "bluetooth:0") {
                    root.bluetoothRequested = false
                    console.info("[native] bluetooth unsubscribed", root.generation)
                } else if (line.startsWith("ack:") || line.startsWith("reject:")) {
                    root.receipt(line)
                } else if (line === "oversize:" + root.generation) {
                    console.warn("[native] oversized snapshot discarded")
                } else if (line === "pong") {
                    root.missed = 0
                } else if (root.mounted && line === "cover:1") {
                    root.coverCapable = true
                } else if (root.active && line.startsWith("question:")) {
                    root.ask(line.slice(9))
                } else if (root.active && line === "withdraw") {
                    root.withdraw()
                } else if (root.active && line.startsWith("confirmed:")) {
                    root.answer(line.slice(10))
                } else if (root.mounted && line === "catalog:1") {
                    root.commandCatalogRequested = true
                } else if (root.active && (line === "prefs:1" || line === "prefs:2")) {
                    root.preferencesRequested = true
                    root.preferencesExpanded = line === "prefs:2"
                } else if (root.active && root.preferencesRequested && line === "prefs:fonts") {
                    root.fontsRequested = true
                } else if (root.active && root.preferencesRequested && line.startsWith("adjust:")) {
                    root.adjustPreference(line)
                } else if (root.active && root.preferencesRequested && line.startsWith("edit:")) {
                    root.editPreference(line)
                } else if (root.active && root.commandCatalogRequested && line.startsWith("builtin:")) {
                    Services.LauncherService.activateNativeCommand(line.slice(8))
                } else if (root.active && (line === "rail:0" || line === "rail:1")) {
                    Services.LauncherService.railExpanded = line === "rail:1"
                } else if (root.active && line.startsWith("launched:")) {
                    Services.LaunchCountService.recordLaunch(decodeURIComponent(line.slice(9)))
                } else if (root.active && root.barActive && root.barDevicesRequested
                           && line.startsWith("brightness-set:")) {
                    const pct = Number(line.slice(15))
                    if (Number.isInteger(pct) && pct >= 1 && pct <= 100)
                        Services.BrightnessService.setBrightness(pct / 100)
                } else if (root.active && root.barActive && root.barDevicesRequested && line === "lid-toggle") {
                    if (Services.LidService.available)
                        Services.LidService.setEnabled(!Services.LidService.enabled)
                } else if (root.active && root.barActive && root.barDevicesRequested && line === "wifi-toggle") {
                    Services.NetworkService.setWifiEnabled(!Services.NetworkService.wifiEnabled)
                } else if (root.active && root.barActive && root.barDevicesRequested && line === "wifi-scan") {
                    Services.NetworkService.scan()
                } else if (root.active && root.barActive && root.barDevicesRequested && line.startsWith("wifi-connect:")) {
                    try {
                        const ssid = decodeURIComponent(line.slice(13))
                        if (ssid)
                            Services.NetworkService.connect(ssid, "", false, "")
                    } catch (e) {}
                } else if (root.active && root.barActive && root.barDevicesRequested && line.startsWith("wifi-disconnect:")) {
                    try {
                        const ssid = decodeURIComponent(line.slice(16))
                        if (ssid)
                            Services.NetworkService.disconnect(ssid)
                    } catch (e) {}
                } else if (root.active && root.barActive && root.barDevicesRequested && line === "bt-scan") {
                    if (Services.BluetoothService.enabled)
                        Services.BluetoothService.startScan()
                } else if (root.active && root.barActive && root.barDevicesRequested && line.startsWith("bt-device:")) {
                    try {
                        const addr = decodeURIComponent(line.slice(10))
                        const devs = Services.BluetoothService.devices && Services.BluetoothService.devices.values
                            ? Array.from(Services.BluetoothService.devices.values) : []
                        const target = devs.find(d => d && String(d.address || "") === addr)
                        if (target) {
                            if (target.connected)
                                Services.BluetoothService.disconnectDevice(target)
                            else
                                Services.BluetoothService.connectDeviceWithTrust(target)
                        }
                    } catch (e) {}
                } else if (root.active && root.barActive && (root.barDevicesRequested || root.barCalendarRequested)
                           && line.startsWith("sidebar:")) {
                    const page = line.slice(8)
                    if (["notifications", "bluetooth", "network", "battery", "calendar"].indexOf(page) >= 0)
                        root.hostRequest("sidebar:" + page)
                } else if (root.active && root.barActive && root.barCalendarRequested && line.startsWith("calendar-toggle:")) {
                    try {
                        const evId = decodeURIComponent(line.slice(16))
                        if (evId)
                            Services.CalendarService.toggleEventDone(evId)
                    } catch (e) {}
                } else if (root.active && root.barActive && root.barCalendarRequested && line === "weather-refresh") {
                    Services.WeatherService.refresh()
                } else if (root.active && root.barActive && root.barDevicesRequested && line.startsWith("bar-context:")) {
                    root.handleBarContextAction(line.slice(12))
                } else if (root.active && root.barActive && root.barNoticesRequested && line.startsWith("notice-")) {
                    root.handleNoticeIntent(line)
                } else if (root.active && root.barActive && (root.bluetoothRequested || root.barDevicesRequested)
                           && (line === "bluetooth" || line === "bt-toggle")) {
                    if (line === "bluetooth" || Services.BluetoothService.bluetoothAvailable)
                        root.hostRequest(line)
                } else if (root.active && ["settings", "notifications", "dnd", "opening", "classic"].indexOf(line) >= 0) {
                    if (line === "opening")
                        root.withdraw()
                    root.hostRequest(line)
                }
            }
        }
        onExited: (code, status) => {
            const unexpected = !root.stopping
            root.releaseConfigLease()
            root.yielded = false
            root.mounted = false
            root.stopping = false
            root.setNoticeHold(false)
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
        function preferences() {
            if (!root.publishedPreferences || !root.preferences || Services.IslandService.expanded)
                Services.SettingsService.togglePanel()
            else
                root.send("preferences")
        }
        function stop() { root.enabled = false }
        function start() { root.enabled = root.configured; Qt.callLater(root.reconcile) }
        function status(): string {
            return !root.active ? "quick" : root.desktop ? "desktop" : "launcher"
        }
    }
}
