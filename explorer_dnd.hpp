// explorer_dnd.hpp - XDND v5 drag-and-drop source & target support for Xlight File Explorer.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/cursorfont.h>
#include <poll.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "explorer_ops.hpp"

namespace xfiles {

struct DndAtoms {
    Atom aware = 0, proxy = 0, enter = 0, position = 0, status = 0, leave = 0, drop = 0, finished = 0;
    Atom selection = 0, type_list = 0;
    Atom act_copy = 0, act_move = 0;
    Atom uri_list = 0, gnome_files = 0, targets = 0, drop_prop = 0;

    void init(Display* dpy) {
        if (!dpy || aware) return;
        aware       = XInternAtom(dpy, "XdndAware", False);
        proxy       = XInternAtom(dpy, "XdndProxy", False);
        enter       = XInternAtom(dpy, "XdndEnter", False);
        position    = XInternAtom(dpy, "XdndPosition", False);
        status      = XInternAtom(dpy, "XdndStatus", False);
        leave       = XInternAtom(dpy, "XdndLeave", False);
        drop        = XInternAtom(dpy, "XdndDrop", False);
        finished    = XInternAtom(dpy, "XdndFinished", False);
        selection   = XInternAtom(dpy, "XdndSelection", False);
        type_list   = XInternAtom(dpy, "XdndTypeList", False);
        act_copy    = XInternAtom(dpy, "XdndActionCopy", False);
        act_move    = XInternAtom(dpy, "XdndActionMove", False);
        uri_list    = XInternAtom(dpy, "text/uri-list", False);
        gnome_files = XInternAtom(dpy, "x-special/gnome-copied-files", False);
        targets     = XInternAtom(dpy, "TARGETS", False);
        drop_prop   = XInternAtom(dpy, "XLIGHT_XDND_DATA", False);
    }
};

class ExplorerDnd {
    DndAtoms a_;
    bool dragging_ = false;
    std::vector<std::string> src_paths_;
    bool force_copy_ = false;

    Window ext_target_ = 0;
    Window ext_raw_target_ = 0;
    int ext_version_ = 5;
    bool ext_accepted_ = false;
    bool ext_status_seen_ = false;
    bool waiting_status_ = false;
    bool has_pending_pos_ = false;
    int pending_rx_ = 0, pending_ry_ = 0;
    Time pending_time_ = 0;
    Time last_pos_time_ = 0;
    Window self_win_ = 0;

    Window incoming_src_ = 0;
    Atom incoming_action_ = 0;
    bool incoming_gnome_ = false;
    Time drop_time_ = 0;
    bool drop_pending_ = false;

    Cursor cur_drag_ = 0;
    Cursor cur_accept_ = 0;

    static bool dbg_enabled() {
        static int v = -1;
        if (v < 0) v = (std::getenv("XLIGHT_DND_DEBUG") != nullptr) ? 1 : 0;
        return v == 1;
    }

    static Window get_xdnd_proxy(Display* dpy, Window w, Atom proxy_atom) {
        Atom type = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
        Window pw = 0;
        if (XGetWindowProperty(dpy, w, proxy_atom, 0, 1, False, XA_WINDOW,
                               &type, &fmt, &n, &after, &data) == Success && data) {
            if (n >= 1 && fmt == 32) pw = (Window)((long*)data)[0];
            XFree(data);
        }
        return pw;
    }

    static int get_xdnd_aware(Display* dpy, Window w, Atom aware_atom) {
        Atom type = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
        int ver = 0;
        if (XGetWindowProperty(dpy, w, aware_atom, 0, 1, False, AnyPropertyType,
                               &type, &fmt, &n, &after, &data) == Success && data) {
            if (n >= 1 && fmt == 32) ver = (int)((long*)data)[0];
            XFree(data);
        }
        return ver;
    }

    struct TargetHit { Window target = 0; Window raw = 0; int ver = 0; };

