import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TASKBAR = (ROOT / "taskbar.hpp").read_text(encoding="utf-8")
GROUP_POPUP = (ROOT / "popup_task_group.hpp").read_text(encoding="utf-8")
ACTIONS_POPUP = (ROOT / "popup_task_actions.hpp").read_text(encoding="utf-8")
FRAMEWORK = (ROOT / "framework.hpp").read_text(encoding="utf-8")
WIDGETS = (ROOT / "widgets.hpp").read_text(encoding="utf-8")
WM = (ROOT / "xlight.cpp").read_text(encoding="utf-8")
WM_TYPES = (ROOT / "wm_types.hpp").read_text(encoding="utf-8")
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")


def body(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:index]
    raise AssertionError(f"unterminated C++ body: {signature}")


class TaskbarGroupingTests(unittest.TestCase):
    def test_same_application_and_transient_windows_share_one_item(self):
        added = body(TASKBAR, "void on_frame_added(Frame* f)")
        removed = body(TASKBAR, "void on_frame_removed(Frame* f)")
        self.assertIn("find_group_by_key(candidate.group_key)", added)
        self.assertIn("candidate.transient_for", added)
        self.assertIn("attach_transient_children", added)
        self.assertIn("candidate_class == group_class", body(TASKBAR, "void attach_transient_children(TaskItem& group)"))
        self.assertIn("item.members.push_back(f)", added)
        self.assertIn("if (!a.name.empty()) it.title = a.name", body(TASKBAR, "void resolve_app_info(TaskItem& it, Frame* f)"))
        self.assertNotIn("candidate.title = f->title", body(TASKBAR, "void on_frame_added(Frame* f)"))
        self.assertNotIn("current->title = f->title", body(TASKBAR, "void on_frame_updated(Frame* f)"))
        self.assertIn("item.members.front()", body(TASKBAR, "void refresh_group(TaskItem& item)"))
        self.assertIn("cairo_surface_t* ic = it.icon", body(TASKBAR, "void draw_item(cairo_t* cr, TaskItem& it"))
        self.assertIn("item.members.erase(member)", removed)
        self.assertIn("item.members.empty() && !item.pinned", removed)

    def test_single_window_uses_normal_taskbar_action_and_multi_window_opens_picker(self):
        release = body(TASKBAR, "void on_button_release(XButtonEvent& e)")
        activate = body(TASKBAR, "void activate_task_frame(Frame* frame)")
        group = body(TASKBAR, "void open_group_popup(int hs, int hi)")
        self.assertIn("members.size() > 1", release)
        self.assertIn("open_group_popup(final_side, final_index)", release)
        self.assertIn("members.size() == 1", release)
        self.assertIn("activate_task_frame(members.front())", release)
        self.assertIn("wm().focus_frame(frame)", activate)
        self.assertIn("wm().iconify_frame(frame)", activate)
        self.assertIn("activate_task_frame(frame)", group)
        self.assertIn("wm().close_popup(this)", GROUP_POPUP)
        self.assertIn("on_activate(chosen)", GROUP_POPUP)

    def test_group_picker_contains_only_window_titles_and_icons(self):
        self.assertNotIn("enum class Action", GROUP_POPUP)
        self.assertNotIn("on_action", GROUP_POPUP)
        self.assertNotIn("Minimize all", GROUP_POPUP)
        self.assertNotIn("Close all", GROUP_POPUP)
        self.assertIn("frame->title", GROUP_POPUP)
        self.assertIn("cairo_set_source_surface(cr, frame->icon", GROUP_POPUP)
        self.assertNotIn("app_title", GROUP_POPUP)
        self.assertNotIn("frames.size()), 12.0", GROUP_POPUP)
        self.assertIn("MAX_HEIGHT = 360", GROUP_POPUP)
        self.assertIn("Button4", GROUP_POPUP)
        self.assertIn("tokens.surface_selected", GROUP_POPUP)
        self.assertIn("tokens.surface_hover", GROUP_POPUP)
        self.assertIn("tokens.divider", GROUP_POPUP)
        self.assertIn("index + 1 < (int)frames.size()", GROUP_POPUP)
        self.assertIn("wm().close_popup(this)", GROUP_POPUP)
        self.assertIn("frames.size() <= 1", GROUP_POPUP)
        self.assertNotIn("group_popup.on_action", TASKBAR)

    def test_context_menu_has_single_and_group_actions(self):
        for action in ("Minimize", "ToggleMaximize", "ToggleFullscreen", "Close", "ForceQuit", "TogglePin", "More"):
            self.assertIn(action, ACTIONS_POPUP)
        self.assertIn("open_actions_popup(hs, hi)", TASKBAR)
        self.assertIn("Close all", ACTIONS_POPUP)
        self.assertIn("Force quit all", ACTIONS_POPUP)
        self.assertIn("wm().close_frames(members)", TASKBAR)
        self.assertIn("all_fullscreen", TASKBAR)
        self.assertIn("Exit full screen", ACTIONS_POPUP)
        self.assertIn("Enter full screen", ACTIONS_POPUP)

    def test_app_side_preference_persists_and_beats_balancing(self):
        self.assertIn("app_side_preferences", TASKBAR)
        self.assertIn("app_side_preference_key", TASKBAR)
        added = body(TASKBAR, "void on_frame_added(Frame* f)")
        self.assertIn("app_side_preferences.find(candidate.group_key)", added)
        self.assertIn("left_items.size() <= right_items.size()", added)
        release = body(TASKBAR, "void on_button_release(XButtonEvent& e)")
        self.assertIn("origin_side != final_side", release)
        self.assertIn("remember_app_side(moved, final_side)", release)
        self.assertIn("app_side_preferences", body(TASKBAR, "void save_config() const"))
        self.assertIn("app_side_preferences", body(TASKBAR, "void load_config()"))

    def test_skip_taskbar_dialogs_are_grouped_instead_of_consuming_slots(self):
        skip = body(WM, "static bool should_skip_taskbar(Window w, Window& transient_for)")
        added = body(TASKBAR, "void on_frame_added(Frame* f)")
        attach = body(TASKBAR, "void attach_transient_children(TaskItem& group)")
        self.assertIn("XGetTransientForHint", skip)
        self.assertIn("A.net_skip_taskbar", skip)
        self.assertIn("A.net_wt_dialog", skip)
        self.assertIn("if (f->skip_taskbar) return", added)
        self.assertIn("candidate_class == group_class", attach)
        self.assertIn("candidate->transient_for == owner->client", attach)

    def test_pango_utf8_renderer_is_shared_by_titles_and_tooltips(self):
        self.assertIn("#include <pango/pangocairo.h>", FRAMEWORK)
        self.assertIn("pango_layout_set_auto_dir(layout, TRUE)", FRAMEWORK)
        self.assertIn("g_utf8_make_valid", FRAMEWORK)
        self.assertIn("pango_layout_set_ellipsize", FRAMEWORK)
        self.assertIn("text_ellipsized_raw", WIDGETS)
        self.assertNotIn("lang::translate(text)", WIDGETS)
        self.assertIn("Xutf8TextPropertyToTextList", WM)
        self.assertIn("A.net_skip_taskbar", WM)
        self.assertIn("should_skip_taskbar", WM)
        self.assertIn("XSetLocaleModifiers", WM)
        self.assertIn("text_ellipsized_raw", TASKBAR)
        self.assertIn("theme::active_tokens().text_scale", FRAMEWORK)
        self.assertIn("CAIRO_HINT_STYLE_FULL", FRAMEWORK)
        self.assertIn("CAIRO_HINT_METRICS_ON", FRAMEWORK)
        self.assertIn("std::round(x), std::round(top)", FRAMEWORK)

    def test_taskbar_vertical_layout_keeps_indicator_and_centers_mini_mode(self):
        draw = body(TASKBAR, "void draw_item(cairo_t* cr, TaskItem& it")
        mini = body(TASKBAR, "void draw_mini_item(cairo_t* cr")
        self.assertIn("r.h - bar_t * 0.5", draw)
        self.assertIn("r.y + r.h - bar_t - (side == TaskbarSide::Top ? 1.0 : 0.0)", draw)
        self.assertIn("r.y + (r.h - bar_t) / 2.0", mini)

    def test_pangocairo_is_a_required_build_dependency(self):
        self.assertIn("PKG_LIBS := x11 cairo pangocairo", MAKEFILE)
        self.assertIn("libpango1.0-dev", MAKEFILE)
        self.assertIn("pango-devel", MAKEFILE)
        self.assertIn("pango-dev", MAKEFILE)
        self.assertIn("xlight-files: ensure-build-deps", MAKEFILE)


if __name__ == "__main__":
    unittest.main()
