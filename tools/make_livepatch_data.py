#!/usr/bin/env python3
"""Writes source/livepatch_data.h: the SSL and account patches as (original bytes, patched bytes), for source/livepatch.c.
    python3 tools/make_livepatch_data.py SSL_CODE ACT_CODE     # the two modules' plain .code (ssl v9, act v9216)
The patched bytes are the ones BadgeCade installs: patches/ssl/0004013000002F02.ips (the site serves the same file as
/files/0004013000002F02.ips) and setup.json's proxyless-account."""
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parents[1]
# Nimbus's own account patch (the same bytes in 2.0.2 to 2.2.0): one record, where ours has the same thing plus our server.
# Nimbus writes it over ours each time it runs, so a 3DS often started with it.
NIMBUS_ACT = {0xE4F8: bytes.fromhex(
    "1fb5041c684602a901aaf6f71dff68460078002801d104a100e00da10022201d00f016fc00201fbd"
    "68747470733a2f2f6163636f756e742e6e696e74656e646f2e6e65742f76312f6170692f00000000"
    "68747470733a2f2f6163636f756e742e70726574656e646f2e63632f76312f6170692f00")}
# The SSL patch BadgeCade installed before it had its own, which is also Nimbus's (3DS-SSL-Patch): many 3DSes start with it.
NIMBUS_SSL = {0x6C56: bytes.fromhex("e71df9373a1b90181b300543bd62002e04d0201c2030311c")}
# Roseverse's patcher writes its own account patch over ours too, and it was running on a 3DS that kept getting 022-2482
#. Its code sits where ours goes, and it adds a branch to it at 0x1BCE2:
# that one goes back to Nintendo's bytes, or it would jump into the middle of our code (act crash E0A14C70).
ROSEVERSE = HERE / "tests/data/roseverse-act.ips"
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


ssl, act = (Path(p).read_bytes() for p in sys.argv[1:3])
fix = next(f for f in json.loads((SITE / "app/setup.json").read_text())["fixes"] if f["id"] == "proxyless-account")
records = {
    "ssl": (ssl, ips((HERE / "patches/ssl/0004013000002F02.ips").read_bytes())),
    "act": (act, [(r["addr"], bytes.fromhex(r["data"])) for s in fix["install"] if s["type"] == "ips_add"
                  and s["path"].endswith("0004013000003802.ips") for r in s["records"]]),
}
rose = bytearray(act)
for at, data in ips(ROSEVERSE.read_bytes()):
    rose[at:at + len(data)] = data
records["act"][1].append((ROSEVERSE_HOOK, act[ROSEVERSE_HOOK:ROSEVERSE_HOOK + 4]))
out = ["// Made by tools/make_livepatch_data.py: don't edit.", "#pragma once", '#include "livepatch_core.h"', ""]
for name, (code, recs) in records.items():
    # Roseverse's branch out first, then code going into free space, the branches to it last
    recs.sort(key=lambda r: (not (name == "act" and r[0] == ROSEVERSE_HOOK), any(code[r[0]:r[0] + len(r[1])])))
    table = []
    for i, (at, new) in enumerate(recs):
        old = code[at:at + len(new)]
        assert len(old) == len(new) and (old != new or at == ROSEVERSE_HOOK), (name, hex(at))
        others = []
        if name == "act":
            others = [b for b in dict.fromkeys((NIMBUS_ACT.get(at), bytes(rose[at:at + len(new)]))) if b and b not in (old, new)]
        if name == "ssl":
            others = [NIMBUS_SSL[at]]
        assert len(others) <= 2 and all(len(b) == len(new) for b in others), hex(at)
        table.append(f"    {{0x{at:05X}, {len(new)}, {name}_old{i}, {name}_new{i}, " + "{" +
                     (", ".join(f"{name}_other{i}_{k}" for k in range(len(others))) or "NULL") + "}},")
        for kind, data in [("old", old), ("new", new)]:
            out.append(f"static const uint8_t {name}_{kind}{i}[] = {{{', '.join(f'0x{b:02X}' for b in data)}}};")
        for k, data in enumerate(others):
            out.append(f"static const uint8_t {name}_other{i}_{k}[] = {{{', '.join(f'0x{b:02X}' for b in data)}}};")
    out.append(f"static const struct live_record {name}_records[] = {{")
    out += table
    out += ["};", ""]
(HERE / "source/livepatch_data.h").write_text("\n".join(out))
print({n: [(hex(a), len(d)) for a, d in r] for n, (_, r) in records.items()})
