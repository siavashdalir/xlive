import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
APP = (ROOT / "settings_app.hpp").read_text(encoding="utf-8")
TASKBAR = (ROOT / "taskbar.hpp").read_text(encoding="utf-8")
WM = (ROOT / "xlight.cpp").read_text(encoding="utf-8")


class SettingsWindowLifecycleTests(unittest.TestCase):
    def test_settings_is_a_normal_managed_top_level_window(self):
        self.assertIn("XCreateWindow(client_dpy_,DefaultRootWindow(client_dpy_)", APP)
        self.assertIn('"_NET_WM_WINDOW_TYPE_NORMAL"', APP)
        self.assertIn("XSetWMProtocols(client_dpy_,win_,&del,1)", APP)
        self.assertNotIn("override_redirect", APP)
        self.assertNotIn("XSetTransientForHint", APP)

    def test_outside_click_does_not_dismiss_settings(self):
        self.assertNotIn("dismiss_if_outside", APP)
        self.assertNotIn("dismiss_settings_on_outside_click", TASKBAR)
        self.assertNotIn("dismiss_settings_on_outside_click", WM)

    def test_explicit_close_actions_remain_available(self):
        self.assertIn("close_rect_.contains(x,y)", APP)
        self.assertIn('"WM_DELETE_WINDOW"', APP)
        self.assertIn("void close_settings()", TASKBAR)


if __name__ == "__main__":
    unittest.main()
