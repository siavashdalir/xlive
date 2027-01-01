// xlight.cpp - a very small reparenting window manager with an animation engine & taskbar.
//
//   single thread - one poll() on the X socket + async command fds + animation timeout
//   idle   : blocks in poll(), 0% CPU
//   active : ~60fps only while something is animating
//
// Layers: anim.hpp -> ui.hpp -> widgets.hpp -> wm_types.hpp -> sys_utils/shortcuts/alt_tab/taskbar -> xlight.cpp

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <algorithm>
#include <array>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <climits>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits.h>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "alt_tab.hpp"
#include "file_explorer.hpp"
#include "gpu_launcher.hpp"
#include "shortcuts.hpp"
#include "taskbar.hpp"
#include "widgets.hpp"
#include "wm_types.hpp"
#include "xsettings_mgr.hpp"
#include "settings_appearance.hpp"

using ui::Color;
using ui::Glyph;
using ui::Rect;

// ------------------------------------------------------------------ tunables
static constexpr int TH = 30;          // titlebar height
static constexpr int BW = 0;           // no visible inner border
static constexpr int RESIZE_HIT_PX = 8; // invisible resize target outside the window edge
static constexpr int BTN = 22;         // titlebar button size
static constexpr int SNAP = 10;        // edge snapping distance while dragging
static constexpr int GRIP = 14;        // corner grip length
static constexpr unsigned E_L = 1, E_R = 2, E_T = 4, E_B = 8;

// ------------------------------------------------------------------ state
static Display* dpy;
static Window root;
static Window wm_check_win = None;
static int scr_w, scr_h;
static bool debug_on = false;
static volatile sig_atomic_t quit_flag = 0;
static volatile sig_atomic_t reload_flag = 0;

static std::vector<char*> g_argv;
static std::string g_exe_path;

static std::vector<Frame*> frames;                       // creation order
static std::vector<Frame*> mru;                          // focus history
static std::unordered_map<Window, Frame*> by_client, by_frame;
static std::unordered_map<Window, std::pair<Frame*, unsigned>> by_resize_handle;
static Frame* focused = nullptr;
static std::vector<Window> desktop_hidden;

static Cursor cur_arrow, cur_edge[16];
static cairo_surface_t* g_svg[4] = {nullptr, nullptr, nullptr, nullptr};

static struct {
    Atom wm_protocols, wm_delete, wm_take_focus, wm_state, wm_change_state, utf8, net_wm_name, net_wm_icon;
    Atom net_supported, net_check, net_client_list, net_active, net_close, net_wm_state, net_fullscreen,
        net_max_v, net_max_h, net_skip_taskbar, net_wtype, net_wt_dock, net_wt_desktop, net_wt_splash, net_wt_notif, net_wt_dialog,
        net_ndesk, net_cdesk, net_geom, net_workarea, gtk_frame_extents, motif_hints, net_wm_moveresize;
} A;

static AltTabSwitcher alt_tab;
static Taskbar taskbar;

// ------------------------------------------------------------------ placement & reload state
struct SavedPlacement {
    int x = 0, y = 0, w = 0, h = 0;
    bool has_size = false;
};
static std::unordered_map<std::string, std::vector<SavedPlacement>> placements;

struct ReloadEntry {
    int instance_idx = 0;
    bool iconic = false, maximized = false, fullscreen = false;
    Rect saved{};
};
static std::unordered_map<Window, ReloadEntry> reload_entries;
static std::vector<Window> reload_mru;
static Window reload_focused_client = 0;

static std::string placement_key(const std::string& wm_class, const std::string& title) {
    std::string k = sysutil::lower_str(sysutil::trim(wm_class));
    if (k.empty()) k = sysutil::lower_str(sysutil::trim(title));
    return k.empty() ? std::string("_default") : k;
}

static std::string placements_path() { return sysutil::config_dir() + "/placements.json"; }
static std::string reload_state_path() {
    return "/tmp/xlight-reload-" + std::to_string((unsigned long)getuid()) + ".state";
}

static void save_placements() {
    std::ofstream f(placements_path());
    if (!f) return;
    f << "{\n";
    bool first_k = true;
    for (const auto& kv : placements) {
        if (kv.second.empty()) continue;
        if (!first_k) f << ",\n";
        first_k = false;
        f << "  " << sysutil::json_escape(kv.first) << ": [\n";
        for (size_t i = 0; i < kv.second.size(); i++) {
            const auto& sp = kv.second[i];
            f << "    {\"x\": " << sp.x << ", \"y\": " << sp.y
              << ", \"w\": " << sp.w << ", \"h\": " << sp.h
              << ", \"s\": " << (sp.has_size ? 1 : 0) << "}"
              << (i + 1 < kv.second.size() ? "," : "") << "\n";
        }
        f << "  ]";
    }
    f << "\n}\n";
}

static void load_placements() {
    placements.clear();
    std::ifstream f(placements_path());
    if (!f) return;
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    size_t i = 0;
    auto ws = [&]() { while (i < s.size() && (unsigned char)s[i] <= ' ') i++; };
    auto parse_str = [&](std::string& out) -> bool {
        ws();
        if (i >= s.size() || s[i] != '"') return false;
        i++; out.clear();
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c == '\\' && i < s.size()) out += s[i++];
            else out += c;
        }
        return false;
    };
    auto parse_int = [&](int& out) -> bool {
        ws();
        char* endp = nullptr;
        long v = std::strtol(s.c_str() + i, &endp, 10);
        if (endp == s.c_str() + i) return false;
        out = (int)v;
        i = (size_t)(endp - s.c_str());
        return true;
    };

    ws();
    if (i >= s.size() || s[i] != '{') return;
    i++;
    while (i < s.size()) {
        ws();
        if (i < s.size() && s[i] == '}') break;
        std::string key;
        if (!parse_str(key)) break;
        ws();
        if (i < s.size() && s[i] == ':') i++;
        ws();
        if (i >= s.size() || s[i] != '[') break;
        i++;
        std::vector<SavedPlacement> list;
        while (i < s.size()) {
            ws();
            if (i < s.size() && s[i] == ']') { i++; break; }
            if (i < s.size() && s[i] == '{') {
                i++;
                SavedPlacement sp;
                while (i < s.size()) {
                    ws();
                    if (i < s.size() && s[i] == '}') { i++; break; }
                    std::string fk;
                    if (!parse_str(fk)) break;
                    ws();
                    if (i < s.size() && s[i] == ':') i++;
                    int val = 0;
                    if (parse_int(val)) {
                        if (fk == "x") sp.x = val;
                        else if (fk == "y") sp.y = val;
                        else if (fk == "w") sp.w = val;
                        else if (fk == "h") sp.h = val;
                        else if (fk == "s") sp.has_size = (val != 0);
                    }
                    ws();
                    if (i < s.size() && s[i] == ',') i++;
                }
                list.push_back(sp);
            }
            ws();
            if (i < s.size() && s[i] == ',') i++;
        }
        if (!list.empty()) placements[key] = std::move(list);
        ws();
        if (i < s.size() && s[i] == ',') i++;
    }
}

static void assign_instance_idx(Frame* f) {
    std::string key = placement_key(f->wm_class, f->title);
    int idx = 0;
    while (true) {
        bool used = false;
        for (auto* o : frames) {
            if (o != f && placement_key(o->wm_class, o->title) == key && o->instance_idx == idx) {
                used = true;
                break;
            }
        }
        if (!used) break;
        idx++;
    }
    f->instance_idx = idx;
}

static void record_placement(Frame* f, bool with_size) {
    if (!f) return;
    int rx = (f->maximized || f->fullscreen) ? f->saved.x : f->x;
    int ry = (f->maximized || f->fullscreen) ? f->saved.y : f->y;
    int rw = (f->maximized || f->fullscreen) ? f->saved.w : f->w;
    int rh = (f->maximized || f->fullscreen) ? f->saved.h : f->h;
    if (rw <= 0 || rh <= 0) return;

    std::string key = placement_key(f->wm_class, f->title);
    auto& vec = placements[key];
    if ((int)vec.size() <= f->instance_idx) vec.resize((size_t)f->instance_idx + 1);
    auto& sp = vec[(size_t)f->instance_idx];
    sp.x = rx; sp.y = ry;
    if (with_size) {
        sp.w = rw; sp.h = rh;
        sp.has_size = true;
    } else if (!sp.has_size) {
        sp.w = rw; sp.h = rh;
    }
    save_placements();
}

static void save_reload_state() {
    std::ofstream f(reload_state_path());
    if (!f) return;
    f << "F " << (focused ? (unsigned long)focused->client : 0UL) << "\n";
    for (auto* fr : mru) f << "M " << (unsigned long)fr->client << "\n";
    for (auto* fr : frames) {
        f << "W " << (unsigned long)fr->client << " " << fr->instance_idx << " "
          << (fr->iconic ? 1 : 0) << " " << (fr->maximized ? 1 : 0) << " "
          << (fr->fullscreen ? 1 : 0) << " "
          << fr->saved.x << " " << fr->saved.y << " " << fr->saved.w << " " << fr->saved.h << "\n";
    }
}

static void load_reload_state() {
    reload_entries.clear();
    reload_mru.clear();
    reload_focused_client = 0;
    std::string path = reload_state_path();
    std::ifstream f(path);
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream ss(line);
        char tag = 0;
        if (!(ss >> tag)) continue;
        if (tag == 'F') {
            unsigned long cid = 0;
            if (ss >> cid) reload_focused_client = (Window)cid;
        } else if (tag == 'M') {
            unsigned long cid = 0;
            if (ss >> cid) reload_mru.push_back((Window)cid);
        } else if (tag == 'W') {
            unsigned long cid = 0;
            ReloadEntry re;
            int ic = 0, mx = 0, fs = 0;
            if (ss >> cid >> re.instance_idx >> ic >> mx >> fs
                   >> re.saved.x >> re.saved.y >> re.saved.w >> re.saved.h) {
                re.iconic = (ic != 0);
                re.maximized = (mx != 0);
                re.fullscreen = (fs != 0);
                reload_entries[(Window)cid] = re;
            }
        }
    }
    unlink(path.c_str());
}

