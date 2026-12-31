#!/usr/bin/env python3
"""Writes source/livepatch_data.h: the SSL, account and shop patches as (original bytes, patched bytes), for source/livepatch.c.
    python3 tools/make_livepatch_data.py SSL_CODE ACT_CODE NIM_CODE     # the modules' plain .code (ssl v9, act v9216, nim v14341)
The patched bytes are the ones BadgeCade installs: patches/ssl/0004013000002F02.ips (the site serves the same file as
/files/0004013000002F02.ips) and setup.json's proxyless-account, keep-my-games and proxyless-shop."""
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parents[1]
# they leave there: none of their code is in the app. Nimbus and Roseverse write their account patch over ours each time
# 0x1BCE2: that one goes back to Nintendo's bytes, or it would jump into the middle of our code (act crash E0A14C70).
OTHERS = {
    ("ssl", 0x6C56, 24): 0x44223E005BD804F9,
    ("act", 0x1BCE2, 4): 0xCE6350B737644B38,  # Roseverse
    ("act", 0x25A60, 84): 0xBBAC6321A521F50C,  # Roseverse
    ("act", 0x25AB4, 160): 0x094CF2F98C5D6402,  # Roseverse
    ("act", 0x25B54, 208): 0x7B5607684990A1E5,  # Roseverse
    ("act", 0xE4F8, 116): 0x81508956C7EBF011,  # Nimbus
}
ROSEVERSE_HOOK = 0x1BCE2
SITE = Path("/var/www/html")


def ips(blob: bytes):
    i, out = 5, []
    while blob[i:i + 3] != b"EOF":
        at, n = int.from_bytes(blob[i:i + 3], "big"), int.from_bytes(blob[i + 3:i + 5], "big")
        assert n, "run-length records aren't used here"
        out.append((at, blob[i + 5:i + 5 + n]))
        i += 5 + n
    return out


ssl, act, nim = (Path(p).read_bytes() for p in sys.argv[1:4])
fixes = {f["id"]: f for f in json.loads((SITE / "app/setup.json").read_text())["fixes"]}
fix = fixes["proxyless-account"]
SHOP = ("keep-my-games", "proxyless-shop")
records = {
    "ssl": (ssl, ips((HERE / "patches/ssl/0004013000002F02.ips").read_bytes())),
    "act": (act, [(r["addr"], bytes.fromhex(r["data"])) for s in fix["install"] if s["type"] == "ips_add"
                  and s["path"].endswith("0004013000003802.ips") for r in s["records"]]),
}
records["nim"] = (nim, [(r["addr"], bytes.fromhex(r["data"])) for i in SHOP for s in fixes[i]["install"] if s["type"] == "ips_add"
                        and s["path"].endswith("0004013000002C02.ips") for r in s["records"]])
assert len(records["nim"][1]) == 7
NIM_SYNC = 0x1A4F0
records["act"][1].append((ROSEVERSE_HOOK, act[ROSEVERSE_HOOK:ROSEVERSE_HOOK + 4]))
out = ["// Made by tools/make_livepatch_data.py: don't edit.", "#pragma once", '#include "livepatch_core.h"', ""]
for name, (code, recs) in records.items():
    # Roseverse's branch out first, then code going into free space, the branches to it last
    recs.sort(key=lambda r: (not (name == "act" and r[0] == ROSEVERSE_HOOK), any(code[r[0]:r[0] + len(r[1])])))
    table = []
    for i, (at, new) in enumerate(recs):
        old = code[at:at + len(new)]
        assert len(old) == len(new) and (old != new or at in (ROSEVERSE_HOOK, NIM_SYNC)), (name, hex(at))
        other = OTHERS.pop((name, at, len(new)), 0)
        table.append(f"    {{0x{at:05X}, {len(new)}, {name}_old{i}, {name}_new{i}, " + f"{{0x{other:016X}}}}},")
        for kind, data in [("old", old), ("new", new)]:
            out.append(f"static const uint8_t {name}_{kind}{i}[] = {{{', '.join(f'0x{b:02X}' for b in data)}}};")
    out.append(f"static const struct live_record {name}_records[] = {{")
    out += table
    out += ["};", ""]
assert not OTHERS, f"no record of ours is there any more: {OTHERS}"
(HERE / "source/livepatch_data.h").write_text("\n".join(out))
print({n: [(hex(a), len(d)) for a, d in r] for n, (_, r) in records.items()})
