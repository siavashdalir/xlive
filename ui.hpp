// ui.hpp - Xlight retained-mode UI layer on top of Xlib + cairo.
//
//   Canvas : one X window + one backing pixmap + a list of Widgets.
//            Only dirty rectangles are repainted and copied to the window.
//   Widget : rectangle + animated properties + draw().  Titlebar buttons, labels,
//            a taskbar button or an analog clock are all just Widgets.
#pragma once
#include <X11/Xlib.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "anim.hpp"
#ifdef HAVE_RSVG
#include <librsvg/rsvg.h>
#endif

namespace ui {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool empty() const { return w <= 0 || h <= 0; }
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    bool intersects(const Rect& o) const { return x < o.x + o.w && o.x < x + w && y < o.y + o.h && o.y < y + h; }
    static Rect unite(const Rect& a, const Rect& b) {
        if (a.empty()) return b;
        if (b.empty()) return a;
        int x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
        int x1 = std::max(a.x + a.w, b.x + b.w), y1 = std::max(a.y + a.h, b.y + b.h);
        return {x0, y0, x1 - x0, y1 - y0};
    }
    static Rect intersect(const Rect& a, const Rect& b) {
        int x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
        int x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
        return {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
    }
};

struct Color {
    double r = 0, g = 0, b = 0, a = 1;
    static Color hex(uint32_t rgb, double alpha = 1) {
        return {((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, alpha};
    }
    uint32_t pixel() const {   // for XSetWindowBackground / border (24-bit TrueColor)
        return ((uint32_t)(r * 255 + .5) << 16) | ((uint32_t)(g * 255 + .5) << 8) | (uint32_t)(b * 255 + .5);
    }
};
inline Color mix(const Color& a, const Color& b, double t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}
inline void set_source(cairo_t* cr, const Color& c, double alpha_mul = 1) {
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a * alpha_mul);
}

class Canvas;

// ---------------------------------------------------------------- context
struct Context {
    Display* dpy = nullptr;
    int screen = 0, depth = 24;
    Visual* vis = nullptr;
    anim::Scheduler sched;
    std::vector<Canvas*> dirty;
    std::vector<Canvas*> canvases; // Live canvases registered for runtime theme/background invalidation.
    void init(Display* d);
    void flush_dirty();   // paint every canvas that has dirty regions
};
inline Context& ctx() { static Context c; return c; }

// ---------------------------------------------------------------- widget
struct Widget {
    Rect    r;                       // position inside its canvas
    Canvas* cv = nullptr;
    bool    interactive = false;     // participates in hit-testing
    virtual ~Widget() {}
    virtual void draw(cairo_t* cr, double now) = 0;
    // Advance animations. Return true to keep ticking; optionally lower `due`
    // (absolute monotonic ms) to sleep until a later moment (e.g. next second).
    virtual bool step(double now, double& due) { (void)now; (void)due; return false; }
    virtual void on_hover(bool) {}
    virtual void on_press(bool) {}
    void invalidate();
    void wake();
};

// ---------------------------------------------------------------- canvas
class Canvas : public anim::Tickable {
public:
    Window win;
    int w, h;                                  // logical size
    anim::Animated focus;                      // 0..1 "active" blend, usable by background + widgets
    std::function<void(cairo_t*, const Rect&, Canvas&)> background;

    Canvas(Window win_, int w_, int h_) : win(win_), w(w_), h(h_) {
        XGCValues v; v.graphics_exposures = False;
        gc = XCreateGC(ctx().dpy, win, GCGraphicsExposures, &v);
        alloc(w, h);
        ctx().canvases.push_back(this);
        invalidate_all();
    }
    ~Canvas() {
        ctx().sched.remove(this);
        auto& d = ctx().dirty;
        d.erase(std::remove(d.begin(), d.end(), this), d.end());
        auto& live = ctx().canvases;
        live.erase(std::remove(live.begin(), live.end(), this), live.end());
        free_backing();
        XFreeGC(ctx().dpy, gc);
    }

    template <class T, class... A> T* add(A&&... a) {
        auto p = std::make_unique<T>(std::forward<A>(a)...);
        T* raw = p.get();
        raw->cv = this;
        widgets.push_back(std::move(p));
        return raw;
    }

    void resize(int nw, int nh) {
        if (nw == w && nh == h) return;
        w = nw; h = nh;
        alloc(w, h);        // reallocates only when it outgrows the backing store
        invalidate_all();
    }

    void invalidate(Rect r) {
        r = Rect::intersect(r, {0, 0, w, h});
        if (r.empty()) return;
        dirty = Rect::unite(dirty, r);
        if (!in_dirty_list) { in_dirty_list = true; ctx().dirty.push_back(this); }
    }
    void invalidate_all() { invalidate({0, 0, w, h}); }
    void wake() { ctx().sched.wake(this); }

    // Repaint dirty region into the backing pixmap, then blit it to the window.
    void paint(double now) {
        in_dirty_list = false;
        Rect d = Rect::intersect(dirty, {0, 0, w, h});
        dirty = {};
        if (d.empty()) return;
        cairo_t* cr = cairo_create(surf);
        cairo_rectangle(cr, d.x, d.y, d.w, d.h);
        cairo_clip(cr);
        if (background) background(cr, d, *this);
        for (auto& wd : widgets)
            if (wd->r.intersects(d)) { cairo_save(cr); wd->draw(cr, now); cairo_restore(cr); }
        cairo_destroy(cr);
        cairo_surface_flush(surf);
        XCopyArea(ctx().dpy, pm, win, gc, d.x, d.y, d.w, d.h, d.x, d.y);
    }

