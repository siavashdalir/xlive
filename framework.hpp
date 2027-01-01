// framework.hpp - Shared UI framework primitives for Xlight (Cairo, Clipboard, InputBox).
// All input boxes and Cairo arc/text/rounded-rect drawing must use fw::InputBox and fw::Cairo.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <cmath>
#include <fcntl.h>
#include <functional>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <pango/pangocairo.h>

#include "ui.hpp"
#include "theme.hpp"   // Declare semantic theme APIs before framework widgets use them.
#include "language.hpp"

namespace fw {

enum class InputValidation { Normal, Warning, Error };

// Framework-level language call. UI code can translate standalone labels with
// fw::translate(), while Cairo text helpers apply it automatically.
inline std::string translate(const std::string& source) {
    return lang::translate(source);
}

// Path-safe Cairo drawing helper: automatically clears/resets paths before arcs/shapes
// and immediately clears the current point after text rendering so stray lines cannot occur.
class Cairo {
    cairo_t* cr = nullptr;

    PangoLayout* make_layout(const std::string& txt, double size, bool bold,
                             const char* family, cairo_font_slant_t slant) const {
        PangoLayout* layout = pango_cairo_create_layout(cr);
        if (!layout) return nullptr;
        // Respect the global appearance text scale and use full font hinting.
        // This keeps small and bold UI labels aligned to the pixel grid.
        const double scale = theme::active_tokens().text_scale;
        const double effective_size = std::max(10.0, std::round(size * scale));
        cairo_font_options_t* font_options = cairo_font_options_create();
        cairo_font_options_set_antialias(font_options, CAIRO_ANTIALIAS_GRAY);
        cairo_font_options_set_hint_style(font_options, CAIRO_HINT_STYLE_FULL);
        cairo_font_options_set_hint_metrics(font_options, CAIRO_HINT_METRICS_ON);
        pango_cairo_context_set_font_options(pango_layout_get_context(layout), font_options);
        cairo_font_options_destroy(font_options);
        PangoFontDescription* desc = pango_font_description_new();
        pango_font_description_set_family(desc, (family && *family) ? family : "Sans");
        pango_font_description_set_absolute_size(desc, effective_size * PANGO_SCALE);
        pango_font_description_set_weight(desc, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
        pango_font_description_set_style(desc, slant == CAIRO_FONT_SLANT_ITALIC ? PANGO_STYLE_ITALIC
                                           : slant == CAIRO_FONT_SLANT_OBLIQUE ? PANGO_STYLE_OBLIQUE
                                                                               : PANGO_STYLE_NORMAL);
        pango_layout_set_font_description(layout, desc);
        pango_font_description_free(desc);
        pango_layout_set_single_paragraph_mode(layout, TRUE);
        pango_layout_set_auto_dir(layout, TRUE);
        gchar* valid = g_utf8_make_valid(txt.c_str(), (gssize)txt.size());
        pango_layout_set_text(layout, valid ? valid : "", -1);
        g_free(valid);
        return layout;
    }

    void render_layout(PangoLayout* layout, double x, double top) const {
        if (!layout) return;
        pango_cairo_update_layout(cr, layout);
        // Fractional origins soften otherwise hinted glyphs; snap to device pixels.
        cairo_move_to(cr, std::round(x), std::round(top));
        pango_cairo_show_layout(cr, layout);
        cairo_new_path(cr);
        g_object_unref(layout);
    }

    PangoLayout* make_current_layout(const std::string& txt) const {
        const char* family = "Sans";
        cairo_font_slant_t slant = CAIRO_FONT_SLANT_NORMAL;
        bool bold = false;
        // Cairo exposes the current font matrix, not a cairo_get_font_size() API.
        // Its x-axis magnitude is the active font size (including scale).
        cairo_matrix_t font_matrix{};
        cairo_get_font_matrix(cr, &font_matrix);
        const double size = std::max(1.0, std::hypot(font_matrix.xx, font_matrix.yx));
        cairo_font_face_t* face = cairo_get_font_face(cr);
        if (face && cairo_font_face_get_type(face) == CAIRO_FONT_TYPE_TOY) {
            family = cairo_toy_font_face_get_family(face);
            slant = cairo_toy_font_face_get_slant(face);
            bold = cairo_toy_font_face_get_weight(face) == CAIRO_FONT_WEIGHT_BOLD;
        }
        return make_layout(txt, size, bold, family, slant);
    }

public:
    struct TextMetrics { double width = 0.0; double height = 0.0; };

    explicit Cairo(cairo_t* cr_) : cr(cr_) {}
    cairo_t* raw() const { return cr; }
    operator cairo_t*() const { return cr; }

    void begin_path() { cairo_new_path(cr); }
    void clear_path() { cairo_new_path(cr); }
    void sub_path()   { cairo_new_sub_path(cr); }

    void set_color(const ui::Color& c, double alpha = 1.0) {
        ui::set_source(cr, c, alpha);
    }

    void arc(double cx, double cy, double r, double a0, double a1, bool new_sub = false) {
        if (new_sub) cairo_new_sub_path(cr);
        else cairo_new_path(cr);
        cairo_arc(cr, cx, cy, r, a0, a1);
    }

    void arc_negative(double cx, double cy, double r, double a0, double a1, bool new_sub = false) {
        if (new_sub) cairo_new_sub_path(cr);
        else cairo_new_path(cr);
        cairo_arc_negative(cr, cx, cy, r, a0, a1);
    }

    void circle(double cx, double cy, double r) {
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, r, 0.0, 2.0 * M_PI);
    }

    void fill_circle(double cx, double cy, double r, const ui::Color& col, double alpha = 1.0) {
        circle(cx, cy, r);
        ui::set_source(cr, col, alpha);
        cairo_fill(cr);
    }

    void stroke_circle(double cx, double cy, double r, double lw, const ui::Color& col, double alpha = 1.0) {
        circle(cx, cy, r);
        ui::set_source(cr, col, alpha);
        cairo_set_line_width(cr, lw);
        cairo_stroke(cr);
    }