static std::string resolve_self_exe(const char* argv0) {
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        std::string p(buf, (size_t)n);
        const std::string del = " (deleted)";
        if (p.size() > del.size() && p.compare(p.size() - del.size(), del.size(), del) == 0)
            p.erase(p.size() - del.size());
        if (!p.empty() && access(p.c_str(), X_OK) == 0) return p;
    }

    if (argv0 && *argv0) {
        if (strchr(argv0, '/')) {
            char rp[PATH_MAX];
            if (realpath(argv0, rp) && access(rp, X_OK) == 0) return std::string(rp);
            if (access(argv0, X_OK) == 0) return std::string(argv0);
        }

        const char* path_env = getenv("PATH");
        if (path_env) {
            std::stringstream ss(path_env);
            std::string dir;
            while (std::getline(ss, dir, ':')) {
                if (dir.empty()) dir = ".";
                std::string cand = dir + "/" + argv0;
                if (access(cand.c_str(), X_OK) == 0) return cand;
            }
        }
    }

    return "";
}

// ------------------------------------------------------------------ X helpers
static int xerror_start(Display*, XErrorEvent*) {
    fprintf(stderr, "xlight: another window manager is already running\n");
    exit(1);
}
static int xerror(Display* d, XErrorEvent* e) {
    if (debug_on && e->error_code != BadWindow) {
        char buf[128]; XGetErrorText(d, e->error_code, buf, sizeof buf);
        fprintf(stderr, "xlight: X error '%s' (request %d)\n", buf, e->request_code);
    }
    return 0;
}

static std::string get_title(Window w) {
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(dpy, w, A.net_wm_name, 0, 4096, False, A.utf8,
                           &type, &fmt, &n, &after, &data) == Success &&
        data && type == A.utf8 && fmt == 8) {
        std::string title((const char*)data, (size_t)n);
        XFree(data);
        while (!title.empty() && title.back() == '\0') title.pop_back();
        return title;
    }
    if (data) XFree(data);

    // Legacy WM_NAME may be STRING or COMPOUND_TEXT. Use Xlib's UTF-8
    // conversion rather than assuming the property bytes are UTF-8 already.
    XTextProperty property{};
    if (XGetWMName(dpy, w, &property) && property.value) {
        char** list = nullptr;
        int count = 0;
        std::string title;
        const int status = Xutf8TextPropertyToTextList(dpy, &property, &list, &count);
        if (status == Success && list && count > 0 && list[0]) title.assign(list[0]);
        if (list) XFreeStringList(list);
        XFree(property.value);
        if (!title.empty()) return title;
    }
    char* name = nullptr;
    if (XFetchName(dpy, w, &name) && name) {
        std::string title(name);
        XFree(name);
        return title;
    }
    return "";
}

static bool has_protocol(Window w, Atom proto) {
    Atom* list = nullptr; int n = 0; bool found = false;
    if (XGetWMProtocols(dpy, w, &list, &n)) {
        for (int i = 0; i < n; i++) if (list[i] == proto) found = true;
        XFree(list);
    }
    return found;
}

static void send_protocol(Window w, Atom proto) {
    XEvent ev; memset(&ev, 0, sizeof ev);
    ev.xclient.type = ClientMessage; ev.xclient.window = w;
    ev.xclient.message_type = A.wm_protocols; ev.xclient.format = 32;
    ev.xclient.data.l[0] = proto; ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, w, False, NoEventMask, &ev);}

static void set_wm_state(Window w, long state) {
    long data[2] = {state, None};
    XChangeProperty(dpy, w, A.wm_state, A.wm_state, 32, PropModeReplace, (unsigned char*)data, 2);
}

static bool get_wm_state_value(Window w, long& state_out) {
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char* data = nullptr;
    bool ok = false;

    state_out = WithdrawnState;

    if (XGetWindowProperty(dpy, w, A.wm_state, 0, 2, False, A.wm_state,
                           &type, &fmt, &n, &after, &data) == Success && data) {
        if (n >= 1 && fmt == 32) {
            state_out = ((long*)data)[0];
            ok = true;
        }
        XFree(data);
    }

    return ok;
}

/*static bool is_iconic_window(Window w) {
    long st = WithdrawnState;
    return get_wm_state_value(w, st) && st == IconicState;
}

static bool is_normal_window(Window w) {
    long st = WithdrawnState;
    return get_wm_state_value(w, st) && st == NormalState;
}

static bool is_withdrawn_window(Window w) {
    long st = WithdrawnState;
    return get_wm_state_value(w, st) && st == WithdrawnState;
}*/

static bool is_xlight_internal_window(Window w) {
    if (!w || w == root) return true;
    if (w == wm_check_win) return true;
    if (w == taskbar.window()) return true;
    
    // Check WM_CLASS for xlight/picom
    // char* res_class = nullptr;
    XClassHint ch;
    if (XGetClassHint(dpy, w, &ch)) {
        if (ch.res_class) {
            std::string cls = sysutil::lower_str(std::string(ch.res_class));
            XFree(ch.res_class);
            if (cls.find("xlight") != std::string::npos || 
                cls.find("xlive") != std::string::npos ||
                cls.find("picom") != std::string::npos ||
                cls.find("compton") != std::string::npos) {
                if (ch.res_name) XFree(ch.res_name);
                return true;
            }
        }
        if (ch.res_name) XFree(ch.res_name);
    }
    
    return false;
}

static void update_client_list() {
    std::vector<Window> l;
    for (auto* f : frames) l.push_back(f->client);
    XChangeProperty(dpy, root, A.net_client_list, XA_WINDOW, 32, PropModeReplace,
                    (unsigned char*)l.data(), (int)l.size());
}

static void update_wm_state_prop(Frame* f) {
    Atom l[4]; int n = 0;
    if (f->fullscreen) l[n++] = A.net_fullscreen;
    if (f->maximized) { l[n++] = A.net_max_v; l[n++] = A.net_max_h; }
    if (f->skip_taskbar) l[n++] = A.net_skip_taskbar;
    XChangeProperty(dpy, f->client, A.net_wm_state, XA_ATOM, 32, PropModeReplace, (unsigned char*)l, n);
}

static bool has_atom_in(Window w, Atom prop, Atom want) {
    Atom type; int fmt; unsigned long n, after; unsigned char* data = nullptr; bool hit = false;
    if (XGetWindowProperty(dpy, w, prop, 0, 32, False, XA_ATOM, &type, &fmt, &n, &after, &data) == Success && data) {
        for (unsigned long i = 0; i < n; i++) if (((Atom*)data)[i] == want) hit = true;
        XFree(data);
    }
    return hit;
}

static bool should_skip_taskbar(Window w, Window& transient_for) {
    transient_for = None;
    const bool transient = XGetTransientForHint(dpy, w, &transient_for) &&
                           transient_for != None && transient_for != root;
    const bool skip_hint = has_atom_in(w, A.net_wm_state, A.net_skip_taskbar);
    const bool dialog_type = has_atom_in(w, A.net_wtype, A.net_wt_dialog);
    return transient || skip_hint || dialog_type;
}

static bool has_client_side_decorations(Window w) {
    // GTK publishes this property for client-side-decorated windows.
    Atom type = None;
    int format = 0;
    unsigned long count = 0, remaining = 0;
    unsigned char* data = nullptr;
    bool gtk_csd = XGetWindowProperty(dpy, w, A.gtk_frame_extents, 0, 4, False,
                                      XA_CARDINAL, &type, &format, &count,
                                      &remaining, &data) == Success &&
                   data && type == XA_CARDINAL && format == 32 && count >= 4;
    if (data) XFree(data);
    if (gtk_csd) return true;

    // Respect an explicit Motif request for no window-manager decorations.
    struct MotifHints {
        unsigned long flags, functions, decorations;
        long input_mode;
        unsigned long status;
    };
    data = nullptr;
    type = None; format = 0; count = remaining = 0;
    const bool got_motif = XGetWindowProperty(dpy, w, A.motif_hints, 0, 5, False,
                                               A.motif_hints, &type, &format,
                                               &count, &remaining, &data) == Success &&
                           data && format == 32 && count >= 3;
    bool motif_csd = false;
    if (got_motif) {
        const auto* hints = reinterpret_cast<const MotifHints*>(data);
        constexpr unsigned long MWM_HINTS_DECORATIONS = 1UL << 1;
        motif_csd = (hints->flags & MWM_HINTS_DECORATIONS) && hints->decorations == 0;
    }
    if (data) XFree(data);
    return motif_csd;
}

static void spawn(const char* cmd) {
    if (fork() == 0) {
        setsid();
        if (dpy) close(ConnectionNumber(dpy));
        execlp("sh", "sh", "-c", cmd, (char*)nullptr);
        _exit(1);
    }
}

// ------------------------------------------------------------------ geometry & workarea
static ui::Rect compute_workarea(bool for_fullscreen) {
    int bar_h = for_fullscreen ? taskbar.mini_height() : taskbar.height();
    if (taskbar.get_side() == TaskbarSide::Top)
        return {0, bar_h, scr_w, std::max(60, scr_h - bar_h)};
    return {0, 0, scr_w, std::max(60, scr_h - bar_h)};
}