    // Expose: just re-blit from the backing pixmap (no re-render).
    void expose(Rect r) {
        if (!dirty.empty()) return;   // a paint is pending and will cover it
        r = Rect::intersect(r, {0, 0, w, h});
        if (!r.empty()) XCopyArea(ctx().dpy, pm, win, gc, r.x, r.y, r.w, r.h, r.x, r.y);
    }

    // ---- pointer routing
    Widget* at(int x, int y) {
        for (auto it = widgets.rbegin(); it != widgets.rend(); ++it)
            if ((*it)->interactive && (*it)->r.contains(x, y)) return it->get();
        return nullptr;
    }
    void pointer_move(int x, int y) {
        Widget* nw = at(x, y);
        if (nw == hot) return;
        if (hot) hot->on_hover(false);
        hot = nw;
        if (hot) hot->on_hover(true);
    }
    void pointer_leave() { if (hot) { hot->on_hover(false); hot = nullptr; } }
    Widget* pointer_down(int x, int y) {
        down = at(x, y);
        if (down) down->on_press(true);
        return down;
    }
    // Returns the widget if this was a complete click (released over the pressed widget).
    Widget* pointer_up(int x, int y) {
        Widget* d = down; down = nullptr;
        if (!d) return nullptr;
        d->on_press(false);
        return d == at(x, y) ? d : nullptr;
    }
    bool pressing() const { return down != nullptr; }

    // ---- scheduler hook
    bool tick(double now) override {
        bool keep = false;
        double next = now + anim::kFrameMs, soonest = 1e300;
        if (focus.running) { focus.step(now); invalidate_all(); keep = true; soonest = next; }
        for (auto& wd : widgets) {
            double d = next;
            if (wd->step(now, d)) { keep = true; soonest = std::min(soonest, d); }
        }
        due = keep ? soonest : now;
        return keep;
    }

private:
    Pixmap pm = 0;
    cairo_surface_t* surf = nullptr;
    GC gc;
    int cap_w = 0, cap_h = 0;
    Rect dirty{};
    bool in_dirty_list = false;
    Widget *hot = nullptr, *down = nullptr;
    std::vector<std::unique_ptr<Widget>> widgets;

    void alloc(int nw, int nh) {
        if (pm && nw <= cap_w && nh <= cap_h) return;
        free_backing();
        cap_w = (nw + 255) & ~255;      // grow in 256px steps => few reallocations while resizing
        cap_h = nh;
        pm   = XCreatePixmap(ctx().dpy, win, cap_w, cap_h, ctx().depth);
        surf = cairo_xlib_surface_create(ctx().dpy, pm, ctx().vis, cap_w, cap_h);
    }
    void free_backing() {
        if (surf) cairo_surface_destroy(surf);
        if (pm) XFreePixmap(ctx().dpy, pm);
        surf = nullptr; pm = 0;
    }
};

inline void Widget::invalidate() { if (cv) cv->invalidate(r); }
inline void Widget::wake()       { if (cv) cv->wake(); }

inline void Context::flush_dirty() {
    if (dirty.empty()) return;
    std::vector<Canvas*> list;
    list.swap(dirty);
    double now = anim::now_ms();
    for (auto* c : list) c->paint(now);
}

// ---------------------------------------------------------------- SVG icons (optional)
// Rasterised once, shared by every window, composited per frame with alpha/scale.
// Without librsvg these functions return nullptr and widgets fall back to cairo paths.
inline cairo_surface_t* load_svg_icon(const std::string& path, int size) {
#ifdef HAVE_RSVG
    GError* err = nullptr;
    RsvgHandle* h = rsvg_handle_new_from_file(path.c_str(), &err);
    if (!h) { if (err) g_error_free(err); return nullptr; }
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cairo_t* cr = cairo_create(s);
    RsvgRectangle vp = {0, 0, (double)size, (double)size};
    rsvg_handle_render_document(h, cr, &vp, nullptr);
    cairo_destroy(cr);
    g_object_unref(h);
    return s;
#else
    (void)path; (void)size;
    return nullptr;
#endif
}

} // namespace ui

namespace theme {
using ui::Color;
// Mutable inline compatibility tokens. theme.hpp refreshes these from the
// semantic palette; ui.hpp-only consumers still receive stable default colors.
inline Color frame_bg        = Color::hex(0x13141A);
inline Color title_active    = Color::hex(0x23252C);
inline Color title_inactive  = Color::hex(0x17181D);
inline Color text_active     = Color::hex(0xEDE6DA);
inline Color text_inactive   = Color::hex(0x7C7F89);
inline Color border_active   = Color::hex(0x5B8DEF);
inline Color border_inactive = Color::hex(0x2A2C33);
inline Color btn_neutral     = Color::hex(0x3B3F4A);
inline Color btn_close       = Color::hex(0xE5484D);
inline Color btn_min         = Color::hex(0x3B3F4A);
inline Color btn_max         = Color::hex(0x3B3F4A);
inline Color accent          = Color::hex(0x5B8DEF);
}