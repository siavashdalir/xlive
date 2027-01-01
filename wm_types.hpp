// wm_types.hpp - Shared WM types, async command runner, and popup/taskbar interfaces.
#pragma once
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <cairo/cairo.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "widgets.hpp"

// ------------------------------------------------------------------ window frame state
struct Frame {
    Window client = 0, frame = 0;
    std::unique_ptr<ui::Canvas> cv;
    ui::Label* label = nullptr;
    ui::IconButton *bmin = nullptr, *bmax = nullptr, *bclose = nullptr;
    int x = 0, y = 0, w = 0, h = 0;
    int th = 30, bw = 0;
    bool client_decorated = false;
    std::array<Window, 8> resize_handles{};
    bool maximized = false, fullscreen = false, iconic = false, focused = false;
    bool skip_taskbar = false;
    Window transient_for = None;
    ui::Rect saved{};
    int ignore_unmap = 0;
    bool input = true, take_focus = false;
    unsigned cur_edges = 0xFF;
    int instance_idx = 0;

    std::string title;
    std::string wm_class;
    cairo_surface_t* icon = nullptr;

    ~Frame() {
        if (icon) { cairo_surface_destroy(icon); icon = nullptr; }
    }
    int cw() const { return w - 2 * bw; }
    int ch() const { return h - th - bw; }
};

// ------------------------------------------------------------------ popup interface
struct PopupBase {
    virtual ~PopupBase() {}
    virtual Window win() const = 0;
    virtual bool is_open() const = 0;
    virtual void close() = 0;
    virtual bool handle_xevent(XEvent& ev) = 0;
};

// Set the EWMH role before mapping an override-redirect surface. Compositors
// use this hint to distinguish menus/tooltips from ordinary windows; without
// it, an override-redirect popup is treated as a normal top-level window.
inline void set_ewmh_window_type(Display* dpy, Window window, const char* type_name) {
    if (!dpy || !window || !type_name || !*type_name) return;
    const Atom property = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    const Atom type = XInternAtom(dpy, type_name, False);
    XChangeProperty(dpy, window, property, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&type), 1);
}

// ------------------------------------------------------------------ non-blocking command runner
struct AsyncTask {
    int fd = -1;
    pid_t pid = -1;
    std::string out;
    std::function<void(const std::string&)> on_done;
    std::function<void(const std::string&)> on_chunk;
};

class AsyncRunner {
    std::vector<AsyncTask> tasks;
public:
    void run(const std::string& cmd, std::function<void(const std::string&)> cb,
             std::function<void(const std::string&)> on_chunk = {}) {
        int pfd[2];
        if (pipe(pfd) != 0) {
            if (cb) cb("Could not create subprocess output pipe.");
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]);
            dup2(pfd[1], STDOUT_FILENO);
            dup2(pfd[1], STDERR_FILENO);
            close(pfd[1]);
            execlp("sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
            _exit(127);
        }
        close(pfd[1]);
        if (pid < 0) {
            close(pfd[0]);
            if (cb) cb("Could not start the subprocess.");
            return;
        }
        fcntl(pfd[0], F_SETFL, fcntl(pfd[0], F_GETFL, 0) | O_NONBLOCK);
        tasks.push_back({pfd[0], pid, "", std::move(cb), std::move(on_chunk)});
    }

    // The bounded stdin overload is used for privileged operations that must
    // receive secrets without placing them in argv, shell text or environment.
    void run(const std::string& cmd, const std::string& stdin_data,
             std::function<void(const std::string&)> cb,
             std::function<void(const std::string&)> on_chunk = {}) {
        if (stdin_data.size() > 4095) { if (cb) cb("Input payload exceeds the secure pipe limit."); return; }
        std::string child_input = stdin_data;
        int pfd[2], input_fd[2];
        if (pipe(pfd) != 0) {
            std::fill(child_input.begin(), child_input.end(), '\0');
            if (cb) cb("Could not create subprocess output pipe.");
            return;
        }
        if (pipe(input_fd) != 0) {
            close(pfd[0]); close(pfd[1]);
            std::fill(child_input.begin(), child_input.end(), '\0');
            if (cb) cb("Could not create subprocess input pipe.");
            return;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]);
            dup2(pfd[1], STDOUT_FILENO);
            dup2(pfd[1], STDERR_FILENO);
            close(pfd[1]);
            size_t offset = 0;
            while (offset < child_input.size()) {
                ssize_t n = write(input_fd[1], child_input.data() + offset, child_input.size() - offset);
                if (n < 0) { if (errno == EINTR) continue; _exit(125); }
                if (n == 0) _exit(125);
                offset += static_cast<size_t>(n);
            }
            char* wipe = child_input.data();
            for (size_t i = 0; i < child_input.size(); ++i) wipe[i] = '\0';
            close(input_fd[1]);
            dup2(input_fd[0], STDIN_FILENO);
            close(input_fd[0]);
            execlp("sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
            _exit(127);
        }
        close(pfd[1]);
        close(input_fd[0]);
        close(input_fd[1]);
        std::fill(child_input.begin(), child_input.end(), '\0');
        if (pid < 0) {
            close(pfd[0]);
            if (cb) cb("Could not start the subprocess.");
            return;
        }
        fcntl(pfd[0], F_SETFL, fcntl(pfd[0], F_GETFL, 0) | O_NONBLOCK);
        tasks.push_back({pfd[0], pid, "", std::move(cb), std::move(on_chunk)});
    }

    void append_pollfds(std::vector<pollfd>& pfds) const {
        for (const auto& t : tasks) pfds.push_back({t.fd, POLLIN, 0});
    }

    void handle_poll() {
        for (size_t i = 0; i < tasks.size();) {
            char buf[2048];
            bool eof = false;
            while (true) {
                ssize_t n = read(tasks[i].fd, buf, sizeof buf);
                if (n > 0) {
                    std::string chunk(buf, (size_t)n);
                    tasks[i].out += chunk;
                    if (tasks[i].on_chunk) tasks[i].on_chunk(chunk);
                }
                else if (n == 0) { eof = true; break; }
                else { if (errno != EAGAIN && errno != EWOULDBLOCK) eof = true; break; }
            }
            if (eof) {
                close(tasks[i].fd);
                waitpid(tasks[i].pid, nullptr, WNOHANG);
                auto cb = std::move(tasks[i].on_done);
                std::string res = std::move(tasks[i].out);
                tasks.erase(tasks.begin() + (long)i);
                if (cb) cb(res);
            } else {
                ++i;
            }
        }
    }
};