    void stroke_arc(double cx, double cy, double r, double a0, double a1, double lw,
                    const ui::Color& col, double alpha = 1.0,
                    cairo_line_cap_t cap = CAIRO_LINE_CAP_BUTT) {
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, r, a0, a1);
        ui::set_source(cr, col, alpha);
        cairo_set_line_width(cr, lw);
        cairo_set_line_cap(cr, cap);
        cairo_stroke(cr);
    }

    void rounded_rect(double x, double y, double w, double h, double r) {
        r = std::min(r, std::min(w, h) * 0.5);
        cairo_new_path(cr);
        cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0.0);
        cairo_arc(cr, x + w - r, y + h - r, r, 0.0, M_PI / 2.0);
        cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
        cairo_arc(cr, x + r, y + r, r, M_PI, 3.0 * M_PI / 2.0);
        cairo_close_path(cr);
    }

    void fill_rounded_rect(double x, double y, double w, double h, double r,
                           const ui::Color& col, double alpha = 1.0) {
        rounded_rect(x, y, w, h, r);
        ui::set_source(cr, col, alpha);
        cairo_fill(cr);
    }

    void stroke_rounded_rect(double x, double y, double w, double h, double r,
                             double lw, const ui::Color& col, double alpha = 1.0) {
        rounded_rect(x, y, w, h, r);
        ui::set_source(cr, col, alpha);
        cairo_set_line_width(cr, lw);
        cairo_stroke(cr);
    }

    void fill_stroke_rounded_rect(double x, double y, double w, double h, double r,
                                  const ui::Color& fill_col, const ui::Color& stroke_col,
                                  double lw = 1.0, double fill_alpha = 1.0, double stroke_alpha = 1.0) {
        rounded_rect(x, y, w, h, r);
        ui::set_source(cr, fill_col, fill_alpha);
        cairo_fill_preserve(cr);
        ui::set_source(cr, stroke_col, stroke_alpha);
        cairo_set_line_width(cr, lw);
        cairo_stroke(cr);
    }

    void fill_rect(double x, double y, double w, double h, const ui::Color& col, double alpha = 1.0) {
        cairo_new_path(cr);
        cairo_rectangle(cr, x, y, w, h);
        ui::set_source(cr, col, alpha);
        cairo_fill(cr);
    }

    void stroke_rect(double x, double y, double w, double h, double lw,
                     const ui::Color& col, double alpha = 1.0) {
        cairo_new_path(cr);
        cairo_rectangle(cr, x, y, w, h);
        ui::set_source(cr, col, alpha);
        cairo_set_line_width(cr, lw);
        cairo_stroke(cr);
    }

    void line(double x1, double y1, double x2, double y2, double lw,
              const ui::Color& col, double alpha = 1.0,
              cairo_line_cap_t cap = CAIRO_LINE_CAP_BUTT) {
        cairo_new_path(cr);
        cairo_move_to(cr, x1, y1);
        cairo_line_to(cr, x2, y2);
        ui::set_source(cr, col, alpha);
        cairo_set_line_width(cr, lw);
        cairo_set_line_cap(cr, cap);
        cairo_stroke(cr);
    }

    // Dynamic/content text (window titles, filenames, user input and tooltips)
    // is shaped as UTF-8 and never passed through the UI translation dictionary.
    void show_text_raw(double x, double baseline_y, const char* txt) {
        if (!txt) return;
        PangoLayout* layout = make_current_layout(std::string(txt));
        if (!layout) return;
        const double baseline = (double)pango_layout_get_baseline(layout) / PANGO_SCALE;
        render_layout(layout, x, baseline_y - baseline);
    }

    void show_text_raw(double x, double baseline_y, const std::string& txt) {
        show_text_raw(x, baseline_y, txt.c_str());
    }

    void show_text(double x, double baseline_y, const char* txt) {
        if (!txt) return;
        show_text_raw(x, baseline_y, translate(txt));
    }

    void show_text(double x, double baseline_y, const std::string& txt) {
        show_text(x, baseline_y, txt.c_str());
    }

    TextMetrics measure_text_raw(const std::string& txt, double size = 12.0,
                                 bool bold = false, const char* family = "Sans") const {
        PangoLayout* layout = make_layout(txt, size, bold, family, CAIRO_FONT_SLANT_NORMAL);
        if (!layout) return {};
        int width = 0, height = 0;
        pango_layout_get_pixel_size(layout, &width, &height);
        g_object_unref(layout);
        return {(double)width, (double)height};
    }

    void text(double x, double baseline_y, const std::string& txt, double size, const ui::Color& col,
              bool bold = false, double alpha = 1.0, const char* family = "Sans") {
        ui::set_source(cr, col, alpha);
        PangoLayout* layout = make_layout(translate(txt), size, bold, family, CAIRO_FONT_SLANT_NORMAL);
        if (!layout) return;
        const double baseline = (double)pango_layout_get_baseline(layout) / PANGO_SCALE;
        render_layout(layout, x, baseline_y - baseline);
    }

    void text_centered_raw(const ui::Rect& r, const std::string& txt, double size,
                           const ui::Color& col, bool bold = false, double y_offset = 0.0,
                           double alpha = 1.0, const char* family = "Sans") {
        PangoLayout* layout = make_layout(txt, size, bold, family, CAIRO_FONT_SLANT_NORMAL);
        if (!layout) return;
        int width = 0, height = 0;
        pango_layout_get_pixel_size(layout, &width, &height);
        ui::set_source(cr, col, alpha);
        render_layout(layout, r.x + (r.w - width) / 2.0,
                      r.y + (r.h - height) / 2.0 + y_offset);
    }

    void text_centered(const ui::Rect& r, const std::string& txt, double size, const ui::Color& col,
                       bool bold = false, double y_offset = 0.0, double alpha = 1.0,
                       const char* family = "Sans") {
        text_centered_raw(r, translate(txt), size, col, bold, y_offset, alpha, family);
    }

    void text_ellipsized_raw(double x, double y, double width, double height,
                             const std::string& txt, double size, const ui::Color& col,
                             bool bold = false, double alpha = 1.0,
                             const char* family = "Sans") {
        if (width <= 0.0 || height <= 0.0) return;
        PangoLayout* layout = make_layout(txt, size, bold, family, CAIRO_FONT_SLANT_NORMAL);
        if (!layout) return;
        pango_layout_set_width(layout, std::max(1, (int)std::floor(width)) * PANGO_SCALE);
        pango_layout_set_height(layout, -1); // constrain to one line before ellipsizing
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        int text_width = 0, text_height = 0;
        pango_layout_get_pixel_size(layout, &text_width, &text_height);
        ui::set_source(cr, col, alpha);
        render_layout(layout, x, y + (height - text_height) / 2.0);
    }

    void text_ellipsized(double x, double y, double width, double height,
                         const std::string& txt, double size, const ui::Color& col,
                         bool bold = false, double alpha = 1.0,
                         const char* family = "Sans") {
        text_ellipsized_raw(x, y, width, height, translate(txt), size, col, bold, alpha, family);
    }
};

