#!/usr/bin/env python3
"""Audit every flash and halo against the tier table.

Why a script: the shell now has one flash component and one halo component, and
what makes them feel like one language is that each host picks a *named tier*
rather than its own numbers. That is exactly the kind of rule that decays
silently - a host adds `flashDuration:` in one place and forgets `haloPeak`, and
the result is a flash that is half entry, half click, which no reader would spot
in a diff.

Tiers (see .agents/skills/lazer-ui-style/SKILL.md):
  click      washPeak clickFlashOpacity, flashDuration clickFlashDuration,
             flashEasing clickFlashEasing, haloPeak glowPeakClick
  indicator  same peaks as a click, but the duration and curve of the gesture the
             light belongs to (an indicator's own travel)
  entry      washPeak 1, flashDuration entryFlashDuration,
             flashEasing entryFlashEasing, haloPeak glowPeakEntry

Usage:
  scripts/check-glow-tiers.py           # table + deviations, non-zero on deviation
  scripts/check-glow-tiers.py --quiet   # deviations only
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCAN_DIRS = ("modules", "services")
COMPONENTS = ("ClickFlash", "GlowBleed")

CLICK = {
    "washPeak": "MotionTokens.clickFlashOpacity",
    "flashDuration": "MotionTokens.clickFlashDuration",
    "flashEasing": "MotionTokens.clickFlashEasing",
    "haloPeak": "LazerTheme.glowPeakClick",
}
ENTRY = {
    "washPeak": "1",
    "flashDuration": "MotionTokens.entryFlashDuration",
    "flashEasing": "MotionTokens.entryFlashEasing",
    "haloPeak": "LazerTheme.glowPeakEntry",
}
# A host that runs the light on the gesture's own clock keeps the click peaks and
# replaces the clock; the value is host-specific, so it is not listed here.
TIER_KEYS = tuple(CLICK.keys())

# Files whose halo lands on the bar's field or a card/panel surface: the light has
# to be tinted by that surface or it reads as white paint floating over it.
SURFACE_REQUIRED = re.compile(
    r"modules/bar/(widgets/(Media|Volume|Network|Battery|Brightness|Bluetooth)|DockzoneSpectrum)"
    r"|modules/lazerbar/(LazerNotificationPopup|ClickFlash)")


def strip_noise(text: str) -> str:
    """Blank out comments and string literals so brace counting is honest."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j == -1 else j
            out.append(" " * (j - i))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j == -1 else j + 2
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j]))
            i = j
        elif c == '"':
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == '"':
                    j += 1
                    break
                j += 1
            out.append('"' + " " * max(0, j - i - 2) + '"')
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def blocks(source: str, name: str):
    """Yield (line, body) for each `<name> { ... }`, depth 1 properties only."""
    for m in re.finditer(r"(?<![\w.])" + re.escape(name) + r"\s*\{", source):
        start = m.end()
        depth, i, n = 1, start, len(source)
        while i < n and depth:
            if source[i] == "{":
                depth += 1
            elif source[i] == "}":
                depth -= 1
            i += 1
        body = source[start:i - 1]
        line = source.count("\n", 0, m.start()) + 1
        yield line, body


def top_level_properties(body: str) -> dict[str, str]:
    """`name: value` pairs at the block's own level, values cut at the line end."""
    props: dict[str, str] = {}
    depth = 0
    for raw in body.split("\n"):
        line = raw.strip()
        if depth == 0 and line:
            m = re.match(r"(?:property\s+\w+\s+|readonly\s+property\s+\w+\s+)?([A-Za-z_]\w*)\s*:\s*(.+?)$", line)
            if m and not line.startswith(("function ", "signal ")):
                props[m.group(1)] = m.group(2).strip().rstrip(",")
        depth += raw.count("{") - raw.count("}")
    return props


def normalise(value: str) -> str:
    return re.sub(r"\s+", " ", value.strip())