    static TargetHit find_xdnd_target_rec(Display* dpy, Window w, Window self_win,
                                          Atom aware_atom, Atom proxy_atom,
                                          int rx, int ry, int ox, int oy) {
        Window r_ret = None, p_ret = None;
        Window* kids = nullptr;
        unsigned n = 0;
        if (!XQueryTree(dpy, w, &r_ret, &p_ret, &kids, &n)) return {};

        TargetHit found{};
        for (int i = (int)n - 1; i >= 0; i--) {
            Window kw = kids[i];
            if (kw == self_win) continue;
            XWindowAttributes wa{};
            if (!XGetWindowAttributes(dpy, kw, &wa) || wa.map_state != IsViewable) continue;
            if (wa.c_class == InputOnly) continue;
            int wx = ox + wa.x, wy = oy + wa.y;
            int bw = wa.border_width;
            if (rx < wx || ry < wy || rx >= wx + wa.width + 2 * bw || ry >= wy + wa.height + 2 * bw) continue;

            auto sub = find_xdnd_target_rec(dpy, kw, self_win, aware_atom, proxy_atom,
                                            rx, ry, wx + bw, wy + bw);
            if (sub.target) { found = sub; break; }

            Window target_w = kw;
            if (Window px = get_xdnd_proxy(dpy, kw, proxy_atom)) {
                if (get_xdnd_proxy(dpy, px, proxy_atom) == px) target_w = px;
            }
            int ver = get_xdnd_aware(dpy, target_w, aware_atom);
            if (ver <= 0 && target_w != kw) ver = get_xdnd_aware(dpy, kw, aware_atom);
            if (ver > 0) { found = {target_w, kw, ver}; break; }
        }
        if (kids) XFree(kids);
        return found;
    }

    static void send_client_msg(Display* dpy, Window dst, Atom type,
                                long d0, long d1, long d2, long d3, long d4) {
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = dst;
        ev.xclient.message_type = type;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = d0;
        ev.xclient.data.l[1] = d1;
        ev.xclient.data.l[2] = d2;
        ev.xclient.data.l[3] = d3;
        ev.xclient.data.l[4] = d4;
        XSendEvent(dpy, dst, False, NoEventMask, &ev);
        XFlush(dpy);
    }

    void update_grab_cursor(Display* dpy, bool accepted) {
        if (!dragging_) return;
        XChangeActivePointerGrab(dpy,
                                 ButtonMotionMask | ButtonReleaseMask | PointerMotionMask,
                                 accepted ? cur_accept_ : cur_drag_, CurrentTime);
    }

    void send_position(Display* dpy, Window win, int rx, int ry, Time ev_time) {
        if (!ext_target_) return;
        long pos = ((long)(rx & 0xFFFF) << 16) | ((long)(ry & 0xFFFF));
        Atom act = a_.act_copy;
        if (dbg_enabled()) {
            std::fprintf(stderr, "[dnd] XdndPosition to=0x%lx (%d,%d)\n",
                         (unsigned long)ext_target_, rx, ry);
        }
        send_client_msg(dpy, ext_target_, a_.position, (long)win, 0, pos, (long)ev_time, (long)act);
        waiting_status_ = true;
        has_pending_pos_ = false;
        last_pos_time_ = ev_time;
    }

public:
    bool is_dragging() const { return dragging_; }

    void cancel_drag(Display* dpy, Window win) {
        if (!dragging_) return;
        dragging_ = false;
        if (ext_target_) send_client_msg(dpy, ext_target_, a_.leave, (long)win, 0, 0, 0, 0);
        if (dpy) {
            XUngrabPointer(dpy, CurrentTime);
            XFlush(dpy);
        }
        ext_target_ = 0;
        ext_raw_target_ = 0;
        ext_accepted_ = false;
        ext_status_seen_ = false;
        waiting_status_ = false;
        has_pending_pos_ = false;
        src_paths_.clear();
        self_win_ = 0;
    }

    bool drop_pending() const { return drop_pending_; }
    const std::vector<std::string>& source_paths() const { return src_paths_; }

    void init_window(Display* dpy, Window win) {
        a_.init(dpy);
        long ver = 5;
        XChangeProperty(dpy, win, a_.aware, XA_ATOM, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(&ver), 1);
        if (!cur_drag_)   cur_drag_   = XCreateFontCursor(dpy, XC_hand2);
        if (!cur_accept_) cur_accept_ = XCreateFontCursor(dpy, XC_plus);
    }

