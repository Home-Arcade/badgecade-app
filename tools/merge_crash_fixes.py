#!/usr/bin/env python3
"""Both setup files with every crash and error fix of 2026-12-23, written to a folder of your choice (never the live ones):

    python3 tools/merge_crash_fixes.py OUTDIR [LIVE_PERCENT]

Reads the live setup.json and setup-v2.json as they are now, then:
 1. splits patch steps the app can't read (split_manifest_steps.py: more than 512 bytes, or 16 records)
 2. adds the crash guards (badge-arcade-null-model/setup-fixes.json); the USA null-model guard covers Original style too
 3. proxyless-mint-*: only on the HOME Menu version whose purchase screen they were made for, in BOTH files. App 3.0 and
    later read setup-v2.json, which missed it: mint 0x18DC60 kept crashing on HOME v29697
 4. adds mint-update-check-* (009-1000, 009-6517)
 4b. adds shop-serial-check (009-6513)
 5. region-fix-*: for every Badge Arcade on the 3DS (a second one from another region had none and crashed), automatic
    in 3.1.6 unless the player has a region file of their own; older apps see it as before
 6. studio-stamp-*: checksums, so a damaged copy is put on again
 7. "live_patches": the percentage of consoles that patch without a restart (default 10, what the owner approved)
Then tests/test_manifest_steps.py runs on both. Publishing is up to the release."""
import hashlib
import importlib.util
import json
import os
import subprocess
import sys
from pathlib import Path

APP = Path(__file__).resolve().parents[1]
REPO = APP.parents[1]
LIVE = Path("/var/www/html/app")
MINT_HOME = {"proxyless-mint-usa": 30720, "proxyless-mint-eur": 29696, "proxyless-mint-jpn": 31745}


def main(out: Path, percent: int) -> None:
    assert out.resolve() != LIVE and 0 <= percent <= 100
    out.mkdir(parents=True, exist_ok=True)
    spec = importlib.util.spec_from_file_location("mint_check", REPO / "client-patches/mint-update-check/build.py")
    mint = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mint)
    spec = importlib.util.spec_from_file_location("nim_serial", REPO / "client-patches/nim-serial-check/build.py")
    serial = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(serial)
    guards = json.loads((REPO / "client-patches/badge-arcade-null-model/setup-fixes.json").read_text())
    made = []
    for name in ("setup.json", "setup-v2.json"):
        target = out / name
        target.unlink(missing_ok=True)
        subprocess.run([sys.executable, "-B", str(APP / "tools/split_manifest_steps.py"), str(LIVE / name), str(target)],
                       check=True, stdout=subprocess.DEVNULL)
        data = json.loads(target.read_text())
        by_id = {f["id"]: f for f in data["fixes"]}
        for fix_id, version in MINT_HOME.items():
            assert by_id[fix_id]["when"].setdefault("home_version", version) == version, fix_id
        by_id["badge-arcade-null-model-usa"]["when"].pop("style_not", None)
        for fix in data["fixes"]:
            if fix["id"].startswith("region-fix-"):  # for each Badge Arcade on the 3DS, and by itself
                game = fix["when"].pop("game", None) or fix["when"]["has_game"]
                # apps before 3.1.6 don't know has_game or auto_if_free: they go by "game" and stay as they are today
                fix["when"] = {"game": game, "has_game": game, **{k: v for k, v in fix["when"].items() if k != "has_game"}}
                fix["auto_if_free"] = True
                fix["say"] = "Your Badge Arcade and your 3DS are from different regions. I'll make them get along!"
        for fix in data["fixes"]:  # a damaged stamp picture crashes the game; with a checksum the app puts it on again
            if fix["id"].startswith("studio-stamp-"):
                for step in fix["install"]:
                    if step["type"] == "download" and "sha256" not in step:
                        served = LIVE.parent / step["url"].removeprefix("https://badgecade.com/")
                        step["sha256"] = hashlib.sha256(served.read_bytes()).hexdigest()
        for fix in guards + mint.fixes(data) + [serial.fix()]:
            if fix["id"] in by_id:
                by_id[fix["id"]].clear()
                by_id[fix["id"]].update(fix)
            else:
                data["fixes"].append(fix)
        data["live_patches"] = percent
        target.write_text(json.dumps(data, ensure_ascii=False, indent=1) + "\n")
        made.append(str(target))
        print(f"{name}: {len(data['fixes'])} fixes")
    subprocess.run([sys.executable, "-B", str(APP / "tests/test_manifest_steps.py")], check=True,
                   env=dict(os.environ, MANIFEST=":".join(made)))
    subprocess.run([sys.executable, "-B", str(APP / "tests/test_older_apps.py")], check=True,
                   env=dict(os.environ, MANIFEST=":".join(made)))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    main(Path(sys.argv[1]), int(sys.argv[2]) if len(sys.argv) > 2 else 10)
