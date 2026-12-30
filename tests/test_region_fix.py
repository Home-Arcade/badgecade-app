"""Region fix for every installed Badge Arcade: MANIFEST=a.json:b.json python3 tests/test_region_fix.py"""
import json, os, unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TITLES = {"USA": "0004000000153500", "EUR": "0004000000153600", "JPN": "0004000000134600"}

LIVE = ["/var/www/html/app/setup.json", "/var/www/html/app/setup-v2.json"]


def lists():
    """The setup files to check: MANIFEST, or else the live ones once they have the 3.1.6 fixes."""
    if "MANIFEST" in os.environ:
        return os.environ["MANIFEST"].split(":")
    if all(Path(p).is_file() and '"shop-serial-check"' in Path(p).read_text() for p in LIVE):
        return LIVE
    raise unittest.SkipTest("no setup files with the 3.1.6 fixes here: run tools/merge_crash_fixes.py OUTDIR and set MANIFEST")


def fits(when, console, games, language):  # the parts of setup_applies these fixes use
    return (when.get("has_game") in games and when.get("console_not") != console and when.get("language", language) == language
            and language not in when.get("language_not", []))


class RegionFix(unittest.TestCase):
    def test_app_knows_the_condition(self):
        self.assertIn('str(when, "has_game")', (ROOT / "source/setup.c").read_text())
        self.assertIn("info->has_game[i] = title_version(MEDIATYPE_SD, GAMES[i].title, &v)", (ROOT / "source/sys.c").read_text())

    def test_exactly_one_file_per_foreign_game(self):
        for path in lists():
            fixes = [f for f in json.loads(Path(path).read_text())["fixes"] if f["id"].startswith("region-fix-")]
            self.assertTrue(all(f.get("auto_if_free") and "auto" not in f and f["when"]["game"] == f["when"]["has_game"] for f in fixes))
            for console in ("USA", "EUR", "JPN", "KOR", "TWN"):
                for games in (["USA"], ["EUR"], ["JPN"], ["JPN", "EUR"], ["USA", "EUR", "JPN"]):
                    for language in ("ja", "en", "fr", "de", "es", "it", "nl", "ko", "zh"):
                        got = [s["path"].split("/")[3] for f in fixes if fits(f["when"], console, games, language) for s in f["install"]]
                        self.assertEqual(sorted(got), sorted(TITLES[g] for g in games if g != console), (console, games, language))


if __name__ == "__main__":
    unittest.main()