    void begin_drag(Display* dpy, Window win, const std::vector<std::string>& paths,
                    bool copy_mod, Time ev_time) {
        if (!dpy || !win || paths.empty()) return;
        a_.init(dpy);
        src_paths_ = paths;
        force_copy_ = copy_mod;
        dragging_ = true;
        self_win_ = win;
        ext_target_ = 0;
        ext_raw_target_ = 0;
        ext_accepted_ = false;
        ext_status_seen_ = false;
        waiting_status_ = false;
        has_pending_pos_ = false;
        last_pos_time_ = 0;

        Atom types[2] = {a_.uri_list, a_.gnome_files};
        XChangeProperty(dpy, win, a_.type_list, XA_ATOM, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(types), 2);
        // Use the actual event timestamp (never CurrentTime) so immediate XdndPosition
        // SelectionRequests never fail ICCCM timestamp ordering against ownership time.
        Time use_t = ev_time ? ev_time : CurrentTime;
        XSetSelectionOwner(dpy, a_.selection, win, use_t);
        if (XGetSelectionOwner(dpy, a_.selection) != win && use_t != CurrentTime) {
            XSetSelectionOwner(dpy, a_.selection, win, CurrentTime);
        }
        int grab_rc = XGrabPointer(dpy, win, False,
                                   ButtonMotionMask | ButtonReleaseMask | PointerMotionMask,
                                   GrabModeAsync, GrabModeAsync, None, cur_drag_, use_t);
        if (grab_rc == GrabInvalidTime) {
            grab_rc = XGrabPointer(dpy, win, False,
                                   ButtonMotionMask | ButtonReleaseMask | PointerMotionMask,
                                   GrabModeAsync, GrabModeAsync, None, cur_drag_, CurrentTime);
        }
        if (grab_rc != GrabSuccess) {
            dragging_ = false;
            if (dbg_enabled()) {
                std::fprintf(stderr, "[dnd] XGrabPointer failed rc=%d\n", grab_rc);
            }
            return;
        }
        XFlush(dpy);
        if (dbg_enabled()) {
            std::fprintf(stderr, "[dnd] begin_drag paths=%zu owner_time=%lu\n",
                         src_paths_.size(), (unsigned long)use_t);
        }
    }

    void update_external_hover(Display* dpy, Window root, Window win, int rx, int ry,
                               bool inside_self, Time ev_time, bool copy_mod) {
        if (!dragging_) return;
        force_copy_ = copy_mod;
        if (inside_self) {
            if (ext_target_) {
                send_client_msg(dpy, ext_target_, a_.leave, (long)win, 0, 0, 0, 0);
                ext_target_ = 0;
                ext_raw_target_ = 0;
                ext_accepted_ = false;
                ext_status_seen_ = false;
                waiting_status_ = false;
                has_pending_pos_ = false;
                update_grab_cursor(dpy, false);
            }
            return;
        }

        TargetHit hit = find_xdnd_target_rec(dpy, root, win, a_.aware, a_.proxy, rx, ry, 0, 0);
        if (hit.target != ext_target_) {
            if (ext_target_) send_client_msg(dpy, ext_target_, a_.leave, (long)win, 0, 0, 0, 0);
            ext_target_ = hit.target;
            ext_raw_target_ = hit.raw;
            ext_version_ = std::clamp(hit.ver, 3, 5);
            ext_accepted_ = false;
            ext_status_seen_ = false;
            waiting_status_ = false;
            has_pending_pos_ = false;
            update_grab_cursor(dpy, false);
            if (dbg_enabled()) {
                std::fprintf(stderr, "[dnd] target=0x%lx ver=%d at (%d,%d)\n",
                             (unsigned long)ext_target_, ext_version_, rx, ry);
            }
            if (ext_target_) {
                long flags = ((long)ext_version_ << 24);
                send_client_msg(dpy, ext_target_, a_.enter, (long)win, flags,
                                (long)a_.uri_list, (long)a_.gnome_files, 0);
                send_position(dpy, win, rx, ry, ev_time);
            }
            return;
        }
        if (ext_target_) {
            bool timed_out = (ev_time != 0 && last_pos_time_ != 0 &&
                              (uint32_t)(ev_time - last_pos_time_) > 150U);
            if (!waiting_status_ || timed_out) {
                send_position(dpy, win, rx, ry, ev_time);
            } else {
                has_pending_pos_ = true;
                pending_rx_ = rx;
                pending_ry_ = ry;
                pending_time_ = ev_time;
            }
        }
    }

