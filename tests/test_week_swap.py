"""The app's own code (which patches go on or off, and may the proxy stay off?) on the real fix lists, with and without
the weekly download through Cloudflare. MANIFEST=a.json:b.json python3 tests/test_week_swap.py (default: the live lists)

2026-12-24: "proxyless-game-week-usa" was an entry meant for nobody, and every app turned the proxy back on because it
wasn't on this 3DS. No check ran proxyless_complete() on the lists."""
import json, os, re, subprocess, sys, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tests"), str(ROOT.parents[1] / "tools")]
from test_older_apps import SHIM, c_json

FILES = os.environ.get("MANIFEST", "/var/www/html/app/setup.json:/var/www/html/app/setup-v2.json").split(":")
WEEK = "/3ds/BadgeCade/week-cloudflare"
NAMES = ("is_game_patch", "game_patch_waits", "game_patch_off_for_now", "auto_fix_action", "variant_on", "proxyless_complete")
CONSOLES = {"USA": ("0004003000008F02", 5136, 30720), "EUR": ("0004003000009802", 5136, 29696), "JPN": ("0004003000008202", 5200, 31745)}  # HOME Menu, game update, HOME Menu version


def functions(source: str, name: str, *names) -> str:
    found = [re.search(rf"^(?:static )?(?:bool|int) {n}\(.*?^}}", source, re.S | re.M) for n in names]
    return "\n".join(f[0] for f in found if f)


def program(fixes, app: str) -> str:
    old = (ROOT / "tests/older_proxyless_complete.c").read_text()
    code = functions(old if app == "old" else (ROOT / "source/main.c").read_text(), app, *NAMES)
    out = []
    keep = lambda f: {k: v for k, v in f.items() if k in ("id", "when", "variant", "auto", "undo_when_unfit", "keep_records") and v is not False}
    rows = ", ".join(c_json(keep(f), "", out) for f in fixes)
    shim = SHIM.split("static json_t *json_object_get")
    rest = shim[1][shim[1].index("#define json_is_object"):shim[1].index("#define STYLE_SD_PATH")]
    return (shim[0] + f"#define N {len(fixes)}\n" + r'''
static bool on[N]; static const json_t fixes[]; static json_t yes = {'t', "on"}, done_ = {'D', "fixes"};
static json_t *json_object_get(const json_t *o, const char *k) {
    if (o && o->type == 'S') return !strcmp(k, "fixes") ? &done_ : NULL;
    if (o && o->type == 'D') { for (int i = 0; i < N; i++) if (on[i] && !strcmp(json_object_get(&fixes[i], "id")->text, k)) return &yes; return NULL; }
    if (o && o->type == 'o') for (size_t i = 0; i < o->count; i++) if (!strcmp(o->items[i].key, k)) return (json_t *)&o->items[i];
    return NULL; }
''' + rest + r'''
#define STYLE_SD_PATH "style"
#define log_line(...) (printf("# " __VA_ARGS__), printf("\n"))
static bool week, hold_game_patch, keep_game_patch;
static bool sys_exists(const char *p) { return !strcmp(p, "WEEK") ? week : !strcmp(p, "/3ds/BadgeCade/proxyless"); }
static int livepatch_ready(void) { return 0; }
typedef struct { const char *region, *game, *language; u64 home_title; bool has_game[3], luma_external_running;
    u16 game_update, home_version, nim_version, act_version, boss_version; int luma_running; bool luma_external; } SysInfo;
static bool fix_file_replaced(json_t *f) { return false; }
static bool setup_ips_missing(json_t *f) { return false; }
static bool setup_base_missing(json_t *f) { return false; }
static bool auto_if_free(json_t *f) { return false; }
static void fix_version(json_t *f, char out[12]) { out[0] = 0; }
'''.replace('"WEEK"', f'"{WEEK}"') + "\n".join(out) + f"\nstatic const json_t fixes[] = {{{rows}}};\n"
        f"static const json_t list_[] = {{{{'a', \"fixes\", 0, 0, fixes, N}}}}; static json_t manifest_ = {{'o', \"\", 0, 0, list_, 1}}, *manifest = &manifest_, state = {{'S'}};\n"
        + functions((ROOT / "source/setup.c").read_text(), "", "setup_applies") + "\n" + code + r'''
/* one start of the app: auto_fixes_job's two passes, then may the proxy be off? */
static void start(const char *name, const SysInfo *info) {
    printf("%s:", name);
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < N; i++) {
        int a = auto_fix_action((json_t *)&fixes[i], &done_, NULL, info);
        if (!a || (a == 1) != (pass == 0)) continue;
        on[i] = a != 1;
        printf(" %c%s", a == 1 ? '-' : '+', json_object_get(&fixes[i], "id")->text);
    }
    printf(" ;\n"); bool c = proxyless_complete(&state, info); printf("%s=%d\n", name, c);
}
int main(int argc, char **argv) {
    SysInfo i = {argv[1], argv[1], "en", strtoull(argv[2], 0, 16), {0}, true, atoi(argv[3]), atoi(argv[4]), 14341, 9216, 14337, argc > 5 ? atoi(argv[5]) : 1};
    i.has_game[!strcmp(argv[1], "USA") ? 0 : !strcmp(argv[1], "EUR") ? 1 : 2] = true;
    start("first", &i); start("again", &i);
    week = true; start("chosen", &i); start("chosen again", &i);
    hold_game_patch = true; start("held", &i); hold_game_patch = false; start("after held", &i);
    hold_game_patch = keep_game_patch = true; start("kept", &i); hold_game_patch = keep_game_patch = false;
    week = false; start("back", &i); start("back again", &i);
}
''')


