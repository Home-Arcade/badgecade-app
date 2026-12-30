"""setup.json is read by every app version: MANIFEST=a.json:b.json python3 tests/test_older_apps.py

Compiles setup_applies as it was in app 3.1.2 (older_setup_applies.c, from commit 3ade597; the same conditions in every 3.x before 3.1.6) and as it is
now, and runs every fix through both on many consoles. Fails when an older app would put on a fix that this one doesn't,
or when a fix uses a condition the older apps don't know and isn't listed in HARMLESS."""
import itertools, json, os, re, subprocess, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
# condition: (the fixes that may use it, why an app that doesn't know it still does the right thing)
HARMLESS = {"has_game": ("region-fix-", "'game' is there too, so an older app only looks at the first game, as before")}
MARKER = "/3ds/BadgeCade/no-serial-number"
SHIM = r'''
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
typedef unsigned long long u64; typedef unsigned short u16; typedef long long json_int_t;
typedef struct json_t { char type; const char *key, *text; json_int_t number; const struct json_t *items; size_t count; } json_t;
static json_t *json_object_get(const json_t *o, const char *k) {
    if (o && o->type == 'o') for (size_t i = 0; i < o->count; i++) if (!strcmp(o->items[i].key, k)) return (json_t *)&o->items[i];
    return NULL; }
#define json_is_object(j) ((j) && (j)->type == 'o')
#define json_is_string(j) ((j) && (j)->type == 's')
#define json_is_integer(j) ((j) && (j)->type == 'i')
#define json_is_true(j) ((j) && (j)->type == 't')
#define json_integer_value(j) ((j)->number)
#define json_string_value(j) (json_is_string(j) ? (j)->text : NULL)
#define json_array_foreach(a, i, v) for (i = 0; (a) && (a)->type == 'a' && i < (a)->count && ((v) = (json_t *)&(a)->items[i]); i++)
static const char *str(json_t *o, const char *k) { return json_string_value(json_object_get(o, k)); }
#define STYLE_SD_PATH "style"
static int files;  /* 1: the marker, 2: proxyless, 4: style, 8: week through Cloudflare */
static bool sys_exists(const char *p) {
    return !strcmp(p, "MARKER_PATH") ? files & 1 : !strcmp(p, STYLE_SD_PATH) ? files & 4 :
        !strcmp(p, "/3ds/BadgeCade/week-cloudflare") ? files & 8 : files & 2; }
typedef struct { const char *region, *game, *language; u64 home_title; bool has_game[3];
    u16 game_update, home_version, nim_version, act_version, boss_version; } SysInfo;
'''

LIVE = ["/var/www/html/app/setup.json", "/var/www/html/app/setup-v2.json"]


def lists():
    """The setup files to check: MANIFEST, or else the live ones once they have the 3.1.6 fixes."""
    if "MANIFEST" in os.environ:
        return os.environ["MANIFEST"].split(":")
    if all(Path(p).is_file() and '"shop-serial-check"' in Path(p).read_text() for p in LIVE):
        return LIVE
    raise unittest.SkipTest("no setup files with the 3.1.6 fixes here: run tools/merge_crash_fixes.py OUTDIR and set MANIFEST")


def function(source: str) -> str:
    return re.search(r"^bool setup_applies\(.*?^}", source, re.S | re.M)[0]


def known(source: str) -> set:
    return set(re.findall(r'when, "([a-z_]+)"', function(source)))


def c_json(value, key="", out=None) -> str:
    """value as a json_t initialiser; its items go to out first"""
    q = lambda s: json.dumps(s, ensure_ascii=True)
    if value is True:
        return f"{{'t', {q(key)}}}"
    if isinstance(value, int):
        return f"{{'i', {q(key)}, 0, {value}}}"
    if isinstance(value, str):
        return f"{{'s', {q(key)}, {q(value)}}}"
    pairs = list(value.items()) if isinstance(value, dict) else [("", v) for v in value]
    items = [c_json(v, k, out) for k, v in pairs]
    name = f"n{len(out)}"
    out.append(f"static const json_t {name}[] = {{{', '.join(items) or '{0}'}}};")
    return f"{{'{'o' if isinstance(value, dict) else 'a'}', {q(key)}, 0, 0, {name}, {len(items)}}}"


