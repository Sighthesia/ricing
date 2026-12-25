# Browser Media, Player Selection & Volatile Artwork (`native/media.cpp`, `native/lyrics.cpp`, `native/bar.cpp`, `native/controls.cpp`)

Treat browser MPRIS as a **lossy transport**, never as the sole source of truth.

## Pipeline Overview

- **`Media`** (`native/media.h`, `native/media.cpp`): dedicated GLib `GMainContext` worker thread subscribing to D-Bus `NameOwnerChanged`, `PropertiesChanged`, and `Seeked` before `discover()`. Publishes immutable `Snapshot`s (`players`, `selected`, `pinned`) to the main thread over mutex + `eventfd`; main thread calls `Media::drain()` to advance `revision`.
- **`Lyrics`** (`native/lyrics.h`, `native/lyrics.cpp`): spawns `python3 -B scripts/netease_web_lyrics_bridge.py` fed by `scripts/tampermonkey/netease-web-lyrics.user.js`, reads NDJSON non-blockingly via `poll` (`fd()` → `drain()` → `update()`), and binds webpage metadata/lyrics to the active player via normalized track matching.
- **`Controls` & `BarScene`** (`native/controls.cpp`, `native/bar.cpp`): combine `Media` and `Lyrics` into the displayed media view (falling back to `Lyrics` title/artist/lyrics when MPRIS omits fields) and crossfade artwork in `BarScene::mediaCoverFade`.

## Diagnose in Order

1. Separate **source omissions** from **selection** and **render/decode** bugs.
2. Inspect raw MPRIS properties (`dbus-send` / `busctl` or temporary `trace(...)` in `Media::Worker`), `Lyrics` traces (`event=lyrics_payload`, `lyrics_ignored`, `lyrics_stale`, `lyrics_bridge_exit`), and `BarScene::CrossfadeImage` `loadState()`.
3. Confirm whether the browser webpage already holds richer metadata/artwork via the userscript bridge before tuning MPRIS timers.

## Verified Native Rules & Fixes

### 1. Filter out `playerctld` (`native/media.cpp`)
`playerctld` mirrors existing MPRIS players under its own bus name, duplicating sources and hijacking auto-selection. `Media::Worker::ownerChanged()` rejects it immediately via `isPlayerCtld(key)` (`key.find("playerctld") != npos`).

### 2. Separate soft source switching from explicit pin (`native/media.h`, `native/media.cpp`, `native/controls.cpp`)
Two user intents exist in the media flyout and must stay distinct:
- **Soft switch** (`Media::select(key)` → `softPreferred`, clears any different `manual` pin):
  - `onPeerPlaybackUpdated()` automatically clears `softPreferred` when that peer transitions `Playing -> non-Playing` (paused/stopped), OR when another peer starts playing (`Playing` or new track while playing) and `softPreferred` is not currently playing.
- **Explicit pin** (`Media::pin(key)` → `manual`, clears `softPreferred`):
  - Survives pause and peer activity changes so the user stays locked to that source.
- **Shared stop release (`choosePlayer()`)**: both `manual` and `softPreferred` are held **only while `Playing || Paused`**. Once `Stopped` (or vanished), selection falls back cleanly in priority order: most-recently-active `Playing` peer (`activity` in 64-bit `g_get_monotonic_time()`) → current `selected` → `Paused` → first non-`Unknown` peer.

### 3. Volatile browser artwork & decode-gated crossfade (`native/bar.cpp`)
Browsers (notably Firefox `firefox-mpris/` temp files) export short-lived `file://` artwork paths that may decode asynchronously or vanish mid-transition:
- `BarScene::CrossfadeImage` (`mediaCoverFade`) registers `cover->setAsyncReadyCallback([this]() { bar.requestUpdate(); })` before calling `cover->setSourceFile(r, art)`.
- Keep `waitingReady = true` while `inImg->loadState() == ImageLoadState::Loading`: hold the outgoing cover at opacity `1` (or placeholder if outgoing failed) and incoming at `0`. Start the **160ms** (`lazer::medium`) `Ease::OutQuad` crossfade only after `ImageLoadState::Ready`.
- If either `outImg` or `inImg` hits `ImageLoadState::Failed` (deleted temp file), hide the failed `Image`, reveal the `music.svg` placeholder immediately, and cancel the broken fade instead of flashing blank or re-adopting the dead file path.
- Never allow a failed temp-file URL to restart recovery or crossfade loops on subsequent polls; blacklist or short-circuit failed URLs until the path changes.

### 4. Webpage metadata/lyrics bridge & track normalization (`native/lyrics.cpp`)
When browser MPRIS omits `mpris:artUrl`, drops `artist`, or lacks synced lyrics, bridge webpage data via `scripts/netease_web_lyrics_bridge.py` + `scripts/tampermonkey/netease-web-lyrics.user.js`:
- **Normalize track identity**: compare tracks with `normalizedText()` (UTF-8 trim, lowercase, collapse whitespace) and `artistTokens()` (splitting on `,` `;` `/` `&`, full-width `，` `、` `；`, `featuring`, `feat.`, `feat`). When one side transiently drops `artist`, `trackMetadataMatches()` preserves title-only equivalence so lyrics do not blink.
- **In `Media::Worker::Peer::readMetadata()`**: detect track switches across `mpris:trackid`, `xesam:url`, and case-folded `xesam:title` (`changedTrackField`) because browser exporters often reuse the same `trackid` across songs.
- **Multi-tab arbitration & weak-payload preservation** (`Lyrics::applyPayload()`): ignore paused/stopped payloads from a background tab while the current track is actively playing; preserve existing lyrics/timeline across weak or pause-gap payloads for the same session; never wipe a paused session on `kStaleTimeoutMs` (15s) silence alone, and suspend display without discarding lyrics when another player temporarily takes focus.
- **64-bit monotonic timers everywhere**: use `micros()` / `g_get_monotonic_time()` (`int64_t`) for `activity`, `positionTime`, `lastUpdateMs_`, `kStaleTimeoutMs`, and restart backoff (`kFastFailureWindowMs`, `kMaxRestartDelayMs`).

## Verification

1. Build cleanly with `meson compile`.
2. Exercise in `isolated-niri-verify` (or live session with `/tmp/afloat-native.log`):
   - `playerctld` running alongside real players does not appear as a duplicate source.
   - Soft-switching (`select`) to Player B falls back to Player A when Player B pauses and Player A plays; explicit `pin` stays on Player B through pause until `Stopped` or unpinned.
   - Switching browser songs with volatile temp artwork holds the previous cover until `ImageLoadState::Ready`, crossfades smoothly over `160ms`, and falls back cleanly to `music.svg` if the temp file is deleted.
   - Rapid track switches and 1s progress ticks update lyrics without 1s blinking (`lyrics_payload` / `lyrics_ignored` / `lyrics_stale` traces stay clean).
3. Gate any extra per-sync debug `trace(...)` lines behind an env var or remove temporary diagnostics before finalizing.
