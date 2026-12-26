// widgets.hpp - reusable widgets. A future taskbar reuses all of these.
#pragma once
#include <cmath>
#include <ctime>
#include <string>
#include "framework.hpp"

namespace ui {

// ================================================================ IconButton
enum class Glyph { Close, Minimize, Maximize, Restore };

class IconButton : public Widget {
public:
    Glyph glyph;
    Color accent;
    cairo_surface_t* svg = nullptr;     // optional shared SVG raster (not owned)
    int svg_size = 16;
    anim::Animated hover, press;

    IconButton(Glyph g, Color a) : glyph(g), accent(a) { interactive = true; }

    void on_hover(bool h) override {
        hover.go(h ? 1 : 0, h ? 130 : 200, anim::Ease::OutCubic); wake();
    }
    void on_press(bool p) override {
        press.go(p ? 1 : 0, p ? 70 : 280, p ? anim::Ease::OutCubic : anim::Ease::OutBack); wake();
    }
    bool step(double now, double&) override {
        bool a = hover.step(now), b = press.step(now);
        if (a || b) invalidate();
        return hover.running || press.running;
    }

    void draw(cairo_t* cr, double) override {
        fw::Cairo c(cr);
        const double h = hover.v, p = press.v;
        const double cx = r.x + r.w / 2.0, cy = r.y + r.h / 2.0, R = r.w / 2.0;
        const double scale = 1.0 - 0.14 * p;

        // soft highlight disc grows + fades in on hover
        if (h > 0.003) {
            c.fill_circle(cx, cy, R * (0.62 + 0.38 * h) * scale, accent, 0.95 * std::min(1.0, h * 1.2));
        }

        cairo_translate(cr, cx, cy);
        cairo_scale(cr, scale, scale);

        Color fg = mix(theme::text_inactive, Color::hex(0xFFFFFF), std::min(1.0, h));
        set_source(cr, fg);

        if (svg) {
            double s = svg_size;
            cairo_set_source_surface(cr, svg, -s / 2, -s / 2);
            cairo_paint_with_alpha(cr, 0.62 + 0.38 * h);
            return;
        }

        cairo_set_line_width(cr, 1.5);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        const double d = 4.2;
        switch (glyph) {
        case Glyph::Close:                       // X that spins a quarter turn on hover
            cairo_rotate(cr, h * M_PI / 2);
            cairo_move_to(cr, -d, -d); cairo_line_to(cr, d, d);
            cairo_move_to(cr,  d, -d); cairo_line_to(cr, -d, d);
            break;
        case Glyph::Minimize: {                  // bar that dips down on hover
            double y = 2.0 + 1.6 * h;
            cairo_move_to(cr, -d, y); cairo_line_to(cr, d, y);
            break; }
        case Glyph::Maximize: {                  // square that swells on hover
            double k = d * (1.0 + 0.12 * h);
            cairo_rectangle(cr, -k, -k, 2 * k, 2 * k);
            break; }
        case Glyph::Restore: {                   // two overlapping squares
            double k = d * 0.82;
            cairo_rectangle(cr, -k - 1.2, -k + 1.2, 2 * k, 2 * k);       // front
            cairo_move_to(cr, -k + 1.2, -k + 1.2);                       // back (visible L)
            cairo_line_to(cr, -k + 1.2, -k - 1.2);
            cairo_line_to(cr,  k + 1.2, -k - 1.2);
            cairo_line_to(cr,  k + 1.2,  k - 1.2);
            cairo_line_to(cr,  k - 1.2,  k - 1.2);
            break; }
        }
        cairo_stroke(cr);
    }
};

// ================================================================ Label
// Single-line text, colour follows the canvas focus blend, UTF-8 ellipsis when too long.
class Label : public Widget {
public:
    std::string text;
    double size = 12.5;
    Color active = theme::text_active, inactive = theme::text_inactive;