class OlderApps(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.old = (ROOT / "tests/older_setup_applies.c").read_text()
        cls.new = (ROOT / "source/setup.c").read_text()
        cls.files = {p: json.loads(Path(p).read_text())["fixes"] for p in lists()}

    def test_conditions_are_known(self):
        rules, now = known(self.old), known(self.new)
        self.assertGreater(len(rules), 10)
        for path, fixes in self.files.items():
            for fix in fixes:
                when = fix.get("when", {})
                self.assertLessEqual(set(when), now, (path, fix["id"]))
                for name in set(when) - rules:
                    self.assertTrue(name in HARMLESS and fix["id"].startswith(HARMLESS[name][0]), (path, fix["id"], name))
                if "has_game" in when:
                    self.assertEqual(when["has_game"], when.get("game"), fix["id"])

    def run_rules(self, fixes):
        """{(fix number, console): (older app, this app)} where either says it fits"""
        whens = [f.get("when", {}) for f in fixes]
        values = lambda key: sorted({w[key] for w in whens if key in w})
        homes = values("home") + ["0004003000008202", "0004003000008F02", "0004003000009802", "000400300000A902"]
        homes = list(dict.fromkeys(homes))
        out = []
        body = ", ".join(c_json(f if "when" not in f else {"when": f["when"]}, "", out) if "when" in f
                         else c_json({"none": 1}, "", out) for f in fixes)
        c = [SHIM.replace("MARKER_PATH", MARKER), function(self.old).replace("setup_applies", "older"),
             function(self.new).replace("setup_applies", "now"), *out, f"static const json_t fixes[] = {{{body}}};"]
        strings = lambda name, v: f"static const char *const {name}[] = {{{', '.join(json.dumps(x) if x else '0' for x in v)}}};"
        numbers = lambda name, v: f"static const u16 {name}[] = {{{', '.join(map(str, [*v, 1]))}}};"
        c += [strings("regions", ["USA", "EUR", "JPN", "KOR", "TWN", "CHN"]), strings("games", ["", "USA", "EUR", "JPN"]),
              strings("languages", ["en", "ja", "fr", "de", "es", "it", "nl"]),
              f"static const u64 homes[] = {{{', '.join('0x' + h + 'ULL' for h in homes)}}};",
              numbers("updates", values("game_update")), numbers("home_versions", values("home_version")),
              numbers("nims", values("nim_version")), numbers("acts", values("act_version")),
              numbers("bosses", values("boss_version"))]
        c.append(r'''
#define N(a) (sizeof a / sizeof *a)
int main(void) {
    static const char *const G[] = {"USA", "EUR", "JPN"};
    for (size_t f = 0; f < N(fixes); f++) {
    json_t *w = json_object_get(&fixes[f], "when");
    /* only what this fix looks at needs more than one value */
#define EACH(i, a, key) for (size_t i = 0; i < (json_object_get(w, key) ? N(a) : 1); i++)
    int game = json_object_get(w, "game") || json_object_get(w, "has_game");
    int lang = json_object_get(w, "language") || json_object_get(w, "language_not");
    for (size_t r = 0; r < N(regions); r++) for (size_t g = 0; g < (game ? N(games) : 1); g++)
    for (int more = 0; more < (json_object_get(w, "has_game") ? 8 : 1); more++) for (size_t l = 0; l < (lang ? N(languages) : 1); l++)
    EACH(h, homes, "home") EACH(u, updates, "game_update") EACH(v, home_versions, "home_version") EACH(n, nims, "nim_version")
    for (int k = 0; k < 16; k++) for (size_t s = 0; s < 2; s++) {
        SysInfo i = {regions[r], games[g], languages[l], homes[h], {more & 1, more >> 1 & 1, more >> 2 & 1},
                     updates[u], home_versions[v], nims[n], s ? 1 : acts[0], s ? 1 : bosses[0]};
        if (!games[g] && more) continue;
        for (int x = 0; x < 3; x++) if (games[g] && !strcmp(G[x], games[g])) i.has_game[x] = true;
        files = k;
        int a = older((json_t *)&fixes[f], &i), b = now((json_t *)&fixes[f], &i);
        static size_t last = -1; static int seen;
        if (last != f) last = f, seen = 0;
        int kind = 1 << (a * 2 + b);
        if (a && k & 1) kind |= 16;   /* an older app, with the marker */
        if (a && !(k & 1)) kind |= 32; /* and without */
        if (kind & ~seen) printf("%zu %d\n", f, seen |= kind);
    }}
}''')
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / "t.c").write_text("\n".join(c))
            subprocess.run(["gcc", "-O2", "-w", "-o", f"{folder}/t", f"{folder}/t.c"], check=True)
            lines = subprocess.run([f"{folder}/t"], check=True, capture_output=True, text=True).stdout.split("\n")
        return {fixes[int(a)]["id"]: int(b) for a, b in (x.split() for x in lines if x)}

    def test_older_apps_put_on_nothing_extra(self):
        for path, fixes in self.files.items():
            seen = self.run_rules(fixes)
            for fix in fixes:
                self.assertFalse(seen[fix["id"]] & 4, (path, fix["id"], "an older app puts this on where 3.1.6 doesn't"))
                self.assertTrue(seen[fix["id"]] & 8, (path, fix["id"], "never fits any console here"))
            self.assertEqual(seen["shop-serial-check"] & 48, 16)  # only where 3.1.6 left the marker

    def test_it_notices(self):
        """the two mistakes this was written for"""
        fixes = json.loads(json.dumps(next(iter(self.files.values()))))
        for fix in fixes:
            if fix["id"].startswith("region-fix-"):
                fix["when"].pop("game")
        seen = self.run_rules(fixes)
        self.assertTrue(all(seen[f["id"]] & 4 for f in fixes if f["id"].startswith("region-fix-")))
        self.assertNotIn("serial_missing", known(self.old))

    def test_marker(self):
        header, code = (ROOT / "source/sys.h").read_text(), (ROOT / "source/sys.c").read_text()
        self.assertIn(f'#define NO_SERIAL_PATH "{MARKER}"', header)
        self.assertIn('#define OLD_MINT_PATH "/3ds/BadgeCade/mint-20480"', header)
        self.assertIn('#define NEW_MINT_PATH "/3ds/BadgeCade/mint-22530"', header)
        for on in ("set_marker(NO_SERIAL_PATH, true)", "set_marker(NO_SERIAL_PATH, false)", "set_marker(OLD_MINT_PATH, old_mint)", "info->mint_version == 20480",
                   "set_marker(NEW_MINT_PATH, new_mint)", "info->mint_version == 22530 && info->home_version != MINTS[i].newest_home"):
            self.assertIn(on, code)
        for fixes in self.files.values():
            fix = next(f for f in fixes if f["id"] == "shop-serial-check")
            self.assertEqual((fix["when"], fix["undo_when_unfit"]), ({"exists": MARKER, "nim_version": 14341}, True))
            for fix in fixes:  # buying plays works with the proxy too (009-6517 on 3.1.6: these asked for "proxyless")
                if fix["id"].startswith("mint-update-check-"):
                    self.assertNotEqual(fix["when"].get("exists"), "/3ds/BadgeCade/proxyless", fix["id"])


if __name__ == "__main__":
    unittest.main()
