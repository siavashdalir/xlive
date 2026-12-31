import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")
PICOM_TEMPLATE = (ROOT / "picom.conf").read_text(encoding="utf-8")


class GraphicsMakefileTests(unittest.TestCase):
    def test_picom_auto_selection_requires_active_hardware_glx_validation(self):
        start = MAKEFILE.index("\n$(PICOM_GENERATED):")
        end = MAKEFILE.index("\ninstall-picom-user-conf:", start)
        recipe = MAKEFILE[start:end]
        self.assertIn("DISPLAY:-}", recipe)
        self.assertIn("command -v glxinfo", recipe)
        self.assertIn("command -v timeout", recipe)
        self.assertIn("GLX_RC=$?", recipe)
        self.assertIn('[ "$GLX_RC" -ne 0 ]', recipe)
        self.assertIn("validated hardware direct GLX on active DISPLAY", recipe)
        self.assertIn("active DISPLAY, glxinfo, or timeout unavailable; GLX runtime unvalidated", recipe)
        self.assertNotIn("proprietary nvidia driver bound", recipe)
        self.assertNotIn("HAS_NV_PROP", recipe)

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
