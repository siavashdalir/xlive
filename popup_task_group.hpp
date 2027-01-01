// popup_task_group.hpp - Flat, scrollable list of windows in one taskbar app group.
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
    static constexpr int POP_W = 420;
    static constexpr int MAX_HEIGHT = 360;
    static constexpr int ROW_H = 48;
    static constexpr int HORIZONTAL_PAD = 14;
    static constexpr int ICON_SIZE = 26;

    Window win_id = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_state = false;
    std::string group_key;
    std::vector<Frame*> frames;
    int scroll_offset = 0;
    int hover_row = -1;
    int visible_rows = 1;
    int list_height = ROW_H;

    int current_height() const { return list_height; }

    void update_geometry() {
        visible_rows = std::max(1, std::min((int)frames.size(), MAX_HEIGHT / ROW_H));
        list_height = std::max(ROW_H, visible_rows * ROW_H);
        scroll_offset = std::clamp(scroll_offset, 0,
                                   std::max(0, (int)frames.size() - visible_rows));
        if (!win_id) return;
        XResizeWindow(wm().dpy, win_id, POP_W, (unsigned)current_height());
        if (cv) {
            cv->resize(POP_W, current_height());
            cv->invalidate_all();
        }
    }

public:
    ~TaskGroupPopup() override { close(); }

    Window win() const override { return win_id; }
    bool is_open() const override { return open_state; }
    const std::string& key() const { return group_key; }

    void open_at(int anchor_x, int anchor_y, TaskbarSide side,
                 const std::string& key, const std::vector<Frame*>& group_frames) {
        if (open_state) wm().close_popup(this);
        group_key = key;
        frames = group_frames;
        scroll_offset = 0;
        hover_row = -1;
        update_geometry();

        auto& api = wm();
        const int pop_h = current_height();
        const int px = std::clamp(anchor_x - POP_W / 2, 6,
                                  std::max(6, api.scr_w - POP_W - 6));
        int py = side == TaskbarSide::Bottom ? anchor_y - pop_h - 6 : anchor_y + 6;
        py = std::clamp(py, 6, std::max(6, api.scr_h - pop_h - 6));

        XSetWindowAttributes a{};
        a.override_redirect = True;
        a.background_pixel = theme::active_tokens().surface_popup.pixel();
        a.border_pixel = theme::active_tokens().border_subtle.pixel();
        a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | LeaveWindowMask | KeyPressMask;
        win_id = XCreateWindow(api.dpy, api.root, px, py, POP_W, (unsigned)pop_h, 1,
                               ui::ctx().depth, InputOutput, ui::ctx().vis,
                               CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        set_ewmh_window_type(api.dpy, win_id, "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU");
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
        if (hover_row >= (int)frames.size()) hover_row = -1;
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
            const int row = y >= 0 && y < list_height
                ? (y / ROW_H) + scroll_offset : -1;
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
            const int index = (ev.xbutton.y / ROW_H) + scroll_offset;
            if (index >= 0 && index < (int)frames.size()) {
                Frame* chosen = frames[(size_t)index];
                wm().close_popup(this);
                if (on_activate) on_activate(chosen);
            }
            return true;
        }
        if (ev.type == KeyPress && XLookupKeysym(&ev.xkey, 0) == XK_Escape) {
            wm().close_popup(this);
            return true;
        }
        return false;
    }

private:
    void draw(cairo_t* cr) {
        fw::Cairo c(cr);
        const auto& tokens = theme::active_tokens();
        c.fill_rect(0, 0, POP_W, current_height(), tokens.surface_popup);

        const int end = std::min((int)frames.size(), scroll_offset + visible_rows);
        for (int index = scroll_offset; index < end; ++index) {
            const int row = index - scroll_offset;
            const int y = row * ROW_H;
            Frame* frame = frames[(size_t)index];
            const bool focused = frame && frame->focused;
            const bool hovered = hover_row == index;

            // Focus and hover are intentionally distinct: the active window
            // retains a quiet selected fill while pointer hover gets a clearer
            // transient surface.
            if (focused)
                c.fill_rect(0, y, POP_W, ROW_H, tokens.surface_selected);
            if (hovered)
                c.fill_rect(0, y, POP_W, ROW_H, tokens.surface_hover);
            if (focused)
                c.fill_rect(0, y + 8, 3, ROW_H - 16, tokens.accent);

            if (frame && frame->icon &&
                cairo_surface_status(frame->icon) == CAIRO_STATUS_SUCCESS) {
                const int iw = cairo_image_surface_get_width(frame->icon);
                const int ih = cairo_image_surface_get_height(frame->icon);
                if (iw > 0 && ih > 0) {
                    cairo_save(cr);
                    cairo_translate(cr, HORIZONTAL_PAD,
                                    y + (ROW_H - ICON_SIZE) / 2);
                    const double scale = (double)ICON_SIZE / std::max(iw, ih);
                    cairo_scale(cr, scale, scale);
                    cairo_set_source_surface(cr, frame->icon, 0, 0);
                    cairo_paint(cr);
                    cairo_restore(cr);
                }
            }

            const std::string title = frame && !frame->title.empty()
                ? frame->title : "Untitled window";
            c.text_ellipsized_raw(HORIZONTAL_PAD + ICON_SIZE + 12, y + 1,
                                  POP_W - (HORIZONTAL_PAD + ICON_SIZE + 12) - 14,
                                  ROW_H - 2, title, 13.0,
                                  tokens.text_primary, focused);

            if (index + 1 < (int)frames.size())
                c.fill_rect(HORIZONTAL_PAD, y + ROW_H - 1,
                            POP_W - HORIZONTAL_PAD * 2, 1, tokens.divider);
        }
    }
};
