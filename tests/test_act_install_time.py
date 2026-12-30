"""The account patch's install time is noted in the session that installs it, before the mode switcher restarts
(2026-12-23: noted one start late, the app took the working game patch off right after a mode switch)."""
import re
import unittest
from pathlib import Path

SOURCE = (Path(__file__).resolve().parents[1] / "source" / "main.c").read_text()


def body(signature: str) -> str:
    start = SOURCE.index(signature + " {")
    return SOURCE[start:SOURCE.index("\n}", start)]


class ActInstallTime(unittest.TestCase):
    def test_noted_right_after_the_patches_go_on(self):
        fixes = body("static void auto_fixes(json_t *state, const SysInfo *info)")
        self.assertLess(fixes.index("auto_fixes_job(&job)"), fixes.index("note_act_installed(state);"))

    def test_a_patch_nimbus_replaced_goes_live(self):
        # noticed before the file is put back, and before live_patches decides whether this start needs it
        fixes = body("static void auto_fixes(json_t *state, const SysInfo *info)")
        self.assertLess(fixes.index("note_act_lost(state);"), fixes.index("live_patches(state, info);"))
        self.assertLess(fixes.index("note_act_lost(state);"), fixes.index("auto_fixes_job(&job)"))
        self.assertIn("proxyless_act_active(state)", body("static void live_patches(json_t *state, const SysInfo *info)"))

    def test_a_replaced_patch_is_not_running(self):

        self.assertIn("!act_lost_this_start(state)", body("static bool proxyless_act_active(json_t *state)"))
        self.assertIn(".active = act_running(state)", body("static void proxyless_switch(json_t *state, const SysInfo *info)"))
        # (that the proxy waits for it: tests/test_proxyless_choice.c)
        # a 3DS already without the proxy keeps its game patch: the next start has everything
        self.assertIn("!keep_game_patch", body("static bool game_patch_off_for_now(json_t *fix, json_t *done)"))

    def test_switcher_installs_before_it_restarts(self):
        switch = body("static void apply_switch(json_t *state, const UiSwitch *sw, const SysInfo *info)")
        self.assertLess(switch.index("auto_fixes(state, info);"), switch.index("APT_HardwareResetAsync();"))

    def test_only_one_place_writes_it(self):
        self.assertEqual(len(re.findall(r'json_object_set_new\(state, "proxyless_installed_at"', SOURCE)), 1)


if __name__ == "__main__":
    unittest.main()