// ------------------------------------------------------------------ WM <-> UI bridge
struct WmApi {
    Display* dpy = nullptr;
    Window root = 0;
    int scr_w = 0, scr_h = 0;
    std::vector<Frame*>* frames = nullptr;
    std::vector<Frame*>* mru = nullptr;
    AsyncRunner async;
    PopupBase* active_popup = nullptr;
    bool popup_pointer_grabbed = false;

    std::function<void(Frame*)> focus_frame;
    std::function<void(Frame*)> iconify_frame;
    std::function<void(Frame*)> restore_frame;
    std::function<void(Frame*, bool)> set_maximized_frame;
    std::function<void(Frame*, bool)> set_fullscreen_frame;
    std::function<void(Frame*)> close_frame;
    std::function<void(const std::vector<Frame*>&)> close_frames;
    std::function<void(Frame*)> force_quit_frame;
    std::function<void(const char*)> spawn;
    std::function<void()> update_workarea;
    std::function<void()> restore_wm_focus;
    // Adopt a top-level window created by an in-process UI as a normal WM client.
    // Returns true when the window was successfully framed and mapped.
    std::function<bool(Window)> manage_client_window;
    std::function<void()> reload_wm;
    std::function<ui::Rect(bool for_fullscreen)> get_workarea;

    // Shortcut & desktop control hooks
    std::function<void()> toggle_start_menu;
    std::function<void()> open_settings;
    std::function<void()> focus_launcher;
    std::function<void()> cycle_language;
    std::function<void(int delta)> step_volume;
    std::function<void()> toggle_mute;
    std::function<void()> show_desktop;
    std::function<void(bool right)> snap_focused;
    std::function<void()> close_focused;
    std::function<void()> maximize_focused;
    std::function<void()> minimize_focused;
    std::function<void()> fullscreen_focused;
    std::function<void(bool reverse)> start_alt_tab;
    std::function<void()> quit_wm;
    std::function<void()> reload_shortcuts;
    std::function<void(bool recording)> set_shortcut_recording;

    void open_popup(PopupBase* p, bool take_kbd_focus) {
        if (!p || !p->win() || !p->is_open() || !dpy) return;
        if (active_popup == p) {
            XRaiseWindow(dpy, p->win());
            if (take_kbd_focus)
                XSetInputFocus(dpy, p->win(), RevertToPointerRoot, CurrentTime);
            return;
        }
        if (active_popup) close_popup();

        // owner_events=False routes every pointer event, including outside
        // clicks on Explorer, to the popup so it can reliably release the grab.
        int rc = XGrabPointer(dpy, p->win(), False,
                              ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                              GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        if (rc != GrabSuccess) {
            std::fprintf(stderr, "xlight: popup pointer grab failed (status=%d)\n", rc);
            p->close();
            if (restore_wm_focus) restore_wm_focus();
            return;
        }

        active_popup = p;
        popup_pointer_grabbed = true;
        XRaiseWindow(dpy, p->win());
        if (take_kbd_focus)
            XSetInputFocus(dpy, p->win(), RevertToPointerRoot, CurrentTime);
        XFlush(dpy);
    }

    void close_popup(PopupBase* p = nullptr) {
        if (!active_popup) return;
        if (p && active_popup != p) return;
        PopupBase* cur = active_popup;
        active_popup = nullptr;
        if (popup_pointer_grabbed) {
            XUngrabPointer(dpy, CurrentTime);
            popup_pointer_grabbed = false;
        }
        if (cur->is_open()) cur->close();
        if (restore_wm_focus) restore_wm_focus();
    }

    void release_input_grabs() {
        if (!dpy) return;
        if (active_popup) close_popup();
        XUngrabPointer(dpy, CurrentTime);
        XUngrabKeyboard(dpy, CurrentTime);
        XUngrabServer(dpy);
        popup_pointer_grabbed = false;
        XSync(dpy, False);
    }
};

inline WmApi& wm() { static WmApi api; return api; }
