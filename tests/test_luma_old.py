"""Luma 10-12 never loaded BadgeCade's system patches: they read /luma/titles/<id>/code.ips, not /luma/sysmodules (12 of 26
consoles with 022-5540/2882, 2026-12)."""
import re, subprocess, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "source/main.c").read_text()


def body(start):
    at = MAIN.index(start)
    return MAIN[at:MAIN.index("\n}\n", at)]


class LumaOld(unittest.TestCase):
    def test_copies(self):
        with tempfile.TemporaryDirectory() as folder:
            subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-fsanitize=address,undefined",
                            "-I", str(ROOT / "tests/host"), str(ROOT / "tests/test_luma_old.c"), str(ROOT / "source/luma_old.c"),
                            str(ROOT / "source/ips.c"), "-o", folder + "/t"], check=True)
            done = subprocess.run([folder + "/t"], cwd=folder, capture_output=True, text=True,
                                  env={"ASAN_OPTIONS": "detect_leaks=0"})
            self.assertIn("PASS", done.stdout, done.stderr)

    def test_runs_after_the_patches_and_before_the_ctrnand_copy(self):
        sync = body("static void luma_files_sync(json_t *state, const SysInfo *info) {")
        self.assertLess(sync.index("luma_old_sync("), sync.index("nand_luma_sync(state, info)"))
        self.assertIn('if (r.account_new) json_object_set_new(state, "proxyless_act_lost_at"', sync)
        fixes = body("static void auto_fixes(json_t *state, const SysInfo *info) {")
        self.assertEqual(fixes.count("luma_files_sync(state, info)"), 2)
        self.assertLess(fixes.index("note_act_installed(state)"), fixes.rindex("luma_files_sync(state, info)"))
        self.assertIn("luma_files_sync(state, &info)", body("static void setup(json_t *state, bool again) {"))

    def test_uninstall_takes_the_copies_off(self):
        gone = body("static bool uninstall(json_t *state) {")
        self.assertLess(gone.index("ui_work(uninstall_job"), gone.index("luma_old_remove(state)"))
        self.assertLess(gone.index("luma_old_remove(state)"), gone.index("remove(STATE_FILE)"))

    def test_every_system_patch_in_the_manifests_is_covered(self):
        modules = set(re.findall(r'"(00040130[0-9A-F]{8})"', (ROOT / "source/luma_old.c").read_text()))
        self.assertEqual(modules, {"0004013000002F02", "0004013000003802", "0004013000002C02", "0004013000003402"})


if __name__ == "__main__":
    unittest.main()