class Clipboard {
public:
    static std::string& cached_text() {
        static std::string buf;
        return buf;
    }

    static void copy(Display* dpy, Window owner, const std::string& text, bool also_primary = false) {
        cached_text() = text;
        if (dpy && owner) {
            Atom clip = XInternAtom(dpy, "CLIPBOARD", False);
            XSetSelectionOwner(dpy, clip, owner, CurrentTime);
            if (also_primary) {
                XSetSelectionOwner(dpy, XA_PRIMARY, owner, CurrentTime);
            }
            XFlush(dpy);
        }
        persist_external(text, false);
        if (also_primary) persist_external(text, true);
    }

    static void set_primary(Display* dpy, Window owner, const std::string& text) {
        if (text.empty()) return;
        cached_primary() = text;
        if (dpy && owner) {
            XSetSelectionOwner(dpy, XA_PRIMARY, owner, CurrentTime);
            XFlush(dpy);
        }
    }

    static std::string& cached_primary() {
        static std::string buf;
        return buf;
    }

    static bool handle_selection_request(Display* dpy, XSelectionRequestEvent& req) {
        if (!dpy) return false;
        Atom targets_atom = XInternAtom(dpy, "TARGETS", False);
        Atom utf8_atom    = XInternAtom(dpy, "UTF8_STRING", False);
        Atom text_atom    = XInternAtom(dpy, "TEXT", False);
        Atom mime_utf8    = XInternAtom(dpy, "text/plain;charset=utf-8", False);
        Atom mime_plain   = XInternAtom(dpy, "text/plain", False);

        const std::string& payload = (req.selection == XA_PRIMARY && !cached_primary().empty())
                                         ? cached_primary()
                                         : cached_text();

        XSelectionEvent resp{};
        resp.type      = SelectionNotify;
        resp.display   = dpy;
        resp.requestor = req.requestor;
        resp.selection = req.selection;
        resp.target    = req.target;
        resp.time      = req.time;
        resp.property  = None;

        Atom prop = (req.property == None) ? req.target : req.property;
        if (req.target == targets_atom) {
            Atom list[6] = {targets_atom, utf8_atom, XA_STRING, text_atom, mime_utf8, mime_plain};
            XChangeProperty(dpy, req.requestor, prop, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<unsigned char*>(list), 6);
            resp.property = prop;
        } else if (req.target == utf8_atom || req.target == XA_STRING ||
                   req.target == text_atom || req.target == mime_utf8 || req.target == mime_plain) {
            Atom out_type = (req.target == XA_STRING) ? XA_STRING
                          : ((req.target == mime_utf8 || req.target == mime_plain) ? req.target : utf8_atom);
            XChangeProperty(dpy, req.requestor, prop, out_type, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(payload.data()),
                            (int)payload.size());
            resp.property = prop;
        }

        XSendEvent(dpy, req.requestor, False, 0, reinterpret_cast<XEvent*>(&resp));
        XFlush(dpy);
        return true;
    }

    static bool read_selection_property(Display* dpy, Window win, Atom prop, std::string& out) {
        out.clear();
        if (!dpy || !win || prop == None) return false;
        Atom type = None;
        int fmt = 0;
        unsigned long n = 0, after = 0;
        unsigned char* data = nullptr;
        if (XGetWindowProperty(dpy, win, prop, 0, 65536, True, AnyPropertyType,
                               &type, &fmt, &n, &after, &data) != Success) {
            if (data) XFree(data);
            return false;
        }
        if (data && fmt == 8 && n > 0) {
            out.assign(reinterpret_cast<const char*>(data), (size_t)n);
        }
        if (data) XFree(data);
        return !out.empty();
    }

private:
    static void persist_external(const std::string& text, bool primary) {
        if (text.empty() || text.size() > 32768) return;
        int pfd[2];
        if (pipe(pfd) != 0) return;

        size_t off = 0;
        while (off < text.size()) {
            ssize_t w = write(pfd[1], text.data() + off, text.size() - off);
            if (w <= 0) break;
            off += (size_t)w;
        }
        close(pfd[1]);

        pid_t pid1 = fork();
        if (pid1 == 0) {
            pid_t pid2 = fork();
            if (pid2 == 0) {
                if (dup2(pfd[0], STDIN_FILENO) < 0) _exit(127);
                close(pfd[0]);
                int devnull = open("/dev/null", O_WRONLY);
                if (devnull >= 0) {
                    dup2(devnull, STDOUT_FILENO);
                    dup2(devnull, STDERR_FILENO);
                    close(devnull);
                }
                const char* sel = primary ? "primary" : "clipboard";
                const char* xsel_flag = primary ? "-p" : "-b";
                execlp("xclip", "xclip", "-selection", sel, "-i", nullptr);
                execlp("xsel", "xsel", xsel_flag, "-i", nullptr);
                _exit(127);
            }
            close(pfd[0]);
            _exit(0);
        }
        close(pfd[0]);
        if (pid1 > 0) {
            int st = 0;
            waitpid(pid1, &st, 0);
        }
    }
};

