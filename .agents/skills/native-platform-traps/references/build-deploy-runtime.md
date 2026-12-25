# Build, Release, Deploy & Runtime Traps

## 1. Pinned Noctalia v5.7.0 & zero-fuzz staging (`build.sh`, `stage_ui.py`)

- `native/build.sh` requires Noctalia commit `e0a4374110154eda3c0d012f70a4e375f0f33a27` and refuses to overwrite an existing mismatched stage.
- `native/stage_ui.py` extracts `lib/` + `src/system/{icon_resolver,freedesktop_key_file}.{h,cpp}` into `<stage>/noctalia` and applies `noctalia-input.patch` and `noctalia-text.patch` with `patch -s -F0`. Never edit the upstream Noctalia checkout directly.
- When `nlohmann-json` or `stb` are unpacked into a private prefix instead of system packages, pass `CPATH=<prefix>/usr/include PKG_CONFIG_PATH=<prefix>/usr/share/pkgconfig CMAKE_PREFIX_PATH=<prefix>/usr` to `build.sh` / `release.py` (and `CPLUS_INCLUDE_PATH` for incremental `meson compile -C <stage>/build`).
- `build.sh` runs `meson setup build`, which fails if `<stage>/build` already exists. For fast iteration on an already-staged build, run `meson compile -C <stage>/build` directly instead of re-running `build.sh`.

## 2. Immutable release bundles & `python3 -B` (`release.py`, `deploy.py`, `resources.h`)

- `native/release.py` requires clean git status across `native/`, `services/launcher/LauncherCategories.js`, `docs/native-launcher/NOTICE.txt`, and all bundled `RESOURCES`.
- `deploy.py verify_bundle()` checks every file against `SHA256SUMS` and **rejects symlinks and any unlisted file** inside `releases/<id>/`.
- Always invoke bundled Python helpers (`template-processor.py`, `apply_app_themes.py`, `niri_config_dump.py`, `netease_web_lyrics_bridge.py`, `semantic_blank_region.py`) with **`python3 -B`** (`PYTHONDONTWRITEBYTECODE=1`). Without `-B`, Python creates `__pycache__/*.pyc` inside the installed release directory and breaks subsequent `deploy.py` verification/rollback.
- Binaries resolve assets once from `read_symlink("/proc/self/exe").parent_path()` (`native/resources.h`), never from `cwd` or the mutable `current` symlink. Flipping `current` mid-run never mixes assets across releases.
- `deploy.py install` runs `<bundle>/afloat-native --inspect-config` against the active config bucket before atomically swapping `previous`, `current`, and `mode=native`. If the probe fails, the release stays installed but unactivated.

## 3. Stale `NIRI_SOCKET` on restart (`bar_state connected=0`)

- Subprocesses or agent shells often inherit an older `NIRI_SOCKET` from a previous compositor session. Launching `afloat-native --shell` with a stale `NIRI_SOCKET` maps the bar but leaves workspaces and active window blank (`event=bar_state connected=0`).
- Always resolve the live socket before starting `afloat-native --shell`:
  ```bash
  REAL_SOCK=$(ls -t /run/user/"$(id -u)"/niri.*.sock | head -n 1)
  NIRI_SOCKET="$REAL_SOCK" ~/.local/share/afloat/current/afloat-native --shell >/tmp/afloat-native.log 2>&1 &
  ```
- Confirm `event=ready`, `event=lock_client_connected`, and `event=bar_state connected=1` in `/tmp/afloat-native.log`.
- If an older `afloat-native` hangs on `SIGTERM` (observed once in `futex_wait` after logging `event=exit`), bound the shutdown wait (e.g., 3 s) before `kill -9` on that PID only — never on `afloat-native-lock`.

## 4. Config fidelity & single-writer discipline (`config_snapshot`, `config_store`, `config_lease`)

- Config lives in `AFLOAT_STATE_DIR` or `~/.local/state/quickshell/by-shell/<md5(~/.config/quickshell/afloat/shell.qml)>/` (`settings.json`, `layout.json`, `launcher.json`).
- **Never serialize projected C++ structs (`BarSettings`) back to disk.** That silently drops unknown keys, user comments/order, disabled widgets, and duplicate widget instances.
- All writes go through `ConfigStore`: read raw bytes into `nlohmann::ordered_json`, patch only targeted paths, back up (up to 10 kept in `.backups/`), fsync, and atomically rename.
- In `--managed-*` mode, Quickshell remains sole writer; native must acquire a short-lived `config-lease:2` lease (`800ms` timeout) before writing.

## 5. `afloat-native-ipc` receipts & exit codes (`ipc_protocol.h`, `ipc_client.cpp`)

- `afloat-native-ipc` uses Linux autobind `AF_UNIX`/`SOCK_DGRAM` with a 2 s receipt timeout and **never retries** side-effecting commands.
- An `ok` receipt means the command was **dispatched**, not that rendering or app launch has finished.
- Exit codes: `0` ok, `64` bad args, `69` socket offline, `74` send failed, `75` timeout (outcome unknown), `76` server error / unsupported / `error locked` / `error managed-by-quick`.
- `scripts/afloat-ipc` defaults to `AFLOAT_IPC_BACKEND=quick`; native desktop binds call `~/.local/share/afloat/current/afloat-native-ipc` directly (or set `AFLOAT_IPC_BACKEND=native` + absolute `AFLOAT_NATIVE`).
