#!/usr/bin/env python3
"""
Apply Afloat's palette to system apps (noctalia/DymicShell model).

Renders the app template targets (kitty, GTK 3/4, qt5ct/qt6ct) from the
active palette for the effective light/dark mode, then applies them:

- gsettings org.gnome.desktop.interface color-scheme  -> system light/dark
- kitty.conf include line + SIGUSR1 reload            -> live kitty colors
- gtk-3.0/gtk-4.0 gtk.css @import                     -> GTK css pickup
- gtk-3.0/gtk-4.0 settings.ini gtk-theme-name          -> theme that reads them
- qt5ct/qt6ct [Appearance] color_scheme_path          -> ct-based Qt palettes

Usage:
    python3 apply_app_themes.py --palette PATH --mode dark|light
        [--config app-themes.toml] [--home-prefix PATH]

--home-prefix redirects ~ expansion to a sandbox root and disables the
system hooks (gsettings/kitty signals); it exists for tests.
"""

from __future__ import annotations

import argparse
import configparser
import re
import subprocess
import sys
from pathlib import Path

PROCESSOR = Path(__file__).resolve().parent / "template-processor.py"
DEFAULT_CONFIG = Path(__file__).resolve().parent / "templates" / "app-themes.toml"

sys.path.insert(0, str(Path(__file__).resolve().parent))


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        prog='apply-app-themes',
        description='Render Afloat app theme templates and apply them',
    )
    parser.add_argument('--palette', type=Path, default=None,
                        help='Palette JSON: {"dark": {...}, "light": {...}} (matugen schema)')
    parser.add_argument('--scheme-name', type=str, default=None,
                        help='Resolve a color scheme preset by name (user dir, then bundled)')
    parser.add_argument('--mode', choices=['dark', 'light'], required=True)
    parser.add_argument('--config', type=Path, default=DEFAULT_CONFIG)
    parser.add_argument('--home-prefix', type=Path, default=None,
                        help='Redirect ~ to this root for testing (disables system hooks)')
    parser.add_argument('--terminal-clear-text', dest='terminal_clear_text',
                        action='store_true', default=True,
                        help='Full-brightness terminal text for translucent backgrounds '
                             '(manages dim_opacity in kitty.conf; default: on)')
    parser.add_argument('--no-terminal-clear-text', dest='terminal_clear_text',
                        action='store_false',
                        help='Remove the managed clear-text lines from kitty.conf')
    parser.add_argument('--only-kitty-text', action='store_true', default=False,
                        help='Only sync the kitty.conf clear-text block, skip template rendering')
    parser.add_argument('--only-system-theme', action='store_true', default=False,
                        help='Only push the system light/dark preference (gsettings '
                             'color-scheme + gtk-theme), skip template rendering')
    parser.add_argument('--niri-animation', type=str, default=None,
                        choices=['custom', 'squash', 'toss', 'tilt3d', 'sweep', 'wave'],
                        help='Only write ~/.config/niri/afloat-animations.kdl for the chosen '
                             'preset and reload Niri')
    return parser.parse_args()


def ensure_line(path: Path, line: str) -> bool:
    """Append line to path when missing. Returns True when file changed.

    Never raises: one unwritable file must not abort the syncs that follow.
    `~/.config/gtk-4.0/gtk.css` is legitimately a symlink into a packaged
    theme (the adw-gtk3 libadwaita route), which is root-owned, so an append
    there fails with EACCES -- and when that exception escaped, every sync
    after it (kdeglobals, qtct, niri, herdr) was silently dropped while the
    templates still rendered.
    """
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        existing = path.read_text() if path.exists() else ""
        if line in existing:
            return False
        with open(path, "a") as f:
            if existing and not existing.endswith("\n"):
                f.write("\n")
            f.write(line + "\n")
        return True
    except OSError as e:
        print(f"Warning: cannot add {line!r} to {path}: {e}", file=sys.stderr)
        return False


# Managed header for a user CSS file we had to unwrap from a theme symlink.
_GTK_CSS_MANAGED_BEGIN = (
    "/* >>> Afloat managed: imports the theme this file was linked to, then"
    " the Afloat palette. */"
)
_GTK_CSS_MANAGED_END = "/* <<< Afloat managed. */"


