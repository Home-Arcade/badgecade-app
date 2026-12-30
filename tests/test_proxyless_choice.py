"""BadgeCade off and on again (12-2026: 18 consoles stuck on the proxy): the simulated 3DS, and that the app uses those rules."""
import subprocess, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class ProxylessChoice(unittest.TestCase):
    def test_simulated_3ds(self):
        with tempfile.TemporaryDirectory() as folder:
            subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(ROOT / "source/proxyless_choice.c"),
                            str(ROOT / "tests/test_proxyless_choice.c"), "-o", folder + "/t"], check=True)
            self.assertIn("PASS", subprocess.run([folder + "/t"], check=True, capture_output=True, text=True).stdout)

    def body(self, start):
        source = (ROOT / "source/main.c").read_text()
        at = source.index(start)
        return source[at:source.index("\n}\n", at)]

    def test_the_app_uses_them(self):
        helper = self.body("static void helper(json_t *state, const SysInfo *start_info) {")
        self.assertLess(helper.index("badgecade_recover(state);"), helper.index("apply_and_point_games(state, &info);"))
        self.assertIn("choice_proxy_step(&facts)", self.body("static void proxyless_switch("))
        self.assertIn("choice_at_start(", self.body("static void badgecade_recover("))
        self.assertIn('"proxyless-account")) json_object_del(state, "proxyless_installed_at");', self.body("static void badgecade_back_on(json_t *state) {"))
        move = self.body("static void pretendo_account_move(json_t *state) {")
        self.assertIn("if (badgecade_switched_off(state)) return;", move)
        # nothing in the app turns the proxy on by itself, but for the server ending proxyless
        source = (ROOT / "source/main.c").read_text()
        self.assertEqual(source.count("set_proxy(state, true)"), 1)
        self.assertIn("set_proxy(state, true)", source[source.index("PROXY_BACK_NOT_ALLOWED"):][:200])
        switch = self.body("static void apply_switch(")
        for part in ("choice_switch_changes(", "badgecade_back_on(state);", '"plain_proxy_on", json_true()'):
            self.assertIn(part, switch)
        setup = self.body("static void setup(json_t *state, bool again) {")
        self.assertIn("if (have_login && !again && badgecade_switched_off(state)) {", setup)
        self.assertLess(setup.index("badgecade_back_on(state);"), setup.index("bool restart_now ="))


if __name__ == "__main__":
    unittest.main()