    bool finish_drag(Display* dpy, Window win, bool inside_self, Time ev_time) {
        if (!dragging_) return false;
        dragging_ = false;
        XUngrabPointer(dpy, ev_time ? ev_time : CurrentTime);
        XFlush(dpy);

        if (inside_self) {
            if (ext_target_) send_client_msg(dpy, ext_target_, a_.leave, (long)win, 0, 0, 0, 0);
            ext_target_ = 0;
            ext_raw_target_ = 0;
            ext_accepted_ = false;
            ext_status_seen_ = false;
            waiting_status_ = false;
            has_pending_pos_ = false;
            return true;
        }

        if (ext_target_ && !ext_accepted_) {
            struct ReqPredArg { Window w; Atom sel; };
            struct StatusPredArg { Window w; Atom status; Window t1; Window t2; };
            ReqPredArg rarg{win, a_.selection};
            StatusPredArg sarg{win, a_.status, ext_target_, ext_raw_target_};
            auto rpred = [](Display*, XEvent* ev, XPointer arg) -> Bool {
                auto* p = reinterpret_cast<ReqPredArg*>(arg);
                return ev->type == SelectionRequest &&
                       ev->xselectionrequest.owner == p->w &&
                       ev->xselectionrequest.selection == p->sel;
            };
            auto spred = [](Display*, XEvent* ev, XPointer arg) -> Bool {
                auto* p = reinterpret_cast<StatusPredArg*>(arg);
                return ev->type == ClientMessage &&
                       ev->xclient.window == p->w &&
                       ev->xclient.message_type == p->status &&
                       ((Window)ev->xclient.data.l[0] == p->t1 || (Window)ev->xclient.data.l[0] == p->t2);
            };
            auto pump = [&]() {
                XEvent xev{};
                while (XCheckIfEvent(dpy, &xev, rpred, reinterpret_cast<XPointer>(&rarg))) {
                    handle_selection_request(dpy, xev.xselectionrequest);
                }
                while (XCheckIfEvent(dpy, &xev, spred, reinterpret_cast<XPointer>(&sarg))) {
                    ext_status_seen_ = true;
                    waiting_status_ = false;
                    if ((xev.xclient.data.l[1] & 1L) != 0) ext_accepted_ = true;
                }
            };
            XSync(dpy, False);
            pump();
            if (waiting_status_ && !ext_accepted_) {
                for (int tries = 0; tries < 3 && waiting_status_ && !ext_accepted_; tries++) {
                    pollfd pfd{ConnectionNumber(dpy), POLLIN, 0};
                    if (poll(&pfd, 1, 15) <= 0) break;
                    pump();
                }
            }
            if (has_pending_pos_ && !ext_accepted_) {
                send_position(dpy, win, pending_rx_, pending_ry_, ev_time ? ev_time : pending_time_);
                ext_status_seen_ = false;
            }
            for (int tries = 0; tries < 2 && !ext_status_seen_ && !ext_accepted_; tries++) {
                pollfd pfd{ConnectionNumber(dpy), POLLIN, 0};
                if (poll(&pfd, 1, 15) <= 0) break;
                pump();
            }
        }

        if (dbg_enabled()) {
            std::fprintf(stderr, "[dnd] finish_drag target=0x%lx accepted=%d\n",
                         (unsigned long)ext_target_, ext_accepted_ ? 1 : 0);
        }
        if (ext_target_ && ext_accepted_) {
            send_client_msg(dpy, ext_target_, a_.drop, (long)win, 0, (long)ev_time, 0, 0);
        } else if (ext_target_) {
            send_client_msg(dpy, ext_target_, a_.leave, (long)win, 0, 0, 0, 0);
        }
        ext_target_ = 0;
        ext_raw_target_ = 0;
        ext_accepted_ = false;
        ext_status_seen_ = false;
        waiting_status_ = false;
        has_pending_pos_ = false;
        return false;
    }

    bool handle_selection_request(Display* dpy, XSelectionRequestEvent& req) const {
        if (req.selection != a_.selection || src_paths_.empty()) return false;
        XSelectionEvent resp{};
        resp.type = SelectionNotify;
        resp.display = dpy;
        resp.requestor = req.requestor;
        resp.selection = req.selection;
        resp.target = req.target;
        resp.time = req.time;
        resp.property = None;

        Atom prop = (req.property == None) ? req.target : req.property;
        if (req.target == a_.targets) {
            Atom list[3] = {a_.targets, a_.uri_list, a_.gnome_files};
            XChangeProperty(dpy, req.requestor, prop, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<unsigned char*>(list), 3);
            resp.property = prop;
        } else if (req.target == a_.uri_list) {
            std::string payload;
            for (const auto& p : src_paths_) payload += url_encode_path(p) + "\r\n";
            XChangeProperty(dpy, req.requestor, prop, a_.uri_list, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(payload.data()), (int)payload.size());
            resp.property = prop;
        } else if (req.target == a_.gnome_files) {
            std::string payload = "copy";
            for (const auto& p : src_paths_) payload += "\n" + url_encode_path(p);
            XChangeProperty(dpy, req.requestor, prop, a_.gnome_files, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(payload.data()), (int)payload.size());
            resp.property = prop;
        }

        if (dbg_enabled()) {
            char* tn = XGetAtomName(dpy, req.target);
            std::fprintf(stderr, "[dnd] SelectionRequest target=%s req=0x%lx ok=%d\n",
                         tn ? tn : "?", (unsigned long)req.requestor, resp.property != None ? 1 : 0);
            if (tn) XFree(tn);
        }

        XSendEvent(dpy, req.requestor, False, 0, reinterpret_cast<XEvent*>(&resp));
        XFlush(dpy);
        return true;
    }

