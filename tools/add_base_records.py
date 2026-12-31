#!/usr/bin/env python3
""""base_records" for the fixes that download Badge Arcade's code.ips whole (cancel-plays, keep-save, original-save):
python3 add_base_records.py OUTDIR [setup.json ...]   (default: the live setup.json and setup-v2.json; they aren't changed)"""
import json, sys
from pathlib import Path

WEB = Path("/var/www/html")
LIVE = [WEB / "app/setup.json", WEB / "app/setup-v2.json"]
MOST = 15


def records(data: bytes) -> list:
    out, at = [], 5
    assert data[:5] == b"PATCH"
    while data[at:at + 3] != b"EOF":
        addr, size = int.from_bytes(data[at:at + 3], "big"), int.from_bytes(data[at + 3:at + 5], "big")
        assert size, "a run record"
        out.append((addr, data[at + 5:at + 5 + size])); at += 5 + size
    return out


def written(fixes: list, path: str) -> list:
    """every place the small fixes write in that file, going on or coming off"""
    return [(r["addr"], len(r["data"]) // 2) for f in fixes for part in ("install", "remove") for s in f.get(part, [])
            if s.get("path") == path and s.get("type") in ("ips_add", "ips_remove") for r in s["records"]]


def add(manifest: dict) -> list:
    done = []
    for fix in manifest["fixes"]:
        step = next((s for s in fix["install"] if s.get("type") == "download" and s["path"].endswith("/code.ips")
                     and s["path"].startswith("/luma/titles/0004000000")), None)
        if not step or not fix["id"].startswith(("cancel-plays-", "keep-save-", "original-save-")):
            continue
        taken = written(manifest["fixes"], step["path"])
        own = [(a, d) for a, d in records((WEB / step["url"].split("badgecade.com/", 1)[1]).read_bytes())
               if not any(a < b + n and b < a + len(d) for b, n in taken)]
        own = sorted(own, key=lambda r: len(r[1]))[:MOST]
        while sum(len(d) for _, d in own) > 512: own.pop()
        assert own, fix["id"]
        fix["base_records"] = {"path": step["path"], "records": [{"addr": a, "data": d.hex()} for a, d in own]}
        done.append((fix["id"], len(own)))
    return done


if __name__ == "__main__":
    out = Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)
    for name in map(Path, sys.argv[2:] or LIVE):
        text = name.read_text(); manifest = json.loads(text)
        print(name.name, add(manifest))
        (out / name.name).write_text(json.dumps(manifest, ensure_ascii=False, indent=1) + ("\n" if text.endswith("\n") else ""))
