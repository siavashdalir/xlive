// xsettings_mgr.hpp - Small XSettings selection owner for desktop preferences.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "theme.hpp"

namespace xsettings {
class Manager {
    Display* dpy_ = nullptr;
    Window owner_ = None;
    Atom selection_ = None, settings_ = None;
    uint32_t serial_ = 1;

    static void u16(std::vector<unsigned char>& b, uint16_t v) {
        b.push_back((unsigned char)(v & 255)); b.push_back((unsigned char)(v >> 8));
    }
    static void u32(std::vector<unsigned char>& b, uint32_t v) {
        for (int i=0;i<4;i++) b.push_back((unsigned char)(v >> (8*i)));
    }
    static void pad(std::vector<unsigned char>& b) { while (b.size() & 3) b.push_back(0); }
    static void entry_string(std::vector<unsigned char>& b, const std::string& n, const std::string& v) {
        b.push_back(1); b.push_back(0); u16(b, (uint16_t)n.size());
        b.insert(b.end(), n.begin(), n.end()); pad(b); u32(b, 0); u32(b, (uint32_t)v.size());
        b.insert(b.end(), v.begin(), v.end()); pad(b);
    }
    static void entry_int(std::vector<unsigned char>& b, const std::string& n, int32_t v) {
        b.push_back(0); b.push_back(0); u16(b, (uint16_t)n.size());
        b.insert(b.end(), n.begin(), n.end()); pad(b); u32(b, 0); u32(b, (uint32_t)v);
    }
public:
    Manager() = default;
    ~Manager() { stop(); }
    bool start(Display* dpy) {
        if (!dpy) return false;
        dpy_ = dpy;
        const int screen = DefaultScreen(dpy_);
        char name[32]; std::snprintf(name, sizeof(name), "_XSETTINGS_S%d", screen);
        selection_ = XInternAtom(dpy_, name, False);
        settings_ = XInternAtom(dpy_, "_XSETTINGS_SETTINGS", False);
        if (XGetSelectionOwner(dpy_, selection_) != None) return false;
        owner_ = XCreateSimpleWindow(dpy_, DefaultRootWindow(dpy_), -1, -1, 1, 1, 0, 0, 0);
        XSetSelectionOwner(dpy_, selection_, owner_, CurrentTime);
        if (XGetSelectionOwner(dpy_, selection_) != owner_) { XDestroyWindow(dpy_, owner_); owner_=None; return false; }
        XEvent ev{}; ev.xclient.type=ClientMessage; ev.xclient.window=DefaultRootWindow(dpy_);
        ev.xclient.message_type=XInternAtom(dpy_, "MANAGER", False); ev.xclient.format=32;
        ev.xclient.data.l[0]=CurrentTime; ev.xclient.data.l[1]=(long)selection_; ev.xclient.data.l[2]=(long)owner_;
        XSendEvent(dpy_, DefaultRootWindow(dpy_), False, StructureNotifyMask, &ev);
        theme::add_listener([this]() { publish(); });
        publish(); return true;
    }
    void stop() { if (dpy_ && owner_) { if (XGetSelectionOwner(dpy_, selection_) == owner_) XSetSelectionOwner(dpy_, selection_, None, CurrentTime); XDestroyWindow(dpy_, owner_); XFlush(dpy_); } owner_=None; dpy_=nullptr; }
    void publish() {
        if (!dpy_ || !owner_) return;
        const auto& p=theme::preferences();
        std::vector<unsigned char> b; b.push_back('l'); b.insert(b.end(),3,0); u32(b,serial_++);
        const uint32_t count=12; u32(b,count);
        const char* mode=theme::mode_name(p.mode);
        entry_string(b,"Net/ThemeName", mode);
        entry_string(b,"Net/IconThemeName","hicolor");
        entry_string(b,"Gtk/CursorThemeName","default");
        entry_int(b,"Gtk/CursorThemeSize",24);
        entry_int(b,"Net/DoubleClickTime",400);
        entry_int(b,"Net/DoubleClickDistance",5);
        entry_int(b,"Net/DndDragThreshold",8);
        entry_string(b,"Gtk/FontName","Sans 10");
        entry_int(b,"Xft/Antialias",1); entry_int(b,"Xft/Hinting",1); entry_int(b,"Xft/DPI",98304);
        entry_int(b,"Gtk/EnableAnimations",theme::preferences().reduced_motion ? 0 : 1);
        // Keep count exact if settings are expanded above.
        uint32_t actual=0;
        // Header count is at byte offset 8.
        for (size_t i=12;i<b.size();) { unsigned type=b[i]; size_t q=i+4; uint16_t nl=(uint16_t)b[i+2] | ((uint16_t)b[i+3]<<8); q+=nl; while(q&3)q++; q+=4; if(type==0)q+=4; else { uint32_t vl=(uint32_t)b[q] | ((uint32_t)b[q+1]<<8) | ((uint32_t)b[q+2]<<16) | ((uint32_t)b[q+3]<<24); q+=4+vl; while(q&3)q++; } if(q<=i||q>b.size())break; i=q; ++actual; }
        (void)count; b[8]=(unsigned char)actual; b[9]=(unsigned char)(actual>>8); b[10]=(unsigned char)(actual>>16); b[11]=(unsigned char)(actual>>24);
        XChangeProperty(dpy_,owner_,settings_,settings_,8,PropModeReplace,b.data(),(int)b.size());
        XFlush(dpy_);
    }
};
inline Manager& manager() { static Manager m; return m; }
}
