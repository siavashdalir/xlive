// popup_explorer_ctx.hpp - Retained-mode Cairo context menu with submenus for Xlight File Explorer.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "framework.hpp"
#include "wm_types.hpp"

namespace xfiles {

struct CtxItem {
    std::string label;
    std::string shortcut;
    bool separator = false;
    bool enabled   = true;
    bool has_check = false;
    bool checked   = false;
    std::function<void()> action;
    std::vector<CtxItem>  children;

    static CtxItem sep() {
        CtxItem c;
        c.separator = true;
        return c;
    }
    static CtxItem act(const std::string& lbl, std::function<void()> fn,
                       const std::string& sc = "", bool en = true) {
        CtxItem c;
        c.label = lbl;
        c.shortcut = sc;
        c.action = std::move(fn);
        c.enabled = en;
        return c;
    }
    static CtxItem chk(const std::string& lbl, bool is_chk, std::function<void()> fn,
                       const std::string& sc = "", bool en = true) {
        CtxItem c;
        c.label = lbl;
        c.shortcut = sc;
        c.has_check = true;
        c.checked = is_chk;
        c.action = std::move(fn);
        c.enabled = en;
        return c;
    }
    static CtxItem sub(const std::string& lbl, std::vector<CtxItem> kids, bool en = true) {
        CtxItem c;
        c.label = lbl;
        c.children = std::move(kids);
        c.enabled = en;
        return c;
    }
};

class ExplorerCtxPopup : public PopupBase {
    static constexpr int ITEM_H = 27;
    static constexpr int SEP_H  = 9;
    static constexpr int PAD_Y  = 6;
    static constexpr int PAD_X  = 10;

    Window win_ = 0;
    Window sub_win_ = 0;
    std::unique_ptr<ui::Canvas> cv_;
    std::unique_ptr<ui::Canvas> sub_cv_;

    bool open_ = false;
    bool sub_open_ = false;

    int mx_ = 0, my_ = 0, mw_ = 220, mh_ = 100;
    int sx_ = 0, sy_ = 0, sw_ = 200, sh_ = 100;

    std::vector<CtxItem> items_;
    int hot_idx_ = -1;
    int open_sub_idx_ = -1;
    int sub_hot_idx_ = -1;
    bool in_sub_focus_ = false;

public:
    ~ExplorerCtxPopup() override {
        destroy_windows();
    }

    Window win() const override { return win_; }
    bool is_open() const override { return open_; }

    void open_at(int rx, int ry, std::vector<CtxItem> menu_items) {
        if (menu_items.empty()) return;
        items_ = std::move(menu_items);
        hot_idx_ = -1;
        open_sub_idx_ = -1;
        sub_hot_idx_ = -1;
        sub_open_ = false;
        in_sub_focus_ = false;

        measure_menu(items_, mw_, mh_);
        mx_ = std::clamp(rx, 4, std::max(4, wm().scr_w - mw_ - 4));
        my_ = std::clamp(ry, 4, std::max(4, wm().scr_h - mh_ - 4));

        ensure_main_window();
        XMoveResizeWindow(wm().dpy, win_, mx_, my_, (unsigned)mw_, (unsigned)mh_);
        cv_->resize(mw_, mh_);
        cv_->invalidate_all();

        if (sub_win_ && sub_open_) XUnmapWindow(wm().dpy, sub_win_);
        sub_open_ = false;

        XMapRaised(wm().dpy, win_);
        open_ = true;
        wm().open_popup(this, true);
    }

    void close() override {
        if (!open_) return;
        open_ = false;
        sub_open_ = false;
        hot_idx_ = -1;
        open_sub_idx_ = -1;
        sub_hot_idx_ = -1;
        if (wm().dpy) {
            if (sub_win_) XUnmapWindow(wm().dpy, sub_win_);
            if (win_) XUnmapWindow(wm().dpy, win_);
        }
        items_.clear();
    }