    void set_text(const std::string& s) {
        if (s == text) return;
        text = s; fit_key = -1; invalidate();
    }
    void draw(cairo_t* cr, double) override {
        fw::Cairo c(cr);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, size);
        const std::string translated = lang::translate(text);
        if (fit_key != r.w || translated != fit_source) {
            shown = fit(cr, translated, r.w);
            fit_source = translated;
            fit_key = r.w;
        }
        cairo_font_extents_t fe; cairo_font_extents(cr, &fe);
        double f = cv ? cv->focus.v : 1.0;
        set_source(cr, mix(inactive, active, f));
        c.show_text_raw(r.x, r.y + (r.h + fe.ascent - fe.descent) / 2.0, shown);
    }
private:
    int fit_key = -1;
    std::string shown;
    std::string fit_source;
    static std::string fit(cairo_t* cr, std::string s, int maxw) {
        cairo_text_extents_t te;
        cairo_text_extents(cr, s.c_str(), &te);
        if (te.x_advance <= maxw) return s;
        while (!s.empty()) {
            do { s.pop_back(); } while (!s.empty() && (s.back() & 0xC0) == 0x80);  // drop whole UTF-8 char
            std::string t = s + "\xE2\x80\xA6";
            cairo_text_extents(cr, t.c_str(), &te);
            if (te.x_advance <= maxw) return t;
        }
        return "";
    }
};

// ================================================================ AnalogClock
// Demonstrates a time-driven (not input-driven) widget: it sleeps ~1s between ticks
// (zero CPU) and wakes at 60fps only for the ~400ms elastic second-hand snap.
class AnalogClock : public Widget {
public:
    AnalogClock() { sec.set(0); }

    bool step(double now, double& due) override {
        time_t t = time(nullptr);
        if (t != last_t) {
            if (last_t == 0) sec.set((double)t);
            else sec.go((double)t, 420, anim::Ease::OutBack, now);
            last_t = t;
            invalidate();
        }
        if (sec.step(now)) invalidate();
        if (sec.running) return true;                   // 60fps while the hand bounces
        timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
        due = now + (1.0 - ts.tv_nsec / 1e9) * 1000.0 + 2;   // sleep until next second
        return true;                                     // clock never finishes
    }

    void draw(cairo_t* cr, double) override {
        fw::Cairo c(cr);
        const double cx = r.x + r.w / 2.0, cy = r.y + r.h / 2.0, R = std::min(r.w, r.h) / 2.0 - 4;
        time_t t = last_t ? last_t : time(nullptr);
        tm lt; localtime_r(&t, &lt);
        double secs = std::fmod(sec.v, 60.0);
        double min  = lt.tm_min + lt.tm_sec / 60.0;
        double hour = (lt.tm_hour % 12) + min / 60.0;

        c.circle(cx, cy, R);
        set_source(cr, theme::title_active); cairo_fill_preserve(cr);
        set_source(cr, theme::border_inactive); cairo_set_line_width(cr, 1.5); cairo_stroke(cr);

        for (int i = 0; i < 12; i++) {                  // hour ticks
            double a = i * M_PI / 6, len = (i % 3 == 0) ? 6 : 3;
            c.line(cx + std::sin(a) * (R - 3), cy - std::cos(a) * (R - 3),
                   cx + std::sin(a) * (R - 3 - len), cy - std::cos(a) * (R - 3 - len),
                   (i % 3 == 0) ? 2 : 1.2, theme::text_inactive, 1.0, CAIRO_LINE_CAP_ROUND);
        }
        auto hand = [&](double ang, double len, double w, const Color& col, double tail = 0) {
            c.line(cx - std::sin(ang) * tail, cy + std::cos(ang) * tail,
                   cx + std::sin(ang) * len, cy - std::cos(ang) * len,
                   w, col, 1.0, CAIRO_LINE_CAP_ROUND);
        };
        hand(hour / 12 * 2 * M_PI, R * 0.50, 3.2, theme::text_active);
        hand(min / 60 * 2 * M_PI,  R * 0.75, 2.2, theme::text_active);
        hand(secs / 60 * 2 * M_PI, R * 0.82, 1.3, theme::accent, R * 0.18);
        c.fill_circle(cx, cy, 3, theme::accent);
    }

private:
    anim::Animated sec;      // epoch seconds, animated => second hand "ticks" with overshoot
    time_t last_t = 0;
};

} // namespace ui