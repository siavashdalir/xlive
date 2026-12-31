// settings_app.hpp - Resizable WM-managed Settings client and navigation shell.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <vector>
#include "settings_ui.hpp"

class SettingsApp {
    Display* client_dpy_ = nullptr;
    Window win_ = None;
    std::unique_ptr<ui::Canvas> canvas_;
    SettingsView view_;
    fw::InputBox search_;
    int width_ = 860, height_ = 600, scroll_ = 0;
    TaskbarSide taskbar_side_ = TaskbarSide::Bottom;
    int taskbar_height_ = 44;
    int hover_ = -1, selected_ = 0;
    bool open_ = false, compact_ = false;
    ui::Rect search_rect_{};
    static constexpr int rail_w = 220;
    struct Nav { const char* title; const char* keywords; int view_page; };
    static const std::array<Nav,16>& nav() {
        static const std::array<Nav,16> v{{
            {"Time, Region & Language", "time date clock timezone time zone region locale language startup defaults", 3},
            {"Displays", "monitor resolution refresh rate brightness night light", -1},
            {"Graphics & GPU", "gpu graphics prime offload discrete integrated vulkan glx vaapi picom", 8},
            {"Appearance & Personalization", "theme light dark automatic high contrast accent wallpaper icons cursor fonts", 1},
            {"Network & Internet", "wifi wired vpn l2tp ipsec openvpn wireguard ikev2 openconnect proxy hotspot", 6},
            {"Remote Desktop", "rdp remote desktop vnc remmina tigervnc server connection", 7},
            {"Bluetooth & Devices", "bluetooth mouse touchpad keyboard printer scanner", -1},
            {"Sound", "audio output input volume microphone", -1},
            {"Power & Battery", "battery suspend hibernate power profile", -1},
            {"Window Management & Desktop", "taskbar workspace snapping desktop", 2},
            {"Apps & Files", "applications file associations", -1},
            {"Notifications & Focus", "notifications do not disturb focus", -1},
            {"Privacy & Security", "privacy permissions security", -1},
            {"Accessibility", "accessibility contrast motion text scale", -1},
            {"Devices & Drivers", "driver hardware updates pci usb", 5},
            {"Shortcuts & Keys", "keyboard shortcuts mouse media keys", 4}
        }}; return v;
    }
    void invalidate() { if (canvas_) canvas_->invalidate_all(); }
    void open_page(int i) {
        selected_ = std::clamp(i,0,(int)nav().size()-1);
        if (nav()[(size_t)selected_].view_page >= 0) {
            view_.open_page((SettingsView::Page)nav()[(size_t)selected_].view_page);
        } else view_.open_page(SettingsView::Page::Main);
        invalidate();
    }
    bool matches(int i, const std::string& q) const {
        std::string hay = std::string(nav()[(size_t)i].title) + " " + nav()[(size_t)i].keywords;
        hay = sysutil::lower_str(hay); return q.empty() || hay.find(q) != std::string::npos;
    }
    void draw(cairo_t* cr) {
        fw::Cairo c(cr); const auto& t=theme::active_tokens();
        c.fill_rect(0,0,width_,height_,t.window_bg);
        compact_ = width_ < 760;
        int rw = compact_ ? 64 : rail_w;
        c.fill_rect(0,0,rw,height_,t.surface_base);
        c.line(rw-1,0,rw-1,height_,1,t.divider);
        c.text(compact_ ? 20 : 18,30,compact_ ? "S" : lang::translate("Settings"),16,t.text_primary,true);
        search_rect_={10,45,rw-20,32}; search_.set_rect(search_rect_); search_.draw(cr);
        int top=88, rowh=37, visible=std::max(1,(height_-top-12)/rowh), shown=0;
        std::string q=sysutil::lower_str(sysutil::trim(search_.text())); int match_count=0;
        for(int i=0;i<(int)nav().size();++i) if(matches(i,q)) ++match_count;
        scroll_=std::clamp(scroll_,0,std::max(0,match_count-visible));
        int idx=0;
        for(int i=0;i<(int)nav().size();++i) {
            if(!matches(i,q)) continue;
            if (idx++ < scroll_) continue;
            if (shown >= visible) break;
            int y=top+shown*rowh; ui::Rect r{7,y,rw-14,rowh-3};
            if(i==selected_) c.fill_rounded_rect(r.x,r.y,r.w,r.h,7,t.surface_selected);
            std::string title=lang::translate(nav()[(size_t)i].title);
            if(compact_) title=title.substr(0,1);
            cairo_save(cr); cairo_rectangle(cr,r.x+8,r.y,r.w-16,r.h); cairo_clip(cr);
            c.text(r.x+10,r.y+23,title,11.5,i==selected_?t.text_primary:t.text_secondary,i==selected_); cairo_restore(cr);
            ++shown;
        }
        int content_x=rw+1, content_w=width_-content_x;
        c.fill_rect(content_x,0,content_w,46,t.surface_elevated);
        c.text(content_x+22,29,lang::translate("Settings")+"  /  "+lang::translate(nav()[(size_t)selected_].title),14,t.text_primary,true);

        c.line(content_x,45,width_,45,1,t.divider);
        if(nav()[(size_t)selected_].view_page>=0) {
            cairo_save(cr); cairo_rectangle(cr,content_x+1,46,content_w-2,height_-96); cairo_clip(cr);
            cairo_translate(cr,content_x+1,46);
            view_.draw(cr,content_w-2,height_-96);
            cairo_restore(cr);
            c.fill_rect(content_x,height_-50,content_w,1,t.divider);
            c.text(content_x+20,height_-22,lang::translate("Changes apply immediately. Some applications may need a restart."),10.5,t.text_muted);
        } else {
            int x=content_x+26,y=82,w=std::max(100,content_w-52);
            c.text(x,y,lang::translate(nav()[(size_t)selected_].title),23,t.text_primary,true);
            c.fill_stroke_rounded_rect(x,y+24,w,116,10,t.surface_card,t.border,1);
            c.text(x+18,y+54,lang::translate("Unavailable / Planned"),14,t.text_primary,true);
            c.text(x+18,y+78,lang::translate("This page is scheduled for a later Xlight stage."),11,t.text_secondary);
            c.text(x+18,y+98,lang::translate("No controls are available here yet."),11,t.text_muted);
        }
    }
public:
    std::function<void(TaskbarSide)> on_side_changed;
    std::function<void(int,int)> on_heights_changed;
    std::function<void()> on_time_changed;
    SettingsApp() {
        search_.set_placeholder("Search settings");
        search_.on_change=[this](const std::string&){scroll_=0;invalidate();};
        search_.on_redraw=[this](){invalidate();};
        view_.on_redraw=[this](){invalidate();};
        view_.on_side_changed=[this](TaskbarSide s){ if(on_side_changed) on_side_changed(s); };
        view_.on_heights_changed=[this](int a,int b){ if(on_heights_changed) on_heights_changed(a,b); };
        view_.on_time_changed=[this](){ if(on_time_changed) on_time_changed(); };
    }
    ~SettingsApp(){ close(); }
    bool is_open() const { return open_; }

