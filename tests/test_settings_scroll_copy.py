import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FRAMEWORK = (ROOT / "framework.hpp").read_text(encoding="utf-8")
SETTINGS = (ROOT / "settings_ui.hpp").read_text(encoding="utf-8")
CONNECTIVITY = (ROOT / "settings_connectivity.hpp").read_text(encoding="utf-8")
DRIVERS = (ROOT / "settings_drivers.hpp").read_text(encoding="utf-8")
SHORTCUTS = (ROOT / "settings_shortcuts.hpp").read_text(encoding="utf-8")
GRAPHICS = (ROOT / "settings_graphics.hpp").read_text(encoding="utf-8")
NETWORK_POPUP = (ROOT / "popup_network.hpp").read_text(encoding="utf-8")
PRIVILEGE = (ROOT / "privilege.hpp").read_text(encoding="utf-8")
EXPLORER = (ROOT / "file_explorer.hpp").read_text(encoding="utf-8")
LANGUAGE_DB = (ROOT / "language_seed.sql").read_text(encoding="utf-8")


class SettingsScrollAndCopyTests(unittest.TestCase):
    def test_settings_content_uses_bounded_scroll_viewport(self):
        self.assertIn("page_content_height(w, h)", SETTINGS)
        self.assertIn("content_scroll_", SETTINGS)
        self.assertIn("cairo_rectangle(cr, 0, 46, w, std::max(0, h - 46))", SETTINGS)
        self.assertIn("cairo_translate(cr, 0, -content_scroll_)", SETTINGS)
        self.assertIn("content_ev.xbutton.y += content_scroll_", SETTINGS)

    def test_fixed_pages_get_virtual_content_heights(self):
        self.assertIn("case Page::Appearance: return 560;", SETTINGS)
        self.assertIn("case Page::TimeRegion:", SETTINGS)
        self.assertIn("case Page::Network: return 46 + (w < 440 ? 592 : 532);", SETTINGS)
        self.assertIn("case Page::RemoteDesktop: return 46 + (w < 440 ? 524 : 464);", SETTINGS)

    def test_vpn_log_scrolls_and_preserves_full_messages(self):
        self.assertIn("vpn_log_.push_back(message);", CONNECTIVITY)
        self.assertNotIn("line.resize(220)", CONNECTIVITY)
        self.assertIn("log_scroll_", CONNECTIVITY)
        self.assertIn("log_rect_.contains(x, y)", CONNECTIVITY)
        self.assertIn('std::string log_text = "Connection log";', CONNECTIVITY)
        self.assertIn("log_rect_, log_text", CONNECTIVITY)

    def test_right_click_uses_x11_clipboard(self):
        self.assertIn("ev.button != Button3", FRAMEWORK)
        self.assertIn("Clipboard::copy(dpy, owner, text);", FRAMEWORK)

    def test_error_status_and_alert_surfaces_are_copyable(self):
        for source in (CONNECTIVITY, DRIVERS, SHORTCUTS, GRAPHICS, NETWORK_POPUP, PRIVILEGE, EXPLORER):
            with self.subTest(source=source[:40]):
                self.assertIn("copy_text_on_right_click", source)
        self.assertIn("status_copy_text", EXPLORER)
        self.assertIn("cur().load_error", EXPLORER)
        self.assertIn("modal_copy_notice_", EXPLORER)

    def test_copy_notice_has_language_database_entry(self):
        self.assertIn("'copied to clipboard','copied to clipboard'", LANGUAGE_DB)


if __name__ == "__main__":
    unittest.main()