static void send_configure(Frame* f) {
    XConfigureEvent ce; memset(&ce, 0, sizeof ce);
    ce.type = ConfigureNotify; ce.display = dpy; ce.event = f->client; ce.window = f->client;
    ce.x = f->x + f->bw;
    ce.y = f->y + f->th;
    ce.width = std::max(1, f->cw()); ce.height = std::max(1, f->ch());
    ce.border_width = 0; ce.above = None; ce.override_redirect = False;
    XSendEvent(dpy, f->client, False, StructureNotifyMask, (XEvent*)&ce);
}

static void layout(Frame* f) {
    if (f->th == 0) {
        f->cv->resize(1, 1);
        for (auto* wd : {(ui::Widget*)f->bmin, (ui::Widget*)f->bmax, (ui::Widget*)f->bclose, (ui::Widget*)f->label})
            wd->r = {};
        return;
    }
    f->cv->resize(std::max(1, f->w), f->th);
    int y = (TH - BTN) / 2, x = f->w - 8 - BTN;
    f->bclose->r = {x, y, BTN, BTN}; x -= BTN + 4;
    f->bmax->r   = {x, y, BTN, BTN}; x -= BTN + 4;
    f->bmin->r   = {x, y, BTN, BTN};
    f->label->r  = {12, 0, std::max(0, f->bmin->r.x - 12 - 10), TH};
    f->cv->invalidate_all();
}

static const unsigned RESIZE_EDGE_MASKS[8] = {
    E_L, E_R, E_T, E_B, E_T | E_L, E_T | E_R, E_B | E_L, E_B | E_R
};

static void create_resize_handles(Frame* f) {
    XSetWindowAttributes a{};
    a.override_redirect = True;
    a.event_mask = ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                   EnterWindowMask | LeaveWindowMask;
    for (size_t i = 0; i < f->resize_handles.size(); ++i) {
        Window handle = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, 0, InputOnly,
                                      CopyFromParent, CWOverrideRedirect | CWEventMask, &a);
        f->resize_handles[i] = handle;
        by_resize_handle[handle] = {f, RESIZE_EDGE_MASKS[i]};
        XDefineCursor(dpy, handle, cur_edge[RESIZE_EDGE_MASKS[i]]);
    }
}

static void sync_resize_handles(Frame* f) {
    const bool visible = !f->iconic && !f->maximized && !f->fullscreen;
    const int hit = RESIZE_HIT_PX;
    const int side_h = std::max(1, f->h - 2 * hit);
    const int side_w = std::max(1, f->w - 2 * hit);
    // Keep all hit targets outside the frame so they never intercept client UI input.
    const int rects[8][4] = {
        {f->x - hit, f->y + hit, hit, side_h},
        {f->x + f->w, f->y + hit, hit, side_h},
        {f->x + hit, f->y - hit, side_w, hit},
        {f->x + hit, f->y + f->h, side_w, hit},
        {f->x - hit, f->y - hit, hit, hit},
        {f->x + f->w, f->y - hit, hit, hit},
        {f->x - hit, f->y + f->h, hit, hit},
        {f->x + f->w, f->y + f->h, hit, hit}
    };
    for (size_t i = 0; i < f->resize_handles.size(); ++i) {
        Window handle = f->resize_handles[i];
        if (!handle) continue;
        if (visible) {
            XMoveResizeWindow(dpy, handle, rects[i][0], rects[i][1],
                              (unsigned)rects[i][2], (unsigned)rects[i][3]);
            XMapWindow(dpy, handle);
        } else {
            XUnmapWindow(dpy, handle);
        }
    }
}

static void destroy_resize_handles(Frame* f) {
    for (Window& handle : f->resize_handles) {
        if (!handle) continue;
        by_resize_handle.erase(handle);
        XDestroyWindow(dpy, handle);
        handle = None;
    }
}

static void apply_geometry(Frame* f) {
    f->bw = BW;
    if (f->fullscreen || f->client_decorated) f->th = 0;
    else f->th = TH;
    XSetWindowBorderWidth(dpy, f->frame, 0);
    XMoveResizeWindow(dpy, f->frame, f->x, f->y, (unsigned)f->w, (unsigned)f->h);
    XMoveResizeWindow(dpy, f->client, f->bw, f->th, (unsigned)std::max(1, f->cw()), (unsigned)std::max(1, f->ch()));
    layout(f);
    sync_resize_handles(f);
    send_configure(f);
}

static void update_workarea_all() {
    ui::Rect wa = compute_workarea(false);
    long data[4] = {wa.x, wa.y, wa.w, wa.h};
    XChangeProperty(dpy, root, A.net_workarea, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)data, 4);

    ui::Rect fswa = compute_workarea(true);
    for (auto* f : frames) {
        if (f->fullscreen) {
            f->x = fswa.x; f->y = fswa.y; f->w = fswa.w; f->h = fswa.h;
            apply_geometry(f);
        } else if (f->maximized) {
            f->x = wa.x; f->y = wa.y; f->w = wa.w; f->h = wa.h;
            apply_geometry(f);
        }
    }
}

static void constrain_client(Frame* f, int& cw, int& ch) {
    XSizeHints h; long supplied;
    if (!XGetWMNormalHints(dpy, f->client, &h, &supplied)) h.flags = 0;
    int minw = 60, minh = 30, maxw = INT_MAX, maxh = INT_MAX, basew = 0, baseh = 0, iw = 1, ih = 1;
    if (h.flags & PMinSize) { minw = std::max(minw, h.min_width); minh = std::max(minh, h.min_height); }
    if (h.flags & PMaxSize) { maxw = h.max_width; maxh = h.max_height; }
    if (h.flags & PBaseSize) { basew = h.base_width; baseh = h.base_height; }
    else if (h.flags & PMinSize) { basew = h.min_width; baseh = h.min_height; }
    if (h.flags & PResizeInc) { iw = std::max(1, h.width_inc); ih = std::max(1, h.height_inc); }
    cw = std::clamp(cw, minw, std::max(minw, maxw));
    ch = std::clamp(ch, minh, std::max(minh, maxh));
    if (iw > 1) { cw = basew + ((cw - basew) / iw) * iw; if (cw < minw) cw += ((minw - cw + iw - 1) / iw) * iw; }
    if (ih > 1) { ch = baseh + ((ch - baseh) / ih) * ih; if (ch < minh) ch += ((minh - ch + ih - 1) / ih) * ih; }
}