def ensure_css_import(path: Path, line: str) -> bool:
    """Like ensure_line, but survives a user CSS file symlinked into a theme.

    nwg-look's GTK4 route replaces ~/.config/gtk-4.0/gtk.css with a symlink to
    the packaged adw-gtk3 gtk.css (root-owned), which makes the palette import
    impossible: the file cannot be appended to, and no other user CSS path
    exists for GTK4. Rewrite the link into a regular file that imports what it
    pointed at and then our colours, so both survive. Idempotent: once the file
    is ours (the managed header is present) nothing is rewritten.
    """
    if not path.is_symlink():
        return ensure_line(path, line)

    try:
        target = path.resolve(strict=True)
    except OSError:
        # Dangling link: replace it outright, there is nothing to preserve.
        target = None

    try:
        path.unlink()
    except OSError as e:
        print(f"Warning: cannot replace symlink {path}: {e}", file=sys.stderr)
        return False

    imports = [_GTK_CSS_MANAGED_BEGIN]
    if target is not None:
        imports.append(f"@import url('{target}');")
    imports.extend([line, _GTK_CSS_MANAGED_END])
    try:
        path.write_text("\n".join(imports) + "\n")
    except OSError as e:
        print(f"Warning: cannot write {path}: {e}", file=sys.stderr)
        return False
    print(f"GTK css: {path} unwrapped from {target or 'a dangling symlink'}")
    return True


def _which(name: str) -> str | None:
    from shutil import which
    return which(name)


def notify_kde_theme() -> bool:
    """Tell KDE applications that global colors changed."""
    try:
        from jeepney import DBusAddress, new_signal
        from jeepney.io.blocking import open_dbus_connection

        address = DBusAddress("/KGlobalSettings", interface="org.kde.KGlobalSettings")
        with open_dbus_connection(bus="SESSION") as connection:
            connection.send(new_signal(address, "notifyChange", "ii", (0, 0)))
        return True
    except Exception:
        pass

    if not _which("dbus-send"):
        return False
    try:
        result = subprocess.run(
            ["dbus-send", "/KGlobalSettings",
             "org.kde.KGlobalSettings.notifyChange", "int32:0", "int32:0"],
            capture_output=True,
            timeout=5,
        )
        return result.returncode == 0
    except (OSError, subprocess.TimeoutExpired):
        return False


# Managed kitty.conf block for the "transparent-terminal clear text" setting:
# dim text is drawn translucent by kitty (0.75 default), which compounds with
# a translucent background and washes TUI secondary rows out. Full brightness
# keeps hierarchy readable on transparency (hierarchy reads via color).
# background_tint is intentionally NOT managed (user opted out); any stray
# background_tint line is removed as legacy.
_MANAGED_BEGIN = "# >>> Afloat managed: transparent-terminal clear text. Do not edit."
_MANAGED_END = "# <<< Afloat managed."
_MANAGED_BODY = ("dim_opacity 1.0\n")
# Stale hand-written comment lines from the manual fix (removed on sync).
_LEGACY_COMMENTS = {
    "# Tint the wallpaper bleed toward the background color so text stays",
    "# readable on translucent background (Afloat: keeps the glow, kills the washout)",
    "# Dim (SGR 2) text is drawn translucent by default (0.75); on a translucent",
    "# background that compounds and washes TUI secondary rows out entirely.",
    "# 1.0 = dim text at full brightness, fixes all terminal apps at once.",
    "# Drop to 0.9 if you want a hint of hierarchy back.",
    "# 1.0 = dim text at full brightness (applies to every terminal app, no",
    "# per-app templates needed). Drop to 0.9 if you want a hint of hierarchy back.",
}

_NIRI_INCLUDE = 'include "./afloat-colors.kdl"'
_NIRI_ANIM_INCLUDE = 'include "./afloat-animations.kdl"'
_NIRI_ANIM_DIR = Path(__file__).resolve().parent / "niri-animations"
_NIRI_ANIM_PRESETS = {
    "squash": ("afloat-lazer.kdl",),
    "toss": ("afloat-lazer.kdl", "afloat-lazer-open-a.kdl"),
    "tilt3d": ("afloat-lazer.kdl", "afloat-lazer-open-c.kdl"),
    "sweep": ("afloat-lazer-sweep.kdl",),
    "wave": ("afloat-lazer-wave.kdl",),
}


