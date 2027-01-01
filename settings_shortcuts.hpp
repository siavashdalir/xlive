// settings_shortcuts.hpp - Interactive Shortcuts & Extra Keys/Mouse Buttons settings panel.
#pragma once
#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "framework.hpp"
#include "shortcuts.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class ShortcutsPanel {
public:
    std::function<void()> on_redraw;

    ShortcutsPanel() {
        search_box.set_placeholder("Filter shortcuts...");
        search_box.on_redraw = [this]() { redraw(); };
        search_box.on_change = [this](const std::string&) {
            scroll_y = 0;
            rebuild_filter();
            redraw();
        };

        edit_name_box.set_placeholder("Shortcut name (e.g. Music)");
        edit_name_box.on_redraw = [this]() { redraw(); };
        edit_cmd_box.set_placeholder("Shell command (e.g. spotify)");
        edit_cmd_box.on_redraw = [this]() { redraw(); };
        edit_cmd_box.on_submit = [this](const std::string&) { save_editor(); };
    }

    void reset() {
        stop_recording();
        editing_idx = -1;
        adding_custom = false;
        edit_name_box.set_focused(false);
        edit_cmd_box.set_focused(false);
        search_box.set_focused(false);
        hover_code = -1;
        scroll_y = 0;
        status_msg = "Click a shortcut pill to bind key, media key, or mouse button";
        rebuild_filter();
    }

    bool is_recording() const { return rec_idx >= 0; }

    bool handle_xevent(Window win, XEvent& ev) {
        if (ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear) {
            if (search_box.handle_xevent(wm().dpy, win, ev)) return true;
            if (editing_active() && edit_name_box.handle_xevent(wm().dpy, win, ev)) return true;
            if (editing_active() && edit_cmd_box.handle_xevent(wm().dpy, win, ev)) return true;
            return false;
        }

        if (rec_idx >= 0) {
            if (ev.type == KeyPress) {
                on_record_key_press(ev.xkey);
                return true;
            }
            if (ev.type == KeyRelease) {
                on_record_key_release(ev.xkey);
                return true;
            }
            if (ev.type == ButtonPress) {
                on_record_button_press(ev.xbutton);
                return true;
            }
            if (ev.type == ButtonRelease) return true;
            if (ev.type == MotionNotify) return true;
        }

        if (ev.type == KeyPress) {
            if (editing_active()) {
                if (edit_name_box.is_focused() && edit_name_box.handle_xevent(wm().dpy, win, ev)) return true;
                if (edit_cmd_box.is_focused() && edit_cmd_box.handle_xevent(wm().dpy, win, ev)) return true;
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                if (ks == XK_Escape) { cancel_editor(); return true; }
            }
            if (search_box.is_focused() && search_box.handle_xevent(wm().dpy, win, ev)) return true;
            return false;
        }

        if (ev.type == MotionNotify && ev.xmotion.window == win) {
            if (search_box.handle_xevent(wm().dpy, win, ev)) return true;
            if (editing_active()) {
                if (edit_name_box.handle_xevent(wm().dpy, win, ev)) return true;
                if (edit_cmd_box.handle_xevent(wm().dpy, win, ev)) return true;
            }
            return on_motion(ev.xmotion.x, ev.xmotion.y);
        }

        if (ev.type == ButtonRelease && ev.xbutton.window == win) {
            if (search_box.handle_xevent(wm().dpy, win, ev)) return true;
            if (editing_active()) {
                if (edit_name_box.handle_xevent(wm().dpy, win, ev)) return true;
                if (edit_cmd_box.handle_xevent(wm().dpy, win, ev)) return true;
            }
            return false;
        }

        if (ev.type == ButtonPress && ev.xbutton.window == win) {
            int x = ev.xbutton.x, y = ev.xbutton.y;
            if (fw::copy_text_on_right_click(wm().dpy, win, ev, status_rect_, status_msg,
                    [this]() { status_msg = "copied to clipboard"; redraw(); })) return true;
            if (search_box.rect().contains(x, y)) {
                edit_name_box.set_focused(false);
                edit_cmd_box.set_focused(false);
                return search_box.handle_xevent(wm().dpy, win, ev);
            }
            if (editing_active()) {
                if (adding_custom && edit_name_box.rect().contains(x, y)) {
                    search_box.set_focused(false);
                    edit_cmd_box.set_focused(false);
                    return edit_name_box.handle_xevent(wm().dpy, win, ev);
                }
                if (edit_cmd_box.rect().contains(x, y)) {
                    search_box.set_focused(false);
                    edit_name_box.set_focused(false);
                    return edit_cmd_box.handle_xevent(wm().dpy, win, ev);
                }
            }
            if (ev.xbutton.button == Button1) {
                search_box.set_focused(false);
                edit_name_box.set_focused(false);
                edit_cmd_box.set_focused(false);
            }
            if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) && r_list.contains(x, y)) {
                int max_s = std::max(0, (int)filtered.size() * ROW_H - r_list.h);
                scroll_y = std::clamp(scroll_y + (ev.xbutton.button == Button4 ? -36 : 36), 0, max_s);
                redraw();
                return true;
            }
            if (ev.xbutton.button == Button1) return on_click(x, y);
        }
        return false;
    }

    bool on_motion(int x, int y) {
        int nh = hit_test(x, y);
        if (nh != hover_code) {
            hover_code = nh;
            redraw();
            return true;
        }
        return false;
    }

    void draw(cairo_t* cr, int w, int h) {
        fw::Cairo c(cr);
        const char* cats[7] = {"All", "System", "Window", "Lang", "Media", "Apps", "Custom"};
        int cx = 14, cy = 54, cw_total = w - 28;
        int chip_w = (cw_total - 6 * 4) / 7;
        for (int i = 0; i < 7; i++) {
            r_cats[i] = {cx + i * (chip_w + 4), cy, chip_w, 24};
            bool act = (cat_idx == i);
            bool hov = (hover_code == 10 + i);
            c.fill_rounded_rect(r_cats[i].x, r_cats[i].y, r_cats[i].w, r_cats[i].h, 5,
                                act ? theme::accent : (hov ? theme::btn_neutral : ui::Color::hex(0x191B22)));
            const std::string shown = lang::translate(cats[i]);
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                                   act ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 10.5);
            cairo_text_extents_t te; cairo_text_extents(cr, shown.c_str(), &te);
            c.set_color(act ? ui::Color::hex(0x0D1117) : (hov ? theme::text_active : theme::text_inactive));
            c.show_text_raw(r_cats[i].x + (r_cats[i].w - te.width) / 2.0, r_cats[i].y + 16, shown);
        }

        search_box.set_rect({14, 84, w - 28, 28});
        search_box.draw(cr);

        int list_top = 118;
        int editor_h = editing_active() ? (adding_custom ? 104 : 70) : 0;
        int bottom_bar_h = 68;
        int list_h = std::max(80, h - list_top - editor_h - bottom_bar_h);

        r_list = {14, list_top, w - 28, list_h};
        c.fill_stroke_rounded_rect(r_list.x, r_list.y, r_list.w, r_list.h, 7,
                                   ui::Color::hex(0x161820), theme::border_inactive, 1.0);

        const auto& all = shortcuts::manager().items();
        row_rects.assign(filtered.size(), RowRects{});

        cairo_save(cr);
        cairo_rectangle(cr, r_list.x + 2, r_list.y + 2, r_list.w - 4, r_list.h - 4);
        cairo_clip(cr);

        if (filtered.empty()) {
            c.text(r_list.x + 14, r_list.y + 28, "No matching shortcuts", 11.5, theme::text_inactive, false);
        }

        for (size_t fi = 0; fi < filtered.size(); fi++) {
            int idx = filtered[fi];
            const auto& ent = all[(size_t)idx];
            int ry = r_list.y + 4 + (int)fi * ROW_H - scroll_y;
            if (ry + ROW_H < r_list.y || ry > r_list.y + r_list.h) continue;

            ui::Rect row_r = {r_list.x + 4, ry, r_list.w - 12, ROW_H - 4};
            c.fill_rounded_rect(row_r.x, row_r.y, row_r.w, row_r.h, 6, ui::Color::hex(0x1C1F29));

            int rx_right = row_r.x + row_r.w - 6;
            if (ent.is_custom) {
                ui::Rect r_del = {rx_right - 18, row_r.y + 5, 18, 18};
                row_rects[fi].del = r_del;
                c.fill_rounded_rect(r_del.x, r_del.y, r_del.w, r_del.h, 4,
                                    hover_code == 4000 + (int)fi ? theme::btn_close : ui::Color::hex(0x282C38));
                c.text(r_del.x + 5, r_del.y + 13, "x", 10.5, theme::text_active, true);
                rx_right -= 22;
            }
            if (ent.has_command) {
                ui::Rect r_cmd = {rx_right - 34, row_r.y + 5, 34, 18};
                row_rects[fi].cmd = r_cmd;
                bool act_e = (!adding_custom && editing_idx == idx);
                c.fill_rounded_rect(r_cmd.x, r_cmd.y, r_cmd.w, r_cmd.h, 4,
                                    act_e ? theme::accent
                                          : (hover_code == 3000 + (int)fi ? theme::btn_neutral : ui::Color::hex(0x262936)));
                c.text(r_cmd.x + 6, r_cmd.y + 13, "Cmd", 9.5,
                       act_e ? ui::Color::hex(0x0D1117) : theme::text_inactive, true);
                rx_right -= 38;
            }

            c.text(row_r.x + 8, row_r.y + 16, ent.name, 11.5, theme::text_active, true);
            c.text(row_r.x + 8, row_r.y + 30, ent.category + (ent.has_command ? ("  \xE2\x80\xA2  " + ent.command) : ""),
                   9.5, theme::text_inactive, false);

            int pill_y = row_r.y + 26;
            int pill_h = 20;
            int pw_each = (row_r.w - 18) / 2;
            ui::Rect r_p1 = {row_r.x + 8, pill_y + 4, pw_each, pill_h};
            ui::Rect r_p2 = {row_r.x + 12 + pw_each, pill_y + 4, pw_each, pill_h};
            row_rects[fi].p1 = r_p1;
            row_rects[fi].p2 = r_p2;

            draw_binding_pill(cr, r_p1, ent.primary, rec_idx == idx && rec_slot == 0,
                              hover_code == 1000 + (int)fi, row_rects[fi].c1);
            draw_binding_pill(cr, r_p2, ent.secondary, rec_idx == idx && rec_slot == 1,
                              hover_code == 2000 + (int)fi, row_rects[fi].c2);
        }

        int total_h = (int)filtered.size() * ROW_H + 8;
        if (total_h > r_list.h) {
            double ratio = (double)r_list.h / total_h;
            double th = std::max(20.0, r_list.h * ratio);
            double ty = r_list.y + (r_list.h - th) * ((double)scroll_y / (total_h - r_list.h));
            c.fill_rounded_rect(r_list.x + r_list.w - 6, ty + 2, 3.5, th - 4, 2, theme::btn_neutral);
        }
        cairo_restore(cr);

        int cur_y = list_top + list_h + 6;
        if (editing_active()) {
            c.fill_stroke_rounded_rect(14, cur_y, w - 28, editor_h - 6, 7,
                                       ui::Color::hex(0x1B1E28), theme::accent, 1.0);
            int ey = cur_y + 6;
            if (adding_custom) {
                edit_name_box.set_rect({22, ey, w - 44, 26});
                edit_name_box.draw(cr);
                ey += 32;
            }
            edit_cmd_box.set_rect({22, ey, w - 148, 26});
            edit_cmd_box.draw(cr);
            r_ed_save = {w - 120, ey, 48, 26};
            r_ed_cancel = {w - 68, ey, 46, 26};
            c.fill_rounded_rect(r_ed_save.x, r_ed_save.y, r_ed_save.w, r_ed_save.h, 5, theme::accent);
            c.text(r_ed_save.x + 9, r_ed_save.y + 17, "Save", 11.0, ui::Color::hex(0x0D1117), true);
            c.fill_rounded_rect(r_ed_cancel.x, r_ed_cancel.y, r_ed_cancel.w, r_ed_cancel.h, 5, theme::btn_neutral);
            c.text(r_ed_cancel.x + 6, r_ed_cancel.y + 17, "Cancel", 10.5, theme::text_active, false);
            cur_y += editor_h;
        }

        int bw = (w - 36) / 2;
        r_add_custom = {14, cur_y, bw, 26};
        r_reset_def  = {22 + bw, cur_y, bw, 26};
        c.fill_rounded_rect(r_add_custom.x, r_add_custom.y, r_add_custom.w, r_add_custom.h, 6,
                            hover_code == 50 ? theme::btn_neutral : ui::Color::hex(0x232734));
        c.text(r_add_custom.x + 28, r_add_custom.y + 17, "+ Add Custom Shortcut", 11.0, theme::text_active, true);

        c.fill_rounded_rect(r_reset_def.x, r_reset_def.y, r_reset_def.w, r_reset_def.h, 6,
                            hover_code == 51 ? theme::btn_neutral : ui::Color::hex(0x232734));
        c.text(r_reset_def.x + 36, r_reset_def.y + 17, "Reset to Defaults", 11.0, theme::text_inactive, false);

        status_rect_ = {14, h - 34, w - 28, 24};
        c.fill_rounded_rect(status_rect_.x, status_rect_.y, status_rect_.w, status_rect_.h, 5, ui::Color::hex(0x13151B));
        cairo_save(cr);
        cairo_rectangle(cr, 20, h - 34, w - 40, 24);
        cairo_clip(cr);
        c.text(22, h - 18, status_msg, 10.5, rec_idx >= 0 ? theme::accent : theme::text_inactive, false);
        cairo_restore(cr);
    }