// ------------------------------------------------------------------ focus / stacking
static void grab_buttons(Frame* f) {
    XUngrabButton(dpy, AnyButton, AnyModifier, f->client);

    // Hold each client click synchronously until the WM either replays it to
    // the application (ordinary left/right clicks) or takes ownership for an
    // Alt-drag. ReplayPointer is required here; an asynchronous passive grab
    // consumes the event and cannot replay it to the client.
    XGrabButton(dpy, AnyButton, AnyModifier, f->client, False,
                ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
}

static void set_focused(Frame* f, bool on) {
    f->focused = on;
    f->cv->focus.go(on ? 1 : 0, 180, anim::Ease::OutCubic);
    f->cv->wake();
    // Client button grabs are installed once in manage(); focus changes must
    // not tear down an active passive grab during a button-press dispatch.
    taskbar.on_frame_updated(f);
    taskbar.invalidate();
}

static void raise_frame(Frame* f) {
    XRaiseWindow(dpy, f->frame);
    for (Window handle : f->resize_handles) if (handle) XRaiseWindow(dpy, handle);
    if (!f->fullscreen || !taskbar.is_collapsed()) taskbar.raise();
}

static void restore_frame(Frame* f) {
    if (!f->iconic) return;
    f->iconic = false;
    XMapWindow(dpy, f->frame);
    sync_resize_handles(f);
    raise_frame(f);
    set_wm_state(f->client, NormalState);
}

static void focus_frame(Frame* f) {
    if (!f) {
        if (focused) set_focused(focused, false);
        focused = nullptr;
        XSetInputFocus(dpy, root, RevertToPointerRoot, CurrentTime);
        XDeleteProperty(dpy, root, A.net_active);
        taskbar.invalidate();
        return;
    }
    if (f->iconic) restore_frame(f);
    if (focused && focused != f) set_focused(focused, false);
    if (!f->focused) set_focused(f, true);
    focused = f;
    mru.erase(std::remove(mru.begin(), mru.end(), f), mru.end());
    mru.insert(mru.begin(), f);
    raise_frame(f);
    if (f->input) XSetInputFocus(dpy, f->client, RevertToPointerRoot, CurrentTime);
    if (f->take_focus) send_protocol(f->client, A.wm_take_focus);
    XChangeProperty(dpy, root, A.net_active, XA_WINDOW, 32, PropModeReplace, (unsigned char*)&f->client, 1);
}

static Frame* first_visible() {
    for (auto* f : mru) if (!f->iconic) return f;
    return nullptr;
}

// ------------------------------------------------------------------ window actions
static void apply_glyph(ui::IconButton* b, Glyph g) {
    b->glyph = g; b->svg = g_svg[(int)g]; b->invalidate();
}

static void set_maximized(Frame* f, bool on) {
    if (!f || f->fullscreen || f->maximized == on) return;
    if (on) {
        f->saved = {f->x, f->y, f->w, f->h};
        f->maximized = true;
        const ui::Rect wa = compute_workarea(false);
        f->x = wa.x; f->y = wa.y; f->w = wa.w; f->h = wa.h;
    } else {
        f->maximized = false;
        f->x = f->saved.x; f->y = f->saved.y; f->w = f->saved.w; f->h = f->saved.h;
    }
    apply_glyph(f->bmax, f->maximized ? Glyph::Restore : Glyph::Maximize);
    apply_geometry(f);
    update_wm_state_prop(f);
    raise_frame(f);
}

static void toggle_maximize(Frame* f) {
    if (f) set_maximized(f, !f->maximized);
}

static void snap_frame(Frame* f, bool right) {
    if (!f || f->fullscreen) return;
    if (f->maximized) {
        f->maximized = false;
        apply_glyph(f->bmax, Glyph::Maximize);
    } else {
        f->saved = {f->x, f->y, f->w, f->h};
    }
    ui::Rect wa = compute_workarea(false);
    int half = wa.w / 2;
    f->x = right ? (wa.x + half) : wa.x;
    f->y = wa.y;
    f->w = right ? (wa.w - half) : half;
    f->h = wa.h;
    apply_geometry(f); update_wm_state_prop(f); raise_frame(f);
    record_placement(f, true);
}

static void set_fullscreen(Frame* f, bool on) {
    if (on == f->fullscreen) return;
    if (on) {
        if (!f->maximized) f->saved = {f->x, f->y, f->w, f->h};
        f->fullscreen = true;
        taskbar.set_collapsed(true);
        ui::Rect wa = compute_workarea(true);
        f->x = wa.x; f->y = wa.y; f->w = wa.w; f->h = wa.h;        raise_frame(f);
    } else {
        f->fullscreen = false;
        if (f->maximized) {
            ui::Rect wa = compute_workarea(false);
            f->x = wa.x; f->y = wa.y; f->w = wa.w; f->h = wa.h;
        } else {
            f->x = f->saved.x; f->y = f->saved.y; f->w = f->saved.w; f->h = f->saved.h;
        }
    }
    apply_geometry(f); update_wm_state_prop(f);
}

static void iconify(Frame* f) {
    if (f->iconic) return;
    f->iconic = true;
    XUnmapWindow(dpy, f->frame);
    sync_resize_handles(f);
    set_wm_state(f->client, IconicState);
    if (focused == f) { set_focused(f, false); focused = nullptr; focus_frame(first_visible()); }
    taskbar.invalidate();
}

static void show_desktop() {
    std::vector<Frame*> vis;
    for (auto* f : mru) if (!f->iconic) vis.push_back(f);
    if (!vis.empty()) {
        desktop_hidden.clear();
        for (auto* f : vis) desktop_hidden.push_back(f->client);
        for (auto* f : vis) iconify(f);
    } else if (!desktop_hidden.empty()) {
        Frame* top = nullptr;
        for (auto it = desktop_hidden.rbegin(); it != desktop_hidden.rend(); ++it) {
            auto ci = by_client.find(*it);
            if (ci != by_client.end()) {
                restore_frame(ci->second);
                top = ci->second;
            }
        }
        desktop_hidden.clear();
        if (top) focus_frame(top);
        taskbar.invalidate();
    }
}

static void close_frame(Frame* f) {
    if (!f) return;
    if (has_protocol(f->client, A.wm_delete)) send_protocol(f->client, A.wm_delete);
    else XKillClient(dpy, f->client);
}

static void close_frames(const std::vector<Frame*>& group) {
    // Queue every graceful close request before flushing. This avoids relying
    // on taskbar membership while the first window is already disappearing.
    std::vector<Window> clients;
    for (Frame* frame : group) {
        if (!frame || !frame->client ||
            std::find(clients.begin(), clients.end(), frame->client) != clients.end())
            continue;
        clients.push_back(frame->client);
        if (has_protocol(frame->client, A.wm_delete))
            send_protocol(frame->client, A.wm_delete);
        else
            XKillClient(dpy, frame->client);
    }
    XFlush(dpy);
}

// Settings is an in-process Xlight client whose button events are dispatched
// directly by SettingsApp. It must not receive the synchronous passive grab
// used for external clients, otherwise its handler can consume ButtonPress
// without ReplayPointer/AsyncPointer and leave the server pointer frozen.
static bool is_wm_owned_settings_client(Window w) {
    XClassHint hint{};
    if (!XGetClassHint(dpy, w, &hint)) return false;
    const bool settings = hint.res_name && std::strcmp(hint.res_name, "xlight-settings") == 0;
    if (hint.res_name) XFree(hint.res_name);
    if (hint.res_class) XFree(hint.res_class);
    return settings;
}

// ------------------------------------------------------------------ manage / unmanage
static void read_hints(Frame* f) {
    XWMHints* h = XGetWMHints(dpy, f->client);
    f->input = !(h && (h->flags & InputHint) && !h->input);
    if (h) XFree(h);
    f->take_focus = has_protocol(f->client, A.wm_take_focus);
}

static void manage(Window w, bool existing, const ReloadEntry* re = nullptr, bool iconic_hint = false) {
    if (by_client.count(w) || by_frame.count(w) || is_xlight_internal_window(w)) return;

    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, w, &wa) || wa.override_redirect) return;
    if (wa.c_class == InputOnly) return;

    if (is_xlight_internal_window(w)) return;

    if (has_atom_in(w, A.net_wtype, A.net_wt_dock) ||
        has_atom_in(w, A.net_wtype, A.net_wt_desktop) ||
        has_atom_in(w, A.net_wtype, A.net_wt_splash) ||
        has_atom_in(w, A.net_wtype, A.net_wt_notif)) {
        XMapWindow(dpy, w);
        if (has_atom_in(w, A.net_wtype, A.net_wt_desktop)) XLowerWindow(dpy, w);
        return;
    }

    auto* f = new Frame;
    f->client = w;
    f->client_decorated = has_client_side_decorations(w);
    f->title = get_title(w);
    f->wm_class = sysutil::get_wm_class(dpy, w);
    f->skip_taskbar = should_skip_taskbar(w, f->transient_for);

    // Client-side-decorated windows keep their own titlebar and controls.
    // All windows use a zero-width visible border; resize hit targets live outside the frame edge.
    f->bw = BW;
    f->th = f->client_decorated ? 0 : TH;

    if (re && re->instance_idx >= 0) f->instance_idx = re->instance_idx;
    else assign_instance_idx(f);

    ui::Rect area = compute_workarea(false);

    int cw = std::min(wa.width, std::max(1, area.w - 2 * f->bw));
    int ch = std::min(wa.height, std::max(1, area.h - f->th - f->bw));
    f->w = cw + 2 * f->bw;
    f->h = ch + f->th + f->bw;

    XSizeHints sh;
    long sup = 0;
    bool user_pos = XGetWMNormalHints(dpy, w, &sh, &sup) && (sh.flags & (USPosition | PPosition));

    if (existing) {
        f->x = wa.x - f->bw;
        f->y = wa.y - f->th;
    } else {
        std::string key = placement_key(f->wm_class, f->title);
        auto pit = placements.find(key);

        if (pit != placements.end() && f->instance_idx >= 0 && f->instance_idx < (int)pit->second.size()) {
            const auto& sp = pit->second[(size_t)f->instance_idx];

            if (sp.has_size && sp.w > 2 * f->bw && sp.h > f->th + f->bw) {
                int ncw = sp.w - 2 * f->bw;
                int nch = sp.h - f->th - f->bw;
                constrain_client(f, ncw, nch);

                cw = std::min(ncw, std::max(1, area.w - 2 * f->bw));
                ch = std::min(nch, std::max(1, area.h - f->th - f->bw));
                f->w = cw + 2 * f->bw;
                f->h = ch + f->th + f->bw;
            }

            f->x = sp.x;
            f->y = sp.y;
        } else if (user_pos) {
            f->x = wa.x - f->bw;
            f->y = wa.y - f->th;
        } else {
            static int cascade = 0;
            int fw = f->w;
            int fh = f->h;
            f->x = area.x + (area.w - fw) / 2 + cascade;
            f->y = area.y + (area.h - fh) / 2 + cascade;
            cascade = (cascade + 28) % 140;
        }
    }

    int fw = f->w;
    int fh = f->h;
    f->x = std::clamp(f->x, area.x, std::max(area.x, area.x + area.w - fw));
    f->y = std::clamp(f->y, area.y, std::max(area.y, area.y + area.h - fh));

    XSetWindowAttributes a;
    a.background_pixel = theme::frame_bg.pixel();
    a.border_pixel = theme::frame_bg.pixel();
    a.event_mask = SubstructureRedirectMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                   EnterWindowMask | LeaveWindowMask | ExposureMask;

    f->frame = XCreateWindow(dpy, root, f->x, f->y, (unsigned)f->w, (unsigned)f->h, 0,
                             ui::ctx().depth, InputOutput, ui::ctx().vis,
                             CWBackPixel | CWBorderPixel | CWEventMask, &a);

    XDefineCursor(dpy, f->frame, cur_arrow);

    f->cv = std::make_unique<ui::Canvas>(f->frame, f->w, TH);
    f->cv->background = [](cairo_t* cr, const Rect&, ui::Canvas& c) {
        ui::set_source(cr, ui::mix(theme::title_inactive, theme::title_active, c.focus.v));
        cairo_paint(cr);

        ui::set_source(cr, Color{1, 1, 1, 0.05});
        cairo_rectangle(cr, 0, 0, c.w, 1);
        cairo_fill(cr);

        ui::set_source(cr, Color{0, 0, 0, 0.35});
        cairo_rectangle(cr, 0, c.h - 1, c.w, 1);
        cairo_fill(cr);
    };

    f->label  = f->cv->add<ui::Label>();
    f->bmin   = f->cv->add<ui::IconButton>(Glyph::Minimize, theme::btn_min);
    f->bmax   = f->cv->add<ui::IconButton>(Glyph::Maximize, theme::btn_max);
    f->bclose = f->cv->add<ui::IconButton>(Glyph::Close,    theme::btn_close);

    for (auto* b : {f->bmin, f->bmax, f->bclose}) apply_glyph(b, b->glyph);

    f->icon = sysutil::get_window_icon(dpy, w, 20);
    f->label->set_text(f->title);

    // Preserve event masks already selected by in-process Xlight clients.
    // External applications normally have no masks selected on the WM's
    // connection, while ExplorerWindow uses this same connection for drawing
    // and input dispatch.
    XSelectInput(dpy, w, wa.your_event_mask | PropertyChangeMask | StructureNotifyMask);
    XSetWindowBorderWidth(dpy, w, 0);

    // When adopting an existing window, reparenting/mapping can generate
    // one or more immediate UnmapNotify events. Ignore them briefly.
    if (existing) {
        f->ignore_unmap = (wa.map_state == IsViewable || wa.map_state == IsUnviewable) ? 2 : 1;
    }

    XReparentWindow(dpy, w, f->frame, f->bw, f->th);
    XMoveResizeWindow(dpy, w, f->bw, f->th, (unsigned)std::max(1, cw), (unsigned)std::max(1, ch));
    read_hints(f);

    by_client[w] = f;
    by_frame[f->frame] = f;
    create_resize_handles(f);

    frames.push_back(f);
    mru.push_back(f);
    update_client_list();

    // Force frame/titlebar geometry immediately.
    apply_geometry(f);

    bool start_iconic = (re && re->iconic) || iconic_hint;

    if (start_iconic) {
        f->iconic = true;
        XUnmapWindow(dpy, w);
        sync_resize_handles(f);
        set_wm_state(w, IconicState);
    } else {
        XMapWindow(dpy, w);
        XMapWindow(dpy, f->frame);
        sync_resize_handles(f);
        set_wm_state(w, NormalState);
    }

    send_configure(f);
    if (!is_wm_owned_settings_client(w)) grab_buttons(f);

    if (re) {
        f->saved = re->saved;

        if (re->fullscreen) {
            set_fullscreen(f, true);
        } else if (re->maximized) {
            f->maximized = true;
            apply_glyph(f->bmax, Glyph::Restore);

            ui::Rect mwa = compute_workarea(false);
            f->x = mwa.x;
            f->y = mwa.y;
            f->w = mwa.w;
            f->h = mwa.h;

            apply_geometry(f);
            update_wm_state_prop(f);
        }
    } else if (has_atom_in(w, A.net_wm_state, A.net_fullscreen)) {
        set_fullscreen(f, true);
    }

    // Make sure stale state does not linger after reload/adoption.
    update_wm_state_prop(f);

    taskbar.on_frame_added(f);

    if (!re) focus_frame(f);
}

