"""Regression checks for global Luma settings and the ACT patch migration."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "client-app" / "badgecade-setup" / "source"


def load_proxyless_fixes():
    spec = importlib.util.spec_from_file_location("badgecade_proxyless_fixes", ROOT / "tools" / "proxyless_fixes.py")
    assert spec and spec.loader
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class LumaModuleSafetyTest(unittest.TestCase):
    def test_badgecade_setup_only_enables_game_patching(self):
        source = (SOURCE / "sys.c").read_text()
        start = source.index("bool sys_luma_enable(void)")
        body = source[start:source.index("\n}", start) + 2]
        self.assertIn('luma_write_setting("enable_game_patching", 1,', body)
        self.assertNotIn("enable_external_firm_and_modules", body)

    def test_proxyless_keeps_proxy_when_external_modules_are_off(self):
        source = (SOURCE / "main.c").read_text()
        start = source.index("static bool proxyless_complete(")
        body = source[start:source.index("\n}", start) + 2]
        self.assertIn("if (!info->luma_external_running && !(livepatch_ready() && info->luma_external))", body)
        self.assertIn("keeping the proxy enabled", body)

    def test_scribblelit_does_not_silently_enable_external_modules(self):
        source = (SOURCE / "sl_core.c").read_text()
        start = source.index("static void luma_allow_patches(void)")
        body = source[start:source.index("\n}", start) + 2]
        self.assertIn('luma_set_on(text, "enable_game_patching")', body)
        self.assertNotIn("enable_external_firm_and_modules", body)
        self.assertIn("loads every /luma/sysmodules patch", source)

    def test_never_offers_to_turn_external_modules_off_and_restores_them(self):
        # turning external modules off stopped Nimbus's account patch (022-5540)
        source = (SOURCE / "main.c").read_text()
        start = source.index("static bool luma_external_fix(")
        body = source[start:source.index("\n}", source.index("static void luma_check(")) + 2]
        self.assertNotIn("sys_luma_external_disable()", body)
        self.assertNotIn("Turn off external module loading?", body)
        self.assertIn("/luma/config.ini.badgecade-external-modules-backup", body)
        self.assertIn("sys_luma_external_enable()", body)
        sys_source = (SOURCE / "sys.c").read_text()
        enable = sys_source[sys_source.index("bool sys_luma_external_enable(void)"):]
        self.assertIn('luma_write_setting("enable_external_firm_and_modules", 1,', enable[:400])

    def test_external_module_disable_only_changes_that_luma_key(self):
        source = (SOURCE / "sys.c").read_text()
        start = source.index("bool sys_luma_external_disable(void)")
        body = source[start:source.index("\n}", start) + 2]
        self.assertIn('luma_write_setting("enable_external_firm_and_modules", 0,', body)
        writer = source[source.index("static bool luma_write_setting("):source.index("bool sys_luma_enable(void)")]
        self.assertIn("backup_sd", writer)
        self.assertIn("rename(aside, \"sdmc:/luma/config.ini\")", writer)
        self.assertIn("keep_backup ? \"sdmc:/luma/config.ini.badgecade-writing\" : backup_fs", writer)
        self.assertIn("config.ini.badgecade-external-modules-backup", source)
        self.assertIn("config.ini.badgecade-game-patching-backup", source)
        self.assertIn("Never overwrite an earlier backup", writer)

    def test_new_app_uses_version_gated_manifest(self):
        source = (SOURCE / "setup.h").read_text()
        self.assertIn('MANIFEST_URL "https://badgecade.com/app/setup-v2.json"', source)


class ActPatchMigrationTest(unittest.TestCase):
    def test_generated_act_fix_backs_up_exact_existing_patch(self):
        fixes, _ = load_proxyless_fixes().fixes()
        act = next(f for f in fixes if f["id"] == "proxyless-account")
        self.assertEqual(act["install"][0], {
            "type": "move",
            "from": "/luma/sysmodules/0004013000003802.ips",
            "to": "/luma/sysmodules/0004013000003802.ips.badgecade-original",
        })
        self.assertEqual(act["remove"][-1], {
            "type": "move",
            "from": "/luma/sysmodules/0004013000003802.ips.badgecade-original",
            "to": "/luma/sysmodules/0004013000003802.ips",
        })

    def test_move_step_with_nothing_to_move_is_not_an_error(self):
        # players saw "can't safely move /3ds/juxt-prod.pem ..." on consoles without that file
        source = (SOURCE / "setup.c").read_text()
        start = source.index('!strcmp(type, "move")')
        body = source[start:source.index("rename(path, to)", start)]
        self.assertNotIn("can't safely move", body)
        self.assertIn("if (!source_exists || destination_exists) return true;", body)

    def test_upgrade_restores_old_recipe_records_before_original_file_move(self):
        source = (SOURCE / "main.c").read_text()
        start = source.index("static void take_out_old_bytes(")
        body = source[start:source.index("\n}", start) + 2]
        self.assertIn('!strcmp(type, "ips_remove")', body)
        self.assertIn('preserving_original && !strcmp(type, "ips_add")', body)
        self.assertIn("strstr(to, \".badgecade-original\")", body)


if __name__ == "__main__":
    unittest.main()