def _extract_kdl_block(text: str, node_name: str) -> tuple[int, int]:
    """Return (start, end) span of a KDL node block `<node_name> { ... }` respecting r\"...\" strings."""
    needle = f"{node_name} {{"
    i = 0
    n = len(text)
    while i < n:
        if text[i:i + 2] == 'r"':
            end_str = text.find('"', i + 2)
            i = n if end_str == -1 else end_str + 1
            continue
        if text[i:i + 2] == "//":
            nl = text.find("\n", i)
            i = n if nl == -1 else nl + 1
            continue
        if text.startswith(needle, i) and (i == 0 or text[i - 1] in " \t\n"):
            brace = text.find("{", i)
            depth = 0
            j = brace
            while j < n:
                if text[j:j + 2] == 'r"':
                    end_str = text.find('"', j + 2)
                    j = n if end_str == -1 else end_str + 1
                    continue
                if text[j:j + 2] == "//":
                    nl = text.find("\n", j)
                    j = n if nl == -1 else nl + 1
                    continue
                if text[j] == "{":
                    depth += 1
                elif text[j] == "}":
                    depth -= 1
                    if depth == 0:
                        return i, j + 1
                j += 1
            raise ValueError(f"Unclosed KDL block for {node_name}")
        i += 1
    raise ValueError(f"KDL block not found: {node_name}")


def render_niri_animation(preset: str) -> str:
    if preset == "custom":
        return "// Managed by Afloat: custom (user config.kdl animations preserved)\n"
    files = _NIRI_ANIM_PRESETS.get(preset)
    if not files:
        raise ValueError(f"Unknown Niri animation preset: {preset}")
    base = (_NIRI_ANIM_DIR / files[0]).read_text().rstrip() + "\n"
    if len(files) > 1:
        override = (_NIRI_ANIM_DIR / files[1]).read_text()
        os_, oe = _extract_kdl_block(override, "window-open")
        bs, be = _extract_kdl_block(base, "window-open")
        base = base[:bs] + override[os_:oe] + base[be:]
    return f"// Managed by Afloat animation preset: {preset}\n\n" + base


def sync_niri_animation_preset(home: Path, preset: str) -> bool:
    """Atomically write ~/.config/niri/afloat-animations.kdl and validate before keeping."""
    niri_dir = home / ".config/niri"
    niri_dir.mkdir(parents=True, exist_ok=True)
    target = niri_dir / "afloat-animations.kdl"
    config = niri_dir / "config.kdl"

    rendered = render_niri_animation(preset)
    previous = target.read_text() if target.exists() else None
    changed = (previous != rendered)
    if changed:
        tmp = niri_dir / ".afloat-animations.kdl.tmp"
        tmp.write_text(rendered)
        if _which("niri"):
            check = subprocess.run(
                ["niri", "validate", "-c", str(tmp)],
                capture_output=True, text=True, timeout=5,
            )
            if check.returncode != 0:
                tmp.unlink(missing_ok=True)
                sys.stderr.write(check.stderr or "Error: invalid Niri animation preset\n")
                raise RuntimeError(f"niri validate failed for preset {preset}")
        tmp.replace(target)

    if preset != "custom" or (config.exists() and _NIRI_ANIM_INCLUDE in config.read_text()):
        existing = config.read_text() if config.exists() else ""
        lines = existing.splitlines()
        if _NIRI_ANIM_INCLUDE not in lines:
            lines.append(_NIRI_ANIM_INCLUDE)
            config.write_text("\n".join(lines).rstrip() + "\n")
            changed = True
    return changed

def sync_niri_config(home: Path) -> bool:
    """Replace DynamicShell color includes and ensure Afloat's include."""
    config = home / ".config/niri/config.kdl"
    config.parent.mkdir(parents=True, exist_ok=True)
    existing = config.read_text() if config.exists() else ""

    kept = []
    for line in existing.splitlines():
        normalized = line.lower()
        if ("include" in normalized
                and ("dymicshell" in normalized or "dynamicshell" in normalized)
                and "color" in normalized):
            continue
        kept.append(line)

    if _NIRI_INCLUDE not in kept:
        kept.append(_NIRI_INCLUDE)

    rendered = "\n".join(kept).rstrip() + "\n"
    if rendered == existing:
        return False
    config.write_text(rendered)
    return True


def reload_niri() -> bool:
    """Ask Niri to reload config; failure is non-fatal for app themes."""
    if not _which("niri"):
        return False
    try:
        result = subprocess.run(
            ["niri", "msg", "action", "load-config-file"],
            capture_output=True,
            timeout=5,
        )
        return result.returncode == 0
    except (OSError, subprocess.TimeoutExpired):
        return False


