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
    enum class Action { MinimizeAll, MaximizeAll, FullscreenAll, CloseAll, ForceQuitAll };
    std::function<void(Frame*)> on_activate;
    std::function<void(Action)> on_action;

private:
    static constexpr int POP_W = 364;
    static constexpr int HEADER_H = 38;
    static constexpr int ROW_H = 32;
    static constexpr int FOOTER_H = 72;
    static constexpr int MAX_VISIBLE_ROWS = 7;

    Window win_id = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_state = false;
    std::string app_title;
    std::string group_key;
    std::vector<Frame*> frames;
    int scroll_offset = 0;
    int hover_row = -1;
    int hover_action = -1;
    int visible_rows = 1;
    int list_height = ROW_H;

    static const char* action_label(Action action) {
        switch (action) {
            case Action::MinimizeAll: return "Minimize all";
            case Action::MaximizeAll: return "Maximize / restore all";
            case Action::FullscreenAll: return "Full screen all";
            case Action::CloseAll: return "Close all";
            case Action::ForceQuitAll: return "Force quit all";
        }
        return "";
    }

    ui::Rect action_rect(int index) const {
        const int col = index % 3;
        const int row = index / 3;
        const int gap = 6;
        const int pad = 8;
        const int width = (POP_W - 2 * pad - 2 * gap) / 3;
        const int y = HEADER_H + list_height + 5 + row * 30;
        return {pad + col * (width + gap), y, width, 26};
    }

    int current_height() const {
        return HEADER_H + list_height + FOOTER_H;
    }

    int hit_action(int x, int y) const {
        for (int i = 0; i < 5; ++i)
            if (action_rect(i).contains(x, y)) return i;
        return -1;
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
        hover_row = hover_action = -1;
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
        update_geometry();
        if (frames.empty()) wm().close_popup(this);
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
            if (hover_row != -1 || hover_action != -1) {
                hover_row = hover_action = -1;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == MotionNotify && ev.xmotion.window == win_id) {
            const int y = ev.xmotion.y;
            int row = -1;
            if (y >= HEADER_H && y < HEADER_H + list_height)
                row = (y - HEADER_H) / ROW_H + scroll_offset;
            const int action = hit_action(ev.xmotion.x, y);
            if (row != hover_row || action != hover_action) {
                hover_row = row;
                hover_action = action;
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
            const int action = hit_action(ev.xbutton.x, y);
            if (action >= 0) {
                const Action chosen = (Action)action;
                wm().close_popup(this);
                if (on_action) on_action(chosen);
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
        c.text_ellipsized_raw(12, 4, POP_W - 110, HEADER_H - 8, app_title, 13.0,
                              theme::text_active, true);
        c.text(POP_W - 92, 24, std::to_string(frames.size()) + " windows", 11.0,
               theme::text_inactive, false);

        const int end = std::min((int)frames.size(), scroll_offset + visible_rows);
        for (int index = scroll_offset; index < end; ++index) {
            const int row = index - scroll_offset;
            const int y = HEADER_H + row * ROW_H;
            if (hover_row == index)
                c.fill_rect(6, y, POP_W - 12, ROW_H, theme::active_tokens().surface_hover);
            Frame* frame = frames[(size_t)index];
            std::string title = frame && !frame->title.empty() ? frame->title : "Untitled window";
            c.text_ellipsized_raw(14, y + 1, POP_W - 110, ROW_H - 2,
                                  title, 11.8, theme::text_active, frame && frame->focused);
            const char* state = !frame ? "" : frame->iconic ? "Minimized"
                                : frame->fullscreen ? "Full screen"
                                : frame->maximized ? "Maximized" : "Open";
            c.text_ellipsized(POP_W - 96, y + 1, 82, ROW_H - 2,
                               state, 10.5, theme::text_inactive, false);
        }

        const Action actions[] = {Action::MinimizeAll, Action::MaximizeAll,
                                  Action::FullscreenAll, Action::CloseAll, Action::ForceQuitAll};
        for (int i = 0; i < 5; ++i) {
            const ui::Rect r = action_rect(i);
            const bool danger = i >= 3;
            const ui::Color bg = hover_action == i
                ? (danger ? ui::Color::hex(0x48262B) : theme::active_tokens().surface_hover)
                : theme::active_tokens().surface_elevated;
            c.fill_rounded_rect(r.x, r.y, r.w, r.h, 5.0, bg);
            c.text_ellipsized(r.x + 4, r.y + 1, r.w - 8, r.h - 2,
                               action_label(actions[i]), 10.2,
                               danger ? ui::Color::hex(0xFCA5A5) : theme::text_active, true);
        }
        if (frames.size() > (size_t)visible_rows) {
            c.text(POP_W - 88, current_height() - 4, "Scroll for more", 9.5,
                   theme::text_inactive, false);
        }
    }
};
