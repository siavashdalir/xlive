import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
APP = (ROOT / "settings_app.hpp").read_text(encoding="utf-8")
TASKBAR = (ROOT / "taskbar.hpp").read_text(encoding="utf-8")
WM = (ROOT / "xlight.cpp").read_text(encoding="utf-8")


class SettingsWindowLifecycleTests(unittest.TestCase):
    def test_settings_is_explicitly_adopted_by_the_window_manager(self):
        self.assertIn("XCreateWindow(client_dpy_,DefaultRootWindow(client_dpy_)", APP)
        self.assertIn('"_NET_WM_WINDOW_TYPE_NORMAL"', APP)
        self.assertIn("XSetWMProtocols(client_dpy_,win_,&del,1)", APP)
        self.assertIn("wm().manage_client_window(win_)", APP)
        self.assertIn("api.manage_client_window = [](Window w)", WM)
        self.assertNotIn("XMapRaised(client_dpy_,win_)", APP)
        self.assertNotIn("override_redirect", APP)
        self.assertNotIn("XSetTransientForHint", APP)

    def test_outside_click_does_not_dismiss_settings(self):
        self.assertNotIn("dismiss_if_outside", APP)
        self.assertNotIn("dismiss_settings_on_outside_click", TASKBAR)
        self.assertNotIn("dismiss_settings_on_outside_click", WM)

    def test_settings_uses_only_the_window_manager_close_control(self):
        self.assertNotIn("close_rect_", APP)
        self.assertNotIn("close_hover_", APP)
        self.assertIn('"WM_DELETE_WINDOW"', APP)
        self.assertIn("void close_settings()", TASKBAR)

    def test_settings_does_not_take_pointer_or_keyboard_grabs(self):
        self.assertNotIn("XGrabPointer", APP)
        self.assertNotIn("XGrabKeyboard", APP)

    def test_settings_ignores_pointer_and_keyboard_events_from_other_windows(self):
        guard_start = APP.index("switch (ev.type)")
        guard_end = APP.index("// ExplorerWindow events are routed globally", guard_start)
        event_guard = APP[guard_start:guard_end]
        self.assertIn("ev.xmotion.window != win_", event_guard)
        self.assertIn("ev.xbutton.window != win_", event_guard)
        self.assertIn("ev.xkey.window != win_", event_guard)
        self.assertIn("ev.xselectionrequest.owner != win_", event_guard)
        self.assertIn("default: return false", event_guard)

    def test_settings_client_skips_synchronous_passive_button_grab(self):
        self.assertIn('std::strcmp(hint.res_name, "xlight-settings") == 0', WM)
        self.assertIn('if (!is_wm_owned_settings_client(w)) grab_buttons(f);', WM)

    def test_client_clicks_replay_and_alt_drag_reuses_active_grab(self):
        grab_start = WM.index("static void grab_buttons(Frame* f)")
        focus_start = WM.index("static void set_focused(Frame* f, bool on)")
        grab_code = WM[grab_start:focus_start]
        self.assertIn("ButtonPressMask, GrabModeSync, GrabModeAsync", grab_code)
        self.assertIn("ReplayPointer is required here", grab_code)

        drag_start = WM.index("static bool begin_drag(")
        drag_end = WM.index("static void do_drag(", drag_start)
        drag_code = WM[drag_start:drag_end]
        self.assertIn("XChangeActivePointerGrab", drag_code)
        self.assertIn("continue_client_grab", drag_code)
        self.assertIn("XAllowEvents(dpy, AsyncPointer, grab_time)", drag_code)

        self.assertIn("XAllowEvents(dpy, ReplayPointer, e.time)", WM)
        focus_start = WM.index("static void set_focused(Frame* f, bool on)")
        focus_end = WM.index("static void raise_frame(", focus_start)
        self.assertNotIn("grab_buttons(f)", WM[focus_start:focus_end])


    def test_resize_hit_regions_are_outside_the_frame(self):
        start = WM.index("static void sync_resize_handles(Frame* f)")
        end = WM.index("static void destroy_resize_handles(Frame* f)", start)
        resize = WM[start:end]

        expected_outer_rects = (
            "{f->x - hit, f->y + hit, hit, side_h}",
            "{f->x + f->w, f->y + hit, hit, side_h}",
            "{f->x + hit, f->y - hit, side_w, hit}",
            "{f->x + hit, f->y + f->h, side_w, hit}",
            "{f->x - hit, f->y - hit, hit, hit}",
            "{f->x + f->w, f->y - hit, hit, hit}",
            "{f->x - hit, f->y + f->h, hit, hit}",
            "{f->x + f->w, f->y + f->h, hit, hit}",
        )
        for rect in expected_outer_rects:
            with self.subTest(rect=rect):
                self.assertIn(rect, resize)

        self.assertIn("RESIZE_HIT_PX = 8; // invisible resize target outside the window edge", WM)
        self.assertNotIn("{f->x, f->y + hit, hit, side_h}", resize)
        self.assertNotIn("{f->x + hit, f->y, side_w, hit}", resize)


if __name__ == "__main__":
    unittest.main()
