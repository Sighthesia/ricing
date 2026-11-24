#!/usr/bin/env python3
"""Light/dark isomorphism ("parity") audit for the Afloat theme.

What this asks
--------------
Not "do the numbers match" but "does the light scheme hold the same visual
RELATIONS the dark scheme holds": the same layer order, the same distance a
state keeps from its host, the same one-sidedness of a flash, the same emphasis
ranking. Every check states one relation, prints both schemes' measured value,
the threshold and a verdict.

How it runs
-----------
Two offscreen qml6 processes (one per scheme, because `lightScheme` must not be
read through a half-updated binding) load the REAL
modules/lazerbar/LazerTheme.qml through scripts/theme-parity-dump.qml and print
every audited token. The dumps go to a tempfile directory and never touch the
repo. No token value is hand-copied here: the event multipliers that MotionTokens
owns are dumped from it, and the two that live at a call site are cited in the
CALL-SITE CONSTANTS block below.

The palette is the dumper's frozen fixture rather than the user's colors.json:
the gate has to measure the same input for everyone. A different wallpaper
palette moves these numbers, and some verdicts with it.

Usage
-----
    scripts/check-theme-parity.py            # full report, then the tally line
    scripts/check-theme-parity.py --quiet    # the tally line only
    scripts/check-theme-parity.py --json     # machine-readable, same verdicts

Exit codes, in the shape the other gates here use:
    0  no violation
    1  at least one violation
    2  the tool itself failed (qml6 missing, empty dump, dump labelled wrong)

Metrics (documented, because the choice moves verdicts)
------------------------------------------------------
* Alpha compositing happens in sRGB channel space, because that is what Qt does
  for a translucent `color` over an opaque one (LazerTheme.mix()/.shade() blend
  per sRGB channel too).
* Lightness L is WCAG relative luminance (sRGB linearised, 0..1); ΔL=(a-b)*100.
  The brief specifies this as the metric.
* Contrast ratio is (Lhi+0.05)/(Llo+0.05) - always WCAG, since it is a ratio.
* CIE L* (0..100) is reported alongside as ΔL*. WCAG luminance is heavily
  compressed at the dark end: the whole dark settings ladder lives between
  L=0.9 and L=2.4, so the same "ΔL >= 2" bar is a large step on paper and an
  unmissable one in the dark field. A MAGNITUDE threshold is therefore treated
  as met when EITHER metric clears it (documented per check), so the dark
  scheme is not failed for the metric's compression. Sign/order checks are
  metric-independent (L* is monotone in luminance) and use both.
* "Colour difference" is chroma difference: chroma = max(r,g,b)-min(r,g,b).
* A translucent token is composited onto its host before it is measured. HOSTS
  names the host for each token and why.

Severity
--------
1 layer collapse/inversion  >  2 state invisible  >  3 text unreadable  >
4 border missing  >  5 magnitude/ranking deviation.
Within a family the milder bucket is used when the miss is small: a check whose
score (measured/threshold, best of both metrics) is >= 0.8 of the bar is
"marginal" and takes 5; below 0.8 it takes the family's harsh bucket. A sign
inversion always takes the harsh bucket.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO = ROOT
DUMP_QML = os.path.join(ROOT, "scripts", "theme-parity-dump.qml")
THEME_FILE = os.path.join(ROOT, "modules", "lazerbar", "LazerTheme.qml")

# --- CALL-SITE CONSTANTS ---------------------------------------------------
# Multipliers applied where the wash is painted rather than in a singleton.
#   1.8  modules/bar/widgets/Media.qml:492  beatPulse*clickFlashOpacity*1.8*barTickGain
#   1.6  modules/bar/widgets/Media.qml:427  beatPulse*clickFlashOpacity*1.6
#   1.0  modules/lazerbar/LazerNotificationPopup.qml:548  washPeak: 1 (entry tier)
#   1.0  modules/lock/LockSurface.qml:878                   washPeak: 1 (entry tier)
BAR_TICK_1_8 = 1.8
BEAT_TRACK_1_6 = 1.6
ENTRY_WASH_PEAK = 1.0

# Which surface a token is painted on. These are the audit's only assumptions,
# so they are the first thing to challenge if a verdict looks wrong.
HOSTS = {
    "barSubtitle": "barSurface",            # bar widgets' 10px secondary text
    "barSubtitleOutline": "barSurface",     # Text styleColor, on the glyph edge
    "hoverForeground": "barSurface",
    "barIcon": "barSurface",
    "iconInactive": "barSurface",
    "hoverFill": "barSurface",
    "pressedFill": "barSurface",
    "activeFill": "barSurface",             # Workspaces mark / calendar today
    "modeContainer": "barSurface",          # ModeSelector sits in LeftZone
    "modeContainerBorder": "barSurface",
    "focusRing": "settingsCard",
    "textPrimary": "settingsPanel",
    "textMuted": "settingsPanel",
    "settingsNavInactive": "settingsRail",  # LazerSettingsNavItem
    "settingsControlSurface": "settingsCard",   # choice/field inside a row card
    "settingsSearchSurface": "settingsCard",
    "settingsTrack": "settingsSection",         # slider track on a section row
    "settingsCardHover": "settingsCard",
    "settingsRowHover": "settingsCard",         # overlay painted over whatever row host
    "settingsSelected": "settingsCard",
    "notificationRail": "settingsCard",
    "settingsToggleOff": "settingsCard",
    "settingsSliderThumb": "settingsTrack",
    "settingsTrackFocus": "settingsTrack",
    "nubGlowColor": "settingsControlSurface",
    "flashWash": "barSurface",
    "barTickWash": "accentColor",           # the played fill it ticks
    "barBeatTrackWash": "barSurface",
    "clickFlashWash": "settingsControlSurface",
    "notificationFlash": "settingsCard",
    "errorFlash": "settingsControlSurface",  # lock auth field
    "divider": "settingsPanel",
    "accentColor": "settingsCard",
    "osuPink": "barSurface",
    "osuGreen": "barSurface",
    "musicGold": "musicBackground",
    "errorColor": "settingsCard",
    "settingsWarning": "settingsCard",
    "glowPulseRing": "barSurface",
}

SEVERITY = {
    1: "层级塌陷/反转",
    2: "状态不可见",
    3: "文字不可读/不可分辨",
    4: "边框缺失",
    5: "量级/排序偏差",
}
SEVERITY_ORDER = [1, 2, 3, 4, 5]

FAMILY = {
    1: "表面阶梯",
    2: "文字层级",
    3: "状态层",
    4: "事件层",
    5: "强调/语义色",
    6: "边框/分隔",
}

MARGINAL = 0.8  # score at/above this is "marginal" (mild severity)


# --------------------------------------------------------------------------
# colour maths
# --------------------------------------------------------------------------

def _lin(c):
    return c / 12.92 if c <= 0.03928 else ((c + 0.055) / 1.055) ** 2.4


def lum(c):
    return 0.2126 * _lin(c[0]) + 0.7152 * _lin(c[1]) + 0.0722 * _lin(c[2])


def lstar(c):
    y = lum(c)
    f = y ** (1.0 / 3.0) if y > 0.008856 else (7.787 * y + 16.0 / 116.0)
    return 116.0 * f - 16.0


def d_l(a, b):
    return (lum(a) - lum(b)) * 100.0


def d_lstar(a, b):
    return lstar(a) - lstar(b)


def contrast(a, b):
    la, lb = lum(a), lum(b)
    hi, lo = max(la, lb), min(la, lb)
    return (hi + 0.05) / (lo + 0.05)


def chroma(c):
    return max(c[0], c[1], c[2]) - min(c[0], c[1], c[2])


def c_diff(a, b):
    return abs(chroma(a) - chroma(b))


def over(fg, bg, alpha=None):
    a = fg[3] if alpha is None else max(0.0, min(1.0, alpha))
    return (fg[0] * a + bg[0] * (1 - a),
            fg[1] * a + bg[1] * (1 - a),
            fg[2] * a + bg[2] * (1 - a))


def hexs(c):
    return "#%02x%02x%02x" % tuple(max(0, min(255, round(v * 255))) for v in c[:3])


def mag(painted, host):
    """Both light metrics + chroma/contrast for a paint over its host."""
    return dict(w=d_l(painted, host), s=d_lstar(painted, host),
                cd=c_diff(painted, host), cr=contrast(painted, host))


def fmt_mag(m, score=None):
    txt = "ΔL=%+.1f ΔL*=%+.1f 色差=%.3f" % (m["w"], m["s"], m["cd"])
    if score is not None:
        txt += " (%.2fx)" % score
    return txt


# --------------------------------------------------------------------------
# dumps
# --------------------------------------------------------------------------

class Scheme:
    def __init__(self, name, path):
        self.name = name
        self.path = path
        self.colors = {}
        self.reals = {}
        self.others = {}
        self.missing = []
        self._load(path)

    def _load(self, path):
        with open(path, "r", encoding="utf-8") as fh:
            for line in fh:
                line = line.rstrip("\n")
                if not line.strip():
                    continue
                parts = line.split("\t")
                name, kind = parts[0], parts[1]
                if kind == "color":
                    self.colors[name] = tuple(float(v) for v in parts[2:6])
                elif kind == "real":
                    self.reals[name] = float(parts[2])
                elif kind == "missing":
                    self.missing.append(name)
                else:
                    self.others[name] = parts[2] if len(parts) > 2 else ""

    def solid(self, name):
        """A colour as painted on an opaque base: translucent tokens composite
        onto the palette surface (the only base a scheme-independent audit has)."""
        c = self.colors[name]
        if c[3] >= 0.999:
            return c[:3]
        return over(c, self.colors["palette.mSurface"])

    def seen(self, token, host=None, alpha=None):
        c = self.colors[token]
        if host is None:
            return c[:3]
        a = c[3] * (1.0 if alpha is None else alpha)
        return over(c, self.solid(host), a)

    def r(self, name):
        return self.reals[name]

    def real(self, name):
        return self.reals[name]


# --------------------------------------------------------------------------
# check registry
# --------------------------------------------------------------------------

class Audit:
    def __init__(self, light, dark):
        self.light = light
        self.dark = dark
        self.checks = []
        self._n = {}

    def s(self, name):
        return self.light if name == "light" else self.dark

    def next_id(self, family):
        n = self._n.get(family, 0) + 1
        self._n[family] = n
        return "F%d.%02d" % (family, n)

    def add(self, family, title, rule, light_txt, dark_txt, light_ok, dark_ok,
            severity, target="", note="", shortfall=0.0, inversion=False,
            verdict=None, scope=None):
        cid = self.next_id(family)
        if verdict is None:
            if light_ok and dark_ok:
                verdict = "PASS-with-inversion" if inversion else "PASS"
                scope = "-"
            elif not light_ok and not dark_ok:
                verdict, scope = "VIOLATION", "both"
            elif not light_ok:
                verdict, scope = "VIOLATION", "light"
            else:
                verdict, scope = "VIOLATION", "dark"
        self.checks.append(dict(cid=cid, family=family, title=title, rule=rule,
                                light=light_txt, dark=dark_txt, verdict=verdict,
                                scope=scope, severity=severity, target=target,
                                note=note, shortfall=round(shortfall, 4)))
        return self.checks[-1]

    # -- shared measurements ------------------------------------------------

    def _per_scheme(self, fn):
        out = {}
        for name in ("light", "dark"):
            out[name] = fn(self.s(name))
        return out

    def magnitude_check(self, family, title, rule, measure, need, severity,
                        min_chroma=None, only=None, target="", note="",
                        direction=None, require_sign_parity=False):
        """
        `measure(scheme)` -> (painted, host). Distance must reach `need` in
        whichever metric is stronger (WCAG ΔL, CIE ΔL*, or chroma if given).
        direction=+1/-1 pins the side; require_sign_parity fails a sign flip.
        """
        m = self._per_scheme(lambda sc: mag(*measure(sc)))
        score, ok, txt, signs = {}, {}, {}, {}
        for name in ("light", "dark"):
            mm = m[name]
            s = max(abs(mm["w"]), abs(mm["s"])) / need
            if min_chroma:
                s = max(s, mm["cd"] / min_chroma)
            if direction is not None:
                ok[name] = (mm["w"] >= need and mm["s"] >= need * 0.5) if direction > 0 else \
                           (mm["w"] <= -need and mm["s"] <= -need * 0.5)
                s = (mm["w"] if direction > 0 else -mm["w"]) / need
            else:
                ok[name] = s >= 1.0
            score[name] = s
            signs[name] = 1 if mm["w"] > 0 else -1
            if only and name not in only:
                ok[name] = True
                txt[name] = "N/A（该 scheme 不承担此令牌，见备注）"
                score[name] = 1.0
            else:
                txt[name] = fmt_mag(mm, s)
        inversion = (signs["light"] != signs["dark"]) and direction is None and not only
        parity_bad = require_sign_parity and signs["light"] != signs["dark"]
        if parity_bad:
            ok["light"] = False
        bad_score = min(score[n] for n in ("light", "dark") if not ok[n]) if not all(ok.values()) else 1.0
        if severity is None:
            sev = severity if severity else None
        harsh, mild = severity
        sev = harsh if bad_score < MARGINAL or parity_bad else mild
        short = max(0.0, 1.0 - bad_score)
        extra = []
        if inversion:
            extra.append("远离方向与另一 scheme 相反（允许，但记录）")
        if parity_bad:
            extra.append("两 scheme 远离方向相反，而该关系要求同号")
        if extra:
            note = (note + " " if note else "") + " ".join(extra)
        return self.add(family, title, rule, txt["light"], txt["dark"],
                        ok["light"], ok["dark"], sev, target=target, note=note,
                        shortfall=short, inversion=inversion and not parity_bad)

    def away(self, family, title, rule, token, host, severity=(2, 5), min_dl=3.0,
             min_chroma=0.12, alpha=None, only=None, target="", note=""):
        return self.magnitude_check(
            family, title, rule,
            lambda sc: (sc.seen(token, host, alpha), sc.solid(host)),
            min_dl, severity, min_chroma=min_chroma, only=only,
            target=target, note=note)

    def contrast_check(self, family, title, token, host, need, sev=(3, 5),
                       alpha=None, target="", note="", fg_host=None):
        ok, txt, score = {}, {}, {}
        for name in ("light", "dark"):
            sc = self.s(name)
            fg = sc.seen(token, fg_host or host, alpha)
            bg = sc.solid(host)
            cr = contrast(fg, bg)
            ok[name] = cr >= need
            score[name] = cr / need
            txt[name] = "%.2f:1 (%s on %s) ΔL*=%+.1f" % (cr, hexs(fg), hexs(bg),
                                                         d_lstar(fg, bg))
        bad = min(score.values())
        sev_mild = sev[1] if bad >= MARGINAL else sev[0]
        return self.add(family, title, "%s 画在 %s 上对比度 ≥ %.1f（WCAG 比值）"
                        % (token, host, need), txt["light"], txt["dark"],
                        ok["light"], ok["dark"], sev_mild, target=target, note=note,
                        shortfall=max(0.0, 1.0 - bad))

    def gap(self, family, title, a_tok, b_tok, severity=(1, 5), min_gap=2.0,
            rule=None, target="", note="", harsh_below=0.5):
        """Sign parity + magnitude for a declared stacked pair (no compositing)."""
        if rule is None:
            rule = "|ΔL(%s,%s)| ≥ %.0f 且两 scheme 同号" % (a_tok, b_tok, min_gap)
        m = self._per_scheme(lambda sc: mag(sc.solid(a_tok), sc.solid(b_tok)))
        ok, txt, score = {}, {}, {}
        for name in ("light", "dark"):
            mm = m[name]
            s = max(abs(mm["w"]), abs(mm["s"])) / min_gap
            ok[name] = s >= 1.0
            score[name] = s
            txt[name] = "ΔL(%s-%s)=%+.1f ΔL*=%+.1f" % (a_tok, b_tok, mm["w"], mm["s"])
        inverted = (m["light"]["w"] * m["dark"]["w"] < 0)
        bad = min(score[n] for n in ("light", "dark") if not ok[n]) if not all(ok.values()) else 1.0
        harsh, mild = severity
        sev = harsh if (inverted or bad < harsh_below) else mild
        extra = "两 scheme 方向相反（层级反转）" if inverted else ""
        if note:
            extra = (extra + "；" if extra else "") + note
        return self.add(family, title, rule, txt["light"], txt["dark"],
                        ok["light"] and not inverted, ok["dark"], sev,
                        target=target, note=extra,
                        shortfall=max(0.0, 1.0 - bad) if not inverted else 1.0,
                        verdict=None if inverted else None,
                        scope="light" if inverted else None)

    def ladder(self, family, tokens, severity, title):
        vals = self._per_scheme(lambda sc: [lstar(sc.solid(t)) for t in tokens])
        order = {n: sorted(range(len(tokens)), key=lambda i: vals[n][i]) for n in vals}

        def rank_txt(n):
            return " < ".join("%s(%.1f)" % (tokens[i], vals[n][i]) for i in order[n])

        same = order["light"] == order["dark"]
        return self.add(family, title,
                        "两个 scheme 的层级排序必须一致（%s）" % " < ".join(tokens),
                        rank_txt("light"), rank_txt("dark"), same, True,
                        severity if not same else 5,
                        note="" if same else "浅色排序与深色不同（按 CIE L* 排序，指标无关）",
                        shortfall=0.0 if same else 1.0,
                        verdict=None if same else "VIOLATION",
                        scope=None if same else "light")

    def undecidable(self, family, title, rule, light_txt, dark_txt, note):
        return self.add(family, title, rule, light_txt, dark_txt, None, None, 0,
                        note=note, verdict="UNDECIDABLE", scope="needs-render")

    def note_only(self, family, title, rule, light_txt, dark_txt, note):
        return self.add(family, title, rule, light_txt, dark_txt, True, True, 0,
                        note=note, verdict="NOTE", scope="-")


# --------------------------------------------------------------------------
# family 1 — surface ladder
# --------------------------------------------------------------------------

def fam1(a: Audit):
    L, D = a.light, a.dark

    a.ladder(1, ["settingsRail", "settingsPanel", "settingsSection", "settingsCard"], 1,
             "settings 四级排序（rail/panel/section/card）")
    a.ladder(1, ["overlayHeaderSurface", "overlaySectionSurface", "overlayContentSurface"],
             1, "overlay 三级排序（header/section/content）")
    a.gap(1, "overlay header 与 section 的台阶", "overlayHeaderSurface",
          "overlaySectionSurface", (1, 5), rule="|ΔL| ≥ 2 且两 scheme 同号",
          note="LazerTheme.qml: 'header darkest, content lightest；monotonic by "
               "construction in both schemes'")
    a.gap(1, "overlay section 与 content 的台阶", "overlaySectionSurface",
          "overlayContentSurface", (1, 5), rule="|ΔL| ≥ 2 且两 scheme 同号")

    # Fixed-direction pairs, each with a stated intent in the source.
    a.gap(1, "section 与它上面的 card", "settingsSection", "settingsCard", (1, 5),
          target="两 scheme 都应 section 比 card 亮 ≥2 dL",
          note="LazerSettingsSection.qml:118 声明 'slightly lighter than the row "
               "cards'；反号则卡片从嵌进块里变成浮在块上")
    a.gap(1, "rail 侧栏与 panel 主体", "settingsRail", "settingsPanel", (1, 5),
          note="LazerTheme.qml: 'dark scheme darkens the surface 15%; light blends "
               "Highest toward the surface' — 两侧都应 rail 更暗")
    a.gap(1, "section 块与 panel 主体", "settingsSection", "settingsPanel", (1, 5),
          rule="|ΔL| ≥ 2 且两 scheme 同号（排序检查要求的同序关系）",
          note="无明文意图；但 dark 的 section 高于 panel、light 低于 panel，"
               "整块的凸/凹相反")

    # Host-relative separations: the scheme is free to pick its own direction
    # (paper lifts, dark field darkens); what must hold in both is the distance.
    a.away(1, "controlSurface 与它所在的 card", "|ΔL|≥2 或彩度差≥0.10",
           "settingsControlSurface", "settingsCard", (2, 5), min_dl=2.0,
           min_chroma=0.10,
           note="深色 controlSurface == card == mSurfaceContainerLow；"
                "该控件静止时无描边（LazerSettingsChoice.qml:176-177 border.width 0），"
                "所以深色下这个字段没有可读的边缘")
    a.away(1, "controlSurface 与所在 section", "|ΔL|≥2 或彩度差≥0.10",
           "settingsControlSurface", "settingsSection", (1, 5), min_dl=2.0,
           min_chroma=0.10)
    a.away(1, "searchSurface 与它所在的 card", "|ΔL|≥2 或彩度差≥0.10",
           "settingsSearchSurface", "settingsCard", (2, 5), min_dl=2.0,
           min_chroma=0.10)
    a.away(1, "track 与所在 section", "|ΔL|≥2 或彩度差≥0.10", "settingsTrack",
           "settingsSection", (1, 5), min_dl=2.0, min_chroma=0.10)
    a.away(1, "cardHover 与 card（hover 抬升）", "|ΔL|≥2 或彩度差≥0.10",
           "settingsCardHover", "settingsCard", (2, 5), min_dl=2.0, min_chroma=0.10)
    a.away(1, "notificationRail 与它所在的 card", "|ΔL|≥2 或彩度差≥0.10",
           "notificationRail", "settingsCard", (2, 5), min_dl=2.0, min_chroma=0.10,
           note="LazerTheme.qml 注释记录的 1.4 倍推导")
    a.away(1, "toggleOff 与 card", "|ΔL|≥2 或彩度差≥0.10", "settingsToggleOff",
           "settingsCard", (2, 5), min_dl=2.0, min_chroma=0.10)

    # popup/menu/tooltip/music backgrounds: all shade(mSurface, alpha) over an
    # unknown backdrop. Bound them over black and white instead of inventing one.
    popups = ["popupBackground", "musicBackground", "tooltipBackground",
              "settingsMenuBackground"]
    txt = {"light": [], "dark": []}
    for name in ("light", "dark"):
        sc = a.s(name)
        for t in popups:
            c = sc.colors[t]
            blk, wht = over(c, (0, 0, 0)), over(c, (1, 1, 1))
            txt[name].append("%s α=%.2f ΔL(黑背板)=%+.1f ΔL(白背板)=%+.1f"
                             % (t, c[3], d_l(blk, (0, 0, 0)), d_l(wht, (1, 1, 1))))
    a.undecidable(1, "popup/menu/tooltip/music 背板与其后方表面的分离",
                  "分离量取决于未知的壁纸背板，只能给区间",
                  " / ".join(txt["light"]), " / ".join(txt["dark"]),
                  "四者都是 shade(mSurface, 0.90..0.96)：同一色只剩透明度之差。"
                  "背板已知前无法判定分离量与四者排序；需要渲染或用户确认背板")

    roles = ["settingsRail", "settingsPanel", "settingsSection", "settingsCard",
             "settingsControlSurface", "settingsSearchSurface", "settingsTrack",
             "settingsCardHover", "settingsToggleOff", "notificationRail"]
    distinct = {}
    for name in ("light", "dark"):
        sc = a.s(name)
        buckets = {}
        for t in roles:
            buckets.setdefault(hexs(sc.solid(t)), []).append(t)
        groups = ["=".join(v) for v in buckets.values() if len(v) > 1]
        distinct[name] = "%d 个不同值；并列: %s" % (len(buckets), "; ".join(groups) or "无")
    a.note_only(1, "角色塌缩：哪些表面令牌在同一个 scheme 里共用一个值",
                "记录项（各自的宿主关系由上面逐条判定）",
                distinct["light"], distinct["dark"],
                "并列的令牌在其各自宿主上仍可分辨，但在同一宿主上互相替代时会消失")


# --------------------------------------------------------------------------
# family 2 — text hierarchy
# --------------------------------------------------------------------------

def fam2(a: Audit):
    a.contrast_check(2, "正文 textPrimary 在 panel 上", "textPrimary", "settingsPanel", 4.5)
    a.contrast_check(2, "正文 textPrimary 在 card 上", "textPrimary", "settingsCard", 4.5)
    a.contrast_check(2, "次要 textMuted 在 panel 上", "textMuted", "settingsPanel", 3.0)
    a.contrast_check(2, "次要 textMuted 在 card 上", "textMuted", "settingsCard", 3.0)
    a.contrast_check(2, "10px 副标题 barSubtitle 在 bar 上（合成后）", "barSubtitle",
                     "barSurface", 3.0)
    a.contrast_check(2, "侧栏非选中 settingsNavInactive 在 rail 上（合成后）",
                     "settingsNavInactive", "settingsRail", 3.0)
    a.contrast_check(2, "hover 前景 hoverForeground 在 bar 上", "hoverForeground",
                     "barSurface", 4.5)
    a.contrast_check(2, "（附加）iconInactive 在 bar 上", "iconInactive", "barSurface", 3.0)

    # primary > muted > inactive, all against one host so the ratios compare.
    txt, ok, rank = {}, {}, {}
    for name in ("light", "dark"):
        sc = a.s(name)
        host = sc.solid("settingsPanel")
        vals = {t: contrast(sc.seen(t, "settingsPanel"), host)
                for t in ("textPrimary", "textMuted", "settingsNavInactive")}
        rank[name] = sorted(vals, key=lambda k: -vals[k])
        txt[name] = " > ".join("%s %.2f:1" % (k, vals[k]) for k in rank[name])
        ok[name] = rank[name] == ["textPrimary", "textMuted", "settingsNavInactive"]
    same = rank["light"] == rank["dark"]
    a.add(2, "文字层级 primary > muted > inactive（统一对 panel 测量）",
          "两个 scheme 的对比度排序必须一致且为 primary > muted > inactive",
          txt["light"], txt["dark"], ok["light"], ok["dark"] and same, 3,
          note="" if same else "浅色排序与深色不同",
          shortfall=0.0 if (ok["light"] and ok["dark"] and same) else 1.0)

    a.undecidable(
        2, "barSubtitleOutline 在字形边缘的实际可见宽度",
        "Text 的 styleColor 描边厚度不是令牌；令牌只给出描边本身相对墨与底色的距离",
        "描边 α=%.2f 白" % a.light.colors["barSubtitleOutline"][3],
        "描边 α=%.2f 黑" % a.dark.colors["barSubtitleOutline"][3],
        "10px 字形上的描边能否看清取决于渲染，需要在屏幕上确认")

    # The subtitle outline sits between the ink it edges and the field it is on.
    for side in ("ink", "field"):
        ok, txt2, score = {}, {}, {}
        for name in ("light", "dark"):
            sc = a.s(name)
            painted = sc.seen("barSubtitleOutline", "barSurface")
            other = (sc.seen("barSubtitle", "barSurface") if side == "ink"
                     else sc.solid("barSurface"))
            mm = mag(painted, other)
            s = max(abs(mm["w"]) / 8.0, abs(mm["s"]) / 8.0, mm["cd"] / 0.15)
            ok[name] = s >= 1.0
            score[name] = s
            txt2[name] = "描边 %s vs %s：ΔL=%+.1f ΔL*=%+.1f 色差=%.3f (%.2fx)" % (
                hexs(painted), side, mm["w"], mm["s"], mm["cd"], s)
        bad = min(score.values())
        a.add(2, "barSubtitleOutline 与%s的分辨" % ("墨色字形" if side == "ink" else "所在表面"),
              "描边必须与两侧都可分辨（ΔL≥8 或彩度差≥0.15）",
              txt2["light"], txt2["dark"], ok["light"], ok["dark"],
              3 if bad < MARGINAL else 5,
              target=("浅色白色描边靠提亮，与 75 dL 底色只差几 dL；"
                      "要与两侧都成立需改往墨侧压" if side == "field" else ""),
              shortfall=max(0.0, 1.0 - bad))


# --------------------------------------------------------------------------
# family 3 — state layers
# --------------------------------------------------------------------------

def fam3(a: Audit):
    a.away(3, "hover 填充远离 bar", "|ΔL|≥3 或彩度差≥0.12", "hoverFill",
           "barSurface", (2, 5))
    a.away(3, "pressed 填充远离 bar", "|ΔL|≥3 或彩度差≥0.12", "pressedFill",
           "barSurface", (2, 5))
    a.away(3, "lightHoverWash 远离 rail（浅色唯一 hover 令牌）",
           "|ΔL|≥3 或彩度差≥0.12", "lightHoverWash", "settingsRail", (2, 5),
           only=("light",),
           note="深色下该令牌为 transparent 是设计（由 hoverFill 承担），只判浅色")
    a.away(3, "active 填充远离 bar", "|ΔL|≥3 或彩度差≥0.12", "activeFill",
           "barSurface", (2, 5))
    a.away(3, "settingsRowHover 远离 card", "|ΔL|≥3 或彩度差≥0.12",
           "settingsRowHover", "settingsCard", (2, 5))
    a.away(3, "settingsRowHover 远离 rail", "|ΔL|≥3 或彩度差≥0.12",
           "settingsRowHover", "settingsRail", (2, 5))
    a.away(3, "settingsCardHover 远离 card", "|ΔL|≥3 或彩度差≥0.12",
           "settingsCardHover", "settingsCard", (2, 5))
    a.away(3, "settingsSelected 远离 card", "|ΔL|≥3 或彩度差≥0.12",
           "settingsSelected", "settingsCard", (2, 5))
    a.away(3, "modeContainer 远离 bar", "|ΔL|≥3 或彩度差≥0.12", "modeContainer",
           "barSurface", (2, 5),
           note="modeContainer = shade(mSurface, 0.14)，而 bar 本身就是 mSurface")
    a.contrast_check(3, "focusRing 在 card 上可见（边框型状态）", "focusRing",
                     "settingsCard", 3.0, sev=(2, 5))

    a.undecidable(
        3, "modeContainer 的胶囊在屏幕上是否还能读出来",
        "填充对 bar 的贡献是 0；只剩 6% 描边，是否可见是渲染判断",
        "填充 ΔL=+0.0；描边 +1.3 dL (1.59x 见 F6.06)",
        "填充 ΔL=+0.0；描边 +1.1 dL (6.4 L*)",
        "填充在两个 scheme 都不起作用；胶囊的'凹陷感'目前完全由 modeContainerBorder 承担")

    # hover 强度 > pressed 强度
    txt, ok = {}, {}
    for name in ("light", "dark"):
        sc = a.s(name)
        host = sc.solid("barSurface")
        hv = max(abs(d_l(sc.seen("hoverFill", "barSurface"), host)),
                 abs(d_lstar(sc.seen("hoverFill", "barSurface"), host)))
        pv = max(abs(d_l(sc.seen("pressedFill", "barSurface"), host)),
                 abs(d_lstar(sc.seen("pressedFill", "barSurface"), host)))
        ok[name] = hv > pv
        txt[name] = "hover %.1f > pressed %.1f（取两指标较大者）" % (hv, pv)
    a.add(3, "hover 强度 > pressed 强度", "hover 的 |ΔL| 必须大于 pressed 的 |ΔL|",
          txt["light"], txt["dark"], ok["light"], ok["dark"], 2,
          shortfall=0.0 if (ok["light"] and ok["dark"]) else 1.0)

    # active/selected 必须是容器着色（彩度高于宿主）
    for token, host in (("activeFill", "barSurface"), ("settingsSelected", "settingsCard")):
        txt2, ok2 = {}, {}
        for name in ("light", "dark"):
            sc = a.s(name)
            painted, h = sc.seen(token, host), sc.solid(host)
            ok2[name] = chroma(painted) > chroma(h)
            txt2[name] = "彩度 %s %.3f vs 宿主 %s %.3f" % (
                token, chroma(painted), hexs(h), chroma(h))
        a.add(3, "%s 必须是容器着色（彩度高于宿主 %s）" % (token, host),
              "彩度(painted) > 彩度(host)", txt2["light"], txt2["dark"],
              ok2["light"], ok2["dark"], 2,
              shortfall=0.0 if (ok2["light"] and ok2["dark"]) else 1.0)

    # 方向一致性：同一 scheme 内不能一半往亮一半往墨
    dirs = {"hoverFill": "barSurface", "pressedFill": "barSurface",
            "activeFill": "barSurface", "settingsRowHover": "settingsCard",
            "settingsCardHover": "settingsCard", "settingsSelected": "settingsCard",
            "modeContainer": "barSurface", "lightHoverWash": "settingsRail"}
    per = {}
    for name in ("light", "dark"):
        sc = a.s(name)
        signs = {}
        for t, host in dirs.items():
            dl = d_l(sc.seen(t, host), sc.solid(host))
            if abs(dl) >= 0.5:
                signs[t] = 1 if dl > 0 else -1
        plus = [t for t, s in signs.items() if s > 0]
        minus = [t for t, s in signs.items() if s < 0]
        per[name] = ("一致（全部 %s）" % ("往亮" if plus else "往墨")
                     if not (plus and minus) else
                     "不一致：往亮 %s / 往墨 %s" % (", ".join(plus), ", ".join(minus)))
    a.add(3, "状态层远离方向在同 scheme 内一致",
          "同一 scheme 内状态层的 ΔL 符号必须一致（方向本身允许两 scheme 相反）",
          per["light"], per["dark"], "一致" in per["light"], "一致" in per["dark"], 2,
          shortfall=0.0 if ("一致" in per["light"] and "一致" in per["dark"]) else 1.0)


# --------------------------------------------------------------------------
# family 4 — event layer
# --------------------------------------------------------------------------

def fam4(a: Audit):
    L, D = a.light, a.dark
    alphas = {}
    for name in ("light", "dark"):
        sc = a.s(name)
        click = sc.r("motion.clickFlashOpacity")
        alphas[name] = dict(
            click=click,
            entry=ENTRY_WASH_PEAK,
            mark=sc.r("markTickPeak"),
            bar_tick=min(1.0, click * BAR_TICK_1_8 * sc.r("barTickGain")),
            beat_track=min(1.0, click * BEAT_TRACK_1_6),
            halo_painted=sc.r("flashGlowEdge") * sc.r("glowPeakBeat"),
            halo_click=sc.r("flashGlowEdge") * sc.r("glowPeakClick"),
        )

    def wash(family, title, token, host, akey, need, severity, direction=None,
             target="", note=""):
        return a.magnitude_check(
            family, title,
            "%s 在 α=%s 下与 %s 的距离 |ΔL| ≥ %.0f（两指标取大者）"
            % (token, akey, host, need),
            lambda sc: (sc.seen(token, host, alphas[sc.name][akey]), sc.solid(host)),
            need, severity, direction=direction, target=target, note=note)

    wash(4, "选择标记闪烁 flashWash 抬升 bar 场", "flashWash", "barSurface", "mark",
         10, (2, 5))
    wash(4, "选择标记闪烁 flashWash 抬升标记本身（osuGreen）", "flashWash",
         "osuGreen", "mark", 10, (2, 5),
         note="深色 α=0.3、浅色 α=0.55（markTickPeak）：事件强度靠这个档位补偿")
    wash(4, "点击闪烁 clickFlashWash 抬升控制面", "clickFlashWash",
         "settingsControlSurface", "click", 10, (2, 5))
    wash(4, "整轨 beat wash 抬升 bar 场", "barBeatTrackWash", "barSurface",
         "beat_track", 10, (2, 5))
    wash(4, "音量/亮度 tick 峰值必须高于 bar 场", "barTickWash", "barSurface",
         "bar_tick", 8, (2, 5), direction=+1,
         note="硬约束：浅色曾出现 -37.9 dL（tick 把 bar 压暗），现场是 +16.5 档")
    wash(4, "通知进入闪烁 notificationFlash 与 card 的分离", "notificationFlash",
         "settingsCard", "entry", 10, (2, 5),
         note="entry 档 washPeak=1，整块替换卡片颜色（LazerNotificationPopup.qml:548）")
    wash(4, "错误进入闪烁 errorFlash 与控制面的分离", "errorFlash",
         "settingsControlSurface", "entry", 10, (2, 5),
         note="entry 档 washPeak=1（LockSurface.qml:878）")

    # Halos are painted at flashGlowEdge x glowPeak over the field they land on and
    # must sit ABOVE it. The light scheme's relative contrast is printed.
    halos = [
        ("glowFor(flashWash, barSurface)", "glowFor_flashWash_barSurface"),
        ("glowFor(accentColor, barSurface)", "glowFor_accent_barSurface"),
        ("glowFor(osuGreen, barSurface)", "glowFor_osuGreen_barSurface"),
        ("glowFor(osuPink, barSurface)", "glowFor_osuPink_barSurface"),
        ("glowFor(errorFlash, barSurface)", "glowFor_errorFlash_barSurface"),
    ]
    for title, token in halos:
        a.magnitude_check(
            4, "光晕 %s 必须比它落的 bar 场亮出 ≥8 dL" % title,
            "halo painted at flashGlowEdge×glowPeak: ΔL ≥ +8, ΔL* ≥ +8",
            lambda sc, tok=token: (
                over(sc.colors[tok], sc.solid("barSurface"),
                     alphas[sc.name]["halo_painted"]),
                sc.solid("barSurface")),
            8, (2, 5), direction=+1,
            target="两侧都要 ≥ +8 dL；浅色只剩 ~25 dL 余量，建议 ≥ +10",
            note="浅色相对对比度见行内 1.0x:1 数值")

    for title, token in (("clickFlashWash（无 surface 入参）", "glowFor_clickFlashWash_noSurface"),
                         ("flashWash（无 surface 入参）", "glowFor_flashWash_noSurface"),
                         ("osuGreen（无 surface 入参）", "glowFor_osuGreen_noSurface")):
        a.magnitude_check(
            4, "光晕 %s 在 click 档必须亮出 ≥8 dL" % title,
            "halo painted at flashGlowEdge×glowPeakClick: ΔL ≥ +8",
            lambda sc, tok=token: (
                over(sc.colors[tok], sc.solid("settingsControlSurface"),
                     alphas[sc.name]["halo_click"]),
                sc.solid("settingsControlSurface")),
            8, (2, 5), direction=+1,
            note="无 surface 时光晕不向任何表面拉近，必须自己站得住")

    # 回归基准：深色三个峰值必须是原值
    for token, want in (("markTickPeak", 0.3), ("barTickPeak", 0.3), ("barTickGain", 1.0)):
        lv, dv = L.real(token), D.real(token)
        a.add(4, "深色回归基准 %s == %g" % (token, want),
              "深色 %s 必须等于原调校值 %g（浅色可不同，须由上面的事件判据兑现）"
              % (token, want),
              "浅色 %g" % lv, "深色 %g" % dv, True, abs(dv - want) < 1e-9, 3,
              note="浅色值 %g 的合理性由对应事件检查判定" % lv,
              shortfall=0.0 if abs(dv - want) < 1e-9 else 1.0)

    diffs = [t for t in ("glowPeakClick", "glowPeakBeat", "glowPeakSweep", "glowPeakEntry")
             if abs(L.real(t) - D.real(t)) > 1e-9]
    a.add(4, "glowPeak* 在两 scheme 相同",
          "事件语义不得按 scheme 分支（LazerTheme.qml 注释的约束）",
          " ".join("%s=%g" % (t, L.real(t)) for t in
                   ("glowPeakClick", "glowPeakBeat", "glowPeakSweep", "glowPeakEntry")),
          " ".join("%s=%g" % (t, D.real(t)) for t in
                   ("glowPeakClick", "glowPeakBeat", "glowPeakSweep", "glowPeakEntry")),
          not diffs, not diffs, 3,
          note="" if not diffs else "分叉: " + ", ".join(diffs),
          shortfall=0.0 if not diffs else 1.0)

    a.note_only(4, "事件几何/档位参数（记录，不判违规）",
                "glowOverlap / flashGlowEdge / markTickPeak 允许按 scheme 不同，"
                "由上面的光晕与 wash 判据兜底",
                "overlap=%g edge=%g markTickPeak=%g barTickPeak=%g barTickGain=%g" % (
                    L.real("glowOverlap"), L.real("flashGlowEdge"),
                    L.real("markTickPeak"), L.real("barTickPeak"), L.real("barTickGain")),
                "overlap=%g edge=%g markTickPeak=%g barTickPeak=%g barTickGain=%g" % (
                    D.real("glowOverlap"), D.real("flashGlowEdge"),
                    D.real("markTickPeak"), D.real("barTickPeak"), D.real("barTickGain")),
                "闪烁/光晕族是已验收的基准；参数不判，判定交给上面 12 条事件检查")

    # Render-dependent remainder of the halo question.
    a.undecidable(
        4, "光晕在宿主边缘 1px 处的实际亮度（GlowBleed 的渐变栅格）",
        "令牌只给出宿主边界处的峰值 alpha；1px 外的可见量取决于 glowReach 与 SVG 斜坡",
        "overlap=%g edge=%g glowReach=%d/%d/%d" % (
            L.real("glowOverlap"), L.real("flashGlowEdge"), L.real("glowReachNarrow"),
            L.real("glowReach"), L.real("glowReachWide")),
        "overlap=%g edge=%g glowReach=%d/%d/%d" % (
            D.real("glowOverlap"), D.real("flashGlowEdge"), D.real("glowReachNarrow"),
            D.real("glowReach"), D.real("glowReachWide")),
        "浅色余量只有 ~25 dL，'够不够看见'要在屏幕上量；本审计只判定峰值不低于 +8 dL")

    rs_l = L.colors["glowFor_clickFlashWash_rawString"]
    rs_d = D.colors["glowFor_clickFlashWash_rawString"]
    a.note_only(4, "glowFor(…, \"transparent\") 字符串入参返回透明黑（契约观察）",
                "函数注释声称 transparent 入参按 alpha 判据处理，对字符串不成立",
                "返回 %s (α=%.2f)" % (hexs(rs_l), rs_l[3]),
                "返回 %s (α=%.2f)" % (hexs(rs_d), rs_d[3]),
                "现场调用点都经 property color 传参（α=0 的 color 对象），线上不触发；"
                "任何直接写字面量的新调用点会得到一个透明暗色光晕")


# --------------------------------------------------------------------------
# family 5 — accent / semantic colours
# --------------------------------------------------------------------------

def fam5(a: Audit):
    L, D = a.light, a.dark
    a.contrast_check(5, "accentColor 在 card 上（正文/图标级前景）", "accentColor",
                     "settingsCard", 3.0)
    a.contrast_check(5, "accentColor 在 bar 上", "accentColor", "barSurface", 3.0,
                     sev=(5, 5))
    a.contrast_check(5, "osuPink 在 bar 上", "osuPink", "barSurface", 3.0, sev=(5, 5),
                     note="调色板模式下 osuPink == accentColor == mPrimary")
    a.contrast_check(5, "osuGreen 在 bar 上（标记色）", "osuGreen", "barSurface",
                     3.0, note="作为色块的可见性另见 ΔL*；此处按前景字形判")
    a.contrast_check(5, "musicGold 在 musicBackground 上", "musicGold",
                     "musicBackground", 3.0,
                     note="musicGold 是硬编码 #FFD000，不随 scheme 变")
    a.contrast_check(5, "errorColor 在 card 上", "errorColor", "settingsCard", 3.0)
    a.contrast_check(5, "settingsWarning 在 card 上", "settingsWarning",
                     "settingsCard", 3.0,
                     note="settingsWarning 是硬编码 #E8A91C，不随 scheme 变")
    a.contrast_check(5, "glowPulseRing 在 bar 上", "glowPulseRing", "barSurface", 3.0)
    a.contrast_check(5, "settingsSliderThumb 在 track 上", "settingsSliderThumb",
                     "settingsTrack", 3.0,
                     note="作为色块 ΔL* 见行内；此处按前景判")
    a.away(5, "nubGlowColor 作为光晕远离 controlSurface", "|ΔL|≥3 或彩度差≥0.12",
           "nubGlowColor", "settingsControlSurface", (5, 5), min_dl=3.0,
           min_chroma=0.12, alpha=L.real("nubGlowOpacity"),
           note="半透明光晕，按'远离'衡量；绘制透明度取 nubGlowOpacity")

    txt, ok, score, rank = {}, {}, {}, {}
    for name in ("light", "dark"):
        sc = a.s(name)
        ring, mark = sc.solid("glowPulseRing"), sc.solid("osuGreen")
        mm = mag(ring, mark)
        s = max(abs(mm["w"]) / 8.0, abs(mm["s"]) / 8.0, mm["cd"] / 0.15)
        ok[name] = s >= 1.0
        score[name] = s
        txt[name] = "ring %s vs mark %s：ΔL=%+.1f ΔL*=%+.1f 色差=%.3f (%.2fx)" % (
            hexs(ring), hexs(mark), mm["w"], mm["s"], mm["cd"], s)
    bad = min(score.values())
    a.add(5, "glowPulseRing 必须从它扫过的标记（osuGreen）里闪出来",
          "光环与标记之间 ΔL≥8 或彩度差≥0.15", txt["light"], txt["dark"],
          ok["light"], ok["dark"], 3 if bad < MARGINAL else 5,
          note="深色光环被 mix 拉到接近纸白；浅色光环直接取 accentColor，"
               "比标记更暗 —— 两侧'谁更亮'正好相反",
          shortfall=max(0.0, 1.0 - bad))

    tokens = ["accentColor", "osuGreen", "musicGold", "errorColor", "settingsWarning"]
    txt2 = {}
    for name in ("light", "dark"):
        sc = a.s(name)
        host = sc.solid("settingsCard")
        vals = {t: contrast(sc.solid(t), host) for t in tokens}
        rank[name] = sorted(tokens, key=lambda k: -vals[k])
        txt2[name] = " > ".join("%s %.2f:1" % (k, vals[k]) for k in rank[name])
    same = rank["light"] == rank["dark"]
    a.add(5, "强调色排序（统一对 card 测量）", "两个 scheme 的对比度排序必须一致",
          txt2["light"], txt2["dark"], same, True, 5,
          note="" if same else "浅色排序与深色不同：'谁更强调'发生换位",
          shortfall=0.0 if same else 1.0,
          verdict=None if same else "VIOLATION", scope=None if same else "light")


# --------------------------------------------------------------------------
# family 6 — borders / dividers
# --------------------------------------------------------------------------

def fam6(a: Audit):
    borders = [
        ("divider", "settingsPanel"),
        ("divider", "settingsCard"),
        ("popupBorder", "popupBackground"),
        ("settingsMenuBorder", "settingsMenuBackground"),
        ("tooltipBorder", "tooltipBackground"),
        ("modeContainerBorder", "barSurface"),
        ("settingsTrackFocus", "settingsTrack"),
        ("settingsPanelBorder", "settingsPanel"),
    ]
    for token, host in borders:
        a.away(6, "%s 在 %s 上可见" % (token, host), "|ΔL|≥4 或彩度差≥0.10",
               token, host, (4, 5), min_dl=4.0, min_chroma=0.10,
               target="ΔL≥4 或彩度差≥0.10；白系描边在浅色底上要换成墨侧")

    present, txt = {}, {}
    for name in ("light", "dark"):
        sc = a.s(name)
        present[name] = {t: sc.colors[t][3] > 0.001 for t, _ in borders}
        txt[name] = ", ".join("%s α=%.2f" % (t, sc.colors[t][3]) for t, _ in borders)
    missing = [t for t, _ in borders if present["light"][t] != present["dark"][t]]
    a.add(6, "边框令牌两侧都存在（不允许一边 transparent、另一边有值）",
          "α>0 的存在性在两个 scheme 必须相同", txt["light"], txt["dark"],
          not missing, not missing, 4,
          note="" if not missing else "两侧不对称: " + ", ".join(missing),
          shortfall=0.0 if not missing else 1.0)

    dead = [t for t, _ in borders if not present["light"][t] and not present["dark"][t]]
    if dead:
        a.note_only(6, "两侧都 transparent 的边框令牌（对称缺失，非 parity 违规）",
                    "两个 scheme 都为 transparent",
                    ", ".join(dead), ", ".join(dead),
                    "对称缺失不影响 parity，但该令牌事实上不画任何东西；"
                    "若设计上需要一条 panel 描边，需要新令牌而不是改这个")


# --------------------------------------------------------------------------
# token inventory
# --------------------------------------------------------------------------

def token_inventory(a: Audit):
    missing = sorted(set(a.light.missing) | set(a.dark.missing))
    ext, internal, declared_only = {}, {}, set()
    if os.path.isdir(REPO):
        names = {n for n in (set(a.light.colors) | set(a.light.reals) | set(a.light.others))
                 if not n.startswith(("palette.", "motion.", "glowFor_"))}
        pats = {n: re.compile(r"\b%s\b" % re.escape(n)) for n in names}
        roots = [os.path.join(REPO, "modules"), os.path.join(REPO, "services"),
                 os.path.join(REPO, "scripts"), os.path.join(REPO, "shell.qml")]
        files = []
        for root in roots:
            if os.path.isfile(root):
                files.append(root)
                continue
            for dirpath, _dirs, fs in os.walk(root):
                files += [os.path.join(dirpath, f) for f in fs if f.endswith((".qml", ".js"))]
        theme = os.path.join("modules", "lazerbar", "LazerTheme.qml")
        # The dumper names every audited token in its own list; counting that as a
        # call site would make every token look used.
        own = os.path.join("scripts", "theme-parity-dump.qml")
        for path in files:
            rel = os.path.relpath(path, REPO)
            if rel == own:
                continue
            try:
                with open(path, "r", encoding="utf-8", errors="ignore") as fh:
                    text = fh.read()
            except OSError:
                continue
            for name, pat in pats.items():
                hits = len(pat.findall(text))
                if not hits:
                    continue
                if rel == theme:
                    # One hit is the declaration itself; two or more means the
                    # singleton derives something from it.
                    if hits >= 2:
                        internal.setdefault(name, []).append(rel)
                    else:
                        declared_only.add(name)
                else:
                    ext.setdefault(name, []).append(rel)
    # Declared on LazerTheme, never derived from inside it and never referenced
    # outside it: the token exists but nothing paints with it.
    unused = sorted(n for n in declared_only if n not in ext) if (ext or internal) else []
    internal_only = sorted(n for n in internal if n not in ext)
    return missing, unused, internal_only, ext


# --------------------------------------------------------------------------
# dumps
# --------------------------------------------------------------------------

class ToolError(Exception):
    """The audit could not measure, as opposed to measured a violation."""


def run_dumps(workdir):
    """Dump both schemes into `workdir`; returns {"light": path, "dark": path}."""
    qml = shutil.which("qml6")
    if not qml:
        raise ToolError("qml6 not found - install qt6-declarative")
    if not os.path.isfile(DUMP_QML):
        raise ToolError("%s is missing" % DUMP_QML)
    env = dict(os.environ)
    # qml6 writes its print() output to stderr, and writes nothing at all unless
    # stderr logging is forced on; offscreen keeps the run from mapping a surface
    # (a second bar on the user's screen is indistinguishable from their shell
    # misbehaving).
    env["QT_FORCE_STDERR_LOGGING"] = "1"
    env["QT_QPA_PLATFORM"] = "offscreen"
    dumps = {}
    for scheme in ("light", "dark"):
        path = os.path.join(workdir, "dump_%s.txt" % scheme)
        with open(path, "w", encoding="utf-8") as fh:
            res = subprocess.run([qml, DUMP_QML, "--", scheme],
                                 stdout=subprocess.DEVNULL, stderr=fh, env=env,
                                 cwd=workdir)
        with open(path, "r", encoding="utf-8") as fh:
            text = re.sub(r"^qml: ", "", fh.read(), flags=re.M)
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(text)
        if res.returncode != 0:
            raise ToolError("dump for %s failed (rc=%d):\n%s"
                            % (scheme, res.returncode, text.strip()[:2000]))
        if not text.strip() or ("scheme\tstring\t%s" % scheme) not in text:
            raise ToolError("dump for %s is empty or unlabelled - qml6 printed nothing useful:\n%s"
                            % (scheme, text.strip()[:2000]))
        dumps[scheme] = path
    return dumps


def fingerprint():
    """Bind a run to the source snapshot it measured (the theme file is edited by
    other hands, so a number without a hash is not reviewable)."""
    try:
        with open(THEME_FILE, "rb") as fh:
            data = fh.read()
    except OSError:
        return "unavailable", "unavailable"
    return (hashlib.sha256(data).hexdigest()[:16],
            time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(os.path.getmtime(THEME_FILE))))


def build_audit(dumps):
    light = Scheme("light", dumps["light"])
    dark = Scheme("dark", dumps["dark"])
    if light.others.get("scheme") != "light" or dark.others.get("scheme") != "dark":
        raise ToolError("dump files are not labelled light/dark as expected")
    if light.others.get("lightScheme") != "true" or dark.others.get("lightScheme") != "false":
        raise ToolError("lightScheme token disagrees with the dump label")
    a = Audit(light, dark)
    for fam in (fam1, fam2, fam3, fam4, fam5, fam6):
        fam(a)
    return a


# --------------------------------------------------------------------------
# reporting
# --------------------------------------------------------------------------

def tally(a: Audit):
    viol = [c for c in a.checks if c["verdict"] == "VIOLATION"]
    return dict(
        checks=len(a.checks),
        passed=len([c for c in a.checks if c["verdict"] == "PASS"]),
        inverted=len([c for c in a.checks if c["verdict"] == "PASS-with-inversion"]),
        violations=len(viol),
        light=len([c for c in viol if c["scope"] == "light"]),
        dark=len([c for c in viol if c["scope"] == "dark"]),
        both=len([c for c in viol if c["scope"] == "both"]),
        undecidable=len([c for c in a.checks if c["verdict"] == "UNDECIDABLE"]),
        notes=len([c for c in a.checks if c["verdict"] == "NOTE"]),
    )


def tally_line(t):
    return ("checks=%d PASS=%d inv=%d VIOLATION=%d (light=%d dark=%d both=%d) "
            "undecidable=%d"
            % (t["checks"], t["passed"], t["inverted"], t["violations"],
               t["light"], t["dark"], t["both"], t["undecidable"]))


def violation_order(a: Audit):
    viol = [c for c in a.checks if c["verdict"] == "VIOLATION"]
    return sorted(viol, key=lambda c: (c["severity"], -c["shortfall"], c["cid"]))


def report(a: Audit, snapshot, inventory, out=sys.stdout):
    w = out.write
    t = tally(a)
    w("Afloat 主题 浅色/深色 同构审计\n")
    w("快照: LazerTheme.qml sha256=%s mtime=%s%s\n"
      % (snapshot["sha"], snapshot["mtime"],
         "  !! 运行期间源码被改动，重跑后数字可能不同" if snapshot["changed"] else ""))
    w("指标: 亮度=WCAG 相对亮度 L(0..1)，ΔL=(a-b)*100，ΔL*=CIE L* 差(0..100)，"
      "对比度=(Lhi+0.05)/(Llo+0.05)；量级阈值取两指标较大者\n")
    w("\n## 违规（按严重度，最严重在前）\n\n")
    if not t["violations"]:
        w("（无）\n\n")
    for i, c in enumerate(violation_order(a), 1):
        w("[%s] F%d %s sev=%d %s scope=%s  #%d\n"
          % (c["cid"], c["family"], FAMILY[c["family"]], c["severity"],
             SEVERITY[c["severity"]], c["scope"], i))
        w("   检查 : %s\n" % c["title"])
        w("   浅色 : %s\n" % c["light"])
        w("   深色 : %s\n" % c["dark"])
        w("   阈值 : %s\n" % c["rule"])
        if c["target"]:
            w("   目标 : %s\n" % c["target"])
        if c["note"]:
            w("   备注 : %s\n" % c["note"])
        w("\n")

    und = [c for c in a.checks if c["verdict"] == "UNDECIDABLE"]
    w("## 无法用令牌数学判定（需要渲染或用户确认）%d 条\n\n" % len(und))
    for c in und:
        w("[%s] UNDECIDABLE F%d %s\n   缺口: %s\n   浅色: %s\n   深色: %s\n\n"
          % (c["cid"], c["family"], c["title"], c["note"], c["light"], c["dark"]))

    notes = [c for c in a.checks if c["verdict"] == "NOTE"]
    w("## 记录项（不参与违规计数）%d 条\n\n" % len(notes))
    for c in notes:
        w("[%s] NOTE %s\n   %s\n   浅色: %s\n   深色: %s\n\n"
          % (c["cid"], c["title"], c["note"], c["light"], c["dark"]))

    missing, unused, internal_only = inventory
    w("## 令牌清单核对（仓库只读扫描）\n\n")
    w("LazerTheme 中不存在（导出缺失/引用错名）: %s\n" % (", ".join(missing) or "无"))
    w("两侧都无任何调用点（含 LazerTheme 内部）: %s\n" % (", ".join(unused) or "无"))
    w("仅 LazerTheme 内部使用（派生中间量）: %s\n\n" % (", ".join(internal_only) or "无"))

    w(tally_line(t) + "\n")


def report_json(a: Audit, snapshot, inventory, out=sys.stdout):
    t = tally(a)
    missing, unused, internal_only = inventory
    payload = dict(
        snapshot=dict(theme_sha=snapshot["sha"], theme_mtime=snapshot["mtime"],
                      changed_during_run=snapshot["changed"]),
        tally=t,
        tally_line=tally_line(t),
        violations=[dict(cid=c["cid"], family=c["family"], family_name=FAMILY[c["family"]],
                         severity=c["severity"], severity_name=SEVERITY[c["severity"]],
                         scope=c["scope"], title=c["title"], rule=c["rule"],
                         light=c["light"], dark=c["dark"], target=c["target"],
                         note=c["note"], shortfall=c["shortfall"])
                    for c in violation_order(a)],
        checks=[dict(cid=c["cid"], family=c["family"], severity=c["severity"],
                     verdict=c["verdict"], scope=c["scope"], title=c["title"],
                     rule=c["rule"], light=c["light"], dark=c["dark"], note=c["note"])
                for c in a.checks],
        inventory=dict(missing=missing, unused=unused, internal_only=internal_only),
    )
    json.dump(payload, out, ensure_ascii=False, indent=2)
    out.write("\n")


# --------------------------------------------------------------------------
# main
# --------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Audit that the light scheme holds the dark scheme's visual relations.")
    ap.add_argument("--quiet", action="store_true", help="print only the tally line")
    ap.add_argument("--json", action="store_true", help="machine-readable output")
    args = ap.parse_args(argv)

    before = fingerprint()
    try:
        with tempfile.TemporaryDirectory(prefix="afloat-theme-parity-") as workdir:
            dumps = run_dumps(workdir)
            a = build_audit(dumps)
            inventory = token_inventory(a)[:3]
    except ToolError as exc:
        print("check-theme-parity: %s" % exc, file=sys.stderr)
        return 2
    except KeyError as exc:
        print("check-theme-parity: token %s is missing from the dump; the audit "
              "cannot judge it" % exc, file=sys.stderr)
        return 2
    after = fingerprint()
    snapshot = dict(sha=after[0], mtime=after[1], changed=before[0] != after[0])

    t = tally(a)
    if args.json:
        report_json(a, snapshot, inventory)
    elif args.quiet:
        print(tally_line(t))
    else:
        report(a, snapshot, inventory)
    return 1 if t["violations"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