static struct Drag {
    bool active = false; Frame* f = nullptr; bool resize = false; unsigned edges = 0;
    int rx = 0, ry = 0; Rect o{}; unsigned button = 0;
} drag;
static Frame* last_click_f = nullptr;
static Time last_click_t = 0;

static void unmanage(Frame* f, bool destroyed, bool for_reload = false) {
    bool was_focused = (focused == f);

    if (drag.f == f) { XUngrabPointer(dpy, CurrentTime); drag.active = false; }
    if (last_click_f == f) last_click_f = nullptr;
    if (was_focused) focused = nullptr;

    alt_tab.on_frame_removed(f);
    taskbar.on_frame_removed(f);

    frames.erase(std::remove(frames.begin(), frames.end(), f), frames.end());
    mru.erase(std::remove(mru.begin(), mru.end(), f), mru.end());

    by_client.erase(f->client);
    by_frame.erase(f->frame);

    if (!destroyed) {
        XSelectInput(dpy, f->client, NoEventMask);
        XUngrabButton(dpy, AnyButton, AnyModifier, f->client);

        int rx = f->x + f->bw;
        int ry = f->y + f->th;

        // The reload state file already contains maximized/fullscreen state.
        // Remove stale EWMH hints so a fallback scan does not misinterpret them.
        if (for_reload) {
            XDeleteProperty(dpy, f->client, A.net_wm_state);
        }

        if (for_reload && f->iconic) {
            XUnmapWindow(dpy, f->client);
            XReparentWindow(dpy, f->client, root, rx, ry);
            set_wm_state(f->client, IconicState);
        } else {
            XReparentWindow(dpy, f->client, root, rx, ry);

            if (for_reload) {
                if (!f->iconic) XMapWindow(dpy, f->client);
            } else if (f->iconic) {
                XMapWindow(dpy, f->client);
            }

            set_wm_state(f->client, for_reload ? NormalState : WithdrawnState);
        }

        XRemoveFromSaveSet(dpy, f->client);
    }

    destroy_resize_handles(f);
    XDestroyWindow(dpy, f->frame);
    delete f;

    update_client_list();

    if (was_focused && !for_reload && !quit_flag) {
        focus_frame(first_visible());
    }
}

// ------------------------------------------------------------------ interactive move / resize
static unsigned hit_edges(Frame* f, int x, int y) {
    if (f->maximized || f->fullscreen) return 0;
    bool l = x < BW || (x < GRIP && (y < BW || y >= f->h - BW));
    bool r = x >= f->w - BW || (x >= f->w - GRIP && (y < BW || y >= f->h - BW));
    bool t = y < BW || (y < GRIP && (x < BW || x >= f->w - BW));
    bool b = y >= f->h - BW || (y >= f->h - GRIP && (x < BW || x >= f->w - BW));
    return (l ? E_L : 0) | (r ? E_R : 0) | (t ? E_T : 0) | (b ? E_B : 0);
}

static void set_edge_cursor(Frame* f, unsigned edges) {
    if (edges == f->cur_edges) return;
    f->cur_edges = edges;
    XDefineCursor(dpy, f->frame, edges ? cur_edge[edges] : cur_arrow);
}

static bool begin_drag(Frame* f, bool resize, unsigned edges, int rx, int ry, unsigned button,
                        bool continue_client_grab = false, Time grab_time = CurrentTime) {
    if (!f || f->maximized || f->fullscreen) return false;
    Cursor cursor = resize && edges ? cur_edge[edges] : cur_arrow;
    if (continue_client_grab) {
        // The button press already activated the WM's passive client grab.
        // Convert that grab into the drag instead of requesting a second grab,
        // which can fail with AlreadyGrabbed and strand pointer ownership.
        XChangeActivePointerGrab(dpy, PointerMotionMask | ButtonReleaseMask, cursor, grab_time);
        // Changing the active grab does not thaw a synchronous passive grab.
        // Release the pointer for the drag only after the drag state is ready.
        XAllowEvents(dpy, AsyncPointer, grab_time);
    } else {
        const int grab = XGrabPointer(dpy, root, False, PointerMotionMask | ButtonReleaseMask,
                                      GrabModeAsync, GrabModeAsync, None, cursor, CurrentTime);
        if (grab != GrabSuccess) {
            if (debug_on) std::fprintf(stderr, "xlight: pointer grab for move/resize failed (%d)\\n", grab);
            return false;
        }
    }
    drag = {true, f, resize, edges, rx, ry, {f->x, f->y, f->w, f->h}, button};
    return true;
}

static void do_drag(int rx, int ry) {
    Frame* f = drag.f;
    int dx = rx - drag.rx, dy = ry - drag.ry;
    if (!drag.resize) {
        int nx = drag.o.x + dx, ny = drag.o.y + dy, fw = f->w, fh = f->h;
        ui::Rect wa = compute_workarea(false);
        if (std::abs(nx) < SNAP) nx = 0; else if (std::abs(nx + fw - scr_w) < SNAP) nx = scr_w - fw;
        if (std::abs(ny - wa.y) < SNAP) ny = wa.y; else if (std::abs(ny + fh - (wa.y + wa.h)) < SNAP) ny = wa.y + wa.h - fh;
        ny = std::clamp(ny, wa.y, std::max(wa.y, wa.y + wa.h - f->th));
        f->x = nx; f->y = ny;
        XMoveWindow(dpy, f->frame, nx, ny);
        sync_resize_handles(f);
        return;
    }
    int nx = drag.o.x, ny = drag.o.y, nw = drag.o.w, nh = drag.o.h;
    if (drag.edges & E_L) { nx += dx; nw -= dx; }
    if (drag.edges & E_R) nw += dx;
    if (drag.edges & E_T) { ny += dy; nh -= dy; }
    if (drag.edges & E_B) nh += dy;
    int cw = nw - 2 * f->bw, ch = nh - f->th - f->bw;
    constrain_client(f, cw, ch);
    nw = cw + 2 * f->bw; nh = ch + f->th + f->bw;
    if (drag.edges & E_L) nx = drag.o.x + drag.o.w - nw;
    if (drag.edges & E_T) ny = drag.o.y + drag.o.h - nh;
    if (nx == f->x && ny == f->y && nw == f->w && nh == f->h) return;
    f->x = nx; f->y = ny; f->w = nw; f->h = nh;
    apply_geometry(f);
}