inline bool copy_text_on_right_click(Display* dpy, Window owner, const XButtonEvent& ev,
                                     const ui::Rect& rect, const std::string& text,
                                     const std::function<void()>& on_copied = {}) {
    if (ev.button != Button3 || !rect.contains(ev.x, ev.y) ||
        text.empty() || !dpy || owner == None) return false;
    Clipboard::copy(dpy, owner, text);
    if (on_copied) on_copied();
    return true;
}

inline bool copy_text_on_right_click(Display* dpy, Window owner, const XEvent& ev,
                                     const ui::Rect& rect, const std::string& text,
                                     const std::function<void()>& on_copied = {}) {
    return ev.type == ButtonPress &&
        copy_text_on_right_click(dpy, owner, ev.xbutton, rect, text, on_copied);
}

class InputBox {
public:
    std::function<void(const std::string&)> on_change;
    std::function<void(const std::string&)> on_submit;
    std::function<void()>                   on_redraw;
    std::function<void(bool)>               on_reveal_toggle;

    ui::Color bg_color           = ui::Color::hex(0x161820);
    ui::Color border_color       = theme::border_inactive;
    ui::Color focus_border_color = theme::accent;
    ui::Color text_color         = theme::text_active;
    ui::Color placeholder_color  = theme::text_inactive;
    ui::Color selection_color    = theme::accent;
    ui::Color caret_color        = theme::accent;
    double    font_size          = 11.5;
    double    corner_radius      = 6.0;
    int       pad_x              = 8;

private:
    ui::Rect rc{};
    std::string buf;
    std::string placeholder_str;

    size_t cursor = 0;
    size_t sel_anchor = 0;
    double scroll_x = 0.0;
    bool keep_cursor_visible = true;

    bool focused = false;
    bool dragging = false;
    unsigned long last_click_time = 0;
    int click_streak = 0;

    bool pending_paste = false;
    Atom pending_sel = None;
    Atom pending_target = None;

    bool enabled = true;
    bool read_only = false;
    bool password = false;
    bool reveal_toggle_enabled = false;
    bool password_revealed = false;
    bool custom_colors_enabled = false;
    InputValidation validation = InputValidation::Normal;

public:
    InputBox() = default;
    ~InputBox() { zeroize_buffer(); }

    InputBox(const InputBox&) = default;
    InputBox& operator=(const InputBox& other) {
        if (this != &other) {
            zeroize_buffer();
            on_change = other.on_change;
            on_submit = other.on_submit;
            on_redraw = other.on_redraw;
            on_reveal_toggle = other.on_reveal_toggle;
            bg_color = other.bg_color;
            border_color = other.border_color;
            focus_border_color = other.focus_border_color;
            text_color = other.text_color;
            placeholder_color = other.placeholder_color;
            selection_color = other.selection_color;
            caret_color = other.caret_color;
            font_size = other.font_size;
            corner_radius = other.corner_radius;
            pad_x = other.pad_x;
            rc = other.rc;
            buf = other.buf;
            placeholder_str = other.placeholder_str;
            cursor = other.cursor;
            sel_anchor = other.sel_anchor;
            scroll_x = other.scroll_x;
            keep_cursor_visible = other.keep_cursor_visible;
            focused = other.focused;
            dragging = other.dragging;
            last_click_time = other.last_click_time;
            click_streak = other.click_streak;
            pending_paste = false;
            pending_sel = None;
            pending_target = None;
            enabled = other.enabled;
            read_only = other.read_only;
            password = other.password;
            reveal_toggle_enabled = other.reveal_toggle_enabled;
            password_revealed = other.password_revealed;
            custom_colors_enabled = other.custom_colors_enabled;
            validation = other.validation;
        }
        return *this;
    }

    void set_rect(const ui::Rect& r) { rc = r; }
    const ui::Rect& rect() const { return rc; }

    void set_placeholder(const std::string& p) { placeholder_str = p; }
    const std::string& text() const { return buf; }

    void set_text(const std::string& s, bool cursor_to_end = true) {
        secure_wipe(buf);
        buf = s;
        cursor = cursor_to_end ? buf.size() : std::min(cursor, buf.size());
        sel_anchor = cursor;
        scroll_x = 0.0;
        keep_cursor_visible = true;
        notify_redraw();
    }

    // Overwrite the live text bytes before releasing the logical contents. This
    // is best-effort process-memory hygiene; it cannot erase copies made by the
    // caller, allocator internals, X server, or external clipboard providers.
    void zeroize_buffer() {
        secure_wipe(buf);
        cursor = sel_anchor = 0;
        scroll_x = 0.0;
        keep_cursor_visible = true;
        dragging = false;
        pending_paste = false;
        pending_sel = None;
        pending_target = None;
        password_revealed = false;
    }

    // `notify` controls whether on_change is called with the now-empty value.
    void clear(bool notify = true) {
        zeroize_buffer();
        if (notify) notify_change();
        notify_redraw();
    }

    void set_validation(InputValidation state) {
        validation = state;
        notify_redraw();
    }
    InputValidation get_validation() const { return validation; }

    void set_password_mode(bool enabled) {
        password = enabled;
        password_revealed = false;
        if (password) clear_selection();
        notify_redraw();
    }
    bool is_password_mode() const { return password; }

    void enable_reveal_toggle(bool enabled) {
        reveal_toggle_enabled = enabled;
        if (!enabled) password_revealed = false;
        notify_redraw();
    }
    bool is_reveal_toggle_enabled() const { return reveal_toggle_enabled; }
    bool is_password_revealed() const { return password_revealed; }

    void set_enabled(bool value) {
        enabled = value;
        if (!enabled) set_focused(false);
        notify_redraw();
    }
    bool is_enabled() const { return enabled; }

    void set_read_only(bool value) {
        read_only = value;
        if (read_only) dragging = false;
        notify_redraw();
    }
    bool is_read_only() const { return read_only; }

