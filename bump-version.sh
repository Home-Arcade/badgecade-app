#!/bin/sh
# Advance APP_VERSION in Makefile using the BadgeCade major.minor.patch policy.
set -eu
cd "$(dirname "$0")"

if [ "$#" -ne 1 ]; then
    echo "Usage: ./bump-version.sh major|minor|patch" >&2
    exit 2
fi

python3 - "$1" Makefile <<'PY'
import re
import sys
from pathlib import Path

kind, filename = sys.argv[1:]
if kind not in {"major", "minor", "patch"}:
    raise SystemExit("Use major, minor, or patch.")

path = Path(filename)
contents = path.read_text()
match = re.search(r"(?m)^APP_VERSION \?= (\d+)\.(\d+)\.(\d+)$", contents)
if not match:
    raise SystemExit("Makefile must contain APP_VERSION ?= major.minor.patch")

major, minor, patch = map(int, match.groups())
if kind == "major":
    major, minor, patch = major + 1, 0, 0
elif kind == "minor":
    minor, patch = minor + 1, 0
else:
    patch += 1

if major > 63 or minor > 63 or patch > 15:
    raise SystemExit("3DS title versions allow major/minor 0-63 and patch 0-15.")

version = f"{major}.{minor}.{patch}"
path.write_text(contents[:match.start(1)] + version + contents[match.end():])
print(version)
PY