def sync_kitty_clear_text(home: Path, enabled: bool) -> bool:
    """Sync the managed clear-text block in kitty.conf. Returns True on change."""
    conf = home / ".config/kitty/kitty.conf"
    conf.parent.mkdir(parents=True, exist_ok=True)
    existing = conf.read_text() if conf.exists() else ""

    kept: list[str] = []
    skip = False
    for raw in existing.splitlines():
        stripped = raw.strip()
        if stripped == _MANAGED_BEGIN:
            skip = True
            continue
        if stripped == _MANAGED_END:
            skip = False
            continue
        if skip:
            continue
        key = stripped.split()[0] if stripped.split() else ""
        if key in ("dim_opacity", "background_tint"):
            continue
        if stripped in _LEGACY_COMMENTS:
            continue
        kept.append(raw)

    if enabled:
        block = _MANAGED_BEGIN + "\n" + _MANAGED_BODY + _MANAGED_END
        text = "\n".join(kept).rstrip("\n")
        text = (text + "\n\n" if text else "") + block + "\n"
    else:
        text = "\n".join(kept)
        if text:
            text += "\n"
    if text == existing or (not text and not conf.exists()):
        return False
    conf.write_text(text)
    return True


def sync_kde_theme(home: Path) -> bool:
    """Merge the rendered Afloat scheme into kdeglobals."""
    source = home / ".local/share/color-schemes/Afloat.colors"
    target = home / ".config/kdeglobals"
    if not source.exists():
        return False

    try:
        parser = configparser.RawConfigParser()
        parser.optionxform = str
        target_text = target.read_text() if target.exists() else ""
        if target_text:
            parser.read_string(target_text, source=str(target))

        scheme = configparser.RawConfigParser()
        scheme.optionxform = str
        scheme.read_string(source.read_text(), source=str(source))

        for section in scheme.sections():
            if not parser.has_section(section):
                parser.add_section(section)
            for key, value in scheme.items(section):
                parser.set(section, key, value)

        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open("w") as output:
            parser.write(output, space_around_delimiters=False)
        return True
    except (configparser.Error, OSError) as e:
        print(f"Warning: KDE theme sync failed: {e}", file=sys.stderr)
        return False


# qt5ct/qt6ct do not pick up Afloat.colors: they read their own
# [Appearance] block in ~/.config/qt{5,6}ct/qt{5,6}ct.conf. The color
# scheme files themselves are rendered by the qt5ct/qt6ct template targets;
# here we only point the settings files at them, since a stale
# color_scheme_path (a previous shell's scheme) made every ct-based app keep
# the old palette. Key names and the "custom_palette" gate mirror what
# qt6ct::readSettings() looks at; without it color_scheme_path is ignored.
_QTCT_TOOLS = ("qt5ct", "qt6ct")
_QTCT_NAME = "Afloat"


def _qtct_scheme_file(conf: Path) -> Path:
    """Rendered palette next to the settings file (template output name)."""
    return conf.parent / "colors" / f"{_QTCT_NAME}.conf"


def _qtct_initial_text(conf: Path) -> str:
    """Existing settings, else the packaged default qtct itself would copy.

    qt6ct::initConfig() copies <XDG_CONFIG_DIRS>/<tool>/<tool>.conf on first
    run; writing a stub over that lookup would silently drop the packaged
    defaults, so seed from the same place when it exists.
    """
    if conf.exists():
        return conf.read_text()
    import os
    dirs = os.environ.get("XDG_CONFIG_DIRS", "/etc/xdg").split(":")
    for directory in dirs:
        if not directory:
            continue
        template = Path(directory) / conf.parent.name / conf.name
        if template.exists():
            return template.read_text()
    return ""


def sync_qtct_theme(home: Path) -> bool:
    """Point qt5ct/qt6ct at the rendered Afloat scheme."""
    import io

    changed = False
    for tool in _QTCT_TOOLS:
        conf = home / f".config/{tool}/{tool}.conf"
        try:
            text = _qtct_initial_text(conf)
            parser = configparser.RawConfigParser()
            parser.optionxform = str
            if text:
                parser.read_string(text, source=str(conf))

            appearance = "Appearance"
            if not parser.has_section(appearance):
                parser.add_section(appearance)
            color_path = str(_qtct_scheme_file(conf))
            want = {
                "color_scheme": _QTCT_NAME,
                "color_scheme_path": color_path,
                "custom_palette": "true",
            }
            for key, value in want.items():
                parser.set(appearance, key, value)

            buffer = io.StringIO()
            parser.write(buffer, space_around_delimiters=False)
            rendered = buffer.getvalue()
            if rendered == text:
                continue
            conf.parent.mkdir(parents=True, exist_ok=True)
            conf.write_text(rendered)
            changed = True
            print(f"{tool}: color_scheme={_QTCT_NAME} -> {color_path}")
        except (configparser.Error, OSError) as e:
            print(f"Warning: {tool} theme sync failed: {e}", file=sys.stderr)
    return changed