    bool handle_xevent(XEvent& ev) override {
        if (!open_) return false;

        if (ev.type == Expose) {
            if (ev.xexpose.window == win_ && cv_) {
                cv_->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
                return true;
            }
            if (ev.xexpose.window == sub_win_ && sub_cv_ && sub_open_) {
                sub_cv_->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
                return true;
            }
            return false;
        }

        if (ev.type == MotionNotify) {
            int rx = ev.xmotion.x_root;
            int ry = ev.xmotion.y_root;
            if (sub_open_ && in_rect(rx, ry, sx_, sy_, sw_, sh_)) {
                int idx = item_at_y(items_[(size_t)open_sub_idx_].children, ry - sy_);
                if (idx != sub_hot_idx_) {
                    sub_hot_idx_ = idx;
                    if (sub_cv_) sub_cv_->invalidate_all();
                }
                return true;
            }
            if (in_rect(rx, ry, mx_, my_, mw_, mh_)) {
                int idx = item_at_y(items_, ry - my_);
                if (idx != hot_idx_) {
                    hot_idx_ = idx;
                    if (hot_idx_ >= 0 && !items_[(size_t)hot_idx_].children.empty() &&
                        items_[(size_t)hot_idx_].enabled) {
                        open_submenu(hot_idx_);
                    } else if (sub_open_ && idx != open_sub_idx_) {
                        close_submenu();
                    }
                    if (cv_) cv_->invalidate_all();
                }
                return true;
            }
            if (hot_idx_ != -1 && !sub_open_) {
                hot_idx_ = -1;
                if (cv_) cv_->invalidate_all();
            }
            return true;
        }

        if (ev.type == ButtonPress) {
            int rx = ev.xbutton.x_root;
            int ry = ev.xbutton.y_root;
            bool in_main = in_rect(rx, ry, mx_, my_, mw_, mh_);
            bool in_sub  = sub_open_ && in_rect(rx, ry, sx_, sy_, sw_, sh_);
            if (!in_main && !in_sub) {
                wm().close_popup(this);
                return true;
            }
            if (ev.xbutton.button != Button1) return true;

            if (in_sub) {
                int idx = item_at_y(items_[(size_t)open_sub_idx_].children, ry - sy_);
                if (idx >= 0) trigger_item(items_[(size_t)open_sub_idx_].children[(size_t)idx]);
            } else if (in_main) {
                int idx = item_at_y(items_, ry - my_);
                if (idx >= 0) {
                    auto& it = items_[(size_t)idx];
                    if (!it.children.empty() && it.enabled) {
                        open_submenu(idx);
                    } else {
                        trigger_item(it);
                    }
                }
            }
            return true;
        }

        if (ev.type == ButtonRelease) {
            return true;
        }

        if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Escape) {
                if (sub_open_ && in_sub_focus_) {
                    in_sub_focus_ = false;
                    close_submenu();
                } else {
                    wm().close_popup(this);
                }
                return true;
            }
            if (ks == XK_Up || ks == XK_Down) {
                int dir = (ks == XK_Down) ? 1 : -1;
                if (sub_open_ && in_sub_focus_) {
                    const auto& kids = items_[(size_t)open_sub_idx_].children;
                    sub_hot_idx_ = step_index(kids, sub_hot_idx_, dir);
                    if (sub_cv_) sub_cv_->invalidate_all();
                } else {
                    hot_idx_ = step_index(items_, hot_idx_, dir);
                    if (cv_) cv_->invalidate_all();
                }
                return true;
            }
            if (ks == XK_Right) {
                if (hot_idx_ >= 0 && !items_[(size_t)hot_idx_].children.empty() &&
                    items_[(size_t)hot_idx_].enabled) {
                    open_submenu(hot_idx_);
                    in_sub_focus_ = true;
                    sub_hot_idx_ = step_index(items_[(size_t)hot_idx_].children, -1, 1);
                    if (sub_cv_) sub_cv_->invalidate_all();
                }
                return true;
            }
            if (ks == XK_Left) {
                if (sub_open_) {
                    in_sub_focus_ = false;
                    close_submenu();
                }
                return true;
            }
            if (ks == XK_Return || ks == XK_KP_Enter) {
                if (sub_open_ && in_sub_focus_ && sub_hot_idx_ >= 0) {
                    trigger_item(items_[(size_t)open_sub_idx_].children[(size_t)sub_hot_idx_]);
                } else if (hot_idx_ >= 0) {
                    auto& it = items_[(size_t)hot_idx_];
                    if (!it.children.empty() && it.enabled) {
                        open_submenu(hot_idx_);
                        in_sub_focus_ = true;
                        sub_hot_idx_ = step_index(it.children, -1, 1);
                        if (sub_cv_) sub_cv_->invalidate_all();
                    } else {
                        trigger_item(it);
                    }
                }
                return true;
            }
            return true;
        }
        return false;
    }

