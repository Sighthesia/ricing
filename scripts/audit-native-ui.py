#!/usr/bin/env python3
"""Index native UI review sites. Counts are matching lines, not defects."""
import argparse
import collections
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[1]
RULES = {
    "hover": r"\b(?:hoverWash|hoverFill|rowHover|menuHover|actionHover|primaryHover|actionHoverColor)\b",
    "actions": r"\b(?:actionBg|actionRestColor|selectedFill|onPrimary|toggleOff|controlSurface)\b",
    "literal": r'\bhex\("#[0-9A-Fa-f]{6,8}"\)',
    "border": r"\b(?:setBorder|clearBorder)\(",
    "power": r"\b(?:energyMode|energyMotion|energyGlow|energySpectrum|reduceEffectsOnBattery|reducedMotionMode|powerGovernorMode|lidScreenOff|lidEnabled|lidDesiredEnabled|ReducedMotionSet|PowerProfileSet|LidToggle)\b",
}
# Single-line definition starts, including methods with multiline arguments.
COMPONENT = re.compile(r"^\s*(?:static\s+)?(?:void|float|auto|Box\s*\*)\s*(?:\w+::)*"
                       r"([a-z]\w*(?:Row|Button|Slider|Toggle|Field|Panel|Menu|Card))\s*\(")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sites", choices=[*RULES, "all"], help="also print path:line and matching source")
    args = parser.parse_args()
    names = subprocess.check_output(["git", "ls-files", "-z", "--", "native/"], cwd=ROOT).decode().split("\0")
    files = [Path(n) for n in names if Path(n).suffix in {".h", ".hh", ".hpp", ".c", ".cc", ".cpp", ".cxx"}]
    if not files:
        parser.error("no tracked native sources found")
    rules = {key: re.compile(pattern) for key, pattern in RULES.items()}
    methods = collections.defaultdict(list)
    total = collections.Counter()
    for path in files:
        for number, line in enumerate((ROOT / path).read_text().splitlines(), 1):
            if line.lstrip().startswith("//"):
                continue
            if path.suffix in {".cpp", ".cc", ".cxx"} and (match := COMPONENT.match(line)):
                methods[match[1]].append((path, number))
            for key, pattern in rules.items():
                if pattern.search(line):
                    total[key] += 1
                    if args.sites in (key, "all"):
                        print(f"{path}:{number}: [{key}] {line.strip()}")
    print(f"tracked source files (working tree): {len(files)}")
    print("matching lines:", " ".join(f"{key}={total[key]}" for key in rules))
    print("cross-file component candidates:")
    for name, sites in sorted(methods.items()):
        if len({path for path, _ in sites}) > 1:
            print(name, *(f"{path}:{number}" for path, number in sites))


if __name__ == "__main__":
    main()