# Herdr keeps its theme in one static [theme.custom] table: herdr > 0.9 only reads
# [theme.custom.light]/[.dark] under auto_switch, and auto_switch is deliberately
# off (herdr-radar drives [theme] name instead, because herdr queries the host
# appearance once at startup). So a single table cannot hold a value per mode —
# we write the appearance-correct one on every apply and let reload-config pick
# it up. The block is managed; a hand-written [theme.custom] is replaced so the
# file never holds two tables with the same name (a TOML parse error).
_HERDR_BEGIN = "# >>> Afloat managed: herdr palette. Do not edit or merge into it."
_HERDR_END = "# <<< Afloat managed."
# A hand-merged table from the generated snippet (the pre-managed workflow).
# Removed together with the comment line that introduced it.
_HERDR_LEGACY_COMMENT = "# Afloat palette (from ~/.config/afloat/app-themes/herdr-theme.toml)."


def _herdr_table_body(text: str) -> list[str]:
    """Return the [theme.custom] entries of one rendered herdr snippet."""
    body: list[str] = []
    inside = False
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.startswith("["):
            inside = stripped == "[theme.custom]"
            continue
        if inside and stripped and not stripped.startswith("#"):
            body.append(stripped)
    return body


def sync_herdr_theme(home: Path, mode: str) -> bool:
    """Write the rendered mode's [theme.custom] into herdr's config.toml.

    Two tables with the same name are a TOML parse error, so the managed block
    owns `[theme.custom]` outright: any hand-written copy (and the old
    `[theme.custom.light]`/`[.dark]` pair, which herdr never reads while
    auto_switch stays off) is replaced. Only that table is touched — keys,
    rows and markers owned by herdr-radar are left alone, and because a foreign
    table no longer exists, radar keeps skipping the one it would otherwise
    write.
    """
    source = home / f".config/afloat/app-themes/herdr-{mode}.toml"
    target = home / ".config/herdr/config.toml"
    if not source.exists() or not target.exists():
        return False

    body = _herdr_table_body(source.read_text())
    if not body:
        print(f"Warning: herdr snippet has no [theme.custom] table: {source}",
              file=sys.stderr)
        return False

    kept: list[str] = []
    in_block = False
    in_foreign_table = False
    for raw in target.read_text().splitlines():
        stripped = raw.strip()
        if stripped == _HERDR_BEGIN:
            in_block = True
            continue
        if in_block:
            if stripped == _HERDR_END:
                in_block = False
            continue
        if stripped.startswith("["):
            # A table we own: drop it and its entries until the next header.
            in_foreign_table = (stripped == "[theme.custom]"
                                or stripped.startswith("[theme.custom."))
            if in_foreign_table:
                continue
        if in_foreign_table:
            continue
        if stripped == _HERDR_LEGACY_COMMENT:
            continue
        kept.append(raw)

    block = [_HERDR_BEGIN, "[theme.custom]", *body, _HERDR_END]
    head = "\n".join(kept).rstrip("\n")
    rendered = (head + "\n\n" if head else "") + "\n".join(block) + "\n"
    if rendered == target.read_text():
        return False
    target.write_text(rendered)
    return True


def reload_herdr() -> bool:
    """Ask herdr to re-read config.toml; failure is non-fatal."""
    if not _which("herdr"):
        return False
    try:
        result = subprocess.run(["herdr", "server", "reload-config"],
                                capture_output=True, timeout=10)
        return result.returncode == 0
    except (OSError, subprocess.TimeoutExpired):
        return False


# Muse resolves its syntax theme only at startup and in its /theme
# picker: a running Codex never re-reads config.toml or theme files, and
# its terminal palette source (DECSET 2031 + OSC 10/11) refreshes only the
# terminal default colors - so per-mode RGB files cannot follow a flip
# live (verified against Codex 0.177.4 / upstream: theme resolution
# happens in set_theme_override at startup and SyntaxThemeSelected in the
# picker, nowhere else). The afloat theme is therefore ANSI-indexed:
# Codex passes palette slots 0-15 through to the terminal, which resolves
# them against its current palette, so kitty's flip remaps already-drawn
# Codex text with no restart. The [tui] line is owned outright while
# app-theme sync is on (a hand-picked /theme choice is overwritten on the
# next apply) and only that line inside `[tui]` is touched; sibling keys,
# Codex's own `[tui.*]` subtables and comments stay put.
_CODEX_TUI_HEADER = re.compile(r"^\[\s*tui\s*\]\s*(#.*)?$")
_CODEX_THEME_LINE = re.compile(r"^\s*theme\s*=")
# Products of the previous per-mode RGB scheme; removed so the /theme
# picker does not keep offering themes that no longer update.
_CODEX_STALE_THEMES = ("afloat-dark.tmTheme", "afloat-light.tmTheme")