    bool handle_client_message(Display* dpy, Window win, XClientMessageEvent& e,
                               std::function<void(int rx, int ry)> on_target_hover,
                               std::function<void()> on_target_leave) {
        a_.init(dpy);
        if (e.message_type == a_.status) {
            Window from = (Window)e.data.l[0];
            if (ext_target_ && (from == ext_target_ || from == ext_raw_target_)) {
                ext_status_seen_ = true;
                waiting_status_ = false;
                bool acc = (e.data.l[1] & 1L) != 0;
                if (dbg_enabled()) {
                    std::fprintf(stderr, "[dnd] XdndStatus from=0x%lx acc=%d flags=0x%lx act=0x%lx\n",
                                 (unsigned long)e.data.l[0], acc ? 1 : 0,
                                 (unsigned long)e.data.l[1], (unsigned long)e.data.l[4]);
                }
                if (acc != ext_accepted_) {
                    ext_accepted_ = acc;
                    update_grab_cursor(dpy, ext_accepted_);
                }
                if (dragging_ && has_pending_pos_ && self_win_) {
                    send_position(dpy, self_win_, pending_rx_, pending_ry_, pending_time_);
                }
            }
            return true;
        }
        if (e.message_type == a_.finished) {
            return true;
        }
        if (e.message_type == a_.enter) {
            incoming_src_ = (Window)e.data.l[0];
            incoming_gnome_ = false;
            return true;
        }
        if (e.message_type == a_.position) {
            incoming_src_ = (Window)e.data.l[0];
            int rx = (int)((e.data.l[2] >> 16) & 0xFFFF);
            int ry = (int)(e.data.l[2] & 0xFFFF);
            incoming_action_ = (Atom)e.data.l[4];
            if (on_target_hover) on_target_hover(rx, ry);
            send_client_msg(dpy, incoming_src_, a_.status, (long)win, 1L, 0, 0,
                            (long)(incoming_action_ == a_.act_move ? a_.act_move : a_.act_copy));
            return true;
        }
        if (e.message_type == a_.leave) {
            incoming_src_ = 0;
            if (on_target_leave) on_target_leave();
            return true;
        }
        if (e.message_type == a_.drop) {
            incoming_src_ = (Window)e.data.l[0];
            drop_time_ = (Time)e.data.l[2];
            incoming_gnome_ = false;
            drop_pending_ = true;
            XConvertSelection(dpy, a_.selection, a_.uri_list, a_.drop_prop, win, drop_time_);
            XFlush(dpy);
            return true;
        }
        return false;
    }

    bool handle_selection_notify(Display* dpy, Window win, XSelectionEvent& e,
                                 std::vector<std::string>& out_paths, bool& out_move) {
        if (e.property != a_.drop_prop && e.selection != a_.selection) return false;
        if (e.property == None && drop_pending_ && !incoming_gnome_) {
            incoming_gnome_ = true;
            XConvertSelection(dpy, a_.selection, a_.gnome_files, a_.drop_prop, win, drop_time_);
            XFlush(dpy);
            return true;
        }
        drop_pending_ = false;
        out_paths.clear();
        out_move = (incoming_action_ == a_.act_move);
        if (e.property != None) {
            std::string raw;
            if (fw::Clipboard::read_selection_property(dpy, win, e.property, raw)) {
                bool dummy_cut = false;
                ExplorerClipboard::parse_clipboard_payload(raw, incoming_gnome_, out_paths, dummy_cut);
            }
        }
        if (incoming_src_) {
            send_client_msg(dpy, incoming_src_, a_.finished, (long)win,
                            out_paths.empty() ? 0L : 1L, (long)incoming_action_, 0, 0);
            incoming_src_ = 0;
        }
        return true;
    }
};

} // namespace xfiles