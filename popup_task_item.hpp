// popup_task_item.hpp - Context/properties menu for taskbar items and empty taskbar space:
// Optional "Copy file location", Pin/Unpin with editable fw::InputBox, and Save/Cancel icons.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cctype>
#include <functional>
#include <memory>
#include <string>

#include "framework.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class TaskItemPopup : public PopupBase {
public:
    std::function<void(const std::string&)> on_copy;
    std::function<void(const std::string&)> on_pin;
    std::function<void()>                   on_unpin;
    std::function<void(const std::string&)> on_save_exec;

private:
    static constexpr int POP_W         = 368;
    static constexpr int POP_H_FULL    = 88;
    static constexpr int POP_H_COMPACT = 48;

    Window win_id = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_state = false;

    bool show_copy = true;
    bool pinned_mode = false;
    std::string exe_path;
    std::string orig_cmd;

    fw::InputBox cmd_input;

    ui::Rect r_copy{}, r_pin{}, r_input{}, r_tick{}, r_cancel{};
    int hover_ctrl = -1; // 0:copy 1:pin/unpin 2:input 3:tick 4:cancel

public:
    ~TaskItemPopup() override { close(); }

    Window win() const override { return win_id; }
    bool is_open() const override { return open_state; }

    void open_at(int anchor_x, int anchor_y, TaskbarSide side,
                 bool is_pinned, const std::string& exec_file_path,
                 const std::string& current_cmd, bool show_copy_option = true) {
        if (open_state) close();

        show_copy = show_copy_option;
        pinned_mode = is_pinned;
        exe_path = exec_file_path;
        orig_cmd = current_cmd;
        hover_ctrl = -1;

        cmd_input.set_placeholder("Command...");
        cmd_input.set_text(current_cmd, true);
        cmd_input.set_focused(true);
        cmd_input.on_change = [this](const std::string&) {
            compute_layout();
            if (cv) cv->invalidate_all();
        };
        cmd_input.on_submit = [this](const std::string& val) {
            if (has_pending_edit()) {
                orig_cmd = val;
                if (on_save_exec) on_save_exec(val);
                compute_layout();
                if (cv) cv->invalidate_all();
            } else if (!show_copy && !pinned_mode) {
                if (!trimmed_copy(val).empty()) {
                    if (on_pin) on_pin(val);
                    wm().close_popup();
                }
            }
        };
        cmd_input.on_redraw = [this]() {
            if (cv) cv->invalidate_all();
        };

        auto& api = wm();
        int pop_h = current_height();
        int px = std::clamp(anchor_x - POP_W / 2, 6, std::max(6, api.scr_w - POP_W - 6));
        int py = (side == TaskbarSide::Bottom) ? (anchor_y - pop_h - 6) : (anchor_y + 6);
        py = std::clamp(py, 6, std::max(6, api.scr_h - pop_h - 6));

        XSetWindowAttributes a;
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | LeaveWindowMask | KeyPressMask;

        win_id = XCreateWindow(api.dpy, api.root, px, py, POP_W, (unsigned)pop_h, 1,
                               ui::ctx().depth, InputOutput, ui::ctx().vis,
                               CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        set_ewmh_window_type(api.dpy, win_id, "_NET_WM_WINDOW_TYPE_POPUP_MENU");
        cv = std::make_unique<ui::Canvas>(win_id, POP_W, pop_h);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };

        open_state = true;
        compute_layout();
        XMapRaised(api.dpy, win_id);
        wm().open_popup(this, true);
        if (cv) cv->invalidate_all();
    }

    void close() override {
        if (!open_state && !win_id) return;
        open_state = false;
        cv.reset();
        if (win_id) {
            XDestroyWindow(wm().dpy, win_id);
            win_id = 0;
        }
    }

    bool handle_xevent(XEvent& ev) override {
        if (!open_state) return false;

        if (ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear) {
            return cmd_input.handle_xevent(wm().dpy, win_id, ev);
        }
        if (ev.type == Expose && ev.xexpose.window == win_id && cv) {
            cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if (ev.type == LeaveNotify && ev.xcrossing.window == win_id) {
            if (hover_ctrl != -1) {
                hover_ctrl = -1;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == MotionNotify && ev.xmotion.window == win_id) {
            cmd_input.handle_xevent(wm().dpy, win_id, ev);
            int nh = hit_test(ev.xmotion.x, ev.xmotion.y);
            if (nh != hover_ctrl) {
                hover_ctrl = nh;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == ButtonPress) {
            if (ev.xbutton.window != win_id ||
                ev.xbutton.x < 0 || ev.xbutton.y < 0 ||
                ev.xbutton.x >= POP_W || ev.xbutton.y >= current_height()) {
                wm().close_popup();
                return true;
            }
            if (cmd_input.handle_xevent(wm().dpy, win_id, ev)) {
                return true;
            }
            if (ev.xbutton.button == Button1) {
                on_click(ev.xbutton.x, ev.xbutton.y);
            }
            return true;
        }
        if (ev.type == ButtonRelease) {
            cmd_input.handle_xevent(wm().dpy, win_id, ev);
            return true;
        }
        if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Escape) {
                wm().close_popup();
                return true;
            }
            cmd_input.handle_xevent(wm().dpy, win_id, ev);
            return true;
        }
        return false;
    }

private:
    int current_height() const {
        return show_copy ? POP_H_FULL : POP_H_COMPACT;
    }

    bool has_pending_edit() const {
        return pinned_mode && (cmd_input.text() != orig_cmd);
    }

    static std::string trimmed_copy(const std::string& s) {
        size_t a = 0;
        while (a < s.size() && std::isspace((unsigned char)s[a])) a++;
        size_t b = s.size();
        while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
        return s.substr(a, b - a);
    }

    void compute_layout() {
        const int pad = 8;
        const int row_h = 32;
        const int gap = 8;

        int r2y = pad;
        if (show_copy) {
            r_copy = {pad, pad, POP_W - 2 * pad, row_h};
            r2y = pad + row_h + gap;
        } else {
            r_copy = {0, 0, 0, 0};
        }

        int pin_w = 68;
        r_pin = {pad, r2y, pin_w, row_h};

        int input_x = r_pin.x + r_pin.w + 6;
        if (has_pending_edit()) {
            const int act_sz = 28;
            const int act_y = r2y + (row_h - act_sz) / 2;
            r_cancel = {POP_W - pad - act_sz, act_y, act_sz, act_sz};
            r_tick   = {r_cancel.x - 4 - act_sz, act_y, act_sz, act_sz};
            r_input  = {input_x, r2y, std::max(60, r_tick.x - 6 - input_x), row_h};
        } else {
            r_tick   = {0, 0, 0, 0};
            r_cancel = {0, 0, 0, 0};
            r_input  = {input_x, r2y, std::max(60, (POP_W - pad) - input_x), row_h};
        }
        cmd_input.set_rect(r_input);
    }

    int hit_test(int x, int y) const {
        if (show_copy && r_copy.contains(x, y)) return 0;
        if (r_pin.contains(x, y)) return 1;
        if (r_input.contains(x, y)) return 2;
        if (has_pending_edit()) {
            if (r_tick.contains(x, y)) return 3;
            if (r_cancel.contains(x, y)) return 4;
        }
        return -1;
    }

    void on_click(int x, int y) {
        int h = hit_test(x, y);
        if (h == 0 && show_copy) {
            if (!exe_path.empty() && on_copy) on_copy(exe_path);
            wm().close_popup();
            return;
        }
        if (h == 1) {
            if (pinned_mode) {
                if (on_unpin) on_unpin();
                wm().close_popup();
            } else {
                std::string cmd = trimmed_copy(cmd_input.text());
                if (cmd.empty()) {
                    cmd_input.set_focused(true);
                    if (cv) cv->invalidate_all();
                    return;
                }
                if (on_pin) on_pin(cmd);
                wm().close_popup();
            }
            return;
        }
        if (h == 3 && has_pending_edit()) {
            orig_cmd = cmd_input.text();
            if (on_save_exec) on_save_exec(orig_cmd);
            compute_layout();
            if (cv) cv->invalidate_all();
            return;
        }
        if (h == 4 && has_pending_edit()) {
            cmd_input.set_text(orig_cmd, true);
            compute_layout();
            if (cv) cv->invalidate_all();
            return;
        }
        cmd_input.set_focused(false);
    }

    void draw(cairo_t* cr) {
        compute_layout();
        fw::Cairo c(cr);

        ui::set_source(cr, theme::frame_bg);
        cairo_paint(cr);

        cairo_font_extents_t fe;

        // 1. Optional Copy file location button
        if (show_copy) {
            bool copy_enabled = !exe_path.empty();
            ui::Color copy_bg = (hover_ctrl == 0 && copy_enabled) ? theme::title_active : ui::Color::hex(0x232632);
            ui::Color copy_fg = copy_enabled ? theme::text_active : theme::text_inactive;
            c.fill_rounded_rect(r_copy.x, r_copy.y, r_copy.w, r_copy.h, 6, copy_bg);

            double ix = r_copy.x + 12, iy = r_copy.y + 9;
            c.stroke_rect(ix + 3.5, iy, 8.5, 10.5, 1.3, copy_fg);
            c.fill_stroke_rounded_rect(ix, iy + 3.5, 8.5, 10.5, 1.0, copy_bg, copy_fg, 1.3);

            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 12.0);
            cairo_font_extents(cr, &fe);
            c.set_color(copy_fg);
            c.show_text(r_copy.x + 32, r_copy.y + (r_copy.h + fe.ascent - fe.descent) / 2.0,
                        copy_enabled ? "Copy file location" : "Copy file location (unavailable)");
        }

        // 2. Pin / Unpin button
        ui::Color pin_bg = (hover_ctrl == 1)
            ? (pinned_mode ? ui::Color::hex(0x3D252C) : ui::Color::hex(0x283650))
            : ui::Color::hex(0x252834);
        c.fill_rounded_rect(r_pin.x, r_pin.y, r_pin.w, r_pin.h, 6, pin_bg);

        const char* pin_lbl = pinned_mode ? "Unpin" : "Pin";
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11.8);
        cairo_font_extents(cr, &fe);
        cairo_text_extents_t te;
        cairo_text_extents(cr, pin_lbl, &te);
        c.set_color(pinned_mode ? ui::Color::hex(0xFCA5A5) : theme::text_active);
        c.show_text(r_pin.x + (r_pin.w - te.width) / 2.0 - te.x_bearing,
                    r_pin.y + (r_pin.h + fe.ascent - fe.descent) / 2.0, pin_lbl);

        // 3. Command input box (via fw::InputBox)
        cmd_input.draw(cr);

        // 4. Green tick & red 45-degree '+' cancel buttons when pinned command is modified
        if (has_pending_edit()) {
            c.fill_rounded_rect(r_tick.x, r_tick.y, r_tick.w, r_tick.h, 6,
                                hover_ctrl == 3 ? ui::Color::hex(0x1E3A2B) : ui::Color::hex(0x1A2B23));

            double tcx = r_tick.x + r_tick.w / 2.0;
            double tcy = r_tick.y + r_tick.h / 2.0;
            c.set_color(ui::Color::hex(0x4ADE80));
            cairo_set_line_width(cr, 2.0);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_new_path(cr);
            cairo_move_to(cr, tcx - 5.5, tcy + 0.5);
            cairo_line_to(cr, tcx - 1.5, tcy + 4.5);
            cairo_line_to(cr, tcx + 6.0, tcy - 4.5);
            cairo_stroke(cr);

            c.fill_rounded_rect(r_cancel.x, r_cancel.y, r_cancel.w, r_cancel.h, 6,
                                hover_ctrl == 4 ? ui::Color::hex(0x3F2026) : ui::Color::hex(0x2F1D22));

            double ccx = r_cancel.x + r_cancel.w / 2.0;
            double ccy = r_cancel.y + r_cancel.h / 2.0;
            c.line(ccx - 4.5, ccy - 4.5, ccx + 4.5, ccy + 4.5, 2.0, theme::btn_close, 1.0, CAIRO_LINE_CAP_ROUND);
            c.line(ccx + 4.5, ccy - 4.5, ccx - 4.5, ccy + 4.5, 2.0, theme::btn_close, 1.0, CAIRO_LINE_CAP_ROUND);
        }
    }
};