def sync_codex_theme(home: Path) -> bool:
    """Point Codex's [tui] theme at afloat; True when config changed.

    Stale per-mode products are removed regardless of whether the config
    line changed. Skips the config edit when ~/.codex/config.toml does
    not exist: inventing a Codex config to hold one line would hand a
    Codex-less home a config only this sync wants. Never raises, like
    the other syncs.
    """
    for stale in _CODEX_STALE_THEMES:
        try:
            (home / ".codex" / "themes" / stale).unlink(missing_ok=True)
        except OSError as e:
            print(f"Warning: cannot remove stale Codex theme {stale}: {e}",
                  file=sys.stderr)
    target = home / ".codex" / "config.toml"
    if not target.exists():
        return False
    want = 'theme = "afloat"'
    try:
        original = target.read_text()
        lines = original.splitlines()
        in_tui = False
        tui_header = None
        replaced = False
        for index, raw in enumerate(lines):
            stripped = raw.strip()
            if stripped.startswith("["):
                in_tui = bool(_CODEX_TUI_HEADER.match(stripped))
                if in_tui:
                    tui_header = index
                continue
            if in_tui and _CODEX_THEME_LINE.match(raw):
                if raw == want:
                    return False
                lines[index] = want
                replaced = True
                break
        if not replaced:
            if tui_header is not None:
                lines.insert(tui_header + 1, want)
            else:
                if lines and lines[-1].strip():
                    lines.append("")
                lines.extend(["[tui]", want])
        rendered = "\n".join(lines) + "\n"
        if rendered == original:
            return False
        target.write_text(rendered)
        print("Codex: [tui] theme -> afloat")
        return True
    except OSError as e:
        print(f"Warning: Codex theme sync failed: {e}", file=sys.stderr)
        return False


def _theme_exists(name: str) -> bool:
    """Check a GTK theme exists in the standard lookup locations."""
    import os
    bases = [
        Path.home() / ".themes",
        Path.home() / ".local/share/themes",
        Path("/usr/share/themes"),
        Path("/usr/local/share/themes"),
    ]
    for path in os.environ.get("XDG_DATA_DIRS", "").split(":"):
        if path:
            bases.append(Path(path) / "themes")
    return any((base / name).is_dir() for base in bases)


# GTK resolves its theme name from ~/.config/gtk-{3,4}.0/settings.ini when no
# XSettings daemon is running (niri, like every non-GNOME session). It must be
# a theme that consumes the libadwaita colour names rendered into
# gtk-*/colors.css (window_bg_color, card_bg_color, ...): adw-gtk3 does,
# stock Adwaita does not, so the palette renders and nothing uses it.
#
# Both majors are written: a stale gtk-4.0/settings.ini pins GTK4/libadwaita
# apps (and Electron builds that link libgtk-4) to the last mode it saw, so
# light/dark never reaches them even though gtk-3.0 and the portal agree.
_GTK_SETTINGS_INIS = (
    ".config/gtk-3.0/settings.ini",
    ".config/gtk-4.0/settings.ini",
)
_GTK_SETTINGS_INI = _GTK_SETTINGS_INIS[0]
_GTK_THEME_FALLBACK = "adw-gtk3"


def _ini_value(path: Path, key: str) -> str:
    """Read key=value from a GKeyFile-style settings file (any group)."""
    if not path.exists():
        return ""
    for raw in path.read_text().splitlines():
        name, sep, value = raw.partition("=")
        if sep and name.strip() == key:
            return value.strip()
    return ""


def set_ini_value(path: Path, key: str, value: str) -> bool:
    """Write key=value into [Settings], in place, keeping every other line.

    Returns True when the file changed. Insertion goes right after the group
    header so hand-ordered groups elsewhere stay untouched. Never raises, for
    the same reason as ensure_line: one unwritable file must not abort the
    remaining syncs.
    """
    try:
        return _write_ini_value(path, key, value)
    except OSError as e:
        print(f"Warning: cannot set {key} in {path}: {e}", file=sys.stderr)
        return False


