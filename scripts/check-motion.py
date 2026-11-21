#!/usr/bin/env python3
"""Audit motion across the shell: glow tiers, named durations, and gating.

Three things make the shell's motion read as one system rather than as a pile of
tweens, and all three decay silently in a diff:

  * every flash is on a named tier, not on per-host numbers - an entry wash with a
    click clock looks like two harmless properties;
  * every animation length comes from MotionTokens, not from a number written at
    the call site;
  * anything that moves or scales is gated on MotionTokens.reducedMotion, which is
    invisible when a new animation forgets it because it only shows for users who
    turned the setting on.

Glow tiers (see .agents/skills/lazer-ui-style/SKILL.md):
  click      washPeak clickFlashOpacity, flashDuration clickFlashDuration,
             flashEasing clickFlashEasing, haloPeak glowPeakClick
  indicator  same peaks as a click, but the duration and curve of the gesture the
             light belongs to (an indicator's own travel)
  entry      washPeak 1, flashDuration entryFlashDuration,
             flashEasing entryFlashEasing, haloPeak glowPeakEntry

The last two checks carry a budget: the counts below are what the tree has today,
and they may only go down. A new literal duration or a new ungated animation
fails the check, which is the point - the existing ones are debt, not policy.

Usage:
  scripts/check-motion.py            # table + every finding, non-zero on deviation
  scripts/check-motion.py --quiet    # findings only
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

# Debts measured when this check was written. They may only go down: see the note
# in the docstring.
BUDGET_LITERAL_DURATIONS = 0
BUDGET_UNGATED_FILES = 0

# A literal duration that cannot be a token. A service may not import the view
# layer (that is why LazerTheme takes its services injected), so a duration a
# service owns has to stay a number here; the shell injects the real token and the
# literal is only the harness fallback.
LITERAL_ALLOWED = {
    "services/RipplePulseService.qml": "ring sweep: shell injects MotionTokens.glowSweep",
    "services/WindowHintService.qml": "pull settle: the view layer is not importable from a service",
}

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



def literal_durations() -> list[str]:
    """Animation lengths written as numbers instead of MotionTokens names."""
    findings: list[str] = []
    for d in SCAN_DIRS:
        for path in sorted((ROOT / d).rglob("*.qml")):
            if path.name == "MotionTokens.qml":
                continue
            rel = str(path.relative_to(ROOT))
            for i, line in enumerate(path.read_text(encoding="utf-8", errors="replace").split("\n"), 1):
                code = re.sub(r"//.*$", "", line)
                for m in re.finditer(r"\bduration\s*:\s*(-?[0-9]+)", code):
                    if int(m.group(1)) == 0:
                        continue  # a zero-length step is not a duration choice
                    if rel in LITERAL_ALLOWED:
                        continue  # documented below
                    findings.append(f"{rel}:{i}  duration: {m.group(1)}")
    return findings


def ungated_motion() -> list[str]:
    """Files that move or scale something without consulting reduced motion.

    Movement and scale are what reduced motion asks to be spared; a colour or
    opacity fade is not, so a file whose only animations are fades is not a
    finding. A file that does not animate at all - it just consumes a progress
    value its host animates - is not one either.
    """
    findings: list[str] = []
    animates = re.compile(r"\b(NumberAnimation|PropertyAnimation|SpringAnimation|Behavior)\b")
    moves = re.compile(r'property\s*:\s*"(x|y|scale|rotation)"'
                       r'|Behavior\s+on\s+(x|y|scale|rotation)\b')
    for d in SCAN_DIRS:
        for path in sorted((ROOT / d).rglob("*.qml")):
            text = path.read_text(encoding="utf-8", errors="replace")
            if not animates.search(text) or not moves.search(text):
                continue
            if "reducedMotion" in text:
                continue
            findings.append(str(path.relative_to(ROOT)))
    return findings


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

    durations = literal_durations()
    ungated = ungated_motion()
    if not quiet:
        if durations:
            print(f"\nliteral durations: {len(durations)} (budget {BUDGET_LITERAL_DURATIONS})")
            for f in durations:
                print("  " + f)
        for rel, why in LITERAL_ALLOWED.items():
            print(f"  allowed: {rel}  ({why})")
        if ungated:
            print(f"\nungated motion: {len(ungated)} file(s) (budget {BUDGET_UNGATED_FILES})")
            for f in ungated:
                print("  " + f)
    if len(durations) > BUDGET_LITERAL_DURATIONS:
        problems.append(f"{len(durations)} literal durations, budget {BUDGET_LITERAL_DURATIONS}: "
                        "name the length in MotionTokens")
    if len(ungated) > BUDGET_UNGATED_FILES:
        problems.append(f"{len(ungated)} animation file(s) never gate on reducedMotion, "
                        f"budget {BUDGET_UNGATED_FILES}")

    if problems:
        print("\ndeviations:", file=sys.stderr)
        for p in problems:
            print("  " + p, file=sys.stderr)
        print(f"\ncheck-motion: {len(problems)} deviation(s)", file=sys.stderr)
        return 1

    print("\ncheck-motion: tiers, durations and gating are all consistent")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
