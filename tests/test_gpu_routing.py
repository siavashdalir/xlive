import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SYS_UTILS = (ROOT / "sys_utils.hpp").read_text(encoding="utf-8")
START_MENU = (ROOT / "start_menu.hpp").read_text(encoding="utf-8")
TASKBAR = (ROOT / "taskbar.hpp").read_text(encoding="utf-8")
SHORTCUTS = (ROOT / "shortcuts.hpp").read_text(encoding="utf-8")
EXPLORER_OPS = (ROOT / "explorer_ops.hpp").read_text(encoding="utf-8")
WM = (ROOT / "xlight.cpp").read_text(encoding="utf-8")
SETTINGS_UI = (ROOT / "settings_ui.hpp").read_text(encoding="utf-8")
SETTINGS_APP = (ROOT / "settings_app.hpp").read_text(encoding="utf-8")
SETTINGS_GRAPHICS = (ROOT / "settings_graphics.hpp").read_text(encoding="utf-8")
DRIVERS = (ROOT / "settings_drivers.hpp").read_text(encoding="utf-8")
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")
LAUNCHER_CLI = (ROOT / "xlight_gpu_launch.cpp").read_text(encoding="utf-8")


SESSION_COMMON = (ROOT / "xlight-session-common.sh").read_text(encoding="utf-8")


class UniversalGpuRoutingTests(unittest.TestCase):
    def test_desktop_entry_gpu_hints_are_parsed(self):
        self.assertIn("bool prefers_non_default_gpu = false;", SYS_UTILS)
        self.assertIn("PrefersNonDefaultGPU", SYS_UTILS)
        self.assertIn("X-KDE-RunOnDiscreteGpu", SYS_UTILS)

    def test_all_launch_paths_route_through_shared_gpu_policy(self):
        self.assertIn("build_effective_launch_plan(", START_MENU)
        self.assertIn("set_pinned_default(app_id)", START_MENU)
        self.assertIn("wrap_shell_command_with_gpu_launcher(item.exec)", TASKBAR)
        self.assertIn('wrap_argv_with_gpu_launcher({"xdg-open", "https://"})', SHORTCUTS)
        self.assertIn("wrap_shell_command_with_gpu_launcher(e.command)", SHORTCUTS)
        self.assertIn('wrap_argv_with_gpu_launcher({"xdg-open", path})', EXPLORER_OPS)
        self.assertIn("wrap_shell_command_with_gpu_launcher(inner)", EXPLORER_OPS)
        self.assertIn("wrap_argv_with_gpu_launcher({term})", EXPLORER_OPS)

    def test_global_session_gpu_sync_keeps_wm_process_isolated(self):
        self.assertIn("gpu_cache.refresh_local();", WM)
        self.assertIn("ensure_auto_gpu_preferences(", WM)
        self.assertIn("sync_environment_d_file(", WM)
        self.assertIn("build_dbus_systemd_sync_command(", WM)
        self.assertIn("--sync-session", SESSION_COMMON)
        self.assertIn("--sync-session", LAUNCHER_CLI)
        self.assertIn("--print-session-env", LAUNCHER_CLI)
        self.assertIn("ensure_auto_gpu_preferences(", LAUNCHER_CLI)
        self.assertNotIn("setenv(\"DRI_PRIME\"", WM)
        self.assertNotIn("setenv(\"__NV_PRIME_RENDER_OFFLOAD\"", WM)

    def test_settings_graphics_page_is_wired(self):
        self.assertIn("Page::Graphics", SETTINGS_UI)
        self.assertIn("graphics_panel.draw(", SETTINGS_UI)
        self.assertIn('{"Graphics & GPU"', SETTINGS_APP)
        self.assertIn("Global session GPU policy", SETTINGS_GRAPHICS)
        self.assertIn("sync_environment_d_file(", SETTINGS_GRAPHICS)
        self.assertIn("Per-application GPU overrides", SETTINGS_GRAPHICS)
        self.assertIn("Close & relaunch single-instance apps", SETTINGS_GRAPHICS)

    def test_cli_wrapper_and_makefile_targets_are_wired(self):
        self.assertIn("--explain", LAUNCHER_CLI)
        self.assertIn("resolve_default_desktop_for_target", LAUNCHER_CLI)
        self.assertIn("xlight-gpu-launch:", MAKEFILE)
        self.assertIn("install -Dm755 xlight-gpu-launch /usr/local/bin/xlight-gpu-launch", MAKEFILE)
        self.assertIn("gpu_launcher.hpp", MAKEFILE)
        self.assertIn("settings_graphics.hpp", MAKEFILE)

    def test_no_hardcoded_intel_pci_device_id_table_remains(self):
        self.assertNotIn("0042|0046|0102", DRIVERS)
        self.assertNotIn("intel_legacy_gpu", DRIVERS)


if __name__ == "__main__":
    unittest.main()