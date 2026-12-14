"""Import the static launcher taxonomy without executing the QML JavaScript."""
import json
from pathlib import Path
import re
import sys

source = Path(sys.argv[1]).read_text()
literal = re.search(r"var appBuckets = (\[.*?\n\])", source, re.S)[1]
buckets = json.loads(re.sub(r"\b(\w+):", r'"\1":', literal))
lines = []
for bucket in buckets:
    fields = [json.dumps(bucket[name]) for name in ("id", "icon")]
    for key in ("exact", "prefixes"):
        fields.append("{" + ", ".join(map(json.dumps, bucket[key])) + "}")
    lines.append("{" + ", ".join(fields) + "},")
Path(sys.argv[2]).write_text("\n".join(lines) + "\n")

# Keep cliphist classification in step with LauncherCategories.js without a
# JS engine in the launcher. Only static RE literals and command word lists.
patterns = dict()
for name, pattern, flag in re.findall(r"^var (\w+Pattern) = /(.+)/(i?);?$", source, re.M):
    patterns[name] = ("(?i)" if flag else "") + pattern

def words(name):
    expression = re.search(r"var " + name + r" = (.*?)(?=\nvar )", source, re.S)[1]
    return "".join(re.findall(r'"([^"]+)"', expression))

strong, everyday = words("strongCommands"), words("everydayCommands")
patterns["commandPattern"] = rf"^\s*(?:{strong})\s+\S"
patterns["pathCommandPattern"] = rf"^(?:~|\.{{1,2}})?/[\w.\-/]*/(?:{strong}|{everyday})\s+\S"
rules = []
for index, group in [(2, ["link"]), (5, ["color", "functionalColor"]), (6, ["number"]),
                     (3, ["sql", "command", "pathCommand", "path", "codeShape", "codeTail", "codeLine"])]:
    regex = "|".join("(?:" + patterns[name + "Pattern"] + ")" for name in group)
    if index == 3:
        regex += "|(?=" + patterns["bracedPattern"] + r").*?" + patterns["bracedFieldPattern"]
    rules.append("{" + str(index) + ", " + json.dumps(regex, ensure_ascii=False) + "},")
Path(sys.argv[3]).write_text("\n".join(rules) + "\n")
