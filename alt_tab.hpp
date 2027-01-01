// alt_tab.hpp - Alt+Tab window switcher popup with window icons & titles.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

#include "sys_utils.hpp"
#include "wm_types.hpp"

class AltTabSwitcher {
    Window win = 0;
    std::unique_ptr<ui::Canvas> cv;
    std::vector<Frame*> list;
    size_t sel = 0;
    bool active = false;
    bool keyboard_grabbed = false;
    int w = 440, h = 100;
    static constexpr int ROW_H = 38;
    static constexpr int PAD = 10;

public:
    bool is_active() const { return active; }

    void begin(bool backwards) {
        auto& api = wm();
        if (!api.frames || api.frames->empty()) return;

        // Build MRU list (or fallback to frames)
        list.clear();
        if (api.mru) {
            for (auto* f : *api.mru) list.push_back(f);
        }
        for (auto* f : *api.frames) {
            if (std::find(list.begin(), list.end(), f) == list.end()) list.push_back(f);
        }
        if (list.empty()) return;

        if (!active) {
            sel = list.size() > 1 ? (backwards ? list.size() - 1 : 1) : 0;
            if (!open_window()) {
                list.clear();
                return;
            }
            active = true;
        } else {
            step_selection(backwards);
        }
    }

    void step_selection(bool backwards) {
        if (!active || list.empty()) return;
        size_t n = list.size();
        sel = backwards ? (sel + n - 1) % n : (sel + 1) % n;
        if (cv) cv->invalidate_all();
    }

    void commit() {
        if (!active) return;
        Frame* target = (sel < list.size()) ? list[sel] : nullptr;
        close();
        if (target && wm().focus_frame) wm().focus_frame(target);
    }

    void cancel() {
        if (!active) return;
        close();
    }

    bool handle_xevent(XEvent& ev) {
        if (!active) return false;
        if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            bool shift = (ev.xkey.state & ShiftMask) != 0;
            if (ks == XK_Tab || ks == XK_ISO_Left_Tab) {
                step_selection(shift || ks == XK_ISO_Left_Tab);
            } else if (ks == XK_Down || ks == XK_Right) {
                step_selection(false);
            } else if (ks == XK_Up || ks == XK_Left) {
                step_selection(true);
            } else if (ks == XK_Return) {
                commit();
            } else if (ks == XK_Escape) {
                cancel();
            }
            return true;
        }
        if (ev.type == KeyRelease) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Alt_L || ks == XK_Alt_R || ks == XK_Meta_L || ks == XK_Meta_R) {
                commit();
            }
            return true;
        }
        if (ev.type == ButtonPress && ev.xbutton.window == win) {
            int idx = (ev.xbutton.y - PAD) / ROW_H;
            if (idx >= 0 && (size_t)idx < list.size()) {
                sel = (size_t)idx;
                commit();
            }
            return true;
        }
        if (ev.type == MotionNotify && ev.xmotion.window == win) {
            int idx = (ev.xmotion.y - PAD) / ROW_H;
            if (idx >= 0 && (size_t)idx < list.size() && (size_t)idx != sel) {
                sel = (size_t)idx;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == Expose && ev.xexpose.window == win && cv) {
            cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        return false;
    }

    void on_frame_removed(Frame* f) {
        if (!active) return;
        auto it = std::find(list.begin(), list.end(), f);
        if (it == list.end()) return;
        list.erase(it);
        if (list.empty()) { cancel(); return; }
        if (sel >= list.size()) sel = list.size() - 1;
        if (cv) cv->invalidate_all();
    }

private:
    bool open_window() {
        auto& api = wm();
        int visible = std::min((int)list.size(), 9);
        w = std::min(460, api.scr_w - 40);
        h = PAD * 2 + visible * ROW_H;
        int x = (api.scr_w - w) / 2;
        int y = (api.scr_h - h) / 2;

        XSetWindowAttributes a;
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | PointerMotionMask;

        win = XCreateWindow(api.dpy, api.root, x, y, (unsigned)w, (unsigned)h, 1,
                            ui::ctx().depth, InputOutput, ui::ctx().vis,
                            CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        set_ewmh_window_type(wm().dpy, win, "_NET_WM_WINDOW_TYPE_DIALOG");

        cv = std::make_unique<ui::Canvas>(win, w, h);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        XMapRaised(api.dpy, win);
        int rc = XGrabKeyboard(api.dpy, api.root, True, GrabModeAsync, GrabModeAsync, CurrentTime);
        if (rc != GrabSuccess) {
            std::fprintf(stderr, "xlight: Alt+Tab keyboard grab failed (status=%d)\n", rc);
            cv.reset();
            XDestroyWindow(api.dpy, win);
            win = 0;
            return false;
        }
        keyboard_grabbed = true;
        XFlush(api.dpy);
        return true;
    }

    void close() {
        active = false;
        if (keyboard_grabbed && wm().dpy) {
            XUngrabKeyboard(wm().dpy, CurrentTime);
            keyboard_grabbed = false;
        }
        cv.reset();
        if (win) { XDestroyWindow(wm().dpy, win); win = 0; }
    }

    void draw(cairo_t* cr) {
        fw::Cairo c(cr);
        ui::set_source(cr, theme::frame_bg);
        cairo_paint(cr);

        int visible = std::min((int)list.size(), 9);
        int start = 0;
        if ((int)sel >= visible) start = (int)sel - visible + 1;

        for (int i = 0; i < visible && start + i < (int)list.size(); i++) {
            size_t idx = (size_t)(start + i);
            Frame* f = list[idx];
            int ry = PAD + i * ROW_H;
            if (idx == sel) {
                c.fill_stroke_rounded_rect(PAD, ry + 2, w - PAD * 2, ROW_H - 4, 6,
                                           theme::title_active, theme::accent, 1.0, 1.0, 0.7);
            }
            std::string title = f->title.empty() ? (f->wm_class.empty() ? "Window" : f->wm_class) : f->title;
            sysutil::draw_app_icon(cr, f->icon, title, PAD + 10, ry + (ROW_H - 22) / 2.0, 22);

            cairo_save(cr);
            cairo_rectangle(cr, PAD + 42, ry, w - PAD * 2 - 52, ROW_H);
            cairo_clip(cr);
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                                   idx == sel ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 13.0);
            cairo_font_extents_t fe; cairo_font_extents(cr, &fe);
            c.set_color(idx == sel ? theme::text_active : theme::text_inactive);
            c.show_text_raw(PAD + 42, ry + (ROW_H + fe.ascent - fe.descent) / 2.0, title);
            cairo_restore(cr);
        }
    }
};