    void set_custom_colors(const ui::Color& bg, const ui::Color& border,
                           const ui::Color& focus_border, const ui::Color& text,
                           const ui::Color& placeholder, const ui::Color& selection,
                           const ui::Color& caret) {
        bg_color = bg;
        border_color = border;
        focus_border_color = focus_border;
        text_color = text;
        placeholder_color = placeholder;
        selection_color = selection;
        caret_color = caret;
        custom_colors_enabled = true;
        notify_redraw();
    }
    void clear_custom_colors() {
        custom_colors_enabled = false;
        notify_redraw();
    }

    void set_focused(bool f) {
        f = f && enabled;
        if (focused == f) return;
        focused = f;
        if (!focused) dragging = false;
        notify_redraw();
    }
    bool is_focused() const { return focused; }

    bool has_selection() const { return sel_anchor != cursor; }

    std::pair<size_t, size_t> selection_range() const {
        return {std::min(sel_anchor, cursor), std::max(sel_anchor, cursor)};
    }

    std::string selected_text() const {
        auto [a, b] = selection_range();
        return buf.substr(a, b - a);
    }

    void select_all() {
        sel_anchor = 0;
        cursor = buf.size();
        keep_cursor_visible = true;
        notify_redraw();
    }

    void clear_selection() {
        sel_anchor = cursor;
    }

    void copy(Display* dpy, Window win) {
        if (password || !has_selection()) return;
        Clipboard::copy(dpy, win, selected_text(), false);
    }

    void cut(Display* dpy, Window win) {
        if (password || read_only || !enabled || !has_selection()) return;
        Clipboard::copy(dpy, win, selected_text(), false);
        delete_selection();
        keep_cursor_visible = true;
        notify_change();
        notify_redraw();
    }

    void paste(Display* dpy, Window win, bool use_primary = false) {
        if (!enabled || read_only || !dpy || !win) return;
        Atom sel = use_primary ? XA_PRIMARY : XInternAtom(dpy, "CLIPBOARD", False);
        Window owner = XGetSelectionOwner(dpy, sel);

        if (owner == win) {
            const std::string& txt = (use_primary && !Clipboard::cached_primary().empty())
                                         ? Clipboard::cached_primary()
                                         : Clipboard::cached_text();
            insert_pasted_text(txt);
            return;
        }
        if (owner == None) {
            if (!use_primary && !Clipboard::cached_text().empty()) {
                insert_pasted_text(Clipboard::cached_text());
            } else if (use_primary && !Clipboard::cached_primary().empty()) {
                insert_pasted_text(Clipboard::cached_primary());
            } else if (use_primary && !Clipboard::cached_text().empty()) {
                insert_pasted_text(Clipboard::cached_text());
            }
            return;
        }

        Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
        Atom prop = XInternAtom(dpy, "XLIGHT_INPUT_PASTE", False);
        pending_paste = true;
        pending_sel = sel;
        pending_target = utf8;
        XConvertSelection(dpy, sel, utf8, prop, win, CurrentTime);
        XFlush(dpy);
    }

    bool handle_xevent(Display* dpy, Window win, XEvent& ev) {
        if (ev.type == SelectionRequest && ev.xselectionrequest.owner == win) {
            if (password) {
                XSelectionEvent reply{};
                reply.type = SelectionNotify;
                reply.display = dpy;
                reply.requestor = ev.xselectionrequest.requestor;
                reply.selection = ev.xselectionrequest.selection;
                reply.target = ev.xselectionrequest.target;
                reply.time = ev.xselectionrequest.time;
                reply.property = None;
                XSendEvent(dpy, reply.requestor, False, 0, reinterpret_cast<XEvent*>(&reply));
                XFlush(dpy);
                return true;
            }
            return Clipboard::handle_selection_request(dpy, ev.xselectionrequest);
        }
        if (ev.type == SelectionClear && ev.xselectionclear.window == win) {
            return true;
        }
        if (ev.type == SelectionNotify && ev.xselection.requestor == win && pending_paste) {
            Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
            Atom prop = XInternAtom(dpy, "XLIGHT_INPUT_PASTE", False);
            if (ev.xselection.property == None) {
                if (pending_target == utf8) {
                    pending_target = XA_STRING;
                    XConvertSelection(dpy, pending_sel, XA_STRING, prop, win, CurrentTime);
                    XFlush(dpy);
                    return true;
                }
                pending_paste = false;
                if (!Clipboard::cached_text().empty()) insert_pasted_text(Clipboard::cached_text());
                return true;
            }
            pending_paste = false;
            std::string txt;
            if (Clipboard::read_selection_property(dpy, win, ev.xselection.property, txt)) {
                insert_pasted_text(txt);
            }
            if (password) secure_wipe(txt);
            return true;
        }

        if (ev.type == ButtonPress && ev.xbutton.window == win) {
            int x = ev.xbutton.x, y = ev.xbutton.y;
            if (!rc.contains(x, y)) return false;
            if (!enabled) return true;

            unsigned int btn = ev.xbutton.button;
            // Logical widget focus does not change X11 keyboard focus. Focus the
            // host window before accepting a click so subsequent KeyPress events
            // are delivered here rather than to whichever application was active.
            if ((btn == Button1 || btn == Button2) && dpy && win != None) {
                XSetInputFocus(dpy, win, RevertToParent, ev.xbutton.time);
                XFlush(dpy);
            }
            if (btn == Button1 && has_reveal_toggle() && reveal_rect().contains(x, y)) {
                focused = true;
                password_revealed = !password_revealed;
                if (on_reveal_toggle) on_reveal_toggle(password_revealed);
                notify_redraw();
                return true;
            }
            if (btn == Button4 || btn == Button5 || btn == 6 || btn == 7) {
                double delta = (btn == Button4 || btn == 6) ? -28.0 : 28.0;
                scroll_horizontal(delta);
                return true;
            }
            if (btn == Button2) {
                focused = true;
                size_t pos = pos_at_x(x);
                cursor = pos;
                sel_anchor = pos;
                keep_cursor_visible = true;
                paste(dpy, win, true);
                notify_redraw();
                return true;
            }
            if (btn == Button1) {
                focused = true;
                if (ev.xbutton.time - last_click_time <= 350) click_streak++;
                else click_streak = 1;
                last_click_time = ev.xbutton.time;

                if (click_streak >= 3) {
                    select_all();
                    dragging = false;
                } else if (click_streak == 2) {
                    select_word_at(pos_at_x(x));
                    dragging = false;
                } else {
                    size_t pos = pos_at_x(x);
                    if (ev.xbutton.state & ShiftMask) {
                        cursor = pos;
                    } else {
                        cursor = pos;
                        sel_anchor = pos;
                    }
                    dragging = true;
                }
                keep_cursor_visible = true;
                if (has_selection() && !password) Clipboard::set_primary(dpy, win, selected_text());
                notify_redraw();
                return true;
            }
            return true;
        }

        if (ev.type == MotionNotify && ev.xmotion.window == win) {
            if (!dragging) return false;
            size_t pos = pos_at_x(ev.xmotion.x);
            if (pos != cursor) {
                cursor = pos;
                keep_cursor_visible = true;
                notify_redraw();
            }
            return true;
        }

        if (ev.type == ButtonRelease && ev.xbutton.window == win) {
            if (dragging && ev.xbutton.button == Button1) {
                dragging = false;
                if (has_selection() && !password) Clipboard::set_primary(dpy, win, selected_text());
                return true;
            }
            return false;
        }

        if (ev.type == KeyPress && focused) {
            return handle_key_press(dpy, win, ev.xkey);
        }
        return false;
    }