def run(fixes, app, region, luma_running=1) -> dict:
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / "t.c"
        source.write_text(program(fixes, app))
        subprocess.run(["gcc", "-O1", "-w", "-o", f"{folder}/t", str(source)], check=True)
        home, update, version = CONSOLES[region]
        text = subprocess.run([f"{folder}/t", region, home, str(update), str(version), str(luma_running)], check=True, capture_output=True, text=True).stdout
    out = {}
    for line in text.splitlines():
        if line.startswith("#"):
            out.setdefault("log", []).append(line)
        elif line.endswith(";"):
            name, moves = line.split(":", 1)
            out[name] = [moves.split()[:-1]]
        else:
            name, answer = line.split("=")
            out[name].append(answer == "1")
    return out


class WeekSwap(unittest.TestCase):
    def setUp(self):
        self.lists = {p: json.loads(Path(p).read_text())["fixes"] for p in FILES}

    def test_the_proxy_stays_off(self):
        for path, fixes in self.lists.items():
            there = any(f["id"].startswith("pl-game-week-") for f in fixes)
            for region in CONSOLES:
                for app in ("old", "new"):
                    with self.subTest(path=path, region=region, app=app):
                        got = run(fixes, app, region)
                        main, week = f"proxyless-game-{region.lower()}", f"pl-game-week-{region.lower()}"
                        self.assertIn("+" + main, got["first"][0])
                        self.assertFalse(any("week" in m for m in got["first"][0]))
                        for name in ("first", "again", "chosen", "chosen again", "after held", "kept", "back", "back again"):
                            self.assertTrue(got[name][1], (name, got))
                        self.assertEqual(got["again"][0], [])
                        if there:
                            self.assertEqual(got["chosen"][0], ["-" + main, "+" + week])  # off first: the same bytes
                            self.assertEqual(got["back"][0], ["-" + week, "+" + main])
                            self.assertEqual((got["chosen again"][0], got["kept"][0], got["back again"][0]), ([], [], []))
                            if app == "new":  # 022-5540: no game patch while the account patch isn't running
                                self.assertEqual((got["held"], got["after held"][0]), ([["-" + week], False], ["+" + week]))

    def test_without_game_patching_the_proxy_does_not_go_off(self):
        """
        without the proxy, so it went off, and the purchase screen asked Nintendo: balance 0.00 ("Insufficient Funds")."""
        for path, fixes in self.lists.items():
            for region in CONSOLES:
                with self.subTest(path=path, region=region):
                    off = run(fixes, "new", region, 0)
                    self.assertFalse(off["first"][1] or off["again"][1])
                    self.assertIn("game patching is not active", off["log"][0])
                    self.assertTrue(run(fixes, "new", region, 1)["again"][1])
                    self.assertTrue(run(fixes, "new", region, -1)["again"][1])  # a Luma that can't tell: as before

    def test_the_marker_can_be_seen(self):
        """sys_exists() adds "sdmc:": with it in the path already, the answer was always no and no 3DS ever swapped (3.1.12)"""
        source, header = (ROOT / "source/main.c").read_text(), (ROOT / "source/setup.h").read_text()
        answer = re.search(r"^static void proxyless_answer\(.*?^}", source, re.S | re.M)[0]
        paths = dict(re.findall(r'^#define (\w+) "([^"]*)"', header, re.M))
        week = answer[answer.index("bool week ="):answer.index("week_changed = true")]
        asked = [paths.get(a, a.strip('"')) for a in re.findall(r"sys_exists\(([^)]*)\)", week)]
        self.assertEqual(asked, ["/3ds/BadgeCade/proxyless", WEEK])

    def test_it_notices_2026_12_24(self):
        fixes = [dict(f) for f in next(iter(self.lists.values())) if not f["id"].startswith("pl-game-week-")]
        fixes.append({"id": "proxyless-game-week-usa", "auto": True, "undo_when_unfit": True, "when": {"exists": WEEK, "game": "USA", "game_update": 5136}})
        for app in ("old", "new"):
            got = run(fixes, app, "USA")
            self.assertFalse(got["again"][1])
            self.assertIn("proxyless-game-week-usa isn't on", got["log"][0])


if __name__ == "__main__":
    unittest.main()
