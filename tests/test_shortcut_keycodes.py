import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHORTCUTS = (ROOT / "shortcuts.hpp").read_text(encoding="utf-8")
SETTINGS_SHORTCUTS = (ROOT / "settings_shortcuts.hpp").read_text(encoding="utf-8")
HANDOUT = (ROOT / "handout.md").read_text(encoding="utf-8")


class ShortcutKeycodeTests(unittest.TestCase):
    def test_default_language_switch_is_alt_right_shift(self):
        self.assertIn(
            'key_trig(Mod1Mask, XK_Shift_R), key_trig(Mod4Mask, XK_space)',
            SHORTCUTS,
        )
        self.assertIn("migrate_language_switch_bindings(dpy)", SHORTCUTS)

    def test_saved_ctrl_shift_language_binding_is_removed_from_both_slots(self):
        self.assertIn("is_ctrl_shift_language_trigger(dpy, entry.primary)", SHORTCUTS)
        self.assertIn("is_ctrl_shift_language_trigger(dpy, entry.secondary)", SHORTCUTS)
        self.assertIn("entry.primary = key_trig(Mod1Mask, XK_Shift_R)", SHORTCUTS)
        self.assertIn("entry.secondary = key_trig(Mod4Mask, XK_space)", SHORTCUTS)
        self.assertIn("if (trigger.mods == ControlMask)", SHORTCUTS)
        self.assertIn("if (trigger.mods == ShiftMask)", SHORTCUTS)
        self.assertIn("trigger.ks == XK_Control_L || trigger.ks == XK_Control_R", SHORTCUTS)
        self.assertIn("trigger.keycode == left_shift || trigger.keycode == right_shift", SHORTCUTS)
        self.assertIn("trigger.keycode == left_control || trigger.keycode == right_control", SHORTCUTS)
        self.assertIn("if (changed) save();", SHORTCUTS)

    def test_ctrl_shift_is_not_grabbed_as_a_modifier_only_shortcut(self):
        self.assertNotIn("Also grab Ctrl when Shift is already held", SHORTCUTS)
        self.assertNotIn("Ctrl+Shift is layout-independent", SHORTCUTS)
        self.assertNotIn(
            "XGrabKey(dpy, ckc, ShiftMask | lk, root, False, GrabModeAsync, GrabModeAsync)",
            SHORTCUTS,
        )

    def test_default_keys_resolve_across_xkb_layout_groups(self):
        self.assertIn("#include <X11/XKBlib.h>", SHORTCUTS)
        self.assertIn("XkbKeycodeToKeysym", SHORTCUTS)
        self.assertIn("group < 4", SHORTCUTS)
        self.assertIn("level < 8", SHORTCUTS)
        self.assertIn("resolve_keycode_for_keysym(dpy, t.ks)", SHORTCUTS)
        self.assertIn('case XK_s: return "AC02";', SHORTCUTS)
        self.assertIn("XkbGetNames(dpy, XkbKeyNamesMask, xkb)", SHORTCUTS)

    def test_trigger_matching_uses_physical_keycode(self):
        self.assertIn("unsigned int keycode = 0;", SHORTCUTS)
        self.assertIn("valid_x11_keycode(unsigned int kc)", SHORTCUTS)
        self.assertIn("static_cast<int>(t.keycode)", SHORTCUTS)
        self.assertIn("static_cast<KeyCode>(kc)", SHORTCUTS)
        self.assertIn(
            "if (keycode && o.keycode) return mods == o.mods && keycode == o.keycode;",
            SHORTCUTS,
        )
        self.assertIn("Trigger cur{TriggerKind::Key, mods, ks, 0, e.keycode};", SHORTCUTS)
        self.assertIn("XGrabKey(dpy, kc, t.mods | lk, root, False", SHORTCUTS)

    def test_recorded_bindings_keep_the_physical_keycode(self):
        self.assertIn(
            "commit_trigger({shortcuts::TriggerKind::Key, mods, ks, 0, e.keycode});",
            SETTINGS_SHORTCUTS,
        )
        self.assertIn('return s + "Keycode" + std::to_string(t.keycode);', SHORTCUTS)
        self.assertIn('llast.rfind("keycode", 0) == 0', SHORTCUTS)

    def test_alt_right_shift_is_detected_in_both_press_orders(self):
        self.assertIn("t.mods == Mod1Mask && (t.ks == XK_Shift_L || t.ks == XK_Shift_R)", SHORTCUTS)
        self.assertIn("mods == ShiftMask && (ks == XK_Alt_L || ks == XK_Alt_R)", SHORTCUTS)
        self.assertIn("Alt+Right Shift", HANDOUT)

    def test_language_switch_keeps_its_existing_secondary_binding(self):
        self.assertIn(
            'key_trig(Mod1Mask, XK_Shift_R), key_trig(Mod4Mask, XK_space)',
            SHORTCUTS,
        )


if __name__ == "__main__":
    unittest.main()
