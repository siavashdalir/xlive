// popup_task_group.hpp - Popup list of all windows belonging to one taskbar app group.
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

class TaskGroupPopup : public PopupBase {
public:
    std::function<void(Frame*)> on_activate;

private:
    static constexpr int POP_W = 390;
    static constexpr int HEADER_H = 40;
    static constexpr int ROW_H = 40;
    static constexpr int MAX_VISIBLE_ROWS = 7;

    Window win_id = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_state = false;
    std::string app_title;
    std::string group_key;
    std::vector<Frame*> frames;
    int scroll_offset = 0;
    int hover_row = -1;
    int visible_rows = 1;
    int list_height = ROW_H;

    int current_height() const {
        return HEADER_H + list_height + 8;
    }

    void update_geometry() {
        visible_rows = std::max(1, std::min((int)frames.size(), MAX_VISIBLE_ROWS));
        list_height = visible_rows * ROW_H;
        scroll_offset = std::clamp(scroll_offset, 0, std::max(0, (int)frames.size() - visible_rows));
        if (!win_id) return;
        int h = current_height();
        XResizeWindow(wm().dpy, win_id, POP_W, (unsigned)h);
        if (cv) {
            cv->resize(POP_W, h);
            cv->invalidate_all();
        }
    }

public:
    ~TaskGroupPopup() override { close(); }

    Window win() const override { return win_id; }
    bool is_open() const override { return open_state; }
    const std::string& key() const { return group_key; }

    void open_at(int anchor_x, int anchor_y, TaskbarSide side,
                 const std::string& title, const std::string& key,
                 const std::vector<Frame*>& group_frames) {
        if (open_state) wm().close_popup(this);
        app_title = title.empty() ? "Application" : title;
        group_key = key;
        frames = group_frames;
        scroll_offset = 0;
        hover_row = -1;
        update_geometry();

        auto& api = wm();
        const int pop_h = current_height();
        const int px = std::clamp(anchor_x - POP_W / 2, 6, std::max(6, api.scr_w - POP_W - 6));
        int py = side == TaskbarSide::Bottom ? anchor_y - pop_h - 6 : anchor_y + 6;
        py = std::clamp(py, 6, std::max(6, api.scr_h - pop_h - 6));

        XSetWindowAttributes a{};
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | LeaveWindowMask | KeyPressMask;
        win_id = XCreateWindow(api.dpy, api.root, px, py, POP_W, (unsigned)pop_h, 1,
                               ui::ctx().depth, InputOutput, ui::ctx().vis,
                               CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        cv = std::make_unique<ui::Canvas>(win_id, POP_W, pop_h);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        open_state = true;
        XMapRaised(api.dpy, win_id);
        wm().open_popup(this, true);
        if (cv) cv->invalidate_all();
    }

    void set_frames(const std::vector<Frame*>& updated) {
        if (!open_state) return;
        frames = updated;
        if (frames.size() <= 1) {
            wm().close_popup(this);
            return;
        }
        update_geometry();
    }

    void close() override {
        if (!open_state && !win_id) return;
        open_state = false;
        cv.reset();
        if (win_id) {
            XDestroyWindow(wm().dpy, win_id);
            win_id = 0;
        }
        frames.clear();
        app_title.clear();
        group_key.clear();
    }

    bool handle_xevent(XEvent& ev) override {
        if (!open_state) return false;
        if (ev.type == Expose && ev.xexpose.window == win_id && cv) {
            cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if (ev.type == LeaveNotify && ev.xcrossing.window == win_id) {
            if (hover_row != -1) {
                hover_row = -1;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == MotionNotify && ev.xmotion.window == win_id) {
            const int y = ev.xmotion.y;
            int row = -1;
            if (y >= HEADER_H && y < HEADER_H + list_height)
                row = (y - HEADER_H) / ROW_H + scroll_offset;
            if (row != hover_row) {
                hover_row = row;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == ButtonPress) {
            if (ev.xbutton.window != win_id || ev.xbutton.x < 0 || ev.xbutton.y < 0 ||
                ev.xbutton.x >= POP_W || ev.xbutton.y >= current_height()) {
                wm().close_popup(this);
                return true;
            }
            if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                const int delta = ev.xbutton.button == Button4 ? -1 : 1;
                scroll_offset = std::clamp(scroll_offset + delta, 0,
                                           std::max(0, (int)frames.size() - visible_rows));
                if (cv) cv->invalidate_all();
                return true;
            }
            if (ev.xbutton.button != Button1) return true;
            const int y = ev.xbutton.y;
            if (y >= HEADER_H && y < HEADER_H + list_height) {
                const int index = (y - HEADER_H) / ROW_H + scroll_offset;
                if (index >= 0 && index < (int)frames.size()) {
                    Frame* chosen = frames[(size_t)index];
                    wm().close_popup(this);
                    if (on_activate) on_activate(chosen);
                    return true;
                }
            }
            return true;
        }
        if (ev.type == KeyPress) {
            if (XLookupKeysym(&ev.xkey, 0) == XK_Escape) {
                wm().close_popup(this);
                return true;
            }
        }
        return false;
    }

private:
    void draw(cairo_t* cr) {
        fw::Cairo c(cr);
        c.fill_rect(0, 0, POP_W, current_height(), theme::frame_bg);
        c.text_ellipsized_raw(14, 4, POP_W - 112, HEADER_H - 8, app_title, 14.0,
                              theme::text_active, true);
        c.text(POP_W - 98, 25, std::to_string(frames.size()), 12.0,
               theme::active_tokens().text_secondary, true);

        const int end = std::min((int)frames.size(), scroll_offset + visible_rows);
        for (int index = scroll_offset; index < end; ++index) {
            const int row = index - scroll_offset;
            const int y = HEADER_H + row * ROW_H;
            if (hover_row == index)
                c.fill_rounded_rect(6, y + 1, POP_W - 12, ROW_H - 2, 5.0,
                                    theme::active_tokens().surface_hover);
            Frame* frame = frames[(size_t)index];
            if (frame && frame->icon && cairo_surface_status(frame->icon) == CAIRO_STATUS_SUCCESS) {
                constexpr int icon_size = 24;
                const int iw = cairo_image_surface_get_width(frame->icon);
                const int ih = cairo_image_surface_get_height(frame->icon);
                if (iw > 0 && ih > 0) {
                    cairo_save(cr);
                    cairo_translate(cr, 16, y + (ROW_H - icon_size) / 2);
                    cairo_scale(cr, (double)icon_size / iw, (double)icon_size / ih);
                    cairo_set_source_surface(cr, frame->icon, 0, 0);
                    cairo_paint(cr);
                    cairo_restore(cr);
                }
            }
            std::string title = frame && !frame->title.empty() ? frame->title : "Untitled window";
            c.text_ellipsized_raw(50, y + 1, POP_W - 66, ROW_H - 2,
                                  title, 13.0, theme::text_active, frame && frame->focused);
        }
        if (frames.size() > (size_t)visible_rows) {
            c.text(POP_W - 108, current_height() - 4, "Scroll for more", 10.5,
                   theme::active_tokens().text_muted, false);
        }
    }
};
