"""What setup does before its own restart, and which HOME Menu counts (reports of 2026-12-24..27)."""
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

SRC = Path(__file__).resolve().parents[1] / "source"
MAIN = (SRC / "main.c").read_text()
SYS = (SRC / "sys.c").read_text()


def body(source: str, signature: str) -> str:
    start = source.index(signature + " {")
    return source[start:source.index("\n}", start)]


class SetupBeforeRestart(unittest.TestCase):
    def test_account_patch_goes_on_before_the_restart(self):
        setup = body(MAIN, "static void setup(json_t *state, bool again)")
        self.assertLess(setup.index("wifi_keep_app_login(state);"), setup.index("patches_before_restart(state, &info, again)"))
        self.assertLess(setup.index("patches_before_restart(state, &info, again)"), setup.index("APT_HardwareResetAsync();"))
        patches = body(MAIN, "static bool patches_before_restart(json_t *state, const SysInfo *info, bool again)")
        order = [patches.index(x) for x in ("proxyless_check(state, info);", "auto_fixes(state, info);", "note_act_installed(state);")]
        self.assertEqual(order, sorted(order))
        self.assertIn("badgecade_switched_off(state)", patches)  # the player's own choice stays

    def test_the_marker_the_server_check_writes_is_found(self):
        """sys_exists put sdmc: in front of a path that had it: the step above returned at once for every new player."""
        header = (SRC / "setup.h").read_text()
        code = SYS[SYS.index("bool sys_exists("):]
        code = code[:code.index("\n}") + 2]
        macros = "\n".join(re.findall(r'^#define (?:HOME_DIR|PROXYLESS_FILE) .*$', header + MAIN, re.M))
        with tempfile.TemporaryDirectory() as folder:
            Path(folder, "t.c").write_text("#include <stdio.h>\n#include <string.h>\n#include <stdbool.h>\n#include <sys/stat.h>\n"
                + macros + "\n" + code + """
int main(void) {
    if (sys_exists(PROXYLESS_FILE) || sys_exists("/3ds/BadgeCade/proxyless")) return 1;
    mkdir("sdmc:", 0777); mkdir("sdmc:/3ds", 0777); mkdir(HOME_DIR, 0777);
    FILE *mark = fopen(PROXYLESS_FILE, "w");
    fclose(mark);
    if (!sys_exists(PROXYLESS_FILE) || !sys_exists("/3ds/BadgeCade/proxyless")) return 2;
    return sys_exists("/3ds/BadgeCade/other") ? 3 : 0;
}""")
            subprocess.run(["cc", "-o", "t", "t.c"], cwd=folder, check=True)
            self.assertEqual(subprocess.run(["./t"], cwd=folder).returncode, 0)

    def test_accounts_put_right_last_before_the_restart(self):
        setup = body(MAIN, "static void setup(json_t *state, bool again)")
        after = setup[setup.index("accounts_before_restart(state);"):]
        self.assertIn("APT_HardwareResetAsync();", after)  # moving Friends goes offline: nothing online after it
        self.assertNotRegex(after, r"proxyless_check|auto_fixes|make_network_id")

    def test_start_up_moves_friends_before_the_slow_badge_steps(self):
        helper = body(MAIN, "static void helper(json_t *state, const SysInfo *start_info)")
        self.assertLess(helper.index("nnid_move_friends();"), helper.index("nnid_badge_home_reset_fix();"))
        self.assertEqual(helper.count("nnid_move_friends();"), 1)
        self.assertIn("if (!moving && (NNID_TEST || !nnid_linked(NULL, 0)))", helper)

    def test_setup_is_proxyless_only(self):
        """..."""
        setup = body(MAIN, "static void setup(json_t *state, bool again)")
        for gone in ("set_proxy", "wifi_set_proxy", "show_manual_steps", "Your Wi-Fi\"", "set up your Wi-Fi", "proxy that", "the proxy goes"):
            self.assertNotIn(gone, setup)
        self.assertNotIn("wifi_set_proxy(", MAIN)  # the one that turned it on

    def test_without_the_patches_setup_is_not_done(self):
        setup = body(MAIN, "static void setup(json_t *state, bool again)")
        stop = setup.index("if (have_login && !patches_before_restart(state, &info, again))")
        self.assertIn("return;", setup[stop:stop + 200])
        self.assertLess(stop, setup.index('"setup_done"'))

    def test_a_first_setup_puts_the_game_patch_on_and_restarts_when_needed(self):
        hold = body(MAIN, "static void decide_game_patch_hold(json_t *state, const SysInfo *info)")
        self.assertIn("!setup_patches", hold)
        self.assertIn("(our_proxy_is_on(state) || badgecade_proxy_live(state))", hold)  # no proxy: nothing to wait for
        patches = body(MAIN, "static bool patches_before_restart(json_t *state, const SysInfo *info, bool again)")
        order = [patches.index(x) for x in ("setup_patches = !again;", "auto_fixes(state, info);", "setup_patches = false;")]
        self.assertEqual(order, sorted(order))
        self.assertIn("restart_now = !again && account_on && (!act_running(state) || info.luma_running == 0)",
                      body(MAIN, "static void setup(json_t *state, bool again)"))

    def test_a_live_account_patch_counts_as_running(self):
        self.assertIn("livepatch_ready() || proxyless_act_active(state)", MAIN)

    def test_only_an_installed_home_menu_counts(self):
        region = body(SYS, "u8 sys_region(u64 *home)")
        self.assertLess(region.index("APT_GetAppletInfo"), region.index("title_version(MEDIATYPE_NAND, HOME_MENUS[region]"))
        self.assertLess(region.index("title_version(MEDIATYPE_NAND, HOME_MENUS[region]"), region.index("*home = HOME_MENUS[region]"))

    def test_own_console_is_asked_before_a_password(self):
        login = body(MAIN, "static bool get_login(char *user, size_t user_size, char *password, size_t password_size)")
        self.assertLess(login.index("here.ok"), login.index("Type your password."))
        self.assertTrue(re.search(r'"this_console", json_true\(\)', MAIN))


if __name__ == "__main__":
    unittest.main()