    void draw(cairo_t* cr) {
        Cairo c(cr);
        const auto& t = theme::active_tokens();
        const ui::Color bg = custom_colors_enabled ? bg_color : t.input_bg;
        const ui::Color border = custom_colors_enabled ? border_color : t.border;
        const ui::Color focus_border = custom_colors_enabled ? focus_border_color : t.border_focus;
        const ui::Color text = custom_colors_enabled ? text_color : (enabled ? t.text_primary : t.text_disabled);
        const ui::Color placeholder = custom_colors_enabled ? placeholder_color : t.text_muted;
        const ui::Color selection = custom_colors_enabled ? selection_color : t.accent_subtle;
        const ui::Color caret = custom_colors_enabled ? caret_color : t.accent;
        ui::Color validation_color = border;
        if (validation == InputValidation::Error) validation_color = t.error;
        else if (validation == InputValidation::Warning) validation_color = t.warning;

        const ui::Color frame_border = validation != InputValidation::Normal
                                           ? validation_color
                                           : (focused ? focus_border : border);
        c.fill_stroke_rounded_rect(rc.x, rc.y, rc.w, rc.h, corner_radius,
                                   bg, frame_border, focused ? 1.35 : 1.0);

        int tx = rc.x + pad_x;
        int tw = text_area_width();

        cairo_save(cr);
        cairo_rectangle(cr, tx, rc.y + 2, tw, std::max(1, rc.h - 4));
        cairo_clip(cr);

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, effective_font_size());
        cairo_font_extents_t fe;
        cairo_font_extents(cr, &fe);

        cursor = std::min(cursor, buf.size());
        sel_anchor = std::min(sel_anchor, buf.size());

        const std::string shown = display_text();
        cairo_text_extents_t pre_te, all_te;
        const std::string shown_prefix = display_prefix(cursor);
        cairo_text_extents(cr, shown_prefix.c_str(), &pre_te);
        cairo_text_extents(cr, shown.c_str(), &all_te);

        double cx_rel = pre_te.x_advance;
        double max_scroll = std::max(0.0, all_te.x_advance - tw + 4.0);
        if (keep_cursor_visible) {
            if (cx_rel - scroll_x > tw - 2) scroll_x = cx_rel - (tw - 2);
            if (cx_rel - scroll_x < 0.0) scroll_x = cx_rel;
            keep_cursor_visible = false;
        }
        scroll_x = std::clamp(scroll_x, 0.0, max_scroll);

        double text_y = rc.y + (rc.h + fe.ascent - fe.descent) / 2.0;

        if (has_selection()) {
            auto [sa, sb] = selection_range();
            cairo_text_extents_t sa_te, sb_te;
            const std::string shown_a = display_prefix(sa);
            const std::string shown_b = display_prefix(sb);
            cairo_text_extents(cr, shown_a.c_str(), &sa_te);
            cairo_text_extents(cr, shown_b.c_str(), &sb_te);
            double sx1 = tx + sa_te.x_advance - scroll_x;
            double sx2 = tx + sb_te.x_advance - scroll_x;
            c.fill_rect(sx1, rc.y + 5, std::max(2.0, sx2 - sx1), rc.h - 10, selection, 0.38);
        }

        if (buf.empty()) {
            if (!placeholder_str.empty()) {
                c.set_color(enabled ? placeholder : t.text_disabled, 0.72);
                c.show_text(tx, text_y, placeholder_str);
            }
        } else {
            c.set_color(text);
            c.show_text_raw(tx - scroll_x, text_y, shown);
        }

        if (focused && enabled && !read_only) {
            double caret_x = tx + cx_rel - scroll_x;
            c.line(caret_x, rc.y + 6, caret_x, rc.y + rc.h - 6, 1.4, caret);
        }

        cairo_restore(cr);
        if (has_reveal_toggle()) draw_reveal_icon(cr, reveal_rect(), enabled ? t.text_secondary : t.text_disabled);
    }