static void end_drag() {
    if (drag.active) XUngrabPointer(dpy, CurrentTime);
    if (drag.active && drag.f) {
        send_configure(drag.f);
        record_placement(drag.f, drag.resize);
    }
    drag.active = false;
}
// ------------------------------------------------------------------ event handlers
static void on_button_press(XButtonEvent& e) {
    if (wm().active_popup) wm().close_popup();

    auto hi = by_resize_handle.find(e.window);
    if (hi != by_resize_handle.end()) {
        if (e.button != Button1) return;
        Frame* f = hi->second.first;
        focus_frame(f);
        begin_drag(f, true, hi->second.second, e.x_root, e.y_root, e.button);
        return;
    }

    auto ci = by_client.find(e.window);
    if (ci != by_client.end()) {
        Frame* f = ci->second;
        if ((e.state & Mod1Mask) && (e.button == Button1 || e.button == Button3)) {
            focus_frame(f);
            bool started = false;
            if (e.button == Button1) {
                started = begin_drag(f, false, 0, e.x_root, e.y_root, e.button, true, e.time);
            } else {
                unsigned edges = ((e.x_root - f->x) < f->w / 2 ? E_L : E_R) |
                                 ((e.y_root - f->y) < f->h / 2 ? E_T : E_B);
                started = begin_drag(f, true, edges, e.x_root, e.y_root, e.button, true, e.time);
            }
            // Never leave the pointer held by a passive grab when drag setup
            // is rejected (for example, on a maximized/fullscreen client).
            if (!started) XAllowEvents(dpy, ReplayPointer, e.time);
         } else {
            focus_frame(f);
            XAllowEvents(dpy, ReplayPointer, e.time);
         }
        return;
    }
    auto fi = by_frame.find(e.window);
    if (fi == by_frame.end() || e.button != Button1) return;
    Frame* f = fi->second;

    unsigned edges = hit_edges(f, e.x, e.y);
    if (edges) { focus_frame(f); begin_drag(f, true, edges, e.x_root, e.y_root, e.button); return; }
    if (e.y >= f->th) return;

    if (f->cv->pointer_down(e.x, e.y)) { focus_frame(f); return; }

    focus_frame(f);
    if (f == last_click_f && e.time - last_click_t < 350) { toggle_maximize(f); last_click_f = nullptr; return; }
    last_click_f = f; last_click_t = e.time;
    begin_drag(f, false, 0, e.x_root, e.y_root, e.button);
}

static void on_button_release(XButtonEvent& e) {
    if (drag.active) { if (e.button == drag.button) end_drag(); return; }
    auto fi = by_frame.find(e.window);
    if (fi == by_frame.end()) return;
    Frame* f = fi->second;
    ui::Widget* w = f->cv->pointer_up(e.x, e.y);
    if (!w) return;
    if (w == f->bclose) close_frame(f);
    else if (w == f->bmax) toggle_maximize(f);
    else if (w == f->bmin) iconify(f);
}

static void on_motion(XEvent& ev) {
    while (XCheckTypedEvent(dpy, MotionNotify, &ev)) {}
    XMotionEvent& e = ev.xmotion;
    if (drag.active) { do_drag(e.x_root, e.y_root); return; }
    auto fi = by_frame.find(e.window);
    if (fi == by_frame.end()) return;
    Frame* f = fi->second;
    f->cv->pointer_move(e.x, e.y);
    set_edge_cursor(f, hit_edges(f, e.x, e.y));
}

static void on_configure_request(XConfigureRequestEvent& e) {
    auto it = by_client.find(e.window);
    if (it == by_client.end()) {
        XWindowChanges wc;
        wc.x = e.x; wc.y = e.y; wc.width = e.width; wc.height = e.height;
        wc.border_width = e.border_width; wc.sibling = e.above; wc.stack_mode = e.detail;
        XConfigureWindow(dpy, e.window, e.value_mask, &wc);
        return;
    }

    Frame* f = it->second;
    if (!f->maximized && !f->fullscreen) {
        ui::Rect area = compute_workarea(false);
        int cw = f->cw(), ch = f->ch();
        if (e.value_mask & CWWidth)  cw = std::min(e.width, std::max(1, area.w - 2 * f->bw));
        if (e.value_mask & CWHeight) ch = std::min(e.height, std::max(1, area.h - f->th - f->bw));
        f->w = cw + 2 * f->bw; f->h = ch + f->th + f->bw;
        if (e.value_mask & CWX) f->x = e.x - f->bw;
        if (e.value_mask & CWY) f->y = e.y - f->th;
        int fw = f->w, fh = f->h;
        f->x = std::clamp(f->x, area.x, std::max(area.x, area.x + area.w - fw));
        f->y = std::clamp(f->y, area.y, std::max(area.y, area.y + area.h - fh));
    }
    apply_geometry(f);
}

static void on_client_message(XClientMessageEvent& e) {
    auto it = by_client.find(e.window);
    if (it == by_client.end()) return;
    Frame* f = it->second;
    if (e.message_type == A.net_wm_moveresize) {
        // EWMH clients (GTK, Qt, Electron and others) request interactive
        // movement/resizing by sending this message to the root window.
        // data[0:1] are root coordinates, data[2] is the direction,
        // data[3] is the initiating mouse button, and data[4] is the source.
        const long direction = e.data.l[2];
        const unsigned button = static_cast<unsigned>(e.data.l[3]);
        if (direction == 11) { // _NET_WM_MOVERESIZE_CANCEL
            if (drag.active && drag.f == f) end_drag();
            return;
        }
        if (button == 0 || direction < 0 || direction > 8) return;
        unsigned edges = 0;
        switch (direction) {
            case 0: edges = E_T | E_L; break; // top-left
            case 1: edges = E_T; break;
            case 2: edges = E_T | E_R; break; // top-right
            case 3: edges = E_R; break;
            case 4: edges = E_B | E_R; break; // bottom-right
            case 5: edges = E_B; break;
            case 6: edges = E_B | E_L; break; // bottom-left
            case 7: edges = E_L; break;
            case 8: edges = 0; break;         // move
        }
        focus_frame(f);
        begin_drag(f, direction != 8, edges,
                   static_cast<int>(e.data.l[0]), static_cast<int>(e.data.l[1]), button);
    } else if (e.message_type == A.net_active) focus_frame(f);
    else if (e.message_type == A.net_close) close_frame(f);
    else if (e.message_type == A.wm_change_state && e.data.l[0] == IconicState) iconify(f);
    else if (e.message_type == A.net_wm_state) {
        long action = e.data.l[0];
        for (int i = 1; i <= 2; i++) {
            Atom a = (Atom)e.data.l[i];
            if (a == A.net_fullscreen) set_fullscreen(f, action == 1 || (action == 2 && !f->fullscreen));
            else if (a == A.net_max_v || a == A.net_max_h) {
                bool want = action == 1 || (action == 2 && !f->maximized);
                if (want != f->maximized) toggle_maximize(f);
            }
        }
    }
}

static void handle_event(XEvent& ev) {
    if (alt_tab.is_active() && alt_tab.handle_xevent(ev)) return;
    if (!shortcuts::manager().is_recording()) {
        if (ev.type == KeyPress && shortcuts::manager().handle_key_press(dpy, ev.xkey)) return;
        if (ev.type == KeyRelease && shortcuts::manager().handle_key_release(ev.xkey)) return;
        if (ev.type == ButtonPress &&
            (!wm().active_popup || ev.xbutton.window == root) &&
            shortcuts::manager().handle_button_press(ev.xbutton)) {
            if (wm().active_popup) wm().close_popup();
            return;
        }
    }
    // The active popup owns the pointer grab. Dispatch it before Explorer
    // windows so an outside click cannot be consumed by the underlying picker.
    if (wm().active_popup && wm().active_popup->is_open() &&
        wm().active_popup->handle_xevent(ev)) return;

    // File Explorer and every file-picker surface share ExplorerWindow. Route
    // owned-window events here so picker and normal Files windows use one path.
    if (xfiles::explorer_mgr().handle_xevent(ev)) return;
    if (taskbar.handle_xevent(ev)) return;

    switch (ev.type) {
	case MapRequest: {
		Window w = ev.xmaprequest.window;

		if (is_xlight_internal_window(w) || by_frame.count(w)) break;

		auto it = by_client.find(w);
		if (it != by_client.end()) {
			focus_frame(it->second);
		} else {
			manage(w, false);
		}
		break;}
    case ConfigureRequest: on_configure_request(ev.xconfigurerequest); break;
    case UnmapNotify: {
        auto it = by_client.find(ev.xunmap.window);
        if (it == by_client.end()) break;
        Frame* f = it->second;
        if (!ev.xunmap.send_event && f->ignore_unmap > 0) { f->ignore_unmap--; break; }
        unmanage(f, false);
        break; }
    case DestroyNotify: {
        auto it = by_client.find(ev.xdestroywindow.window);
        if (it != by_client.end()) unmanage(it->second, true);
        break; }
    case ClientMessage: on_client_message(ev.xclient); break;
    case PropertyNotify: {
        auto it = by_client.find(ev.xproperty.window);
        if (it == by_client.end()) break;
        Frame* f = it->second;
        Atom a = ev.xproperty.atom;
        if (a == A.net_wm_name || a == XA_WM_NAME) {
            f->title = get_title(ev.xproperty.window);
            f->label->set_text(f->title);
            taskbar.on_frame_updated(f);
        } else if (a == A.net_wm_icon) {
            if (f->icon) cairo_surface_destroy(f->icon);
            f->icon = sysutil::get_window_icon(dpy, f->client, 20);
            taskbar.on_frame_updated(f);
        } else if (a == XA_WM_CLASS) {
            f->wm_class = sysutil::get_wm_class(dpy, f->client);
            taskbar.on_frame_updated(f);
        } else if (a == XA_WM_HINTS || a == A.wm_protocols) {
            read_hints(f);
        } else if (a == A.gtk_frame_extents || a == A.motif_hints) {
            // Decoration mode is selected at initial management; do not reparent a live client for late hint changes.
        } else if (a == XA_WM_TRANSIENT_FOR || a == A.net_wm_state || a == A.net_wtype) {
            f->skip_taskbar = should_skip_taskbar(f->client, f->transient_for);
            taskbar.on_frame_updated(f);
        }
        break; }
    case ButtonPress:   on_button_press(ev.xbutton); break;
    case ButtonRelease: on_button_release(ev.xbutton); break;
    case MotionNotify:  on_motion(ev); break;
    case EnterNotify: {
        auto rh = by_resize_handle.find(ev.xcrossing.window);
        if (rh != by_resize_handle.end()) {
            set_edge_cursor(rh->second.first, rh->second.second);
            break;
        }
        auto it = by_frame.find(ev.xcrossing.window);
        if (it != by_frame.end()) {
            it->second->cv->pointer_move(ev.xcrossing.x, ev.xcrossing.y);
            set_edge_cursor(it->second, hit_edges(it->second, ev.xcrossing.x, ev.xcrossing.y));
        }
        break; }
    case LeaveNotify: {
        auto it = by_frame.find(ev.xcrossing.window);
        if (it != by_frame.end() && !it->second->cv->pressing()) {
            it->second->cv->pointer_leave();
            set_edge_cursor(it->second, 0);
        }
        break; }
    case Expose: {
        XExposeEvent& e = ev.xexpose;
        Rect r{e.x, e.y, e.width, e.height};
        auto it = by_frame.find(e.window);
        if (it != by_frame.end()) it->second->cv->expose(r);
        break; }
    }
}

