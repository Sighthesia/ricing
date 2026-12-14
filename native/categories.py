"""Import the static appBuckets literal without executing the QML JavaScript."""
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
