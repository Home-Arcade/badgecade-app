"""Luma's external modules get one repair each time they go off, not one per 3DS (2026-12-23: 7 consoles stayed on 022-5540)."""
import unittest
from pathlib import Path

SOURCE = (Path(__file__).resolve().parents[1] / "source" / "main.c").read_text()
START = SOURCE.index("static void luma_check(json_t *state, const SysInfo *info) {")
CHECK = SOURCE[START:SOURCE.index("\n}", START)]
START = SOURCE.index("static bool luma_external_fix(json_t *state, const SysInfo *info) {")
FIX = SOURCE[START:SOURCE.index("\n}", START)]


def repairs(starts, marked=False):
    """What luma_check does over starts of (running, file) settings; a repair writes the file, live from the next start."""
    done = []
    marked = marked == 2  # the "true" of 3.1.5 and older does not count
    for running, in_file in starts:
        if running:
            marked = False
        fix = not in_file and not marked
        marked = marked or fix
        done.append(fix)
    return done


class ExternalRepair(unittest.TestCase):
    def test_mark_is_cleared_only_by_a_start_with_them_running_and_before_the_repair(self):
        clear = CHECK.index('json_object_del(state, "luma_external_restored")')
        self.assertIn("if (info->luma_external_running && json_object_get(state", CHECK[clear - 200:clear])
        self.assertLess(clear, CHECK.index("luma_external_fix(state, info)"))
        self.assertEqual(SOURCE.count('json_object_del(state, "luma_external_restored")'), 1)

    def test_each_time_off_gets_one_repair(self):
        self.assertEqual(repairs([(0, 0), (1, 1), (0, 0), (1, 1)]), [True, False, True, False])

    def test_a_setting_that_never_takes_is_not_written_again_and_again(self):
        self.assertEqual(repairs([(0, 0), (0, 0), (0, 0)]), [True, False, False])

    def test_the_mark_of_an_older_version_does_not_block_the_repair(self):
        """Console 961: repaired by 3.1.5, off again before its first start of 3.1.7."""
        self.assertEqual(repairs([(0, 0), (0, 0)], marked=True), [True, False])
        self.assertEqual(repairs([(0, 0)], marked=2), [False])
        self.assertIn("#define LUMA_EXTERNAL_MARK 2", SOURCE)
        self.assertEqual(FIX.count("!luma_external_repaired(state)"), 2)
        self.assertEqual(FIX.count('"luma_external_restored", json_integer(LUMA_EXTERNAL_MARK)'), 2)
        self.assertNotIn('json_is_true(json_object_get(state, "luma_external_restored"))', SOURCE)

    def test_setup_switches_them_on_after_its_patches_and_before_its_restart(self):
        """127 new consoles, 2026-12: setup's restart came up without them, and 36 got 022-5540 within a day."""
        patches = SOURCE.index("ui_work(setup_fixes_job, &job);")
        fix = SOURCE.index("luma_external_fix(state, &info);")
        self.assertLess(patches, fix)
        self.assertLess(fix, SOURCE.index('log_line("setup: restarting so the new proxy setting is used'))
        # Luma started from CTRNAND copies the setting from info: it must know the new one
        self.assertLess(SOURCE.index("info.luma_external = true;", fix), SOURCE.index("luma_files_sync(state, &info);", fix))
        self.assertNotIn("return", SOURCE[patches:fix])
        self.assertIn("if (have_login && !proxyless_setup) {", SOURCE[fix:fix + 1500])


if __name__ == "__main__":
    unittest.main()
