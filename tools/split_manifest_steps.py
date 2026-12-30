#!/usr/bin/env python3
"""Make the studio stamp's removal work: it never did ("a patch in setup.json is broken", 40 consoles, 2026-12).
1. ips_remove steps the app can't read (over 512 bytes or 16 records, setup.c ips_step) become smaller ones.
2. The stamp's removal no longer puts cancel-plays' hook at 0x2514B4 back. That hook jumps to cancel-plays' own code at
   0x3D7D10, which isn't there in Original style: the game would crash. Without the record the game's own code runs.
3. The purchase screen's patch (proxyless-mint-*) goes only on the HOME Menu version it was made for. That check was
   added on 2026-12-10 to setup.json alone; apps from 3.0 read setup-v2.json, so 3DSes on an older system still got the
   patch and crashed on buying plays (mint 0x18DC60, HOME v29697).
Don't raise the app's 512 limit instead: an app opens on the setup.json it saved last, so it would run the old, bad
removal once before it gets the corrected file.
split_manifest_steps.py IN.json OUT.json   (never writes over IN)
Only "remove" lists are touched: an app reinstalls a fix when its install steps change (fix_version, main.c)."""
import json
import os
import sys

MAX_BYTES, MAX_RECORDS = 512, 16
CANCEL_HOOK = 0x1514B4  # as in the .ips (game address - 0x100000)

MINT_HOME = {"proxyless-mint-usa": 30720, "proxyless-mint-eur": 29696, "proxyless-mint-jpn": 31745}


def size(record):
    return len(record["data"]) // 2


def split(step):
    parts, used = [[]], 0
    for record in step["records"]:
        if size(record) > MAX_BYTES:
            raise SystemExit(f"one record of {size(record)} bytes can't be split here")
        if parts[-1] and (used + size(record) > MAX_BYTES or len(parts[-1]) == MAX_RECORDS):
            parts.append([])
            used = 0
        parts[-1].append(record)
        used += size(record)
    return [{**step, "records": part} for part in parts]


def split_manifest(manifest):
    changed = []
    for fix in manifest["fixes"]:
        if fix["id"] in MINT_HOME and fix["when"].get("home_version") != MINT_HOME[fix["id"]]:
            fix["when"]["home_version"] = MINT_HOME[fix["id"]]
            changed.append(fix["id"])
        steps = []
        for step in fix.get("remove", []):
            if fix["id"].startswith("studio-stamp-") and step.get("type") == "ips_add":
                if [r["addr"] for r in step["records"]] != [CANCEL_HOOK]:
                    raise SystemExit(f"{fix['id']}: its removal changed, look at it again")
                continue
            steps += split(step) if step.get("type") == "ips_remove" else [step]
        if steps != fix.get("remove", []):
            fix["remove"] = steps
            changed.append(fix["id"])
    return changed


if __name__ == "__main__":
    source, target = sys.argv[1:]
    if os.path.realpath(source) == os.path.realpath(target):
        raise SystemExit("write to another file")
    with open(source) as f:
        manifest = json.load(f)
    print("changed:", ", ".join(split_manifest(manifest)) or "nothing")
    with open(target, "w") as f:
        json.dump(manifest, f, indent=2, ensure_ascii=False)