def _write_ini_value(path: Path, key: str, value: str) -> bool:
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = path.read_text().splitlines() if path.exists() else []
    replacement = f"{key}={value}"

    for index, raw in enumerate(lines):
        name, sep, _ = raw.partition("=")
        if sep and name.strip() == key:
            if raw == replacement:
                return False
            lines[index] = replacement
            break
    else:
        try:
            header = lines.index("[Settings]")
        except ValueError:
            if lines and lines[-1].strip():
                lines.append("")
            lines.extend(["[Settings]", replacement])
        else:
            lines.insert(header + 1, replacement)

    path.write_text("\n".join(lines) + "\n")
    return True


def _sync_gtk_theme(mode: str) -> None:
    """Pair the GTK theme with the mode (adw-gtk3 <-> adw-gtk3-dark style).

    Writes settings.ini because that is the source GTK3 actually reads here,
    and mirrors the value into gsettings for the settings portal (GTK4/
    libadwaita) and for sessions that do run an XSettings daemon. A current
    value that names no installed theme -- e.g. a gsettings error string that
    once got stored as the value -- is discarded instead of being suffixed
    into another missing name.

    Every configured GTK major gets the pair: a gtk-4.0/settings.ini left at
    the previous mode keeps GTK4/libadwaita surfaces (and Electron builds that
    link libgtk-4) dark while the rest of the session is light.
    """
    ini = Path.home() / _GTK_SETTINGS_INI
    current = _ini_value(ini, "gtk-theme-name")

    gsettings = _which("gsettings")
    if not current and gsettings:
        try:
            current = subprocess.run(
                [gsettings, "get", "org.gnome.desktop.interface", "gtk-theme"],
                capture_output=True, text=True, timeout=5).stdout.strip().strip("'")
        except (OSError, subprocess.TimeoutExpired) as e:
            print(f"Warning: gtk-theme read failed: {e}", file=sys.stderr)

    base = current[:-5] if current.endswith("-dark") else current
    if not _theme_exists(base):
        base = _GTK_THEME_FALLBACK
    target = base + ("" if mode == "light" else "-dark")
    if not _theme_exists(target):
        print(f"Warning: GTK theme not installed: {target}", file=sys.stderr)
        return

    # adw-gtk3 ships both variants through this flag; leaving it at a stale
    # true renders light mode with the dark palette.
    changed = False
    for relative in _GTK_SETTINGS_INIS:
        path = Path.home() / relative
        changed |= set_ini_value(path, "gtk-theme-name", target)
        changed |= set_ini_value(
            path, "gtk-application-prefer-dark-theme",
            "true" if mode == "dark" else "false")
    if changed:
        print(f"GTK theme: {target}")

    if not gsettings:
        return
    try:
        subprocess.run(
            [gsettings, "set", "org.gnome.desktop.interface", "gtk-theme", target],
            capture_output=True, text=True, timeout=5)
    except (OSError, subprocess.TimeoutExpired) as e:
        print(f"Warning: gtk-theme set failed: {e}", file=sys.stderr)


def sync_system_theme(mode: str) -> None:
    """Push the system light/dark preference (portals, libadwaita, Electron).

    Standalone so a mode flip reaches Electron/Chromium even when full app
    template sync is disabled (noctalia syncGsettings model).
    """
    gsettings = _which("gsettings")
    if not gsettings:
        _sync_gtk_theme(mode)
        return
    value = "prefer-dark" if mode == "dark" else "prefer-light"
    try:
        current = subprocess.run(
            [gsettings, "get", "org.gnome.desktop.interface", "color-scheme"],
            capture_output=True, text=True, timeout=5).stdout.strip()
        if current != f"'{value}'":
            subprocess.run(
                [gsettings, "set", "org.gnome.desktop.interface",
                 "color-scheme", value],
                capture_output=True, text=True, timeout=5)
    except (OSError, subprocess.TimeoutExpired) as e:
        print(f"Warning: gsettings sync failed: {e}", file=sys.stderr)
        _sync_gtk_theme(mode)
        return
    # GTK3 visual theme pairs with the scheme (adw-gtk3 family).
    _sync_gtk_theme(mode)


