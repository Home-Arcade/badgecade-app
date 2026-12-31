"""
.other and only then. MANIFEST=a.json:b.json python3 tests/test_base_patch.py   (default: the live lists, base records added)"""
import copy, json, os, re, subprocess, sys, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "tools")]
sys.dont_write_bytecode = True
import add_base_records as base
from test_older_apps import c_json

FILES = os.environ["MANIFEST"].split(":") if "MANIFEST" in os.environ else [str(p) for p in base.LIVE]
SHIM = r'''
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ips.h"
typedef long long json_int_t;
typedef struct json_t { char type; const char *key, *text; json_int_t value; const struct json_t *items; size_t count; } json_t;
static json_t *json_object_get(const json_t *j, const char *k) {
    for (size_t i = 0; j && j->type == 'o' && i < j->count; i++) if (!strcmp(j->items[i].key, k)) return (json_t *)&j->items[i];
    return NULL; }
static const char *json_string_value(const json_t *j) { return j && j->type == 's' ? j->text : NULL; }
static bool json_is_string(const json_t *j) { return j && j->type == 's'; }
static bool json_is_integer(const json_t *j) { return j && j->type == 'i'; }
static json_int_t json_integer_value(const json_t *j) { return json_is_integer(j) ? j->value : 0; }
#define json_array_foreach(a, i, v) for (i = 0; (a) && i < (a)->count && ((v) = (json_t *)&(a)->items[i]); i++)
static void log_line(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }
static bool sd(const char *in, char *out, size_t size) { return in && snprintf(out, size, "%s%s", getenv("CARD"), in) < (int)size; }
'''


def function(source: str, start: str) -> str:
    at = source.index(start)
    return source[at:source.index("\n}\n", at) + 3]


def ips(records) -> bytes:
    return b"PATCH" + b"".join(a.to_bytes(3, "big") + len(d).to_bytes(2, "big") + d for a, d in records) + b"EOF"


def apply(data: bytes, records) -> bytes:  # what ips_add leaves
    kept = [(a, d) for a, d in base.records(data) if not any(a < b + len(e) and b < a + len(d) for b, e in records)]
    return ips(kept + records)


class BasePatch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lists, cls.built, cls.folder = {}, {}, tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.folder.cleanup)
        for name in FILES:
            manifest = json.loads(Path(name).read_text())
            if not any("base_records" in f for f in manifest["fixes"]): base.add(manifest)
            cls.lists[name] = manifest["fixes"]
        source = (ROOT / "source/setup.c").read_text()
        cls.code = SHIM + "".join(function(source, s) for s in ("static const char *str(", "static int ips_records(",
            "static long read_patch_file(", "bool setup_base_missing(", "void setup_keep_other_file("))

    def program(self, fix):  # built once for each fix
        if fix["id"] not in self.built:
            folder = Path(self.folder.name) / fix["id"]; folder.mkdir(); out = []
            row = c_json(fix, "", out)
            (folder / "t.c").write_text(self.code + "\n".join(out) + f"\nstatic const json_t fix = {row};\n"
                "int main(void) { bool m = setup_base_missing((json_t *)&fix); if (m) setup_keep_other_file((json_t *)&fix); printf(\"%d\\n\", m); }\n")
            subprocess.run(["gcc", "-std=gnu11", "-w", "-fsanitize=address,undefined", "-I", str(ROOT / "source"), "-o", str(folder / "t"),
                            str(folder / "t.c"), str(ROOT / "source/ips.c")], check=True)
            self.built[fix["id"]] = folder / "t"
        return self.built[fix["id"]]

    def ask(self, fix, data):
        """(missing, log, the .other file) for this file on the card"""
        with tempfile.TemporaryDirectory() as folder:
            card = Path(folder)
            path = card / fix["base_records"]["path"][1:]; path.parent.mkdir(parents=True)
            if data is not None: path.write_bytes(data)
            text = subprocess.run([str(self.program(fix))], check=True, capture_output=True, text=True, env={"CARD": str(card)}).stdout
            other = path.with_name("code.ips.other")
            self.assertEqual(path.read_bytes() if path.exists() else None, data)  # the check itself changes nothing
            return text.strip()[-1] == "1", text, other.read_bytes() if other.exists() else None

    def small(self, fixes, path):
        return [[(r["addr"], bytes.fromhex(r["data"])) for r in s["records"]] for f in fixes for s in f["install"]
                if s.get("type") == "ips_add" and s["path"] == path]

    def test_every_base(self):
        for name, fixes in self.lists.items():
            bases = [f for f in fixes if "base_records" in f]
            self.assertEqual(sorted(f["id"][:-4] for f in bases), sorted(["cancel-plays", "keep-save", "original-save"] * 3))
            for fix in bases if name == FILES[0] else []:
                with self.subTest(fix=fix["id"]):
                    path = fix["base_records"]["path"]
                    url = next(s["url"] for s in fix["install"] if s.get("path") == path)
                    ours = (base.WEB / url.split("badgecade.com/", 1)[1]).read_bytes()
                    self.assertEqual(self.ask(fix, ours)[0], False)
                    full = ours
                    for records in self.small(fixes, path): full = apply(full, records)
                    self.assertEqual(self.ask(fix, full)[0], False)  # every small fix on top: still ours
                    foreign = ips([(0x1B034C, b"\x01\x02\x03\xea"), (0x2D7B00, b"\x55" * 700)])
                    missing, log, other = self.ask(fix, foreign)
                    self.assertTrue(missing); self.assertEqual(other, foreign); self.assertIn("1B034C+4", log)
                    mixed = foreign
                    for records in self.small(fixes, path): mixed = apply(mixed, records)
                    self.assertTrue(self.ask(fix, mixed)[0])
                    self.assertEqual(self.ask(fix, None)[0::2], (True, None))  # no file at all
                    self.assertTrue(self.ask(fix, b"PATCH")[0])  # cut short

    def test_base_comes_first(self):
        """The whole download goes before the small fixes, or it would take them out again."""
        for fixes in self.lists.values():
            for path in {f["base_records"]["path"] for f in fixes if "base_records" in f}:
                whole = [i for i, f in enumerate(fixes) if f.get("base_records", {}).get("path") == path]
                small = [i for i, f in enumerate(fixes) for s in f["install"] if s.get("path") == path and s.get("type") == "ips_add"]
                self.assertLess(max(whole), min(small))

    def test_same_version_for_players(self):
        """Nobody downloads anything again because of the new key: only "install" makes a fix's version."""
        self.assertIn('json_dumps(json_object_get(fix, "install")', (ROOT / "source/main.c").read_text())

    def test_app_uses_it(self):
        main = (ROOT / "source/main.c").read_text()
        self.assertRegex(function(main, "static int auto_fix_action("), r"has && fits\) \{[^}]*setup_base_missing\(fix\)\) return 3;")
        job = function(main, "static void auto_fixes_job(")
        self.assertLess(job.index("setup_keep_other_file(fix)"), job.index("setup_run_steps(steps, name)"))


if __name__ == "__main__":
    unittest.main()