private:
    static constexpr int ROW_H = 56;
    struct RowRects { ui::Rect p1{}, p2{}, c1{}, c2{}, cmd{}, del{}; };

    int cat_idx = 0;
    int scroll_y = 0;
    int hover_code = -1;
    std::vector<int> filtered;
    std::vector<RowRects> row_rects;

    fw::InputBox search_box, edit_name_box, edit_cmd_box;
    int editing_idx = -1;
    bool adding_custom = false;

    int rec_idx = -1, rec_slot = -1;
    bool rec_mod_pending = false;
    unsigned int rec_mod_kc = 0;
    shortcuts::Trigger rec_mod_trig{};
    std::string status_msg = "Click a shortcut pill to bind key, media key, or mouse button";
    ui::Rect status_rect_{};

    ui::Rect r_cats[7]{}, r_list{}, r_add_custom{}, r_reset_def{}, r_ed_save{}, r_ed_cancel{};

    void redraw() { if (on_redraw) on_redraw(); }
    bool editing_active() const { return adding_custom || editing_idx >= 0; }

    void rebuild_filter() {
        filtered.clear();
        static const char* cat_names[7] = {"", "System", "Window", "Language", "Media", "Apps", "Custom"};
        std::string q = sysutil::lower_str(sysutil::trim(search_box.text()));
        const auto& all = shortcuts::manager().items();
        for (int i = 0; i < (int)all.size(); i++) {
            const auto& e = all[(size_t)i];
            if (cat_idx > 0 && e.category != cat_names[cat_idx]) continue;
            if (!q.empty()) {
                if (sysutil::lower_str(e.name).find(q) == std::string::npos &&
                    sysutil::lower_str(e.category).find(q) == std::string::npos &&
                    sysutil::lower_str(shortcuts::format_trigger(e.primary)).find(q) == std::string::npos &&
                    sysutil::lower_str(shortcuts::format_trigger(e.secondary)).find(q) == std::string::npos)
                    continue;
            }
            filtered.push_back(i);
        }
    }

    void start_recording(int idx, int slot) {
        rec_idx = idx;
        rec_slot = slot;
        rec_mod_pending = false;
        rec_mod_kc = 0;
        status_msg = "Press any key, media key, or mouse button (Esc cancels)...";
        if (wm().set_shortcut_recording) wm().set_shortcut_recording(true);
        redraw();
    }

    void stop_recording() {
        bool was = (rec_idx >= 0);
        rec_idx = -1;
        rec_slot = -1;
        rec_mod_pending = false;
        rec_mod_kc = 0;
        if (was && wm().set_shortcut_recording) wm().set_shortcut_recording(false);
    }

    void commit_trigger(const shortcuts::Trigger& t) {
        if (rec_idx < 0) return;
        if (shortcuts::is_unsafe_mouse_trigger(t)) {
            status_msg = "Left/Right click alone requires a modifier (e.g. Alt+Click)";
            stop_recording();
            redraw();
            return;
        }
        auto& mgr = shortcuts::manager();
        int conflict = mgr.find_conflict(t, rec_idx, rec_slot);
        std::string extra;
        if (conflict >= 0) {
            auto& ce = mgr.items_mut()[(size_t)conflict];
            if (ce.primary == t) ce.primary = {};
            if (ce.secondary == t) ce.secondary = {};
            extra = " (reassigned from " + ce.name + ")";
        }
        auto& target = mgr.items_mut()[(size_t)rec_idx];
        if (rec_slot == 0) target.primary = t;
        else target.secondary = t;
        mgr.save();
        status_msg = "Bound " + target.name + " to " + shortcuts::format_trigger(t) + extra;
        stop_recording();
        if (wm().reload_shortcuts) wm().reload_shortcuts();
        redraw();
    }

    void on_record_key_press(XKeyEvent& e) {
        if (!shortcuts::valid_x11_keycode(e.keycode)) return;
        const unsigned int mods = shortcuts::normalize_mods(e.state);
        const KeySym modifier_ks = shortcuts::modifier_keysym_for_keycode(wm().dpy, e.keycode);
        const KeySym ks = modifier_ks != NoSymbol
            ? modifier_ks : shortcuts::keycode_to_sym(wm().dpy, e.keycode);
        if (ks == XK_Escape && mods == 0) {
            status_msg = "Cancelled";
            stop_recording();
            redraw();
            return;
        }
        if (modifier_ks != NoSymbol) {
            rec_mod_pending = true;
            rec_mod_kc = e.keycode;
            rec_mod_trig = {shortcuts::TriggerKind::Key, mods, modifier_ks, 0, e.keycode};
            return;
        }
        rec_mod_pending = false;
        // Keep the physical keycode so a shortcut recorded in Persian (or any
        // other active group) remains bound to the same physical key later.
        commit_trigger({shortcuts::TriggerKind::Key, mods, ks, 0, e.keycode});
    }

    void on_record_key_release(XKeyEvent& e) {
        if (rec_mod_pending && e.keycode == rec_mod_kc) {
            rec_mod_pending = false;
            commit_trigger(rec_mod_trig);
        }
    }

    void on_record_button_press(XButtonEvent& e) {
        rec_mod_pending = false;
        unsigned int mods = shortcuts::normalize_mods(e.state);
        if (mods == 0 && e.button == Button1) {
            status_msg = "Cancelled (use modifier or side/middle mouse button to bind)";
            stop_recording();
            redraw();
            return;
        }
        commit_trigger({shortcuts::TriggerKind::Mouse, mods, NoSymbol, e.button});
    }

    void save_editor() {
        auto& mgr = shortcuts::manager();
        std::string cmd = sysutil::trim(edit_cmd_box.text());
        if (adding_custom) {
            std::string nm = sysutil::trim(edit_name_box.text());
            if (!cmd.empty()) {
                int nidx = mgr.add_custom(nm, cmd);
                mgr.save();
                cat_idx = 0;
                rebuild_filter();
                status_msg = "Added custom shortcut: " + mgr.items()[(size_t)nidx].name;
            }
        } else if (editing_idx >= 0 && editing_idx < (int)mgr.items().size()) {
            mgr.items_mut()[(size_t)editing_idx].command = cmd;
            mgr.save();
            status_msg = "Updated command for " + mgr.items()[(size_t)editing_idx].name;
        }
        cancel_editor();
    }

    void cancel_editor() {
        adding_custom = false;
        editing_idx = -1;
        edit_name_box.set_focused(false);
        edit_cmd_box.set_focused(false);
        redraw();
    }

    int hit_test(int x, int y) const {
        for (int i = 0; i < 7; i++) if (r_cats[i].contains(x, y)) return 10 + i;
        if (r_add_custom.contains(x, y)) return 50;
        if (r_reset_def.contains(x, y)) return 51;
        if (r_list.contains(x, y)) {
            for (size_t fi = 0; fi < row_rects.size(); fi++) {
                const auto& rr = row_rects[fi];
                if (rr.del.w > 0 && rr.del.contains(x, y)) return 4000 + (int)fi;
                if (rr.cmd.w > 0 && rr.cmd.contains(x, y)) return 3000 + (int)fi;
                if (rr.c1.w > 0 && rr.c1.contains(x, y)) return 5000 + (int)fi;
                if (rr.c2.w > 0 && rr.c2.contains(x, y)) return 6000 + (int)fi;
                if (rr.p1.contains(x, y)) return 1000 + (int)fi;
                if (rr.p2.contains(x, y)) return 2000 + (int)fi;
            }
        }
        return -1;
    }

    bool on_click(int x, int y) {
        if (editing_active()) {
            if (r_ed_save.contains(x, y)) { save_editor(); return true; }
            if (r_ed_cancel.contains(x, y)) { cancel_editor(); return true; }
        }
        int h = hit_test(x, y);
        if (h >= 10 && h <= 16) {
            cat_idx = h - 10;
            scroll_y = 0;
            rebuild_filter();
            redraw();
            return true;
        }
        if (h == 50) {
            editing_idx = -1;
            adding_custom = true;
            edit_name_box.set_text("", false);
            edit_cmd_box.set_text("", false);
            edit_name_box.set_focused(true);
            redraw();
            return true;
        }
        if (h == 51) {
            shortcuts::manager().reset_defaults();
            shortcuts::manager().save();
            if (wm().reload_shortcuts) wm().reload_shortcuts();
            rebuild_filter();
            status_msg = "Restored all default shortcuts";
            redraw();
            return true;
        }
        auto clear_slot = [&](int fi, int slot) {
            if (fi < 0 || fi >= (int)filtered.size()) return;
            int idx = filtered[(size_t)fi];
            auto& e = shortcuts::manager().items_mut()[(size_t)idx];
            if (slot == 0) e.primary = {};
            else e.secondary = {};
            shortcuts::manager().save();
            if (wm().reload_shortcuts) wm().reload_shortcuts();
            status_msg = "Cleared binding for " + e.name;
            redraw();
        };
        if (h >= 5000 && h < 6000) { clear_slot(h - 5000, 0); return true; }
        if (h >= 6000 && h < 7000) { clear_slot(h - 6000, 1); return true; }
        if (h >= 1000 && h < 2000) {
            int fi = h - 1000;
            if (fi < (int)filtered.size()) start_recording(filtered[(size_t)fi], 0);
            return true;
        }
        if (h >= 2000 && h < 3000) {
            int fi = h - 2000;
            if (fi < (int)filtered.size()) start_recording(filtered[(size_t)fi], 1);
            return true;
        }
        if (h >= 3000 && h < 4000) {
            int fi = h - 3000;
            if (fi < (int)filtered.size()) {
                int idx = filtered[(size_t)fi];
                adding_custom = false;
                editing_idx = idx;
                edit_cmd_box.set_text(shortcuts::manager().items()[(size_t)idx].command, true);
                edit_cmd_box.set_focused(true);
                redraw();
            }
            return true;
        }
        if (h >= 4000 && h < 5000) {
            int fi = h - 4000;
            if (fi < (int)filtered.size()) {
                int idx = filtered[(size_t)fi];
                shortcuts::manager().remove_custom(idx);
                shortcuts::manager().save();
                if (wm().reload_shortcuts) wm().reload_shortcuts();
                editing_idx = -1;
                rebuild_filter();
                status_msg = "Removed custom shortcut";
                redraw();
            }
            return true;
        }
        return false;
    }

    void draw_binding_pill(cairo_t* cr, const ui::Rect& r, const shortcuts::Trigger& t,
                           bool recording, bool hov, ui::Rect& out_clear) const {
        fw::Cairo c(cr);
        bool bound = !t.empty();
        ui::Color bg = recording ? ui::Color::hex(0x283854)
                                 : (hov ? theme::btn_neutral : (bound ? ui::Color::hex(0x252936) : ui::Color::hex(0x161820)));
        c.fill_stroke_rounded_rect(r.x, r.y, r.w, r.h, 4, bg,
                                   recording ? theme::accent : theme::border_inactive, recording ? 1.4 : 0.8);

        std::string txt = recording ? "Press key..." : (bound ? shortcuts::format_trigger(t) : "+ Bind");
        int text_w = bound && !recording ? (r.w - 22) : (r.w - 8);
        cairo_save(cr);
        cairo_rectangle(cr, r.x + 4, r.y, std::max(0, text_w), r.h);
        cairo_clip(cr);
        c.text(r.x + 6, r.y + 14, txt, 10.0,
               recording ? theme::accent : (bound ? theme::text_active : theme::text_inactive),
               recording || bound);
        cairo_restore(cr);

        if (bound && !recording) {
            out_clear = {r.x + r.w - 17, r.y + 2, 15, r.h - 4};
            c.text(out_clear.x + 4, r.y + 13.5, "x", 9.5, theme::text_inactive, false);
        } else {
            out_clear = {};
        }
    }
};