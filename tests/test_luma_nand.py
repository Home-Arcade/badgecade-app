"""Luma on CTRNAND: BadgeCade's patches and settings went to nand:/rw/rw/luma, where Luma never looks (until 3.1.15)."""
import os, shutil, subprocess, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / "source/main.c").read_text()
SYS = (ROOT / "source/sys.c").read_text()
JANSSON = Path(os.environ.get("DEVKITPRO", "/opt/devkitpro")) / "portlibs/3ds/include"


class LumaNand(unittest.TestCase):
    def test_folder_settings_and_the_players_own_files(self):
        with tempfile.TemporaryDirectory() as folder:
            for name in ("jansson.h", "jansson_config.h"):
                shutil.copy(JANSSON / name, folder)
            at = SYS.index("static bool set_key_value(")
            end = SYS.index("\n", SYS.index("bool sys_ini_set(", at))
            Path(folder, "sys_ini.inc").write_text(SYS[at:end] + "\n")
            Path(folder, "sys.h").write_text("#pragma once\n#include <stdbool.h>\nbool sys_ini_set(char **text, const char *key, int value);\n")
            Path(folder, "log.h").write_text("#pragma once\nvoid log_line(const char *f, ...);\nvoid log_result(const char *w, u32 r);\n")
            Path(folder, "luma_nand.c").write_text((ROOT / "source/luma_nand.c").read_text())
            for name in ("luma_nand.h", "luma_bin.h", "luma_old.h"):
                shutil.copy(ROOT / "source" / name, folder)
            subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unknown-warning-option", "-Wno-pragmas",
                            "-fsanitize=address,undefined", "-I", str(ROOT / "tests/host_nand"), "-I", folder,
                            str(ROOT / "tests/test_luma_nand.c"), folder + "/luma_nand.c", str(ROOT / "source/luma_bin.c"),
                            "-l:libjansson.so.4", "-o", folder + "/t"], check=True)
            os.mkdir(folder + "/run")
            done = subprocess.run([folder + "/t"], cwd=folder + "/run", capture_output=True, text=True,
                                  env={"ASAN_OPTIONS": "detect_leaks=0"})
            self.assertIn("PASS", done.stdout, done.stdout[-600:] + done.stderr[-2500:])

    def test_the_account_patch_counts_from_the_next_start(self):
        at = MAIN.index("static void nand_luma_sync(")
        self.assertIn('if (r.account_new) json_object_set_new(state, "proxyless_act_lost_at"', MAIN[at:MAIN.index("\n}\n", at)])

    def test_uninstall_takes_them_off(self):
        at = MAIN.index("static bool uninstall(json_t *state) {")
        gone = MAIN[at:MAIN.index("\n}\n", at)]
        self.assertLess(gone.index("luma_old_remove(state)"), gone.index("luma_nand_sync(NULL, state"))
        self.assertLess(gone.index("luma_nand_sync(NULL, state"), gone.index("remove(STATE_FILE)"))


if __name__ == "__main__":
    unittest.main()
