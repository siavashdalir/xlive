import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")
PICOM_TEMPLATE = (ROOT / "picom.conf").read_text(encoding="utf-8")
PICOM_SCRIPT = ROOT / "scripts" / "select-picom-backend.sh"
PICOM_SCRIPT_TEXT = PICOM_SCRIPT.read_text(encoding="utf-8")
SESSION = (ROOT / "xlight-session").read_text(encoding="utf-8")
SESSION_DEV = (ROOT / "xlight-session-dev").read_text(encoding="utf-8")


class GraphicsMakefileTests(unittest.TestCase):
    def test_language_database_generation_avoids_filesystem_rename_and_checks_integrity(self):
        start = MAKEFILE.index("\\nlanguages.sqlite3: language_seed.sql")
        end = MAKEFILE.index("\\n\\n\\nensure-dbus:", start)
        recipe = MAKEFILE[start:end]
        self.assertIn('sqlite3 -bail "$@" < "$<"', recipe)
        self.assertIn('PRAGMA quick_check;', recipe)
        self.assertNotIn("mv ", recipe)
        self.assertNotIn("languages.sqlite3.tmp", recipe)

    def test_picom_auto_selection_requires_active_hardware_glx_validation(self):
        start = MAKEFILE.index("\n$(PICOM_GENERATED):")
        end = MAKEFILE.index("\ninstall-picom-user-conf:", start)
        recipe = MAKEFILE[start:end]
        self.assertIn("scripts/select-picom-backend.sh --print", recipe)
        self.assertIn("DISPLAY:-}", PICOM_SCRIPT_TEXT)
        self.assertIn('[ -c "$node" ]', PICOM_SCRIPT_TEXT)
        self.assertIn("command -v glxinfo", PICOM_SCRIPT_TEXT)
        self.assertIn("command -v timeout", PICOM_SCRIPT_TEXT)
        self.assertIn("glx_rc=$?", PICOM_SCRIPT_TEXT)
        self.assertIn("validated hardware direct GLX on active DISPLAY", PICOM_SCRIPT_TEXT)
        self.assertIn("active DISPLAY, glxinfo, or timeout unavailable; GLX runtime unvalidated", PICOM_SCRIPT_TEXT)
        self.assertIn("XLIGHT_PICOM_KEEP_CONFIG", PICOM_SCRIPT_TEXT)
        self.assertIn('[ -L "$target" ]', PICOM_SCRIPT_TEXT)
        self.assertNotIn("proprietary nvidia driver bound", PICOM_SCRIPT_TEXT)
        self.assertNotIn("HAS_NV_PROP", PICOM_SCRIPT_TEXT)

    def test_session_launchers_apply_runtime_picom_backend_selection(self):
        self.assertIn("/usr/local/lib/xlight/select-picom-backend.sh", MAKEFILE)
        self.assertIn("/usr/local/lib/xlight/select-picom-backend.sh", SESSION)
        self.assertIn("scripts/select-picom-backend.sh", SESSION_DEV)

    def test_picom_selector_script_syntax_and_unvalidated_fallback(self):
        syntax = subprocess.run(
            ["sh", "-n", str(PICOM_SCRIPT)],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
        )
        self.assertEqual(syntax.returncode, 0, syntax.stdout)
        result = subprocess.run(
            ["sh", str(PICOM_SCRIPT), "--print"],
            env={"PATH": "/usr/bin:/bin"},
            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(result.stdout.strip(), "xrender")

    def test_standalone_picom_template_uses_safe_xrender_default(self):
        self.assertIn('backend = "xrender";', PICOM_TEMPLATE)
        self.assertNotIn('backend = "glx";', PICOM_TEMPLATE)

    def test_procps_is_declared_for_pgrep_runtime_detection(self):
        self.assertIn("command -v pgrep >/dev/null 2>&1 || missing=1", MAKEFILE)
        self.assertIn("command -v pgrep >/dev/null 2>&1 && pkg-config --exists", MAKEFILE)
        for package in ("procps libcairo2-dev", "procps-ng cairo", "procps-ng cairo-devel",
                        "procps cairo-devel", "procps cairo-dev"):
            with self.subTest(package=package):
                self.assertIn(package, MAKEFILE)

    def test_picom_generation_recipe_has_valid_shell_syntax(self):
        result = subprocess.run(
            ["make", "-nB", "picom.conf.gen"],
            cwd=ROOT, text=True, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("Selected picom backend", result.stdout)
        syntax = subprocess.run(
            ["sh", "-n"], input=result.stdout, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
        )
        self.assertEqual(syntax.returncode, 0, syntax.stdout + result.stdout)


if __name__ == "__main__":
    unittest.main()