// ------------------------------------------------------------------ setup
static void on_signal(int sig) {
    if (sig == SIGUSR1) reload_flag = 1;
    quit_flag = 1;
}
static void on_child(int) { while (waitpid(-1, nullptr, WNOHANG) > 0) {} }

static void setup_signals() {
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, nullptr); sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGHUP, &sa, nullptr); sigaction(SIGUSR1, &sa, nullptr);
    sa.sa_handler = on_child; sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, nullptr);
}

static void setup_atoms() {
    auto I = [](const char* n) { return XInternAtom(dpy, n, False); };
    A.wm_protocols = I("WM_PROTOCOLS"); A.wm_delete = I("WM_DELETE_WINDOW"); A.wm_take_focus = I("WM_TAKE_FOCUS");
    A.wm_state = I("WM_STATE"); A.wm_change_state = I("WM_CHANGE_STATE"); A.utf8 = I("UTF8_STRING");
    A.net_wm_name = I("_NET_WM_NAME"); A.net_wm_icon = I("_NET_WM_ICON"); A.net_supported = I("_NET_SUPPORTED");
    A.net_check = I("_NET_SUPPORTING_WM_CHECK"); A.net_client_list = I("_NET_CLIENT_LIST");
    A.net_active = I("_NET_ACTIVE_WINDOW"); A.net_close = I("_NET_CLOSE_WINDOW");
    A.net_wm_state = I("_NET_WM_STATE"); A.net_fullscreen = I("_NET_WM_STATE_FULLSCREEN");
    A.net_skip_taskbar = I("_NET_WM_STATE_SKIP_TASKBAR");
    A.net_max_v = I("_NET_WM_STATE_MAXIMIZED_VERT"); A.net_max_h = I("_NET_WM_STATE_MAXIMIZED_HORZ");
    A.net_wtype = I("_NET_WM_WINDOW_TYPE"); A.net_wt_dock = I("_NET_WM_WINDOW_TYPE_DOCK");
    A.net_wt_desktop = I("_NET_WM_WINDOW_TYPE_DESKTOP"); A.net_wt_splash = I("_NET_WM_WINDOW_TYPE_SPLASH");
    A.net_wt_notif = I("_NET_WM_WINDOW_TYPE_NOTIFICATION");
    A.net_wt_dialog = I("_NET_WM_WINDOW_TYPE_DIALOG");
    A.net_ndesk = I("_NET_NUMBER_OF_DESKTOPS"); A.net_cdesk = I("_NET_CURRENT_DESKTOP");
    A.net_geom = I("_NET_DESKTOP_GEOMETRY"); A.net_workarea = I("_NET_WORKAREA");
    A.net_wm_moveresize = I("_NET_WM_MOVERESIZE");
    A.gtk_frame_extents = I("_GTK_FRAME_EXTENTS"); A.motif_hints = I("_MOTIF_WM_HINTS");
}

static void setup_ewmh() {
    XSetWindowAttributes a;
    a.override_redirect = True;
    wm_check_win = XCreateWindow(dpy, root, -1, -1, 1, 1, 0, CopyFromParent, InputOnly,
                                 CopyFromParent, CWOverrideRedirect, &a);
    XChangeProperty(dpy, root, A.net_check, XA_WINDOW, 32, PropModeReplace, (unsigned char*)&wm_check_win, 1);
    XChangeProperty(dpy, wm_check_win, A.net_check, XA_WINDOW, 32, PropModeReplace, (unsigned char*)&wm_check_win, 1);
    XChangeProperty(dpy, wm_check_win, A.net_wm_name, A.utf8, 8, PropModeReplace, (const unsigned char*)"Xlight", 6);
    Atom sup[] = {A.net_supported, A.net_check, A.net_client_list, A.net_active, A.net_close, A.net_wm_state,
                  A.net_fullscreen, A.net_max_v, A.net_max_h, A.net_skip_taskbar, A.net_wtype, A.net_ndesk, A.net_cdesk,
                  A.net_geom, A.net_workarea, A.net_wm_moveresize};
    XChangeProperty(dpy, root, A.net_supported, XA_ATOM, 32, PropModeReplace, (unsigned char*)sup, sizeof sup / sizeof *sup);
    long one = 1, zero = 0, geom[2] = {scr_w, scr_h};
    XChangeProperty(dpy, root, A.net_ndesk, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&one, 1);
    XChangeProperty(dpy, root, A.net_cdesk, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&zero, 1);
    XChangeProperty(dpy, root, A.net_geom, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)geom, 2);
    update_client_list();
}

static void setup_cursors() {
    cur_arrow = XCreateFontCursor(dpy, XC_left_ptr);
    XDefineCursor(dpy, root, cur_arrow);
    cur_edge[E_L] = XCreateFontCursor(dpy, XC_left_side);         cur_edge[E_R] = XCreateFontCursor(dpy, XC_right_side);
    cur_edge[E_T] = XCreateFontCursor(dpy, XC_top_side);          cur_edge[E_B] = XCreateFontCursor(dpy, XC_bottom_side);
    cur_edge[E_T | E_L] = XCreateFontCursor(dpy, XC_top_left_corner);
    cur_edge[E_T | E_R] = XCreateFontCursor(dpy, XC_top_right_corner);
    cur_edge[E_B | E_L] = XCreateFontCursor(dpy, XC_bottom_left_corner);
    cur_edge[E_B | E_R] = XCreateFontCursor(dpy, XC_bottom_right_corner);
}

static void setup_keys() {
    shortcuts::manager().load();
    shortcuts::manager().grab_all(dpy, root);
}

static void setup_svg_icons() {
    const char* xdg = getenv("XDG_CONFIG_HOME"); const char* home = getenv("HOME");
    std::string dir = xdg ? std::string(xdg) : std::string(home ? home : "") + "/.config";
    dir += "/xlight/icons/";
    const char* names[4] = {"close.svg", "minimize.svg", "maximize.svg", "restore.svg"};
    for (int i = 0; i < 4; i++) {
        std::string p = dir + names[i];
        if (access(p.c_str(), R_OK) == 0) g_svg[i] = ui::load_svg_icon(p, 16);
    }
}

static void setup_wm_bridge() {
    auto& api = wm();
    api.dpy = dpy;
    api.root = root;
    api.scr_w = scr_w;
    api.scr_h = scr_h;
    api.frames = &frames;
    api.mru = &mru;
    api.focus_frame = [](Frame* f) { focus_frame(f); };
    api.iconify_frame = [](Frame* f) { if (f) iconify(f); };
    api.restore_frame = [](Frame* f) { if (f) restore_frame(f); };
    api.set_maximized_frame = [](Frame* f, bool on) { set_maximized(f, on); };
    api.set_fullscreen_frame = [](Frame* f, bool on) { if (f) set_fullscreen(f, on); };
    api.close_frame = [](Frame* f) { if (f) close_frame(f); };
    api.close_frames = [](const std::vector<Frame*>& group) { close_frames(group); };
    api.force_quit_frame = [](Frame* f) { if (f) XKillClient(dpy, f->client); };
    api.spawn = [](const char* c) { spawn(c); };
    api.update_workarea = []() { update_workarea_all(); };
    api.restore_wm_focus = []() {
        if (focused && focused->input) XSetInputFocus(dpy, focused->client, RevertToPointerRoot, CurrentTime);
        else XSetInputFocus(dpy, root, RevertToPointerRoot, CurrentTime);
    };
    api.manage_client_window = [](Window w) {
        if (!w || by_client.count(w) || by_frame.count(w)) return false;
        manage(w, false);
        return by_client.count(w) != 0;
    };
    api.reload_wm = []() { reload_flag = 1; quit_flag = 1; };
    api.get_workarea = [](bool fs) { return compute_workarea(fs); };

    api.show_desktop = []() { show_desktop(); };
    api.snap_focused = [](bool right) { if (focused) snap_frame(focused, right); };
    api.close_focused = []() { if (focused) close_frame(focused); };
    api.maximize_focused = []() { if (focused) toggle_maximize(focused); };
    api.minimize_focused = []() { if (focused) iconify(focused); };
    api.fullscreen_focused = []() { if (focused) set_fullscreen(focused, !focused->fullscreen); };
    api.start_alt_tab = [](bool reverse) {
        if (wm().active_popup) wm().close_popup();
        alt_tab.begin(reverse);
    };
    api.quit_wm = []() { quit_flag = 1; };
    api.reload_shortcuts = []() { shortcuts::manager().grab_all(dpy, root); };
    api.set_shortcut_recording = [](bool rec) { shortcuts::manager().set_recording(rec, dpy, root); };
}

struct ScopedXServerGrab {
    Display* display = nullptr;
    explicit ScopedXServerGrab(Display* d) : display(d) {
        if (display) XGrabServer(display);
    }
    ~ScopedXServerGrab() { release(); }
    void release() {
        if (!display) return;
        XUngrabServer(display);
        XSync(display, False);
        display = nullptr;
    }
};

