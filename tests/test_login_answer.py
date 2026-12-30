"""Check everything without internet kept asking for the login (18 players, 12-2026): only a real "no" from the server may."""
import re, subprocess, tempfile, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class LoginAnswer(unittest.TestCase):
    def test_answers(self):
        with tempfile.TemporaryDirectory() as folder:
            subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests/test_login_answer.c"),
                            "-o", folder + "/t"], check=True)
            self.assertIn("PASS", subprocess.run([folder + "/t"], check=True, capture_output=True, text=True).stdout)

    def test_setup_keeps_the_login(self):
        source = (ROOT / "source/main.c").read_text()
        at = source.index("static void setup(json_t *state, bool again) {")
        body = source[at:source.index("\n}\n", at)]
        check = body.index("last_login_answer != LOGIN_NO_ANSWER")
        self.assertLess(check, body.index("get_login(user"))  # before anything asks for a login
        self.assertIn("return;", body[check:body.index("get_login(user")])

    def test_the_server_refuses_with_200(self):
        source = (ROOT.parents[1] / "portal/server.py").read_text()
        at = source.index("def _app_account(")
        body = source[at:source.index("\n    def ", at + 10)]
        for said in re.finditer(r"didn't work\.", body):
            self.assertIn("self._json(200,", body[max(0, said.start() - 220):said.start()])


if __name__ == "__main__":
    unittest.main()