private:
    static bool in_rect(int px, int py, int rx, int ry, int rw, int rh) {
        return px >= rx && py >= ry && px < rx + rw && py < ry + rh;
    }

    static int step_index(const std::vector<CtxItem>& list, int cur, int dir) {
        if (list.empty()) return -1;
        int n = (int)list.size();
        for (int i = 1; i <= n; i++) {
            int idx = ((cur < 0 ? (dir > 0 ? -1 : 0) : cur) + dir * i + n * 4) % n;
            if (!list[(size_t)idx].separator && list[(size_t)idx].enabled) return idx;
        }
        return cur;
    }

    static int item_y_offset(const std::vector<CtxItem>& list, int target_idx) {
        int y = PAD_Y;
        for (int i = 0; i < target_idx && i < (int)list.size(); i++) {
            y += list[(size_t)i].separator ? SEP_H : ITEM_H;
        }
        return y;
    }

    static int item_at_y(const std::vector<CtxItem>& list, int local_y) {
        int y = PAD_Y;
        for (int i = 0; i < (int)list.size(); i++) {
            int h = list[(size_t)i].separator ? SEP_H : ITEM_H;
            if (local_y >= y && local_y < y + h) {
                return list[(size_t)i].separator ? -1 : i;
            }
            y += h;
        }
        return -1;
    }

    static void measure_menu(const std::vector<CtxItem>& list, int& out_w, int& out_h) {
        cairo_surface_t* tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t* cr = cairo_create(tmp);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 12.5);

        double max_lbl = 90.0;
        double max_sc  = 0.0;
        bool has_sub = false;
        bool has_chk = false;

        for (const auto& it : list) {
            if (it.separator) continue;
            if (it.has_check) has_chk = true;
            if (!it.children.empty()) has_sub = true;
            cairo_text_extents_t te{};
            const std::string shown_label = lang::translate(it.label);
            cairo_text_extents(cr, shown_label.c_str(), &te);
            max_lbl = std::max(max_lbl, te.x_advance);
            if (!it.shortcut.empty()) {
                cairo_set_font_size(cr, 10.5);
                cairo_text_extents(cr, it.shortcut.c_str(), &te);
                max_sc = std::max(max_sc, te.x_advance);
                cairo_set_font_size(cr, 12.5);
            }
        }
        cairo_destroy(cr);
        cairo_surface_destroy(tmp);

        int left_pad = has_chk ? 26 : 14;
        int right_pad = (max_sc > 0 ? (int)max_sc + 22 : 0) + (has_sub ? 22 : 16);
        out_w = std::clamp(left_pad + (int)max_lbl + right_pad, 170, 340);

        int h = PAD_Y * 2;
        for (const auto& it : list) h += it.separator ? SEP_H : ITEM_H;
        out_h = std::max(40, h);
    }

    static void draw_menu(cairo_t* cr, int w, int h, const std::vector<CtxItem>& list, int hot_idx) {
        cairo_font_options_t* fo = cairo_font_options_create();
        cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_SUBPIXEL);
        cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_ON);
        cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_SLIGHT);
        cairo_set_font_options(cr, fo);
        cairo_font_options_destroy(fo);

        fw::Cairo c(cr);
        c.fill_stroke_rounded_rect(0.5, 0.5, w - 1.0, h - 1.0, 8.0,
                                   ui::Color::hex(0x171921), ui::Color::hex(0x3E4354), 1.0);

        bool any_chk = false;
        for (const auto& it : list) if (it.has_check) { any_chk = true; break; }
        int text_x = any_chk ? 26 : 14;

        int y = PAD_Y;
        for (int i = 0; i < (int)list.size(); i++) {
            const auto& it = list[(size_t)i];
            if (it.separator) {
                c.line(10, y + SEP_H / 2.0, w - 10, y + SEP_H / 2.0, 1.0,
                       ui::Color::hex(0x2D303D));
                y += SEP_H;
                continue;
            }
            bool hot = (i == hot_idx && it.enabled);
            if (hot) {
                c.fill_rounded_rect(5, y + 1, w - 10, ITEM_H - 2, 5.0,
                                    theme::accent, 0.24);
            }

            ui::Color fg = it.enabled
                ? (hot ? ui::Color::hex(0xFFFFFF) : ui::Color::hex(0xF0F2F7))
                : ui::Color::hex(0x636775);

            if (it.has_check && it.checked) {
                c.line(10, y + ITEM_H * 0.52, 13.5, y + ITEM_H * 0.68, 1.8, theme::accent, 1.0, CAIRO_LINE_CAP_ROUND);
                c.line(13.5, y + ITEM_H * 0.68, 19.5, y + ITEM_H * 0.34, 1.8, theme::accent, 1.0, CAIRO_LINE_CAP_ROUND);
            }

            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 12.5);
            cairo_font_extents_t fe{};
            cairo_font_extents(cr, &fe);
            double ty = std::round(y + (ITEM_H + fe.ascent - fe.descent) / 2.0);

            c.set_color(fg);
            c.show_text(text_x, ty, it.label);

            if (!it.children.empty()) {
                double ax = w - 14.0;
                double ay = y + ITEM_H / 2.0;
                c.line(ax - 3, ay - 4, ax + 1, ay, 1.5, fg, 0.85, CAIRO_LINE_CAP_ROUND);
                c.line(ax + 1, ay, ax - 3, ay + 4, 1.5, fg, 0.85, CAIRO_LINE_CAP_ROUND);
            } else if (!it.shortcut.empty()) {
                cairo_set_font_size(cr, 10.5);
                cairo_text_extents_t te{};
                cairo_text_extents(cr, it.shortcut.c_str(), &te);
                c.set_color(it.enabled ? ui::Color::hex(0x9BA2B4) : ui::Color::hex(0x525663));
                c.show_text(std::round(w - 12.0 - te.x_advance), ty, it.shortcut);
            }

            y += ITEM_H;
        }
    }

    void trigger_item(const CtxItem& it) {
        if (!it.enabled || !it.action) return;
        auto fn = it.action;
        wm().close_popup(this);
        fn();
    }

    void open_submenu(int parent_idx) {
        if (parent_idx < 0 || parent_idx >= (int)items_.size()) return;
        const auto& kids = items_[(size_t)parent_idx].children;
        if (kids.empty()) return;

        open_sub_idx_ = parent_idx;
        sub_hot_idx_ = -1;
        measure_menu(kids, sw_, sh_);

        int item_top = my_ + item_y_offset(items_, parent_idx) - PAD_Y;
        sx_ = (mx_ + mw_ + sw_ <= wm().scr_w - 4) ? (mx_ + mw_ - 4) : std::max(4, mx_ - sw_ + 4);
        sy_ = std::clamp(item_top, 4, std::max(4, wm().scr_h - sh_ - 4));

        ensure_sub_window();
        XMoveResizeWindow(wm().dpy, sub_win_, sx_, sy_, (unsigned)sw_, (unsigned)sh_);
        sub_cv_->resize(sw_, sh_);
        sub_cv_->invalidate_all();
        XMapRaised(wm().dpy, sub_win_);
        sub_open_ = true;
    }

    void close_submenu() {
        if (!sub_open_) return;
        sub_open_ = false;
        open_sub_idx_ = -1;
        sub_hot_idx_ = -1;
        if (sub_win_ && wm().dpy) XUnmapWindow(wm().dpy, sub_win_);
    }

    void ensure_main_window() {
        if (win_) return;
        XSetWindowAttributes a{};
        a.override_redirect = True;
        a.background_pixel = ui::Color::hex(0x1B1D25).pixel();
        a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask;
        win_ = XCreateWindow(wm().dpy, wm().root, 0, 0, (unsigned)mw_, (unsigned)mh_, 0,
                             ui::ctx().depth, InputOutput, ui::ctx().vis,
                             CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
        set_ewmh_window_type(wm().dpy, win_, "_NET_WM_WINDOW_TYPE_POPUP_MENU");
        set_ewmh_window_type(wm().dpy, win_, "_NET_WM_WINDOW_TYPE_POPUP_MENU");
        cv_ = std::make_unique<ui::Canvas>(win_, mw_, mh_);
        cv_->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas& c) {
            draw_menu(cr, c.w, c.h, items_, hot_idx_);
        };
    }

    void ensure_sub_window() {
        if (sub_win_) return;
        XSetWindowAttributes a{};
        a.override_redirect = True;
        a.background_pixel = ui::Color::hex(0x1B1D25).pixel();
        a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask;
        sub_win_ = XCreateWindow(wm().dpy, wm().root, 0, 0, (unsigned)sw_, (unsigned)sh_, 0,
                                 ui::ctx().depth, InputOutput, ui::ctx().vis,
                                 CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
        set_ewmh_window_type(wm().dpy, sub_win_, "_NET_WM_WINDOW_TYPE_POPUP_MENU");
        set_ewmh_window_type(wm().dpy, sub_win_, "_NET_WM_WINDOW_TYPE_POPUP_MENU");
        sub_cv_ = std::make_unique<ui::Canvas>(sub_win_, sw_, sh_);
        sub_cv_->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas& c) {
            if (open_sub_idx_ >= 0 && open_sub_idx_ < (int)items_.size()) {
                draw_menu(cr, c.w, c.h, items_[(size_t)open_sub_idx_].children, sub_hot_idx_);
            }
        };
    }

    void destroy_windows() {
        sub_cv_.reset();
        cv_.reset();
        if (wm().dpy) {
            if (sub_win_) { XDestroyWindow(wm().dpy, sub_win_); sub_win_ = 0; }
            if (win_) { XDestroyWindow(wm().dpy, win_); win_ = 0; }
        }
    }
};

} // namespace xfiles
