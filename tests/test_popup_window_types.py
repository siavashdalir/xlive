import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class PopupWindowTypeTests(unittest.TestCase):
    def source(self, name):
        return (ROOT / name).read_text(encoding="utf-8")

    def test_shared_helper_sets_the_ewmh_window_type_atom(self):
        source = self.source("wm_types.hpp")
        self.assertIn('"_NET_WM_WINDOW_TYPE"', source)
        self.assertIn("XChangeProperty(dpy, window, property, XA_ATOM, 32, PropModeReplace", source)

    def test_picom_disables_animations_for_non_normal_window_types(self):
        source = self.source("picom.conf")
        self.assertIn('match = "window_type != \'normal\'";', source)
        self.assertIn('{ triggers = ["open", "close", "show", "hide"]; duration = 0; }', source)

    def assert_window_type_before_map(self, path, variable, display, window_type):
        source = self.source(path)
        create = source.find(f"{variable} = XCreateWindow(")
        prop = source.find(f'set_ewmh_window_type({display}, {variable}, "{window_type}");', create)
        mapped = source.find("XMapRaised", prop)
        self.assertGreaterEqual(create, 0, f"{path}: missing creation of {variable}")
        self.assertGreater(prop, create, f"{path}: {variable} has no EWMH window type")
        self.assertGreater(mapped, prop, f"{path}: {variable} is mapped before its EWMH type is assigned")

    def test_start_and_taskbar_menu_surfaces_are_typed(self):
        specs = (
            ("start_menu.hpp", "w_", "api.dpy", "_NET_WM_WINDOW_TYPE_POPUP_MENU"),
            ("popup_task_item.hpp", "win_id", "api.dpy", "_NET_WM_WINDOW_TYPE_POPUP_MENU"),
            ("popup_task_group.hpp", "win_id", "api.dpy", "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU"),
            ("popup_task_actions.hpp", "win_id", "api.dpy", "_NET_WM_WINDOW_TYPE_POPUP_MENU"),
        )
        for spec in specs:
            with self.subTest(spec=spec):
                self.assert_window_type_before_map(*spec)

    def test_taskbar_provider_popups_and_tooltip_are_typed(self):
        for path in ("popup_bluetooth.hpp", "popup_lang.hpp", "popup_network.hpp", "popup_volume.hpp"):
            with self.subTest(path=path):
                self.assert_window_type_before_map(path, "w_", "api.dpy", "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU")
        self.assert_window_type_before_map("taskbar.hpp", "tip_win", "wm().dpy", "_NET_WM_WINDOW_TYPE_TOOLTIP")

    def test_taskbar_and_secondary_popup_surfaces_are_typed(self):
        self.assert_window_type_before_map("taskbar.hpp", "win", "api.dpy", "_NET_WM_WINDOW_TYPE_DOCK")
        self.assert_window_type_before_map("alt_tab.hpp", "win", "api.dpy", "_NET_WM_WINDOW_TYPE_DIALOG")
        source = self.source("popup_explorer_ctx.hpp")
        self.assertIn('set_ewmh_window_type(wm().dpy, win_, "_NET_WM_WINDOW_TYPE_POPUP_MENU");', source)
        self.assertIn('set_ewmh_window_type(wm().dpy, sub_win_, "_NET_WM_WINDOW_TYPE_POPUP_MENU");', source)
        self.assertEqual(source.count('set_ewmh_window_type(wm().dpy, win_, "_NET_WM_WINDOW_TYPE_POPUP_MENU");'), 1)
        self.assertEqual(source.count('set_ewmh_window_type(wm().dpy, sub_win_, "_NET_WM_WINDOW_TYPE_POPUP_MENU");'), 1)


if __name__ == "__main__":
    unittest.main()