def run_hooks(mode: str) -> None:
    """System-level application hooks (never run under --home-prefix)."""
    sync_system_theme(mode)

    # Live kitty reload: the config include is ensured below in main().
    if _which("pkill"):
        try:
            subprocess.run(["pkill", "-USR1", "-x", "kitty"],
                           capture_output=True, timeout=5)
        except (OSError, subprocess.TimeoutExpired) as e:
            print(f"Warning: kitty reload failed: {e}", file=sys.stderr)


def main() -> int:
    args = parse_args()

    if args.home_prefix is not None:
        # Sandbox ~ for both the renderer and the include-ensure step.
        args.home_prefix.mkdir(parents=True, exist_ok=True)
        import os
        os.environ["HOME"] = str(args.home_prefix)

    if args.only_kitty_text:
        # Kitty-only fast path: no palette or template config needed.
        home = Path.home()
        sync_kitty_clear_text(home, args.terminal_clear_text)
        state = "on" if args.terminal_clear_text else "off"
        print(f"Kitty clear text {state}")
        return 0

    if args.niri_animation is not None:
        home = Path.home()
        try:
            sync_niri_animation_preset(home, args.niri_animation)
        except Exception as e:
            print(f"Error: {e}", file=sys.stderr)
            return 1
        if args.home_prefix is None:
            if not reload_niri():
                print("Warning: Niri config reload unavailable", file=sys.stderr)
        print(f"Niri animation preset applied: {args.niri_animation}")
        return 0

    if args.only_system_theme:
        # System-theme-only fast path: no palette or template config needed.
        # Lets the shell push light/dark to portals/Electron even when full
        # app template sync is off.
        if args.home_prefix is None:
            sync_system_theme(args.mode)
        else:
            print("System theme sync skipped (sandbox)")
        print(f"System theme applied: mode={args.mode}")
        return 0

    if args.scheme_name:
        home = Path.home()
        candidates = [
            home / ".config/afloat/colorschemes" / args.scheme_name / f"{args.scheme_name}.json",
            Path(__file__).resolve().parents[2] / "Assets/ColorScheme"
                / args.scheme_name / f"{args.scheme_name}.json",
        ]
        args.palette = next((c for c in candidates if c.exists()), None)
        if args.palette is None:
            print(f"Error: scheme not found: {args.scheme_name}", file=sys.stderr)
            return 1
    if args.palette is None or not args.palette.exists():
        print(f"Error: palette not found: {args.palette}", file=sys.stderr)
        return 1
    if not args.config.exists():
        print(f"Error: config not found: {args.config}", file=sys.stderr)
        return 1

    render = subprocess.run(
        [sys.executable, str(PROCESSOR),
         "--scheme", str(args.palette),
         "--mode", args.mode,
         "--default-mode", args.mode,
         "--config", str(args.config)],
        capture_output=True, text=True,
        # Matugen semantics: template input_path is relative to the config.
        cwd=args.config.parent)
    if render.returncode != 0:
        sys.stderr.write(render.stderr)
        return render.returncode

    home = Path.home()
    ensure_line(home / ".config/kitty/kitty.conf", "include kitty-colors.conf")
    ensure_css_import(home / ".config/gtk-3.0/gtk.css", "@import 'colors.css';")
    ensure_css_import(home / ".config/gtk-4.0/gtk.css", "@import 'colors.css';")
    sync_kitty_clear_text(home, args.terminal_clear_text)
    sync_kde_theme(home)
    sync_qtct_theme(home)
    sync_niri_config(home)
    herdr_changed = sync_herdr_theme(home, args.mode)
    codex_changed = sync_codex_theme(home)

    if args.home_prefix is None:
        notify_kde_theme()
        run_hooks(args.mode)
        if not reload_niri():
            print("Warning: Niri config reload unavailable", file=sys.stderr)
        if herdr_changed:
            if not reload_herdr():
                print("Warning: Herdr config reload unavailable", file=sys.stderr)
            else:
                # Measured on herdr 0.9.5: the socket reload only reaches clients
                # that attach afterwards. An already-attached TUI keeps the
                # palette it resolved at attach time even across a full redraw;
                # only its own reload keybinding re-resolves it.
                print("Herdr: a running TUI applies the new palette on "
                      "prefix+shift+r (keys.reload_config)")
        if codex_changed:
            # The indexed theme still has to be loaded once (restart, or
            # re-pick via /theme); after that, palette flips reach a
            # running Codex through the terminal palette itself.
            print("Codex: theme=afloat written - restart Codex once (or "
                  "re-pick via /theme); later flips apply live")

    print(f"App themes applied: palette={args.palette} mode={args.mode}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
