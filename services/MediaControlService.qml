pragma Singleton

import Quickshell
import Quickshell.Io
import QtQuick
import "./" as Services

// Merge MPRIS media state with NetEase lyric state for compact bar rendering.
Singleton {
    id: root

    readonly property bool preferLyrics: true
    readonly property bool preferTranslatedLyrics: true
    readonly property string _lyricsMetadataKey: root._normalizedTrackKey(
        Services.NeteaseWebLyricsService.title,
        Services.NeteaseWebLyricsService.artist
    )
    readonly property string _lyricsSessionKey:
        Services.NeteaseWebLyricsService.songId !== ""
            ? "id:" + Services.NeteaseWebLyricsService.songId
            : (root._lyricsMetadataKey !== "" ? "meta:" + root._lyricsMetadataKey : "")
    readonly property string _playerTrackKey: Services.MediaService.hasPlayer
        ? root._normalizedTrackKey(Services.MediaService.title, Services.MediaService.artist)
        : ""
    // A suspended lyric session (bound to a non-active player) must not
    // drive the merged media surface; fall back to the active MPRIS player.
    readonly property bool _lyricsSignalActive:
        root.preferLyrics
            && Services.NeteaseWebLyricsService.boundToActivePlayer
            && (Services.NeteaseWebLyricsService.active
                || Services.NeteaseWebLyricsService.hasLyrics
                || Services.NeteaseWebLyricsService.currentLyric !== ""
                || Services.NeteaseWebLyricsService.nextLyric !== ""
                || Services.NeteaseWebLyricsService.currentTranslatedLyric !== ""
                || Services.NeteaseWebLyricsService.nextTranslatedLyric !== "")
    readonly property bool _preferLyricsMediaSource:
        root._lyricsSourceLatched && Services.NeteaseWebLyricsService.boundToActivePlayer
    readonly property bool _mprisPlaying: Services.MediaService.hasPlayer && Services.MediaService.playbackState === "playing"
    readonly property bool _neteasePlaying: Services.NeteaseWebLyricsService.playbackState === "playing"

    property bool _lyricsSourceLatched: false
    property string _latchedLyricsSessionKey: ""
    property string _latchedPlayerTrackKey: ""
    property string _latchedSourceTrackKey: ""
    property string _stableCurrentLyric: ""
    property string _stableNextLyric: ""
    property string _stableCurrentTranslatedLyric: ""
    property string _stableNextTranslatedLyric: ""
    property string _compactDisplayedLyric: ""
    property string _compactDisplayedLyricKey: ""
    property string _compactDisplayedTranslatedLyric: ""
    property string _compactDisplayedTranslatedLyricKey: ""
    property string _compactDisplayedTrack: ""
    property string _compactDisplayedLyricsSessionKey: ""
    property string _compactDisplayedLyricsPlayerTrackKey: ""

    readonly property bool hasMedia:
        Services.MediaService.hasPlayer || Services.NeteaseWebLyricsService.active || root._preferLyricsMediaSource
    readonly property string title: {
        if (root._preferLyricsMediaSource)
            return Services.NeteaseWebLyricsService.title !== "" ? Services.NeteaseWebLyricsService.title : (Services.MediaService.hasPlayer ? Services.MediaService.title : "")
        if (root._mprisPlaying) {
            const t = Services.MediaService.title
            return t !== "" ? t : (Services.NeteaseWebLyricsService.title !== "" ? Services.NeteaseWebLyricsService.title : t)
        }
        if (root._neteasePlaying && Services.NeteaseWebLyricsService.title !== "")
            return Services.NeteaseWebLyricsService.title
        return Services.MediaService.hasPlayer ? Services.MediaService.title : Services.NeteaseWebLyricsService.title
    }
    readonly property string artist: {
        if (root._preferLyricsMediaSource)
            return Services.NeteaseWebLyricsService.artist !== "" ? Services.NeteaseWebLyricsService.artist : (Services.MediaService.hasPlayer ? Services.MediaService.artist : "")
        if (root._mprisPlaying) {
            const a = Services.MediaService.artist
            // A titled MPRIS player with no artist is a complete metadata
            // value (for example, a video), not permission to inherit the
            // artist from the lyric session.
            return a
        }
        if (root._neteasePlaying && Services.NeteaseWebLyricsService.artist !== "")
            return Services.NeteaseWebLyricsService.artist
        return Services.MediaService.hasPlayer ? Services.MediaService.artist : Services.NeteaseWebLyricsService.artist
    }
    readonly property string artUrl: {
        const mprisArt = Services.MediaService.hasPlayer ? Services.MediaService.artUrl : ""
        const neteaseArt = Services.NeteaseWebLyricsService.artUrl
        if (root._preferLyricsMediaSource) {
            // Only trust the MPRIS cover when it is not provably stale: if
            // this art URL was previously cached under a different track
            // (e.g. the paused video's cover lingering in MediaService.artUrl
            // after the title already switched back to music), fall back to
            // the lyric session's own art, then the cached music cover.
            if (root._lyricsMetadataKey === "")
                return mprisArt !== "" ? mprisArt : (neteaseArt !== "" ? neteaseArt : "")
            if (mprisArt !== ""
                    && !Services.MediaService._isArtUrlStaleForTrack(mprisArt,
                        Services.NeteaseWebLyricsService.title,
                        Services.NeteaseWebLyricsService.artist))
                return mprisArt !== "" ? mprisArt : (neteaseArt !== "" ? neteaseArt : "")
            if (neteaseArt !== "")
                return neteaseArt
            return Services.MediaService._cachedArtForTrack(
                Services.NeteaseWebLyricsService.title,
                Services.NeteaseWebLyricsService.artist)
        }
        if (root._mprisPlaying) {
            // The playing player is the newest source, so its metadata owns
            // every slot: nothing from an older source may fill in behind it.
            const currentTitle = Services.MediaService.title
            const currentArtist = Services.MediaService.artist
            // A player can keep publishing the previous track's cover for one
            // or more syncs after its title switched; never show that.
            if (mprisArt !== ""
                    && !Services.MediaService._isArtUrlStaleForTrack(mprisArt,
                        currentTitle, currentArtist))
                return mprisArt
            // A player that publishes no art of its own (a video, a tab that
            // has not written its cover yet) only inherits art provably
            // belonging to this exact track: the lyric source bound to it, or
            // the track cache. The previous media's cover is not an option.
            if (neteaseArt !== "" && currentTitle !== ""
                    && Services.NeteaseWebLyricsService.boundToActivePlayer)
                return neteaseArt
            return Services.MediaService._cachedArtForTrack(currentTitle, currentArtist)
        }
        // A paused/stopped MPRIS video can retain its last cover even after
        // the lyric session becomes the visible media source again. Never
        // let that stale video cover survive the source switch: prefer the
        // lyric session's own art, then the music track's previously cached
        // MPRIS cover, and finally blank rather than the wrong cover.
        if (root._neteasePlaying) {
            if (neteaseArt !== "")
                return neteaseArt
            const cachedMusicArt = Services.MediaService._cachedArtForTrack(
                Services.NeteaseWebLyricsService.title,
                Services.NeteaseWebLyricsService.artist)
            if (cachedMusicArt !== "")
                return cachedMusicArt
            return ""
        }
        const bottomTitle = Services.MediaService.title
        const bottomArtist = Services.MediaService.artist
        if (mprisArt !== ""
                && bottomTitle !== ""
                && Services.MediaService._isArtUrlStaleForTrack(mprisArt,
                    bottomTitle, bottomArtist)) {
            if (neteaseArt !== "")
                return neteaseArt
            const bottomCachedArt = Services.MediaService._cachedArtForTrack(
                bottomTitle, bottomArtist)
            if (bottomCachedArt !== "")
                return bottomCachedArt
            return ""
        }
        return mprisArt !== "" ? mprisArt : (neteaseArt !== "" ? neteaseArt : "")
    }
    readonly property string playerName: Services.MediaService.hasPlayer ? Services.MediaService.playerName : ""
    readonly property string playbackState: {
        if (root._preferLyricsMediaSource) {
            if (Services.MediaService.hasPlayer && Services.MediaService.playbackState !== "playing")
                return Services.MediaService.playbackState
            if (Services.NeteaseWebLyricsService.playbackState !== "stopped" || !Services.MediaService.hasPlayer)
                return Services.NeteaseWebLyricsService.playbackState
            return Services.MediaService.playbackState
        }
        if (root._mprisPlaying)
            return Services.MediaService.playbackState
        if (root._neteasePlaying)
            return Services.NeteaseWebLyricsService.playbackState
        return Services.MediaService.hasPlayer ? Services.MediaService.playbackState : Services.NeteaseWebLyricsService.playbackState
    }
    readonly property int positionMs: {
        if (root._preferLyricsMediaSource) {
            if (Services.MediaService.hasPlayer && Services.MediaService.playbackState !== "playing")
                return Services.MediaService.positionMs
            if (Services.NeteaseWebLyricsService.durationMs > 0 || Services.NeteaseWebLyricsService.positionMs > 0 || !Services.MediaService.hasPlayer)
                return Services.NeteaseWebLyricsService.positionMs
            return Services.MediaService.positionMs
        }
        if (root._mprisPlaying)
            return Services.MediaService.positionMs
        if (root._neteasePlaying)
            return Services.NeteaseWebLyricsService.positionMs
        return Services.MediaService.hasPlayer ? Services.MediaService.positionMs : Services.NeteaseWebLyricsService.positionMs
    }
    readonly property int lengthMs: {
        if (root._preferLyricsMediaSource) {
            if (Services.MediaService.hasPlayer && Services.MediaService.playbackState !== "playing")
                return Services.MediaService.lengthMs
            if (Services.NeteaseWebLyricsService.durationMs > 0 || !Services.MediaService.hasPlayer)
                return Services.NeteaseWebLyricsService.durationMs
            return Services.MediaService.lengthMs
        }
        if (root._mprisPlaying)
            return Services.MediaService.lengthMs
        if (root._neteasePlaying)
            return Services.NeteaseWebLyricsService.durationMs
        return Services.MediaService.hasPlayer ? Services.MediaService.lengthMs : Services.NeteaseWebLyricsService.durationMs
    }
    readonly property bool canGoPrevious: Services.MediaService.hasPlayer ? Services.MediaService.canGoPrevious : false
    readonly property bool canTogglePlayback: Services.MediaService.hasPlayer ? Services.MediaService.canTogglePlayback : false
    readonly property bool canGoNext: Services.MediaService.hasPlayer ? Services.MediaService.canGoNext : false
    readonly property bool canSeek: Services.MediaService.hasPlayer ? Services.MediaService.canSeek : false
    readonly property string currentLyric:
        Services.NeteaseWebLyricsService.currentLyric !== ""
            ? Services.NeteaseWebLyricsService.currentLyric
            : ((Services.NeteaseWebLyricsService.currentLyric === ""
                    && Services.NeteaseWebLyricsService.nextLyric === ""
                    && root._preferLyricsMediaSource)
                ? root._stableCurrentLyric
                : "")
    readonly property string nextLyric:
        Services.NeteaseWebLyricsService.nextLyric !== ""
            ? Services.NeteaseWebLyricsService.nextLyric
            : ((Services.NeteaseWebLyricsService.currentLyric === ""
                    && Services.NeteaseWebLyricsService.nextLyric === ""
                    && root._preferLyricsMediaSource)
                ? root._stableNextLyric
                : "")
    readonly property string currentTranslatedLyric:
        Services.NeteaseWebLyricsService.currentTranslatedLyric !== ""
            ? Services.NeteaseWebLyricsService.currentTranslatedLyric
            : ((Services.NeteaseWebLyricsService.currentTranslatedLyric === ""
                    && Services.NeteaseWebLyricsService.nextTranslatedLyric === ""
                    && root._preferLyricsMediaSource)
                ? root._stableCurrentTranslatedLyric
                : "")
    readonly property string nextTranslatedLyric:
        Services.NeteaseWebLyricsService.nextTranslatedLyric !== ""
            ? Services.NeteaseWebLyricsService.nextTranslatedLyric
            : ((Services.NeteaseWebLyricsService.currentTranslatedLyric === ""
                    && Services.NeteaseWebLyricsService.nextTranslatedLyric === ""
                    && root._preferLyricsMediaSource)
                ? root._stableNextTranslatedLyric
                : "")
    readonly property bool hasLyrics:
        !!Services.NeteaseWebLyricsService.hasLyrics
            || (root._preferLyricsMediaSource && root._hasStableLyricsCache())
    readonly property string displayPrimaryLyric: root.preferTranslatedLyrics
        ? (root.currentTranslatedLyric !== ""
            ? root.currentTranslatedLyric
            : (root.currentLyric !== "" ? root.currentLyric : ""))
        : (root.currentLyric !== ""
            ? root.currentLyric
            : (root.currentTranslatedLyric !== "" ? root.currentTranslatedLyric : ""))
    readonly property string displayNextLyric: root.preferTranslatedLyrics
        ? (root.nextTranslatedLyric !== ""
            ? root.nextTranslatedLyric
            : (root.nextLyric !== "" ? root.nextLyric : ""))
        : (root.nextLyric !== ""
            ? root.nextLyric
            : (root.nextTranslatedLyric !== "" ? root.nextTranslatedLyric : ""))
    readonly property bool _compactOriginalIsInstrumental: root._isInstrumentalLyric(root._compactDisplayedLyric)
    readonly property string compactOriginalLyric: root._compactOriginalIsInstrumental ? "" : root._compactDisplayedLyric
    readonly property string compactOriginalLyricKey: root._compactOriginalIsInstrumental ? "" : root._compactDisplayedLyricKey
    readonly property string compactTranslatedLyric: root._compactOriginalIsInstrumental || root._isInstrumentalLyric(root._compactDisplayedTranslatedLyric) ? "" : root._compactDisplayedTranslatedLyric
    readonly property string compactTranslatedLyricKey: root._compactOriginalIsInstrumental || root._isInstrumentalLyric(root._compactDisplayedTranslatedLyric) ? "" : root._compactDisplayedTranslatedLyricKey
    // Primary compact line follows the translation preference and falls
    // back to the original line when no translated text is available.
    readonly property string compactPrimaryLyric: root.compactTranslatedLyric !== ""
        ? root.compactTranslatedLyric : root.compactOriginalLyric
    readonly property string compactPrimaryLyricKey: root.compactTranslatedLyric !== ""
        ? root.compactTranslatedLyricKey : root.compactOriginalLyricKey
    readonly property bool showCompactLyric:
        root.preferLyrics
            && (root._preferLyricsMediaSource || Services.MediaService.title === "" || (!root._mprisPlaying && root._neteasePlaying))
            && (root.compactOriginalLyric !== "" || root.compactTranslatedLyric !== "")
    readonly property real progress:
        root.lengthMs > 0 ? Math.max(0, Math.min(1, root.positionMs / root.lengthMs)) : 0

    function _isInstrumentalLyric(text) {
        return text === "纯音乐，请欣赏" || text === "纯音乐，请欣赏。"
    }

    function _normalizedTrackTitle(value) {
        return value != null ? String(value).trim().toLowerCase().replace(/\s+/g, " ") : ""
    }

    function _normalizedArtistKey(value) {
        const normalized = value != null ? String(value).trim().toLowerCase().replace(/\s+/g, " ") : ""
        if (normalized === "")
            return ""

        const tokens = normalized
            .split(/\s*(?:,|，|\/|&|、|;|；| feat\.? | featuring )\s*/)
            .map(token => token.trim())
            .filter(token => token !== "")

        const unique = []
        for (let index = 0; index < tokens.length; index += 1) {
            const token = tokens[index]
            if (unique.indexOf(token) === -1)
                unique.push(token)
        }

        unique.sort()
        return unique.join(",")
    }

    function _normalizedTrackKey(title, artist) {
        const normalizedTitle = root._normalizedTrackTitle(title)
        if (normalizedTitle === "")
            return ""

        return [normalizedTitle, root._normalizedArtistKey(artist)].join("|")
    }

    function _trackKeysMatch(firstKey, secondKey) {
        if (firstKey === "" || secondKey === "")
            return false
        if (firstKey === secondKey)
            return true

        const firstParts = firstKey.split("|")
        const secondParts = secondKey.split("|")
        const firstTitle = firstParts.length > 0 ? firstParts[0] : ""
        const secondTitle = secondParts.length > 0 ? secondParts[0] : ""
        if (firstTitle === "" || secondTitle === "" || firstTitle !== secondTitle)
            return false

        const firstArtist = firstParts.length > 1 ? firstParts[1] : ""
        const secondArtist = secondParts.length > 1 ? secondParts[1] : ""
        return firstArtist === "" || secondArtist === ""
    }

    function _lyricKey(prefix, phase, index, text) {
        if (text === "")
            return ""

        return prefix + ":" + text
    }

    function _compactTrackDisplayState(prefix, phase, index, text) {
        if (text === "")
            return { text: "", key: "" }

        return {
            text: text,
            key: root._lyricKey(prefix, phase, index, text)
        }
    }

    function _selectedCompactTrackPrefix() {
        return root.preferTranslatedLyrics ? "translated" : "original"
    }

    function _setCompactDisplayedTrack(trackPrefix, state) {
        if (trackPrefix === "translated") {
            root._compactDisplayedTranslatedLyric = state.text
            root._compactDisplayedTranslatedLyricKey = state.key
            return
        }

        root._compactDisplayedTrack = state.text !== "" ? trackPrefix : ""
        root._compactDisplayedLyric = state.text
        root._compactDisplayedLyricKey = state.key
        root._compactDisplayedLyricsSessionKey = state.text !== "" ? root._lyricsSessionKey : ""
        root._compactDisplayedLyricsPlayerTrackKey = state.text !== "" ? root._playerTrackKey : ""
    }

    function _clearCompactDisplayedLyric() {
        root._compactDisplayedTrack = ""
        root._compactDisplayedLyric = ""
        root._compactDisplayedLyricKey = ""
        root._compactDisplayedTranslatedLyric = ""
        root._compactDisplayedTranslatedLyricKey = ""
        root._compactDisplayedLyricsSessionKey = ""
        root._compactDisplayedLyricsPlayerTrackKey = ""
    }

    function _clearStableLyrics() {
        root._stableCurrentLyric = ""
        root._stableNextLyric = ""
        root._stableCurrentTranslatedLyric = ""
        root._stableNextTranslatedLyric = ""
        root._clearCompactDisplayedLyric()
    }

    function _hasStableLyricsCache() {
        return root._stableCurrentLyric !== ""
            || root._stableNextLyric !== ""
            || root._stableCurrentTranslatedLyric !== ""
            || root._stableNextTranslatedLyric !== ""
    }

    function _resetLyricsLatch() {
        lyricsSourceTimer.stop()
        root._lyricsSourceLatched = false
        root._latchedLyricsSessionKey = ""
        root._latchedPlayerTrackKey = ""
        root._latchedSourceTrackKey = ""
        root._clearStableLyrics()
    }

    function _compactDisplayedState(trackPrefix) {
        if (trackPrefix === "translated") {
            return {
                text: root._compactDisplayedTranslatedLyric,
                key: root._compactDisplayedTranslatedLyricKey
            }
        }

        return {
            text: root._compactDisplayedLyric,
            key: root._compactDisplayedLyricKey
        }
    }

    function _updateCompactDisplayedTrack(trackPrefix) {
        const isTranslatedTrack = trackPrefix === "translated"
        const currentServiceValue = isTranslatedTrack ? Services.NeteaseWebLyricsService.currentTranslatedLyric : Services.NeteaseWebLyricsService.currentLyric
        const nextServiceValue = isTranslatedTrack ? Services.NeteaseWebLyricsService.nextTranslatedLyric : Services.NeteaseWebLyricsService.nextLyric
        const displayedState = root._compactDisplayedState(trackPrefix)
        // Both tracks share the stable-cache fallback: a transiently empty
        // service value (e.g. mid-refresh) must not drop the displayed line.
        const stableFallback = isTranslatedTrack ? root._stableCurrentTranslatedLyric : root._stableCurrentLyric
        // Position before the first line (song just started, replay wrapped
        // to the top, or a seek back): current is legitimately empty while
        // the first line is next. Neither the stable cache nor the retained
        // displayed line may resurrect the previous pass's last line here;
        // the pill should show the just-started state (title) instead.
        const beforeFirstLine = currentServiceValue === "" && nextServiceValue !== ""

        let desiredState = root._compactTrackDisplayState(
            trackPrefix,
            "current",
            isTranslatedTrack ? Services.NeteaseWebLyricsService.currentTranslatedLyricIndex : Services.NeteaseWebLyricsService.currentLyricIndex,
            beforeFirstLine ? "" : (currentServiceValue === "" && stableFallback !== "" ? stableFallback : currentServiceValue)
        )

        if (desiredState.text === "") {
            if (isTranslatedTrack || beforeFirstLine) {
                desiredState = { text: "", key: "" }
            } else if (displayedState.text !== "") {
                desiredState = displayedState
            }
        }

        if (desiredState.text === displayedState.text && desiredState.key === displayedState.key)
            return

        root._setCompactDisplayedTrack(trackPrefix, desiredState)
    }

    function _updateCompactDisplayedLyric() {
        root._updateCompactDisplayedTrack("original")
        root._updateCompactDisplayedTrack("translated")
    }

    function _refreshLyricsSession() {
        const sessionKey = root._lyricsSessionKey
        const playerTrackKey = root._playerTrackKey
        const sourceTrackKey = root._lyricsMetadataKey
        const currentTrackMatchesLatched = root._trackKeysMatch(playerTrackKey, root._latchedPlayerTrackKey)
        const hasStableLyrics = root.hasLyrics || root._hasStableLyricsCache()
        const lyricsSessionChanged = sessionKey !== "" && root._latchedLyricsSessionKey !== ""
            && sessionKey !== root._latchedLyricsSessionKey
        const playerTrackChanged = playerTrackKey !== "" && root._latchedPlayerTrackKey !== ""
            && !root._trackKeysMatch(playerTrackKey, root._latchedPlayerTrackKey)
        // The lyric source's own track identity is authoritative: when it
        // changes, the song switched even if the player's metadata key lags
        // behind and would otherwise mask the session churn.
        const sourceTrackChanged = sourceTrackKey !== "" && root._latchedSourceTrackKey !== ""
            && !root._trackKeysMatch(sourceTrackKey, root._latchedSourceTrackKey)
        // An id-keyed session change is an authoritative track switch even
        // if the player's metadata key lags behind the web source.
        const sessionIdChanged = lyricsSessionChanged
            && sessionKey.indexOf("id:") === 0
            && root._latchedLyricsSessionKey.indexOf("id:") === 0
        const shouldIgnoreSessionKeyChurn = lyricsSessionChanged && !sessionIdChanged
            && currentTrackMatchesLatched
            && hasStableLyrics && root._lyricsSignalActive

        if ((lyricsSessionChanged && !shouldIgnoreSessionKeyChurn) || playerTrackChanged || sourceTrackChanged)
            root._resetLyricsLatch()

        if (sessionKey !== "")
            root._latchedLyricsSessionKey = sessionKey
        if (playerTrackKey !== "")
            root._latchedPlayerTrackKey = playerTrackKey
        if (sourceTrackKey !== "")
            root._latchedSourceTrackKey = sourceTrackKey

        if (Services.NeteaseWebLyricsService.currentLyric !== "")
            root._stableCurrentLyric = Services.NeteaseWebLyricsService.currentLyric
        else
            root._stableCurrentLyric = ""

        if (Services.NeteaseWebLyricsService.nextLyric !== "")
            root._stableNextLyric = Services.NeteaseWebLyricsService.nextLyric
        else
            root._stableNextLyric = ""
            
        // For translated/secondary lyrics: keep empty when no actual translated lyric
        // (don't use fallback, so secondary line stays blank)
        if (Services.NeteaseWebLyricsService.currentTranslatedLyric !== "")
            root._stableCurrentTranslatedLyric = Services.NeteaseWebLyricsService.currentTranslatedLyric
        if (Services.NeteaseWebLyricsService.nextTranslatedLyric !== "")
            root._stableNextTranslatedLyric = Services.NeteaseWebLyricsService.nextTranslatedLyric

        if (!root._lyricsSignalActive && !(currentTrackMatchesLatched && hasStableLyrics)) {
            root._updateCompactDisplayedLyric()
            return
        }

        root._lyricsSourceLatched = true
        lyricsSourceTimer.restart()
        root._updateCompactDisplayedLyric()
    }

    function playPause() {
        Services.MediaService.playPause()
    }

    function previous() {
        Services.MediaService.previous()
    }

    function next() {
        Services.MediaService.next()
    }

    function seekToProgress(progressValue) {
        Services.MediaService.setProgress(progressValue)
    }

    Component.onCompleted: {
        root._refreshLyricsSession()
        root._updateCompactDisplayedLyric()
    }

    // Coalesce refreshes onto the next event-loop turn: a track switch
    // arrives as a burst of property writes (songId, title, artist, lyric
    // window), and evaluating mid-batch would refill the stable caches from
    // half-updated values and resurrect the previous song's lines.
    function _scheduleLyricsRefresh() {
        lyricsRefreshCoalescer.restart()
    }

    Timer {
        id: lyricsRefreshCoalescer

        interval: 0
        repeat: false
        onTriggered: root._refreshLyricsSession()
    }

    onCurrentLyricChanged: root._scheduleLyricsRefresh()
    onNextLyricChanged: root._scheduleLyricsRefresh()
    onCurrentTranslatedLyricChanged: root._scheduleLyricsRefresh()
    onNextTranslatedLyricChanged: root._scheduleLyricsRefresh()
    onHasLyricsChanged: root._scheduleLyricsRefresh()

    Timer {
        id: lyricsSourceTimer

        interval: 15000
        repeat: false
        onTriggered: {
            if (root._lyricsSignalActive || (root._playerTrackKey !== ""
                    && root._latchedPlayerTrackKey !== ""
                    && root._trackKeysMatch(root._playerTrackKey, root._latchedPlayerTrackKey)
                    && root._hasStableLyricsCache())) {
                lyricsSourceTimer.restart()
                return
            }

            root._resetLyricsLatch()
        }
    }

    Connections {
        target: Services.MediaService

        function onTitleChanged() { root._scheduleLyricsRefresh() }
        function onArtistChanged() { root._scheduleLyricsRefresh() }
        function onPlaybackStateChanged() { root._scheduleLyricsRefresh() }
        function onHasPlayerChanged() { root._scheduleLyricsRefresh() }
    }

    Connections {
        target: Services.NeteaseWebLyricsService

        function onSongIdChanged() { root._scheduleLyricsRefresh() }
        function onTitleChanged() { root._scheduleLyricsRefresh() }
        function onArtistChanged() { root._scheduleLyricsRefresh() }
        function onActiveChanged() { root._scheduleLyricsRefresh() }
        function onHasLyricsChanged() { root._scheduleLyricsRefresh() }
        function onRawLyricChanged() { root._scheduleLyricsRefresh() }
        function onTranslatedLyricChanged() { root._scheduleLyricsRefresh() }
        function onCurrentLyricChanged() { root._scheduleLyricsRefresh() }
        function onNextLyricChanged() { root._scheduleLyricsRefresh() }
        function onCurrentTranslatedLyricChanged() { root._scheduleLyricsRefresh() }
        function onNextTranslatedLyricChanged() { root._scheduleLyricsRefresh() }
        function onPlaybackStateChanged() { root._scheduleLyricsRefresh() }
        function onBoundToActivePlayerChanged() { root._scheduleLyricsRefresh() }
    }

    // Quickshell 0.3.2 only exposes MPRIS players that finish their initial
    // GetAll. Firefox re-registers its MPRIS service while the exported object
    // still answers UnknownMethod, so that player never becomes ready and is
    // silently absent from `Mpris.players` for the rest of the shell session —
    // taking the cover and the transport with it. playerctld republishes the
    // active player through its own (well-behaved) MPRIS service, so start it
    // only in that broken state: media is playing through the lyric session,
    // yet no MPRIS player is visible.
    readonly property bool _mprisMissingWhilePlaying:
        !Services.MediaService.hasPlayer
            && (Services.NeteaseWebLyricsService.playbackState === "playing"
                || Services.NeteaseWebLyricsService.active)
    property real _lastPlayerctldStart: 0
    property bool _playerctldStartLogged: false

    function _ensurePlayerctld() {
        const now = Date.now()
        if (now - root._lastPlayerctldStart < 15000)
            return

        root._lastPlayerctldStart = now
        if (!root._playerctldStartLogged) {
            root._playerctldStartLogged = true
            console.info("[Media] MPRIS player missing while media plays; starting playerctld")
        }
        playerctldStart.running = true
    }

    Timer {
        interval: 3000
        repeat: true
        running: root._mprisMissingWhilePlaying
        onTriggered: root._ensurePlayerctld()
    }

    // `daemon` activates the packaged D-Bus service and exits; the daemon
    // itself outlives this process.
    Process {
        id: playerctldStart

        command: ["playerctld", "daemon"]
        onExited: (exitCode, exitStatus) => {
            if (exitCode !== 0)
                console.warn("[Media] playerctld daemon exited with", exitCode)
        }
    }
}
