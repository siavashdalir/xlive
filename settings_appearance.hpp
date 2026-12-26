// settings_appearance.hpp - Cached root wallpaper rendering for Appearance settings.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>
#include <algorithm>
#include <cctype>
#include <string>
#include "theme.hpp"
#ifdef HAVE_RSVG
#include <librsvg/rsvg.h>
#endif

namespace appearance {
inline Pixmap& root_pixmap() { static Pixmap p=None; return p; }
inline bool apply_wallpaper(Display* dpy, Window root, const std::string& path, const std::string& fit,
                            std::string* error=nullptr) {
    if (!dpy || path.empty()) { if(error)*error="Enter an image path first."; return false; }
    const int screen=DefaultScreen(dpy), w=DisplayWidth(dpy,screen), h=DisplayHeight(dpy,screen);
    cairo_surface_t* source=nullptr;
    const auto dot=path.find_last_of('.');
    std::string ext=dot==std::string::npos?"":path.substr(dot+1);
    std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return (char)std::tolower(c);});
    if(ext=="png") source=cairo_image_surface_create_from_png(path.c_str());
#ifdef HAVE_RSVG
    else if(ext=="svg") {
        GError* ge=nullptr; RsvgHandle* handle=rsvg_handle_new_from_file(path.c_str(),&ge);
        if(handle){source=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,w,h); cairo_t* tc=cairo_create(source);
            RsvgRectangle viewport{0,0,(double)w,(double)h}; rsvg_handle_render_document(handle,tc,&viewport,&ge);
            cairo_destroy(tc); g_object_unref(handle);}
        if(ge){if(error)*error=ge->message;g_error_free(ge);}
    }
#endif
    else { if(error)*error="Wallpaper preview supports PNG";
#ifndef HAVE_RSVG
        if(ext=="svg" && error)*error="SVG wallpaper needs librsvg support";
#endif
        return false;
    }
    if(!source || cairo_surface_status(source)!=CAIRO_STATUS_SUCCESS){
        if(error && error->empty()) *error="Could not decode this image. Check the path and file format.";
        if (source) cairo_surface_destroy(source);
        return false;
    }
    int iw=cairo_image_surface_get_width(source), ih=cairo_image_surface_get_height(source);
    if(ext=="svg") {iw=w;ih=h;}
    if(iw<=0||ih<=0){cairo_surface_destroy(source);if(error)*error="The image has invalid dimensions.";return false;}
    Pixmap pm=XCreatePixmap(dpy,root,(unsigned)w,(unsigned)h,(unsigned)DefaultDepth(dpy,screen));
    cairo_surface_t* target=cairo_xlib_surface_create(dpy,pm,DefaultVisual(dpy,screen),w,h);
    cairo_t* cr=cairo_create(target); cairo_set_source_rgb(cr,0.07,0.08,0.10); cairo_paint(cr);
    if(fit=="tile") {
        cairo_pattern_t* pat=cairo_pattern_create_for_surface(source); cairo_pattern_set_extend(pat,CAIRO_EXTEND_REPEAT);
        cairo_set_source(cr,pat); cairo_paint(cr); cairo_pattern_destroy(pat);
    } else {
        double sx=(double)w/iw, sy=(double)h/ih, scale=1;
        if(fit=="fill"||fit=="span")scale=std::max(sx,sy);
        else if(fit=="fit")scale=std::min(sx,sy);
        else if(fit=="stretch") { cairo_scale(cr,sx,sy); cairo_set_source_surface(cr,source,0,0); cairo_paint(cr); }
        else scale=1;
        if(fit!="stretch") {double dw=iw*scale, dh=ih*scale; cairo_translate(cr,(w-dw)/2.0,(h-dh)/2.0); cairo_scale(cr,scale,scale); cairo_set_source_surface(cr,source,0,0); cairo_paint(cr);}
    }
    cairo_destroy(cr); cairo_surface_flush(target); cairo_surface_destroy(target); cairo_surface_destroy(source);
    XSetWindowBackgroundPixmap(dpy,root,pm); XClearWindow(dpy,root);
    Atom a=XInternAtom(dpy,"_XROOTPMAP_ID",False), b=XInternAtom(dpy,"ESETROOT_PMAP_ID",False);
    unsigned long val=(unsigned long)pm; XChangeProperty(dpy,root,a,XA_PIXMAP,32,PropModeReplace,(unsigned char*)&val,1);
    XChangeProperty(dpy,root,b,XA_PIXMAP,32,PropModeReplace,(unsigned char*)&val,1);
    XSync(dpy,False); if(root_pixmap()!=None) XFreePixmap(dpy,root_pixmap()); root_pixmap()=pm; return true;
}
}