    void set_taskbar_state(TaskbarSide side, int full, int mini) {
        taskbar_side_=side; taskbar_height_=full;
        view_.current_side=side; view_.full_height=full; view_.mini_height=mini;
    }
    void open(int page=2) {
        if(open_) { XRaiseWindow(client_dpy_,win_); XSetInputFocus(client_dpy_,win_,RevertToParent,CurrentTime); open_page(page); return; }
        // Settings is a normal client on the WM's connection. Canvas and Xlib
        // resources must stay on the same Display as the retained UI context.
        client_dpy_=wm().dpy; if(!client_dpy_) return;
        int sw=DisplayWidth(client_dpy_,DefaultScreen(client_dpy_)), sh=DisplayHeight(client_dpy_,DefaultScreen(client_dpy_));
        width_=std::clamp(860,640,std::max(640,sw-32)); height_=std::clamp(650,440,std::max(440,sh-48));
        XSetWindowAttributes a{}; a.background_pixel=theme::frame_bg.pixel(); a.event_mask=ExposureMask|StructureNotifyMask|KeyPressMask|KeyReleaseMask|ButtonPressMask|ButtonReleaseMask|PointerMotionMask|FocusChangeMask;
        int x=std::max(0,(sw-width_)/2);
        int y=taskbar_side_==TaskbarSide::Bottom ? sh-taskbar_height_-height_-8 : taskbar_height_+8;
        y=std::clamp(y,8,std::max(8,sh-height_-8));
        win_=XCreateWindow(client_dpy_,DefaultRootWindow(client_dpy_),x,y,(unsigned)width_,(unsigned)height_,0,CopyFromParent,InputOutput,CopyFromParent,CWBackPixel|CWEventMask,&a);
        XClassHint ch{}; ch.res_name=(char*)"xlight-settings"; ch.res_class=(char*)"Settings"; XSetClassHint(client_dpy_,win_,&ch);
        XStoreName(client_dpy_,win_,"Settings");
        Atom del=XInternAtom(client_dpy_,"WM_DELETE_WINDOW",False); XSetWMProtocols(client_dpy_,win_,&del,1);
        XSizeHints hints{}; hints.flags=PMinSize|PMaxSize; hints.min_width=640; hints.min_height=440; hints.max_width=sw; hints.max_height=sh; XSetWMNormalHints(client_dpy_,win_,&hints);
        Atom normal=XInternAtom(client_dpy_,"_NET_WM_WINDOW_TYPE_NORMAL",False), type=XInternAtom(client_dpy_,"_NET_WM_WINDOW_TYPE",False); XChangeProperty(client_dpy_,win_,type,XA_ATOM,32,PropModeReplace,(unsigned char*)&normal,1);
        canvas_=std::make_unique<ui::Canvas>(win_,width_,height_); canvas_->background=[this](cairo_t* cr,const ui::Rect&,ui::Canvas&){draw(cr);};
        view_.current_side=TaskbarSide::Bottom; view_.full_height=44; view_.mini_height=18;
        open_=true;
        open_page(page);

        // This window is created by the WM itself, so its MapWindow request
        // cannot be redirected back to the same X client as a MapRequest.
        // Adopt it explicitly to receive the standard frame, titlebar controls,
        // resize handles, stacking, focus and taskbar integration.
        if (!wm().manage_client_window || !wm().manage_client_window(win_)) {
            open_=false;
            canvas_.reset();
            XDestroyWindow(client_dpy_,win_);
            win_=None;
            client_dpy_=nullptr;
            return;
        }
        XFlush(client_dpy_);
    }
    void close() {
        if (!open_) return;
        view_.reset(); search_.set_focused(false); open_=false; canvas_.reset();
        if (client_dpy_ && win_) XDestroyWindow(client_dpy_,win_);
        win_=None;
        client_dpy_=nullptr;
    }
    bool handle_xevent(XEvent& ev) {
        if(!open_) return false;

        // Taskbar calls this handler from the global event dispatcher. Only
        // consume events that belong to the Settings client; otherwise a click
        // on another application could be mistaken for a Settings control and
        // prevent the WM from replaying/releasing that application's button grab.
        switch (ev.type) {
            case Expose: if (ev.xexpose.window != win_) return false; break;
            case ConfigureNotify: if (ev.xconfigure.window != win_) return false; break;
            case ClientMessage: if (ev.xclient.window != win_) return false; break;
            case MotionNotify: if (ev.xmotion.window != win_) return false; break;
            case ButtonPress:
            case ButtonRelease: if (ev.xbutton.window != win_) return false; break;
            case KeyPress:
            case KeyRelease: if (ev.xkey.window != win_) return false; break;
            case SelectionRequest: if (ev.xselectionrequest.owner != win_) return false; break;
            case SelectionNotify: if (ev.xselection.requestor != win_) return false; break;
            case SelectionClear: if (ev.xselectionclear.window != win_) return false; break;
            default: return false;
        }

        // ExplorerWindow events are routed globally by the WM dispatcher before
        // this Settings client receives events.
        if(ev.type==Expose && ev.xexpose.window==win_) { canvas_->expose({ev.xexpose.x,ev.xexpose.y,ev.xexpose.width,ev.xexpose.height}); return true; }
        if(ev.type==ConfigureNotify && ev.xconfigure.window==win_) {
            width_=std::max(640,ev.xconfigure.width); height_=std::max(440,ev.xconfigure.height); canvas_->resize(width_,height_); invalidate(); return true;
        }
        if(ev.type==ClientMessage && ev.xclient.window==win_ && (Atom)ev.xclient.data.l[0]==XInternAtom(client_dpy_,"WM_DELETE_WINDOW",False)){close();return true;}
        if (view_.has_auth_prompt()) {
            search_.set_focused(false);
            if (ev.type == MotionNotify || ev.type == ButtonPress || ev.type == ButtonRelease) {
                int rw = width_ < 760 ? 64 : rail_w;
                XEvent local = ev;
                local.xbutton.x -= rw + 1;
                local.xbutton.y -= 46;
                return view_.handle_xevent(win_, local);
            }
            if (ev.type == KeyPress || ev.type == KeyRelease ||
                ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear) {
                return view_.handle_xevent(win_, ev);
            }
        }
        if(ev.type==SelectionRequest||ev.type==SelectionNotify||ev.type==SelectionClear) {
            if(search_.handle_xevent(wm().dpy,win_,ev)) return true;
            return view_.handle_xevent(win_,ev);
        }
        if (ev.type == KeyPress && search_.is_focused()) {
            if (search_.handle_xevent(wm().dpy, win_, ev)) return true;
        }
        if(ev.type==MotionNotify) {
            int x=ev.xmotion.x,y=ev.xmotion.y; int rw=width_<760?64:rail_w;
            if(x<rw && y>=88) {int i=(y-88)/37+scroll_, idx=0; for(int n=0;n<(int)nav().size();++n) if(matches(n,sysutil::lower_str(sysutil::trim(search_.text())))){if(idx++==i){hover_=n;break;}} invalidate();return true;}
            if(x>=rw+1) { XEvent local=ev; local.xmotion.x-=rw+1; local.xmotion.y-=46; return view_.handle_xevent(win_,local); }
        }
        if(ev.type==ButtonPress) {
            int x=ev.xbutton.x,y=ev.xbutton.y,rw=width_<760?64:rail_w;
            if((ev.xbutton.button==Button4||ev.xbutton.button==Button5)&&x<rw){scroll_=std::max(0,scroll_+(ev.xbutton.button==Button4?-1:1));invalidate();return true;}
            if(x<rw&&search_rect_.contains(x,y)) return search_.handle_xevent(wm().dpy,win_,ev);
            if(x<rw&&y>=88&&ev.xbutton.button==Button1){int i=(y-88)/37+scroll_,idx=0;std::string q=sysutil::lower_str(sysutil::trim(search_.text()));for(int n=0;n<(int)nav().size();++n)if(matches(n,q)){if(idx++==i){open_page(n);break;}}return true;}
            if(x>=rw+1){XEvent local=ev;local.xbutton.x-=rw+1;local.xbutton.y-=46;return view_.handle_xevent(win_,local);}
        }
        if (ev.type == ButtonRelease) {
            if (search_.handle_xevent(wm().dpy,win_,ev)) return true;
            int rw=width_<760?64:rail_w;
            if (ev.xbutton.x>=rw+1) { XEvent local=ev; local.xbutton.x-=rw+1; local.xbutton.y-=46; return view_.handle_xevent(win_,local); }
        }
        if (ev.type == KeyPress && !search_.is_focused() && ev.xkey.window==win_)
            return view_.handle_xevent(win_,ev);
        if(ev.type==KeyPress && (ev.xkey.state&ControlMask) && XLookupKeysym(&ev.xkey,0)==XK_f){ search_.set_focused(true); invalidate(); return true; }
        return false;
    }
};
