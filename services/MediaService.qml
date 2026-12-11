pragma Singleton

import Quickshell
import Quickshell.Io
import Quickshell.Services.Mpris
import QtQuick

// Normalize the active MPRIS player into a single media state surface.
Singleton {
    id: root

    readonly property bool _artDebugEnabled:
        (Quickshell.env("AFLOAT_MEDIA_ART_DEBUG") || "").trim() === "1"

    property int _positionTick: 0
    property string _preferredPlayerKey: ""
    property var _activePlayerRef: null
    // App pinned to the front of the surface, persisted so it outlives a
    // player re-registering and a shell restart. It keeps the surface while it
    // has a player that is playing or paused.
    readonly property string pinnedSource: {
        const stored = SettingsService.media ? SettingsService.media.pinnedSource : ""
        return stored != null ? String(stored) : ""
    }
    // Debounce timestamp (ms) to suppress auto-switching when multiple players
    // are simultaneously playing; the selection only switches if a different
    // player has been preferred for longer than this window.
    property real _lastSelectionChangeAt: 0
    readonly property real _selectionDebounceMs: 800
    property string artUrl: ""
    property string _lastArtKey: ""
    property string _lastArtPlayerKey: ""
    property string _lastArtTitle: ""
    property string _lastArtArtist: ""
    property bool _artRecoveryPending: false
    property real _artRecoveryStartedAt: 0
    property var _artUrlCache: ({})
    property var _failedArtUrlCache: ({})
    property string _lastSeenArtKey: ""
    // A direct art URL rejected as stale for the current track key, and when
    // it was first seen there; see the settled-stale adoption in _syncArtUrl.
    property string _staleArtCandidateKey: ""
    property string _staleArtCandidateUrl: ""
    property real _staleArtCandidateSince: 0
    property int _cacheVersion: 0
    // Per player: when it last started content while playing, and which track
    // that content was, so a new track inside an already-playing player counts
    // as newly started media.
    property var _playerLastActivityAt: ({})
    property var _playerLastTrackKey: ({})
    property var _playerWasPlaying: ({})
    // One-shot trace: the pinned source last seen holding against a newer one,
    // so a stuck surface can be read out of the log afterwards.
    property string _lastPinnedHoldLog: ""

    readonly property var activePlayer: root._activePlayerRef
    readonly property bool hasPlayer: activePlayer !== null
    // Live list of all MPRIS players for control-center listing.
    readonly property var playerList: Mpris.players.values
    readonly property int playerCount: root.playerList.length
    readonly property int activePlayerIndex: {
        const players = root.playerList
        const current = root.activePlayer
        if (!current)
            return -1

        for (let i = 0; i < players.length; i += 1) {
            if (players[i] === current)
                return i
        }
        return -1
    }

    // State word for any player, not just the one on screen: a source list
    // shows what every listed player is doing. Declared above the properties
    // that call it: a binding evaluated during construction cannot see a
    // function declared later in this file.
    function playerPlaybackState(player) {
        if (!player)
            return "stopped"
        if (player.playbackState === MprisPlaybackState.Playing)
            return "playing"
        if (player.playbackState === MprisPlaybackState.Paused)
            return "paused"
        return "stopped"
    }

    readonly property bool playing: root.playbackState === "playing"
    // Identity of the player the surface is showing, and whether the user
    // pinned it: a hovering source list needs both to render the switch state.
    readonly property string activePlayerKey: root._artPlayerKey(root.activePlayer)
    readonly property string playerName:
        hasPlayer ? (activePlayer.identity || activePlayer.desktopEntry || "") : ""
    readonly property string desktopEntry:
        hasPlayer ? (activePlayer.desktopEntry || "") : ""
    readonly property string title:
        hasPlayer ? (activePlayer.trackTitle || "") : ""
    readonly property string artist:
        hasPlayer ? (activePlayer.trackArtist || "") : ""
    readonly property string album:
        hasPlayer ? (activePlayer.trackAlbum || "") : ""
    readonly property int positionMs: {
        root._positionTick
        if (!hasPlayer || !activePlayer.positionSupported)
            return 0
        // `position` is absent for a frame after a player appears, and undefined
        // assigned to an int warns on every track change.
        return Math.max(0, Math.round((Number(activePlayer.position) || 0) * 1000))
    }
    readonly property int lengthMs:
        hasPlayer && activePlayer.lengthSupported
            ? Math.max(0, Math.round(activePlayer.length * 1000))
            : 0
    readonly property bool canGoPrevious:
        hasPlayer && activePlayer.canControl && activePlayer.canGoPrevious
    readonly property bool canTogglePlayback:
        hasPlayer && activePlayer.canControl && activePlayer.canTogglePlaying
    readonly property bool canGoNext:
        hasPlayer && activePlayer.canControl && activePlayer.canGoNext
    readonly property bool canSeek:
        hasPlayer && activePlayer.canControl && activePlayer.canSeek && activePlayer.positionSupported
    readonly property string playbackState: root.playerPlaybackState(root.activePlayer)

    signal mediaChanged()

    function _cloneArtCache(cache) {
        if (!cache || typeof cache !== "object")
            return ({})

        return Object.assign({}, cache)
    }

    function _debugArtLog(event, player, artUrl, extra) {
        if (!root._artDebugEnabled)
            return

        const safePlayer = player || root.activePlayer
        const payload = {
            event: event,
            player: safePlayer ? (safePlayer.identity || safePlayer.desktopEntry || "") : "",
            title: safePlayer ? (safePlayer.trackTitle || "") : "",
            artist: safePlayer ? (safePlayer.trackArtist || "") : "",
            trackArtUrl: safePlayer ? root._normalizeArtUrl(safePlayer.trackArtUrl || "") : "",
            artUrl: root._normalizeArtUrl(artUrl != null ? artUrl : root.artUrl),
            failed: root._isFailedArtUrl(artUrl != null ? artUrl : root.artUrl),
            recoveryPending: root._artRecoveryPending,
            recoveryStartedAt: root._artRecoveryStartedAt
        }

        if (extra && typeof extra === "object")
            Object.assign(payload, extra)

        console.log("[afloat:MediaArt]", JSON.stringify(payload))
    }

    function _rememberArtContext(playerKey, artKey, trackTitle, trackArtist) {
        root._lastArtPlayerKey = playerKey
        root._lastArtKey = artKey
        root._lastArtTitle = trackTitle
        root._lastArtArtist = trackArtist
    }

    function _applyLoadedArtCache(cache) {
        root._artUrlCache = root._cloneArtCache(cache)

        if (root.hasPlayer)
            root._syncArtUrl()
    }

    // Unique per player instance: two windows of the same app are distinct
    // D-Bus names. identity/desktopEntry alone would conflate them.
    function _artPlayerKey(player) {
        if (!player)
            return ""

        const dbusName = root._normalizeArtUrl(player.dbusName || "")
        if (dbusName !== "")
            return dbusName

        if (player.uniqueId !== undefined && player.uniqueId !== null && player.uniqueId !== "")
            return "uid:" + player.uniqueId

        return player.identity || player.desktopEntry || ""
    }

    // Stable key for one player, for surfaces that let the user pick a source.
    function playerKey(player) {
        return root._artPlayerKey(player)
    }

    // App identity a pin is stored against: stable across a player's D-Bus
    // instance (a browser re-registers under a new name) and across sessions.
    function playerEntry(player) {
        if (!player)
            return ""
        return String(player.desktopEntry || player.identity || "")
    }

    function _artKey(player) {
        if (!player)
            return ""

        return [
            root._artPlayerKey(player),
            player.trackTitle || "",
            player.trackArtist || ""
        ].join("|")
    }

    function _isBrowserPlayer(player) {
        if (!player)
            return false
        const identity = (player.identity || "").toLowerCase()
        const desktopEntry = (player.desktopEntry || "").toLowerCase()
        return identity.indexOf("firefox") !== -1
            || identity.indexOf("chromium") !== -1
            || identity.indexOf("chrome") !== -1
            || desktopEntry.indexOf("firefox") !== -1
            || desktopEntry.indexOf("chromium") !== -1
            || desktopEntry.indexOf("chrome") !== -1
    }

    function _artRecoveryTimeout(player) {
        return root._isBrowserPlayer(player) ? 30000 : 15000
    }

    function _cacheArtUrl(artKey, artUrl) {
        const normalizedArtUrl = root._normalizeArtUrl(artUrl)
        if (!artKey || !normalizedArtUrl)
            return

        const cache = root._cloneArtCache(root._artUrlCache)
        const keys = Object.keys(cache)
        if (keys.length >= 200) {
            const oldestKey = keys[0]
            delete cache[oldestKey]
        }
        cache[artKey] = normalizedArtUrl
        root._artUrlCache = cache
        root._cacheVersion += 1
        artCacheAdapter.artUrlCache = cache
        artCacheSaveTimer.restart()
    }

    function _normalizeArtUrl(artUrl) {
        return artUrl != null ? String(artUrl).trim() : ""
    }

    function _lookupCachedArtUrl(artKey) {
        if (!artKey)
            return ""

        const cachedArtUrl = root._artUrlCache[artKey] || ""
        return root._isFailedArtUrl(cachedArtUrl) ? "" : cachedArtUrl
    }

    // True when this art URL was previously cached under a different track
    // and not under the given one: the caller is looking at a stale cover
    // (e.g. a paused video's art lingering after the title switched back).
    // Album art legitimately shared across tracks is cached under the
    // current key too, so it is never reported stale.
    function _isArtUrlStaleForTrack(artUrl, trackTitle, trackArtist) {
        const wantedUrl = root._normalizeArtUrl(artUrl)
        const wantedTitle = trackTitle != null ? String(trackTitle) : ""
        const wantedArtist = trackArtist != null ? String(trackArtist) : ""
        if (wantedUrl === "" || (wantedTitle === "" && wantedArtist === ""))
            return false

        const cache = root._artUrlCache || {}
        const keys = Object.keys(cache)
        let foundCurrent = false
        let foundOther = false
        for (let index = 0; index < keys.length; index += 1) {
            if (root._normalizeArtUrl(cache[keys[index]]) !== wantedUrl)
                continue
            const parts = String(keys[index]).split("|")
            if (parts.length < 3)
                continue
            const cachedArtist = parts.pop()
            const cachedTitle = parts.pop()
            if (cachedTitle === wantedTitle && cachedArtist === wantedArtist)
                foundCurrent = true
            else
                foundOther = true
        }
        return foundOther && !foundCurrent
    }

    // Look up a previously seen cover by track identity across players: when
    // a video takes over the active player, the still-playing music track's
    // cover is no longer the current player's art, but it survives here.
    function _cachedArtForTrack(trackTitle, trackArtist) {
        const wantedTitle = trackTitle != null ? String(trackTitle) : ""
        const wantedArtist = trackArtist != null ? String(trackArtist) : ""
        if (wantedTitle === "" && wantedArtist === "")
            return ""

        const cache = root._artUrlCache || {}
        const keys = Object.keys(cache)
        for (let index = 0; index < keys.length; index += 1) {
            const parts = String(keys[index]).split("|")
            if (parts.length < 3)
                continue
            const cachedArtist = parts.pop()
            const cachedTitle = parts.pop()
            if (cachedTitle !== wantedTitle || cachedArtist !== wantedArtist)
                continue
            const cachedArtUrl = root._normalizeArtUrl(cache[keys[index]])
            if (cachedArtUrl !== "" && !root._isFailedArtUrl(cachedArtUrl))
                return cachedArtUrl
        }
        return ""
    }

    function _isFailedArtUrl(artUrl) {
        const normalizedArtUrl = root._normalizeArtUrl(artUrl)
        return !!(normalizedArtUrl && root._failedArtUrlCache[normalizedArtUrl])
    }

    function _rememberFailedArtUrl(artUrl) {
        const normalizedArtUrl = root._normalizeArtUrl(artUrl)
        if (!normalizedArtUrl || root._isFailedArtUrl(normalizedArtUrl))
            return

        const failedCache = root._cloneArtCache(root._failedArtUrlCache)
        failedCache[normalizedArtUrl] = true
        root._failedArtUrlCache = failedCache

        // A cover that just failed to open is worthless as a cached fallback:
        // the bar would only retry the same dead temp file and blank the slot.
        // Drop its entries so this URL is never handed back as a track's art.
        const cache = root._artUrlCache || {}
        const keys = Object.keys(cache)
        let pruned = null
        for (let index = 0; index < keys.length; index += 1) {
            if (root._normalizeArtUrl(cache[keys[index]]) !== normalizedArtUrl)
                continue
            if (pruned === null)
                pruned = root._cloneArtCache(cache)
            delete pruned[keys[index]]
        }
        if (pruned !== null) {
            root._artUrlCache = pruned
            root._cacheVersion += 1
            artCacheAdapter.artUrlCache = pruned
            artCacheSaveTimer.restart()
        }
    }

    function reportArtLoadFailure(artUrl) {
        const failedArtUrl = root._normalizeArtUrl(artUrl)
        if (!failedArtUrl)
            return

        root._rememberFailedArtUrl(failedArtUrl)
        root._debugArtLog("load-failure", root.activePlayer, failedArtUrl)

        if (root._normalizeArtUrl(root.artUrl) === failedArtUrl) {
            root.artUrl = ""
            root._artRecoveryPending = root.hasPlayer && root._artKey(root.activePlayer) !== ""
            root._artRecoveryStartedAt = root._artRecoveryPending ? Date.now() : 0
        }

        if (root.hasPlayer)
            root._syncArtUrl()
    }

    // Identity of the content a player is showing, not just its label: a course
    // video keeps the same page title across lessons, so the player's own track
    // counter (mpris:trackid / xesam:url / xesam:title changes) and the running
    // time are what actually move when the next item starts.
    function _playerTrackKey(player) {
        if (!player)
            return ""

        const lengthSeconds = Number(player.length)
        return [
            player.uniqueId,
            isFinite(lengthSeconds) ? Math.round(lengthSeconds) : 0,
            player.trackTitle || "",
            player.trackArtist || ""
        ].join("|")
    }

    function _selectActivePlayer() {
        const players = Mpris.players.values
        const now = Date.now()
        const current = root._activePlayerRef
        const currentKey = root._artPlayerKey(current)

        let preferredPlayer = null
        let bestPlayingPlayer = null
        let bestActivityAt = -1

        // Recency of the content each player started, not just of the
        // transition into playing: a video that begins inside a browser that
        // was already playing is newly started media too, and must preempt
        // the older source instead of inheriting its slot. Pausing the newer
        // player still falls back to the one that kept playing.
        const wasPlayingMap = Object.assign({}, root._playerWasPlaying || {})
        const activityMap = Object.assign({}, root._playerLastActivityAt || {})
        const trackKeyMap = Object.assign({}, root._playerLastTrackKey || {})
        let wasPlayingDirty = false
        let activityDirty = false
        let trackKeyDirty = false

        for (let index = 0; index < players.length; index += 1) {
            const player = players[index]
            if (!player)
                continue

            const playerKey = root._artPlayerKey(player)

            if (playerKey !== "" && playerKey === root._preferredPlayerKey)
                preferredPlayer = player

            const isPlaying = !!player.isPlaying
            const wasPlaying = !!wasPlayingMap[playerKey]
            const trackKey = root._playerTrackKey(player)
            const seenTrackKey = trackKeyMap[playerKey]
            const trackStarted = seenTrackKey !== undefined && seenTrackKey !== trackKey

            if (isPlaying && (!wasPlaying || trackStarted)) {
                activityMap[playerKey] = now
                activityDirty = true
            }
            if (seenTrackKey !== trackKey) {
                trackKeyMap[playerKey] = trackKey
                trackKeyDirty = true
            }
            if (wasPlaying !== isPlaying) {
                wasPlayingMap[playerKey] = isPlaying
                wasPlayingDirty = true
            }

            if (!isPlaying)
                continue

            const activityAt = activityMap[playerKey] || 0
            const ties = bestPlayingPlayer !== null && activityAt === bestActivityAt
            if (bestPlayingPlayer === null || activityAt > bestActivityAt
                    // Equal recency keeps the player already on screen: the
                    // order of `Mpris.players` says nothing about which media
                    // started last. A cold start has nothing on screen yet and
                    // keeps the list order the bar used before recency existed.
                    || (ties && (currentKey === "" || playerKey === currentKey))) {
                bestPlayingPlayer = player
                bestActivityAt = activityAt
            }
        }

        // Prune stale keys for players that disappeared
        const liveKeys = {}
        for (let p = 0; p < players.length; p += 1) {
            const k = root._artPlayerKey(players[p])
            if (k !== "")
                liveKeys[k] = true
        }
        for (const k in activityMap) {
            if (!liveKeys[k]) {
                delete activityMap[k]
                activityDirty = true
            }
        }
        for (const k in trackKeyMap) {
            if (!liveKeys[k]) {
                delete trackKeyMap[k]
                trackKeyDirty = true
            }
        }
        for (const k in wasPlayingMap) {
            if (!liveKeys[k]) {
                delete wasPlayingMap[k]
                wasPlayingDirty = true
            }
        }

        if (activityDirty)
            root._playerLastActivityAt = activityMap
        if (trackKeyDirty)
            root._playerLastTrackKey = trackKeyMap
        if (wasPlayingDirty)
            root._playerWasPlaying = wasPlayingMap

        // A pinned app owns the surface while it has a player that is playing or
        // paused: pinning states a preference, so media starting later does not
        // take it away. A stopped pinned app holds nothing; the pin itself stays
        // for the next time that app plays.
        if (root.pinnedSource !== "") {
            let pinnedPlayer = null
            for (let index = 0; index < players.length; index += 1) {
                const player = players[index]
                if (!player || root.playerEntry(player) !== root.pinnedSource)
                    continue

                const usable = player.isPlaying
                    || player.playbackState === MprisPlaybackState.Paused
                if (!usable)
                    continue
                if (player.isPlaying) {
                    pinnedPlayer = player
                    break
                }
                if (pinnedPlayer === null)
                    pinnedPlayer = player
            }

            if (pinnedPlayer) {
                if (bestPlayingPlayer !== null && bestPlayingPlayer !== pinnedPlayer) {
                    const holdSignature = root._artPlayerKey(pinnedPlayer)
                        + "<" + root._artPlayerKey(bestPlayingPlayer)
                    if (holdSignature !== root._lastPinnedHoldLog) {
                        root._lastPinnedHoldLog = holdSignature
                        console.info("[afloat:Media] pinned source",
                            root._artPlayerKey(pinnedPlayer), "holds against",
                            root._artPlayerKey(bestPlayingPlayer))
                    }
                }
                return pinnedPlayer
            }
        }

        // Prefer any currently playing player. The player that started its
        // current content most recently wins, so newly started media preempts
        // the previous one, and when it pauses we immediately fall back to the
        // still-playing previous one without debounce churn.
        if (bestPlayingPlayer !== null) {
            const candidateKey = root._artPlayerKey(bestPlayingPlayer)
            if (currentKey !== candidateKey)
                root._lastSelectionChangeAt = Date.now()
            return bestPlayingPlayer
        }

        if (preferredPlayer !== null)
            return preferredPlayer

        // Fall back to the current player if it still exists, even when paused,
        // so the bar does not flash empty on transient play/pause toggles.
        if (current)
            return current

        return players.length > 0 ? players[0] : null
    }

    function _syncActivePlayer() {
        const nextPlayer = root._selectActivePlayer()
        const previousKey = root._artPlayerKey(root._activePlayerRef)
        const nextKey = root._artPlayerKey(nextPlayer)
        if (previousKey !== nextKey) {
            root._lastSelectionChangeAt = Date.now()
            console.info("[afloat:Media] source", nextKey || "(none)",
                "pinned=" + (root.pinnedSource || "none"))
        }

        root._activePlayerRef = nextPlayer
        root._preferredPlayerKey = nextKey
    }

    // Hand the surface to a source and pin its app there: the choice outlives
    // track changes, the player re-registering and the next shell start.
    function setActivePlayer(playerKey) {
        const normalizedKey = playerKey != null ? String(playerKey) : ""
        if (normalizedKey === "")
            return

        const players = Mpris.players.values
        for (let index = 0; index < players.length; index += 1) {
            const player = players[index]
            if (player && root._artPlayerKey(player) === normalizedKey) {
                root._pinSource(root.playerEntry(player))
                root._activePlayerRef = player
                root._preferredPlayerKey = normalizedKey
                root._lastSelectionChangeAt = Date.now()
                root._syncArtUrl()
                root.mediaChanged()
                return
            }
        }
    }

    function _pinSource(entry) {
        if (entry === "" || entry === root.pinnedSource)
            return
        SettingsService.media.pinnedSource = entry
    }

    // Release the pin so the newest media owns the surface again.
    function clearPinnedSource() {
        if (root.pinnedSource !== "")
            SettingsService.media.pinnedSource = ""
        root._syncActivePlayer()
        root._syncArtUrl()
        root.mediaChanged()
    }

    // Pin the source's app to the front, or release the pin when it is the
    // pinned one. Picking a row only selects; the pin control is what toggles.
    function togglePlayerPin(playerKey) {
        const normalizedKey = playerKey != null ? String(playerKey) : ""
        if (normalizedKey === "")
            return

        const players = Mpris.players.values
        for (let index = 0; index < players.length; index += 1) {
            const player = players[index]
            if (!player || root._artPlayerKey(player) !== normalizedKey)
                continue

            if (root.playerEntry(player) === root.pinnedSource)
                root.clearPinnedSource()
            else
                root.setActivePlayer(normalizedKey)
            return
        }
    }

    function _syncArtUrl() {
        if (!root.hasPlayer) {
            root.artUrl = ""
            root._lastArtKey = ""
            root._lastArtPlayerKey = ""
            root._lastArtTitle = ""
            root._lastArtArtist = ""
            root._artRecoveryPending = false
            root._artRecoveryStartedAt = 0
            root._lastSeenArtKey = ""
            return
        }

        const player = root.activePlayer
        if (!player) {
            root.artUrl = ""
            root._artRecoveryPending = false
            root._artRecoveryStartedAt = 0
            return
        }

        const playerKey = root._artPlayerKey(player)
        const artKey = root._artKey(player)
        const trackTitle = player.trackTitle || ""
        const trackArtist = player.trackArtist || ""
        const nextArtUrl = root._normalizeArtUrl(player.trackArtUrl || "")
        const trackChanged = artKey !== root._lastSeenArtKey

        // Track changed: reset recovery timer so new track gets full window.
        if (trackChanged) {
            root._lastSeenArtKey = artKey
            root._artRecoveryStartedAt = 0
        }

        const cachedArt = root._lookupCachedArtUrl(artKey)
        root._debugArtLog("sync", player, nextArtUrl, {
            trackChanged: trackChanged,
            artKey: artKey,
            cachedArt: cachedArt,
            failedTrackArtUrl: root._isFailedArtUrl(nextArtUrl),
            failedCurrentArtUrl: root._isFailedArtUrl(root.artUrl)
        })

        // Player provides art URL directly: use and cache it, unless that
        // URL is provably a stale cover from another track (e.g. a video's
        // cover lingering in the MPRIS metadata during the title switch back
        // to music). A stale direct URL must not overwrite, nor be cached
        // under, the new track's key.
        if (nextArtUrl !== "" && !root._isFailedArtUrl(nextArtUrl)
                && !root._isArtUrlStaleForTrack(nextArtUrl, trackTitle, trackArtist)) {
            root._staleArtCandidateKey = ""
            root._staleArtCandidateUrl = ""
            root._staleArtCandidateSince = 0
            root._rememberArtContext(playerKey, artKey, trackTitle, trackArtist)
            root.artUrl = nextArtUrl
            root._artRecoveryPending = false
            root._artRecoveryStartedAt = 0
            root._cacheArtUrl(artKey, nextArtUrl)
            return
        }
        // A stale direct URL falls through to the cached/blank handling
        // below so the previous track's cover is not resurrected — unless
        // the publisher has settled on it for this track. Browser exporters
        // publish artwork before the title in separate metadata updates and
        // reuse the same temp path (overwritten with the new cover), so the
        // URL gets cached under the previous track's key moments before the
        // title flips; permanent rejection then blanks the real cover. If
        // the same URL stays published under the current key for a full
        // second, the publisher has settled: adopt it and cache it under
        // the current key. A genuinely lingering stale cover is replaced
        // by the correct art within that window in practice, and adopting
        // it interim only costs one crossfade when the real art arrives.
        if (nextArtUrl !== "" && !root._isFailedArtUrl(nextArtUrl)
                && root._isArtUrlStaleForTrack(nextArtUrl, trackTitle, trackArtist)) {
            const now = Date.now()
            if (root._staleArtCandidateKey === artKey
                    && root._staleArtCandidateUrl === nextArtUrl
                    && root._staleArtCandidateSince > 0
                    && now - root._staleArtCandidateSince >= 1000) {
                root._staleArtCandidateKey = ""
                root._staleArtCandidateUrl = ""
                root._staleArtCandidateSince = 0
                root._rememberArtContext(playerKey, artKey, trackTitle, trackArtist)
                root.artUrl = nextArtUrl
                root._artRecoveryPending = false
                root._artRecoveryStartedAt = 0
                root._cacheArtUrl(artKey, nextArtUrl)
                root._debugArtLog("adopt-settled-stale-art", player, nextArtUrl, { artKey: artKey })
                return
            }
            if (root._staleArtCandidateKey !== artKey
                    || root._staleArtCandidateUrl !== nextArtUrl) {
                root._staleArtCandidateKey = artKey
                root._staleArtCandidateUrl = nextArtUrl
                root._staleArtCandidateSince = now
            }
            root._debugArtLog("stale-direct-art", player, nextArtUrl)
        }

        if (nextArtUrl !== "" && root._isFailedArtUrl(nextArtUrl)) {
            root._rememberArtContext(playerKey, artKey, trackTitle, trackArtist)
            root.artUrl = ""
            root._artRecoveryPending = false
            root._artRecoveryStartedAt = 0
            return
        }

        // Art URL empty: check track-level cache for previously seen art.
        if (cachedArt !== "") {
            root._rememberArtContext(playerKey, artKey, trackTitle, trackArtist)
            root.artUrl = cachedArt
            root._artRecoveryPending = false
            root._artRecoveryStartedAt = 0
            return
        }

        // New track without art yet: clear the previous track's cover immediately.
        if (trackChanged) {
            root._rememberArtContext(playerKey, artKey, trackTitle, trackArtist)
            root.artUrl = ""
            root._artRecoveryPending = artKey !== ""
            root._artRecoveryStartedAt = root._artRecoveryPending ? Date.now() : 0
            return
        }

        // No cache hit: enter recovery mode to wait for delayed art URL.
        if (root.artUrl !== "" && artKey !== "" && artKey === root._lastArtKey
                && playerKey === root._lastArtPlayerKey) {
            if (root._artRecoveryStartedAt === 0)
                root._artRecoveryStartedAt = Date.now()

            const timeout = root._artRecoveryTimeout(player)
            root._artRecoveryPending = true
            if (Date.now() - root._artRecoveryStartedAt <= timeout)
                return

            root.artUrl = ""
        }

        root._rememberArtContext(playerKey, artKey, trackTitle, trackArtist)
        if (root.artUrl === "") {
            root._artRecoveryPending = artKey !== ""
            root._artRecoveryStartedAt = root._artRecoveryPending && root._artRecoveryStartedAt === 0
                ? Date.now()
                : root._artRecoveryStartedAt
        } else {
            root._artRecoveryPending = true
            if (root._artRecoveryStartedAt === 0)
                root._artRecoveryStartedAt = Date.now()
        }
    }

    function _shouldRetryArtRecovery() {
        if (!root.hasPlayer || !root._artRecoveryPending)
            return false

        if (root._artRecoveryStartedAt === 0)
            return true

        const timeout = root._artRecoveryTimeout(root.activePlayer)
        return Date.now() - root._artRecoveryStartedAt <= timeout
    }

    function playPause() {
        if (!root.canTogglePlayback)
            return

        if (root.playbackState === "playing")
            root.activePlayer.pause()
        else
            root.activePlayer.play()
    }

    function previous() {
        if (root.canGoPrevious)
            root.activePlayer.previous()
    }

    function next() {
        if (root.canGoNext)
            root.activePlayer.next()
    }

    function setProgress(progress) {
        if (!root.canSeek || root.lengthMs <= 0)
            return

        root.activePlayer.position = Math.max(0, Math.min(1, progress)) * root.lengthMs / 1000
        root._positionTick += 1
        root.mediaChanged()
    }

    onActivePlayerChanged: {
        root._syncArtUrl()
        root.mediaChanged()
    }

    Timer {
        interval: 1000
        repeat: true
        running: root.hasPlayer && root.playbackState === "playing"
        onTriggered: {
            root._syncActivePlayer()
            root._positionTick += 1
        }
    }

    // Rescan the player list so newly playing players can take focus.
    Timer {
        interval: 1000
        repeat: true
        running: Mpris.players.values.length > 0
        onTriggered: {
            root._syncActivePlayer()
            root._syncArtUrl()
        }
    }

    // Retry art recovery while the player publishes incomplete metadata.
    Timer {
        id: artRecoveryTimer

        interval: 1000
        repeat: true
        running: root._shouldRetryArtRecovery()
        onTriggered: root._syncArtUrl()
    }

    // Debounce saving the art URL cache to disk.
    Timer {
        id: artCacheSaveTimer
        interval: 500
        repeat: false
        onTriggered: artCacheFile.writeAdapter()
    }

    Connections {
        target: Mpris.players

        function onObjectInsertedPost() {
            root._syncActivePlayer()
            root._syncArtUrl()
            root.mediaChanged()
        }

        function onObjectRemovedPre() {
            root._syncActivePlayer()
            root._syncArtUrl()
            root.mediaChanged()
        }
    }

    Connections {
        target: root.activePlayer
        ignoreUnknownSignals: true

        function onTrackTitleChanged() {
            root._syncActivePlayer()
            root._syncArtUrl()
            root.mediaChanged()
        }

        function onTrackArtistChanged() {
            root._syncActivePlayer()
            root._syncArtUrl()
            root.mediaChanged()
        }

        function onTrackAlbumChanged() {
            root._syncActivePlayer()
            root.mediaChanged()
        }

        function onTrackArtUrlChanged() {
            root._syncActivePlayer()
            root._syncArtUrl()
            root.mediaChanged()
        }

        function onPlaybackStateChanged() {
            root._syncActivePlayer()
            root._syncArtUrl()
            root.mediaChanged()
        }

        function onIdentityChanged() {
            root._syncActivePlayer()
            root._syncArtUrl()
            root.mediaChanged()
        }

        function onDesktopEntryChanged() {
            root._syncActivePlayer()
            root._syncArtUrl()
            root.mediaChanged()
        }

        function onPositionChanged() {
            root._syncActivePlayer()
            root._positionTick += 1
            root.mediaChanged()
        }

        function onLengthChanged() { root._syncActivePlayer(); root.mediaChanged() }
        function onCanControlChanged() { root._syncActivePlayer(); root.mediaChanged() }
        function onCanGoPreviousChanged() { root._syncActivePlayer(); root.mediaChanged() }
        function onCanTogglePlayingChanged() { root._syncActivePlayer(); root.mediaChanged() }
        function onCanGoNextChanged() { root._syncActivePlayer(); root.mediaChanged() }
        function onCanSeekChanged() { root._syncActivePlayer(); root.mediaChanged() }
        function onPositionSupportedChanged() { root._syncActivePlayer(); root.mediaChanged() }
        function onLengthSupportedChanged() { root._syncActivePlayer(); root.mediaChanged() }
    }

    // Preserve the existing MediaService IPC target for niri keybind compatibility.
    IpcHandler {
        target: "MediaService"

        function playPause() { root.playPause() }
        function previous() { root.previous() }
        function next() { root.next() }

        // Arbitration snapshot: which source owns the surface, whether it is
        // pinned, and how recently every player started its current content.
        function debugState(): string {
            const players = root.playerList
            const rows = []
            for (let index = 0; index < players.length; index += 1) {
                const player = players[index]
                const key = root._artPlayerKey(player)
                rows.push({
                    key: key,
                    title: player.trackTitle || "",
                    playing: !!player.isPlaying,
                    track: (root._playerLastTrackKey || {})[key] || "",
                    activity: (root._playerLastActivityAt || {})[key] || 0
                })
            }

            return JSON.stringify({
                active: root.activePlayerKey,
                pinned: root.pinnedSource,
                players: rows
            })
        }

    }

    Component.onCompleted: {
        root._syncActivePlayer()
        root._syncArtUrl()
    }

    // Persist the art URL cache across shell reloads.
    property FileView artCacheFile: FileView {
        id: artCacheFile

        path: Quickshell.cacheDir + "/media-art-cache.json"
        watchChanges: true
        blockLoading: true
        onFileChanged: reload()
        onLoaded: root._applyLoadedArtCache(artCacheAdapter.artUrlCache)
        onLoadFailed: error => {
            if (error === FileViewError.FileNotFound) {
                artCacheFile.writeAdapter()
            } else {
                console.warn("MediaService: failed to load media-art-cache.json, error =", error)
            }
        }

        JsonAdapter {
            id: artCacheAdapter
            property var artUrlCache: ({})
        }
    }
}