private:
    static void secure_wipe(std::string& value) {
        volatile char* p = value.empty() ? nullptr : value.data();
        for (size_t i = 0; i < value.size(); ++i) p[i] = 0;
        value.clear();
    }

    static void secure_wipe_range(std::string& value, size_t first, size_t last) {
        first = std::min(first, value.size());
        last = std::min(last, value.size());
        if (last <= first) return;
        volatile char* p = value.data();
        for (size_t i = first; i < last; ++i) p[i] = 0;
    }

    bool hidden_password() const { return password && !password_revealed; }
    bool has_reveal_toggle() const { return password && reveal_toggle_enabled; }
    ui::Rect reveal_rect() const {
        const int width = std::min(30, std::max(22, rc.w / 4));
        return {rc.x + rc.w - width, rc.y, width, rc.h};
    }
    int text_area_width() const {
        const int reveal_space = has_reveal_toggle() ? reveal_rect().w : 0;
        return std::max(8, rc.w - 2 * pad_x - reveal_space);
    }
    double effective_font_size() const {
        return font_size * std::clamp(theme::active_tokens().text_scale, 0.75, 1.75);
    }
    static size_t utf8_count(const std::string& value, size_t first, size_t last) {
        first = std::min(first, value.size());
        last = std::min(last, value.size());
        if (last < first) std::swap(first, last);
        size_t count = 0;
        for (size_t i = first; i < last; ++i) {
            if ((static_cast<unsigned char>(value[i]) & 0xC0) != 0x80) ++count;
        }
        return count;
    }
    static std::string bullets(size_t count) {
        std::string result;
        result.reserve(count * 3);
        for (size_t i = 0; i < count; ++i) result += "\xE2\x80\xA2";
        return result;
    }
    std::string display_text() const {
        return hidden_password() ? bullets(utf8_count(buf, 0, buf.size())) : buf;
    }
    std::string display_prefix(size_t byte_pos) const {
        byte_pos = std::min(byte_pos, buf.size());
        return hidden_password() ? bullets(utf8_count(buf, 0, byte_pos)) : buf.substr(0, byte_pos);
    }
    void draw_reveal_icon(cairo_t* cr, const ui::Rect& r, const ui::Color& color) const {
        const double cx = r.x + r.w / 2.0;
        const double cy = r.y + r.h / 2.0;
        cairo_save(cr);
        cairo_new_path(cr);
        cairo_move_to(cr, cx - 8.0, cy);
        cairo_curve_to(cr, cx - 4.5, cy - 5.5, cx + 4.5, cy - 5.5, cx + 8.0, cy);
        cairo_curve_to(cr, cx + 4.5, cy + 5.5, cx - 4.5, cy + 5.5, cx - 8.0, cy);
        ui::set_source(cr, color);
        cairo_set_line_width(cr, 1.25);
        cairo_stroke(cr);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, 2.2, 0.0, 2.0 * M_PI);
        cairo_stroke(cr);
        if (!password_revealed) {
            cairo_new_path(cr);
            cairo_move_to(cr, cx - 8.0, cy + 7.0);
            cairo_line_to(cr, cx + 8.0, cy - 7.0);
            cairo_stroke(cr);
        }
        cairo_restore(cr);
    }

    void notify_change() {
        if (on_change) on_change(buf);
    }
    void notify_redraw() {
        if (on_redraw) on_redraw();
    }

    size_t prev_utf8(size_t pos) const {
        if (pos == 0) return 0;
        pos--;
        while (pos > 0 && (buf[pos] & 0xC0) == 0x80) pos--;
        return pos;
    }

    size_t next_utf8(size_t pos) const {
        if (pos >= buf.size()) return buf.size();
        pos++;
        while (pos < buf.size() && (buf[pos] & 0xC0) == 0x80) pos++;
        return pos;
    }

    size_t prev_word(size_t pos) const {
        while (pos > 0 && std::isspace((unsigned char)buf[pos - 1])) pos--;
        while (pos > 0 && !std::isspace((unsigned char)buf[pos - 1])) pos--;
        return pos;
    }

    size_t next_word(size_t pos) const {
        while (pos < buf.size() && !std::isspace((unsigned char)buf[pos])) pos++;
        while (pos < buf.size() && std::isspace((unsigned char)buf[pos])) pos++;
        return pos;
    }

    void erase_range(size_t first, size_t last) {
        first = std::min(first, buf.size());
        last = std::min(last, buf.size());
        if (last <= first) return;
        if (!password) {
            buf.erase(first, last - first);
            return;
        }
        // Shift the suffix in place, wipe the old tail while it is still part
        // of the string's live range, then shrink without retaining deleted bytes.
        const size_t old_size = buf.size();
        const size_t removed = last - first;
        char* data = buf.data();
        std::memmove(data + first, data + last, old_size - last);
        volatile char* tail = data + (old_size - removed);
        for (size_t i = 0; i < removed; ++i) tail[i] = 0;
        buf.resize(old_size - removed);
    }

    void delete_selection() {
        auto [a, b] = selection_range();
        if (b > a) {
            erase_range(a, b);
            cursor = a;
            sel_anchor = a;
        }
    }

    void select_word_at(size_t pos) {
        if (buf.empty()) { sel_anchor = cursor = 0; return; }
        size_t a = pos, b = pos;
        auto is_word = [](unsigned char c) {
            return std::isalnum(c) || c == '_' || c == '-' || c == '/' || c == '.';
        };
        if (a < buf.size() && is_word((unsigned char)buf[a])) {
            while (a > 0 && is_word((unsigned char)buf[a - 1])) a--;
            while (b < buf.size() && is_word((unsigned char)buf[b])) b++;
        } else {
            while (a > 0 && !std::isspace((unsigned char)buf[a - 1])) a--;
            while (b < buf.size() && !std::isspace((unsigned char)buf[b])) b++;
        }
        sel_anchor = a;
        cursor = b;
    }

    void insert_pasted_text(const std::string& raw) {
        if (!enabled || read_only || raw.empty()) return;
        std::string clean;
        clean.reserve(raw.size());
        for (unsigned char c : raw) {
            if (c == '\r') continue;
            if (c == '\n' || c == '\t') clean.push_back(' ');
            else if (c >= 0x20 && c != 0x7f) clean.push_back((char)c);
        }
        if (clean.empty()) return;
        if (has_selection()) delete_selection();
        buf.insert(cursor, clean);
        cursor += clean.size();
        sel_anchor = cursor;
        keep_cursor_visible = true;
        notify_change();
        notify_redraw();
        if (password) secure_wipe(clean);
    }

    void scroll_horizontal(double delta) {
        cairo_surface_t* tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t* cr = cairo_create(tmp);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, effective_font_size());
        const std::string shown = display_text();
        cairo_text_extents_t all_te;
        cairo_text_extents(cr, shown.c_str(), &all_te);
        cairo_destroy(cr);
        cairo_surface_destroy(tmp);

        int tw = text_area_width();
        double max_scroll = std::max(0.0, all_te.x_advance - tw + 4.0);
        double ns = std::clamp(scroll_x + delta, 0.0, max_scroll);
        keep_cursor_visible = false;
        if (ns != scroll_x) {
            scroll_x = ns;
            notify_redraw();
        }
    }

    size_t pos_at_x(int px) const {
        cairo_surface_t* tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t* cr = cairo_create(tmp);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, effective_font_size());

        double rel_x = (double)(px - (rc.x + pad_x)) + scroll_x;
        size_t best_pos = 0;
        double best_dist = 1e9;
        size_t pos = 0;
        while (pos <= buf.size()) {
            cairo_text_extents_t te;
            const std::string prefix = display_prefix(pos);
            cairo_text_extents(cr, prefix.c_str(), &te);
            double d = std::abs(te.x_advance - rel_x);
            if (d < best_dist) { best_dist = d; best_pos = pos; }
            if (pos == buf.size()) break;
            pos = next_utf8(pos);
        }
        cairo_destroy(cr);
        cairo_surface_destroy(tmp);
        return best_pos;
    }

    bool handle_key_press(Display* dpy, Window win, XKeyEvent& key) {
        if (!enabled) return true;
        char kbuf[32]{};
        struct KeyBufferWiper {
            char* data;
            size_t size;
            ~KeyBufferWiper() {
                volatile char* p = data;
                for (size_t i = 0; i < size; ++i) p[i] = 0;
            }
        } key_buffer_wiper{kbuf, sizeof(kbuf)};
        KeySym ks = NoSymbol;
        int len = XLookupString(&key, kbuf, sizeof(kbuf) - 1, &ks, nullptr);

        bool ctrl  = (key.state & ControlMask) != 0;
        bool shift = (key.state & ShiftMask) != 0;

        if (ks == XK_Escape) return false;

        if (ctrl && (ks == XK_a || ks == XK_A)) {
            select_all();
            if (has_selection() && !password) Clipboard::set_primary(dpy, win, selected_text());
            return true;
        }
        if ((ctrl && (ks == XK_c || ks == XK_C)) || (ctrl && ks == XK_Insert)) {
            copy(dpy, win);
            return true;
        }
        if ((ctrl && (ks == XK_x || ks == XK_X)) || (shift && ks == XK_Delete)) {
            cut(dpy, win);
            return true;
        }
        if ((ctrl && (ks == XK_v || ks == XK_V)) || (shift && ks == XK_Insert)) {
            paste(dpy, win, false);
            return true;
        }
        if (ctrl && (ks == XK_u || ks == XK_U)) {
            if (!read_only) clear(true);
            return true;
        }

        if (ks == XK_Return || ks == XK_KP_Enter) {
            if (on_submit && enabled) on_submit(buf);
            return true;
        }

        if (read_only) {
            if (ks == XK_Left || ks == XK_Right || ks == XK_Home || ks == XK_End ||
                ks == XK_BackSpace || ks == XK_Delete) {
                // Navigation remains available, but content is immutable.
                if (ks == XK_Left) cursor = has_selection() ? selection_range().first : prev_utf8(cursor);
                else if (ks == XK_Right) cursor = has_selection() ? selection_range().second : next_utf8(cursor);
                else if (ks == XK_Home) cursor = 0;
                else if (ks == XK_End) cursor = buf.size();
                sel_anchor = cursor;
                notify_redraw();
            }
            return true;
        }

        if (ks == XK_Left) {
            if (!shift && has_selection()) {
                cursor = selection_range().first;
                sel_anchor = cursor;
            } else {
                cursor = ctrl ? prev_word(cursor) : prev_utf8(cursor);
                if (!shift) sel_anchor = cursor;
            }
            keep_cursor_visible = true;
            notify_redraw();
            return true;
        }
        if (ks == XK_Right) {
            if (!shift && has_selection()) {
                cursor = selection_range().second;
                sel_anchor = cursor;
            } else {
                cursor = ctrl ? next_word(cursor) : next_utf8(cursor);
                if (!shift) sel_anchor = cursor;
            }
            keep_cursor_visible = true;
            notify_redraw();
            return true;
        }
        if (ks == XK_Home) {
            cursor = 0;
            if (!shift) sel_anchor = cursor;
            keep_cursor_visible = true;
            notify_redraw();
            return true;
        }
        if (ks == XK_End) {
            cursor = buf.size();
            if (!shift) sel_anchor = cursor;
            keep_cursor_visible = true;
            notify_redraw();
            return true;
        }

        if (ks == XK_BackSpace) {
            if (has_selection()) {
                delete_selection();
            } else if (cursor > 0) {
                size_t p = ctrl ? prev_word(cursor) : prev_utf8(cursor);
                erase_range(p, cursor);
                cursor = sel_anchor = p;
            } else {
                return true;
            }
            keep_cursor_visible = true;
            notify_change();
            notify_redraw();
            return true;
        }
        if (ks == XK_Delete) {
            if (has_selection()) {
                delete_selection();
            } else if (cursor < buf.size()) {
                size_t p = ctrl ? next_word(cursor) : next_utf8(cursor);
                erase_range(cursor, p);
                sel_anchor = cursor;
            } else {
                return true;
            }
            keep_cursor_visible = true;
            notify_change();
            notify_redraw();
            return true;
        }

        if (!ctrl && len > 0 && (unsigned char)kbuf[0] >= 0x20 && (unsigned char)kbuf[0] != 0x7f) {
            if (!read_only) {
                if (has_selection()) delete_selection();
                buf.insert(cursor, kbuf, (size_t)len);
                cursor += (size_t)len;
                sel_anchor = cursor;
                keep_cursor_visible = true;
                notify_change();
                notify_redraw();
            }
            return true;
        }
        return true;
    }
};

} // namespace fw