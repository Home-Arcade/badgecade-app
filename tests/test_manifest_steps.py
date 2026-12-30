"""Patch steps small enough for the app, run through its own ips.c.
MANIFEST=/path/setup.json:/path/setup-v2.json python3 tests/test_manifest_steps.py   (default: the live setup.json and setup-v2.json, split first)"""
import copy
import ctypes
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

APP = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(APP / "tools"))
sys.dont_write_bytecode = True
import split_manifest_steps as splitter

FILES = os.environ["MANIFEST"].split(":") if "MANIFEST" in os.environ else ["/var/www/html/app/setup.json", "/var/www/html/app/setup-v2.json"]


class Record(ctypes.Structure):
    _fields_ = [("addr", ctypes.c_uint), ("data", ctypes.c_char_p), ("size", ctypes.c_size_t)]


def ips_steps(fix, part):
    return [s for s in fix.get(part, []) if s.get("type") in ("ips_add", "ips_remove")]


class ManifestSteps(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.TemporaryDirectory()
        lib = Path(cls.dir.name) / "ips.so"
        subprocess.run(["gcc", "-shared", "-fPIC", "-o", lib, APP / "source" / "ips.c"], check=True)
        cls.lib = ctypes.CDLL(str(lib))
        for f in (cls.lib.ips_add, cls.lib.ips_remove):
            f.restype = ctypes.c_bool
            f.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(Record), ctypes.c_int,
                          ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_size_t)]

    def run_step(self, data, step):
        records = [Record(r["addr"], bytes.fromhex(r["data"]), len(r["data"]) // 2) for r in step["records"]]
        out, size = ctypes.c_void_p(), ctypes.c_size_t()
        call = self.lib.ips_add if step["type"] == "ips_add" else self.lib.ips_remove
        self.assertTrue(call(data, len(data), (Record * len(records))(*records), len(records), out, size))
        return ctypes.string_at(out, size.value)

    def run_steps(self, data, steps):
        for step in steps:
            data = self.run_step(data, step)
        return data

    def test_header_matches(self):
        fields = re.search(r"typedef struct\s*\w*\s*{(.*?)}\s*IpsRecord;", (APP / "source" / "ips.h").read_text(), re.S)[1]
        self.assertEqual(re.findall(r"(\w+);", re.sub(r"//.*", "", fields)), ["addr", "data", "size"])

    def test_steps(self):
        for name in FILES:
            before = json.loads(Path(name).read_text())
            after = copy.deepcopy(before)
            if "MANIFEST" not in os.environ:
                splitter.split_manifest(after)
            others = {"type": "ips_add", "records": [{"addr": 0x10, "data": "01020304"}, {"addr": 0x1D7F40, "data": "aabb"}]}
            for old, new in zip(before["fixes"], after["fixes"]):
                with self.subTest(file=name, fix=old["id"]):
                    self.assertEqual(old.get("install"), new.get("install"))  # no reinstall on players' 3DSes
                    for step in ips_steps(new, "install") + ips_steps(new, "remove"):
                        self.assertLessEqual(sum(len(r["data"]) // 2 for r in step["records"]), 512)
                        self.assertLessEqual(len(step["records"]), 16)
                    if old["id"].startswith("studio-stamp-"):
                        self.check_stamp(old["id"][-3:].upper(), new, others)

    def test_same_conditions_in_both_files(self):
        """A fix's conditions must not differ between setup.json and setup-v2.json (the mint crash, 2026-12-10..23)."""
        if len(FILES) < 2:
            self.skipTest("one file given")
        conditions = []
        for name in FILES:
            manifest = json.loads(Path(name).read_text())
            if "MANIFEST" not in os.environ:
                splitter.split_manifest(manifest)
            conditions.append({fix["id"]: fix.get("when") for fix in manifest["fixes"]})
            for fix, home in splitter.MINT_HOME.items():
                self.assertEqual(conditions[-1][fix]["home_version"], home)
        self.assertEqual(*conditions)

    def check_stamp(self, region, fix, others):
        files = Path("/var/www/html/files")
        original = (files / "original" / f"code-{region}-v131.ips").read_bytes()
        install, remove = ips_steps(fix, "install"), ips_steps(fix, "remove")
        # a console stuck in Original style, one that has other patches only, one with nothing: all stay as they are
        for start in (original, self.run_step(b"", others), b""):
            self.assertEqual(self.run_steps(start, remove), start)
            self.assertEqual(self.run_steps(self.run_steps(start, install), remove), start)
        # with cancel-plays: everything of the stamp out, nothing else touched but the hook they share
        cancel = (files / "cancel-plays" / f"code-{region}-v131.ips").read_bytes()
        left = self.run_steps(self.run_steps(cancel, install), remove)
        for step in install:
            for r in step["records"]:
                self.assertNotIn(r["addr"].to_bytes(3, "big") + (len(r["data"]) // 2).to_bytes(2, "big") + bytes.fromhex(r["data"]), left)
        print("stamp removal ok:", region)


if __name__ == "__main__":
    unittest.main()