def classify(props: dict[str, str]) -> tuple[str, list[str]]:
    """Return (tier, problems) for one ClickFlash.

    A knob that is absent is not "any tier": ClickFlash's defaults are the click
    tier, so the effective value of every knob is what decides the tier.
    """
    problems: list[str] = []
    given = {k: normalise(props[k]) for k in TIER_KEYS if k in props}
    effective = {k: given.get(k, CLICK[k]) for k in TIER_KEYS}

    # A clock cannot be a literal: no tier states one as a number. A peak can be,
    # but only when it is the tier's own value - the entry tier's full-strength
    # wash is 1, and spelling that as a token would be a name for "one".
    for k in ("flashDuration", "flashEasing"):
        v = given.get(k, "")
        if v and re.fullmatch(r"[0-9.]+", v):
            problems.append(f"{k}: {v} is a literal; name the token instead")
    for k in ("washPeak", "haloPeak"):
        v = given.get(k, "")
        if v and re.fullmatch(r"[0-9.]+", v) and v not in (CLICK[k], ENTRY[k]):
            problems.append(f"{k}: {v} is a literal and not either tier's value")

    peaks_click = all(effective[k] == CLICK[k] for k in ("washPeak", "haloPeak"))
    peaks_entry = all(effective[k] == ENTRY[k] for k in ("washPeak", "haloPeak"))
    clock_click = all(effective[k] == CLICK[k] for k in ("flashDuration", "flashEasing"))
    clock_entry = all(effective[k] == ENTRY[k] for k in ("flashDuration", "flashEasing"))

    if peaks_entry and clock_entry:
        return "entry", problems
    if peaks_click and clock_click:
        return "click", problems
    if peaks_click and not clock_click:
        # Click peaks on the gesture's own clock: the indicator tier. Both halves
        # of the clock must be given, or the light fades on one curve and arrives
        # on another.
        if "flashDuration" in given and "flashEasing" not in given:
            problems.append("sets flashDuration without flashEasing: the curve is still the click's")
        if "flashEasing" in given and "flashDuration" not in given:
            problems.append("sets flashEasing without flashDuration: the length is still the click's")
        return "indicator", problems
    if peaks_entry:
        problems.append("entry peaks with a clock that is neither the entry's nor a host's")
    else:
        problems.append("peaks are on neither tier")
    return "mixed", problems


def main() -> int:
    quiet = "--quiet" in sys.argv
    rows: list[tuple[str, int, str, str, str]] = []
    problems: list[str] = []

    for d in SCAN_DIRS:
        for path in sorted((ROOT / d).rglob("*.qml")):
            rel = str(path.relative_to(ROOT))
            text = strip_noise(path.read_text(encoding="utf-8", errors="replace"))

            for line, body in blocks(text, "ClickFlash"):
                props = top_level_properties(body)
                tier, why = classify(props)
                spread = normalise(props.get("glowSpread", "—"))
                surface = "yes" if "surfaceColor" in props else "no"
                rows.append((rel, line, "flash", tier, f"reach {spread}, surface {surface}"))
                for w in why:
                    problems.append(f"{rel}:{line}  {w}")
                if surface == "no" and SURFACE_REQUIRED.search(rel):
                    problems.append(f"{rel}:{line}  no surfaceColor: the halo will not be tinted by what it lands on")

            for line, body in blocks(text, "GlowBleed"):
                props = top_level_properties(body)
                reach = normalise(props.get("spreadX") or props.get("spread") or "—")
                edge = normalise(props.get("edgeAlpha", "—"))
                rows.append((rel, line, "halo", "manual", f"reach {reach}, edge {edge}"))
                if re.fullmatch(r"[0-9.]+", edge):
                    problems.append(f"{rel}:{line}  edgeAlpha {edge}: a literal; use LazerTheme.flashGlowEdge")

    if not quiet:
        width = max(len(r[0]) for r in rows)
        tier_w = max(len(r[3]) for r in rows)
        print(f"{'file':{width}}  {'line':>5}  {'kind':5}  {'tier':{tier_w}}  detail")
        for rel, line, kind, tier, detail in rows:
            print(f"{rel:{width}}  {line:5d}  {kind:5}  {tier:{tier_w}}  {detail}")
        print(f"\n{len(rows)} host(s): "
              + ", ".join(f"{t} {sum(1 for r in rows if r[3] == t)}"
                          for t in ("click", "indicator", "entry", "manual")))

    if problems:
        print("\ndeviations:", file=sys.stderr)
        for p in problems:
            print("  " + p, file=sys.stderr)
        print(f"\ncheck-glow-tiers: {len(problems)} deviation(s)", file=sys.stderr)
        return 1

    print("\ncheck-glow-tiers: every flash is on a named tier, every halo tinted by its surface")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