static void scan_existing() {
    load_reload_state();

    Window r = None, p = None;
    Window* kids = nullptr;
    unsigned n = 0;

    ScopedXServerGrab server_grab(dpy);

    if (XQueryTree(dpy, root, &r, &p, &kids, &n)) {
        for (unsigned i = 0; i < n; i++) {
            Window w = kids[i];

            if (is_xlight_internal_window(w)) continue;

            XWindowAttributes wa;
            if (!XGetWindowAttributes(dpy, w, &wa) || wa.override_redirect) continue;
            if (wa.c_class == InputOnly) continue;

            auto rit = reload_entries.find(w);

            long st = WithdrawnState;
            bool has_state = get_wm_state_value(w, st);

            bool iconic = has_state && (st == IconicState);
            bool normal = has_state && (st == NormalState);

            if (rit != reload_entries.end()) {
                manage(w, true, &rit->second, iconic || rit->second.iconic);
                continue;
            }

            // Adopt viewable or ICCCM-active (NormalState/IconicState) windows.
            // Do not adopt unmapped helper windows that lack WM_STATE or are WithdrawnState.
            bool should_manage =
                (wa.map_state == IsViewable) ||
                (wa.map_state == IsUnviewable) ||
                iconic ||                normal;

            if (should_manage) {
                manage(w, true, nullptr, iconic);
            }
        }

        if (kids) XFree(kids);
    }

    server_grab.release();

    if (!reload_mru.empty()) {
        std::vector<Frame*> ordered;

        for (Window cid : reload_mru) {
            auto it = by_client.find(cid);
            if (it != by_client.end()) ordered.push_back(it->second);
        }

        for (auto* f : mru) {
            if (std::find(ordered.begin(), ordered.end(), f) == ordered.end()) {
                ordered.push_back(f);
            }
        }

        mru.swap(ordered);
    }

    if (reload_focused_client) {
        auto it = by_client.find(reload_focused_client);
        if (it != by_client.end() && !it->second->iconic) {
            focus_frame(it->second);
        } else {
            focus_frame(first_visible());
        }
    } else if (!frames.empty()) {
        focus_frame(first_visible());
    }

    reload_entries.clear();
    reload_mru.clear();
    reload_focused_client = 0;
}

static void run_autostart() {
    const char* xdg = getenv("XDG_CONFIG_HOME"); const char* home = getenv("HOME");
    std::string p = (xdg ? std::string(xdg) : std::string(home ? home : "") + "/.config") + "/xlight/autostart";
    if (access(p.c_str(), X_OK) == 0) spawn(p.c_str());
}

int main(int argc, char** argv) {
    std::setlocale(LC_CTYPE, "");
    XSetLocaleModifiers("");
    for (int i = 0; i < argc; i++) g_argv.push_back(argv[i]);
    g_argv.push_back(nullptr);
    g_exe_path = resolve_self_exe(argv[0]);
    if (!lang::initialize(g_exe_path)) {
        std::fprintf(stderr, "xlight: language database unavailable (%s); using source-language labels\n",
                     lang::last_error().c_str());
    }

    bool is_reloading = (getenv("XLIGHT_RELOADING") != nullptr);
    unsetenv("XLIGHT_RELOADING");
    const char* debug_env = std::getenv("XLIGHT_DEBUG");
    if (debug_env && *debug_env && std::strcmp(debug_env, "0") != 0) debug_on = true;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--debug")) debug_on = true;
        else {
            printf("usage: xlight [--debug]\n"
                   "  Shortcuts are configurable in Settings -> Shortcuts (~/.config/xlight/shortcuts.json)\n");
            return 0;
        }
    }
    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "xlight: cannot open display\n"); return 1; }
    root = DefaultRootWindow(dpy);
    scr_w = DisplayWidth(dpy, DefaultScreen(dpy)); scr_h = DisplayHeight(dpy, DefaultScreen(dpy));

    XSetErrorHandler(xerror_start);
    XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | ButtonPressMask);
    XSync(dpy, False);
    XSetErrorHandler(xerror);

    ui::ctx().init(dpy);
    load_placements();
    setup_signals(); setup_atoms(); setup_cursors(); setup_ewmh(); setup_keys(); setup_svg_icons();
    setup_wm_bridge();
    {
        auto& gpu_cache = xlight::graphics::launcher::cached_gpu_state();
        gpu_cache.refresh_local();
        const size_t usable_gpus = static_cast<size_t>(std::count_if(
            gpu_cache.gpus.begin(), gpu_cache.gpus.end(),
            [](const xlight::graphics::GpuDevice& g) {
                return !g.bound_driver.empty() && g.has_render_node && g.render_node_accessible;
            }));
        auto sync_gpu_session = [](xlight::graphics::launcher::CachedGpuState& cache) {
            (void)xlight::graphics::ensure_auto_gpu_preferences(
                cache.store, cache.gpus, cache.switcheroo, true);
            const auto sess = xlight::graphics::build_session_env_plan(
                cache.store.default_policy(), cache.store.default_policy_pci(),
                cache.gpus, cache.switcheroo);
            (void)xlight::graphics::sync_environment_d_file(sess);
            const std::string cmd = xlight::graphics::build_dbus_systemd_sync_command(sess);
            wm().async.run(cmd, nullptr);
        };
        if (usable_gpus >= 2) {
            const auto gen = ++gpu_cache.generation;
            wm().async.run(
                "if command -v switcherooctl >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 2s switcherooctl list 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?",
                [gen, sync_gpu_session](const std::string& out) {
                    auto& cache = xlight::graphics::launcher::cached_gpu_state();
                    if (gen != cache.generation) return;
                    cache.switcheroo = xlight::graphics::parse_switcherooctl_probe_result(
                        xlight::graphics::make_shell_probe_result(out), cache.gpus);
                    xlight::graphics::apply_switcheroo_roles(cache.gpus, cache.switcheroo);
                    sync_gpu_session(cache);
                });
        } else {
            sync_gpu_session(gpu_cache);
        }
    }
    taskbar.init();
    xsettings::manager().start(dpy);
    if (!theme::preferences().wallpaper_path.empty()) {
        std::string wallpaper_error;
        if (!appearance::apply_wallpaper(dpy,root,theme::preferences().wallpaper_path,
                                         theme::preferences().wallpaper_fit,&wallpaper_error))
            std::fprintf(stderr,"xlight: wallpaper not restored: %s\n",wallpaper_error.c_str());
    }
    // Keep the desktop identity and supported toolkit portal opt-in available
    // to applications launched by Xlight. GTK_USE_PORTAL=1 enables the GTK 3
    // GtkFileChooserNative route into the standard XDG FileChooser portal.
    // The session launcher also imports it into D-Bus/systemd activation.
    // Do not force GIO_USE_PORTALS: that is an opt-in/debug override, not the
    // Xlight desktop policy. The GTK3 legacy-dialog bridge is loaded separately
    // through GTK3_MODULES by the session launcher (never GTK_MODULES/GTK2).
    setenv("XDG_CURRENT_DESKTOP", "xlight", 1);
    setenv("XDG_SESSION_DESKTOP", "xlight", 1);
    setenv("DESKTOP_SESSION", "xlight", 1);
    setenv("XDG_SESSION_TYPE", "x11", 1);
    setenv("GTK_USE_PORTAL", "1", 1);
    update_workarea_all();
    scan_existing();
    if (!is_reloading) {
        run_autostart();
    }

    const int xfd = ConnectionNumber(dpy);
    while (!quit_flag) {
        XEvent ev;
        while (XPending(dpy)) { XNextEvent(dpy, &ev); handle_event(ev); }

        ui::ctx().sched.run(anim::now_ms());
        ui::ctx().flush_dirty();
        XFlush(dpy);

        if (XPending(dpy)) continue;
        std::vector<pollfd> pfds;
        pfds.push_back({xfd, POLLIN, 0});
        wm().async.append_pollfds(pfds);
        taskbar.append_pollfds(pfds);

        int timeout = ui::ctx().sched.timeout_ms(anim::now_ms());
        const int network_timeout = taskbar.async_timeout_ms();
        if (network_timeout >= 0)
            timeout = timeout < 0 ? network_timeout : std::min(timeout, network_timeout);

        int ret = poll(pfds.data(), (nfds_t)pfds.size(), timeout);
        if (ret > 0) {
            bool async_ready = false;
            for (size_t i = 1; i < pfds.size(); ++i)
                async_ready = async_ready || pfds[i].revents != 0;
            if (async_ready) wm().async.handle_poll();
            taskbar.handle_async_poll();
        }
        taskbar.tick_async();
    }

    alt_tab.cancel();
    wm().close_popup();
    xsettings::manager().stop();
    save_placements();
    if (reload_flag) save_reload_state();

    XSelectInput(dpy, root, NoEventMask);
    XSync(dpy, False);
    while (!frames.empty()) unmanage(frames.back(), false, reload_flag != 0);
    taskbar.close_settings();
    xfiles::explorer_mgr().close_all();
    wm().release_input_grabs();
    XSync(dpy, False);
    XCloseDisplay(dpy);

    if (reload_flag) {
        setenv("XLIGHT_RELOADING", "1", 1);

        std::string exe = resolve_self_exe(g_argv[0]);
        if (exe.empty()) exe = g_exe_path;

        if (!exe.empty() && access(exe.c_str(), X_OK) == 0) {
            execv(exe.c_str(), g_argv.data());
        }

        execvp(g_argv[0], g_argv.data());

        perror("xlight: reload exec failed");
        return 1;
    }
    return 0;
}