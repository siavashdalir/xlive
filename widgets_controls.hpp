// widgets_controls.hpp - Reusable semantic controls and capability/state views.
// Controls are Cairo-retained primitives that can be embedded in any Canvas,
// popup, or future Settings/File Dialog surface without adding a UI toolkit.
#pragma once

#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "framework.hpp"

namespace ui::controls {

inline double clamp_value(double v, double lo, double hi) {
    return std::clamp(v, lo, hi);
}
inline double center_y(const ui::Rect& r) { return r.y + r.h * 0.5; }
inline std::string number_text(double value, int precision) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(std::clamp(precision, 0, 6)) << value;
    return out.str();
}
inline const theme::Tokens& tokens() { return theme::active_tokens(); }
inline bool key_activate(KeySym key) { return key == XK_space || key == XK_Return || key == XK_KP_Enter; }
inline void raw_text(cairo_t* cr, double x, double y, const std::string& value,
                     double size, const ui::Color& color, bool bold = false) {
    fw::Cairo c(cr);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    c.set_color(color);
    c.show_text_raw(x, y, value);
}

// -----------------------------------------------------------------------------
// Section heading and settings row primitives

class SectionHeader {
public:
    std::string title;
    std::string subtitle;
    bool divider = true;

    SectionHeader() = default;
    explicit SectionHeader(std::string title_, std::string subtitle_ = {})
        : title(std::move(title_)), subtitle(std::move(subtitle_)) {}

    void draw(cairo_t* cr, const ui::Rect& r) const {
        fw::Cairo c(cr);
        const auto& t = tokens();
        const double scale = t.text_scale;
        c.text(r.x, r.y + 19 * scale, title, 13 * scale, t.text_primary, true);
        if (!subtitle.empty()) c.text(r.x, r.y + 38 * scale, subtitle, 10.5 * scale, t.text_muted);
        if (divider) c.line(r.x, r.y + r.h - 1, r.x + r.w, r.y + r.h - 1, 1, t.divider);
    }
};

class SettingsRow {
public:
    std::string title;
    std::string subtitle;
    std::string leading_icon;
    std::string help_text;
    bool enabled = true;
    std::function<void(cairo_t*, const ui::Rect&)> draw_trailing;

    SettingsRow() = default;
    SettingsRow(std::string title_, std::string subtitle_ = {})
        : title(std::move(title_)), subtitle(std::move(subtitle_)) {}

    void draw(cairo_t* cr, const ui::Rect& r, bool hovered = false) const {
        fw::Cairo c(cr);
        const auto& t = tokens();
        if (hovered && enabled) c.fill_rounded_rect(r.x, r.y, r.w, r.h, t.radius_medium, t.surface_hover);
        int left = r.x + 14;
        if (!leading_icon.empty()) {
            c.text(left, center_y(r) + 5, leading_icon, 17 * t.text_scale,
                   enabled ? t.text_secondary : t.text_disabled);
            left += 30;
        }
        const ui::Color main = enabled ? t.text_primary : t.text_disabled;
        const ui::Color sub = enabled ? t.text_secondary : t.text_disabled;
        if (subtitle.empty()) c.text(left, center_y(r) + 4, title, 12 * t.text_scale, main, true);
        else {
            c.text(left, r.y + r.h * .43, title, 12 * t.text_scale, main, true);
            c.text(left, r.y + r.h * .72, subtitle, 10 * t.text_scale, sub);
        }
        if (!help_text.empty()) {
            const double hx = r.x + r.w - (draw_trailing ? 48 : 22);
            c.stroke_circle(hx, center_y(r), 7, 1, t.text_muted);
            c.text_centered({(int)hx - 7, (int)center_y(r) - 7, 14, 14}, "?", 9, t.text_muted, true);
        }
        if (draw_trailing) {
            ui::Rect slot{r.x + r.w - std::min(210, r.w / 2), r.y, std::min(196, r.w / 2 - 12), r.h};
            draw_trailing(cr, slot);
        }
    }
};

// -----------------------------------------------------------------------------
// Toggle switch

class ToggleSwitch {
    ui::Rect rect_{};
    bool value_ = false;
    bool enabled_ = true;
    anim::Animated knob_{0, 0, 0, 0, 0, anim::Ease::OutCubic, false};
public:
    std::string state_label;
    std::function<void(bool)> on_change;

    ToggleSwitch() = default;
    explicit ToggleSwitch(bool value) : value_(value) { knob_.set(value ? 1 : 0); }
    void set_rect(const ui::Rect& r) { rect_ = r; }
    const ui::Rect& rect() const { return rect_; }
    bool value() const { return value_; }
    void set_enabled(bool v) { enabled_ = v; }
    bool enabled() const { return enabled_; }
    void set_value(bool v, bool notify = false) {
        value_ = v;
        knob_.go(v ? 1 : 0, 150);
        if (notify && on_change) on_change(value_);
    }
    bool handle_press(int x, int y) {
        if (!enabled_ || !rect_.contains(x, y)) return false;
        set_value(!value_, true);
        return true;
    }
    bool handle_key(KeySym key) {
        if (!enabled_ || !key_activate(key)) return false;
        set_value(!value_, true);
        return true;
    }
    bool step(double now) { return knob_.step(now); }
    void draw(cairo_t* cr) const {
        fw::Cairo c(cr);
        const auto& t = tokens();
        const double h = std::max(18, std::min(24, rect_.h - 4));
        const double w = h * 1.82;
        const double x = rect_.x + (rect_.w - w) * .5;
        const double y = rect_.y + (rect_.h - h) * .5;
        const ui::Color track = !enabled_ ? t.surface_pressed : (value_ ? t.accent : t.surface_hover);
        c.fill_rounded_rect(x, y, w, h, h / 2, track);
        c.stroke_rounded_rect(x, y, w, h, h / 2, 1, enabled_ ? t.border : t.border_subtle);
        const double knob_r = h * .36;
        const double travel = w - 2 * knob_r - 2 * (h * .14);
        const double kx = x + knob_r + h * .14 + travel * knob_.v;
        c.fill_circle(kx, y + h / 2, knob_r, enabled_ ? t.on_accent : t.text_disabled);
        if (!state_label.empty()) c.text(rect_.x, rect_.y + rect_.h + 14, state_label, 9.5, t.text_muted);
    }
};

// -----------------------------------------------------------------------------
// Debounced numeric slider. Preview is immediate; apply is delayed until input
// has settled, using the existing poll-driven animation scheduler (no timer loop).

class Slider {
    struct Debouncer : anim::Tickable {
        Slider* owner = nullptr;
        bool tick(double) override {
            if (owner) owner->apply_pending();
            return false;
        }
    } debouncer_;

    ui::Rect rect_{};
    double min_ = 0, max_ = 100, value_ = 0, step_ = 1;
    int precision_ = 0;
    bool enabled_ = true, dragging_ = false;
    unsigned debounce_ms_ = 240;
    std::vector<double> ticks_;
    std::string unit_;

    void update_from_x(int x, bool schedule_apply) {
        if (!enabled_ || rect_.w <= 1) return;
        const double usable = std::max(1, rect_.w - 20);
        double f = clamp_value((x - (rect_.x + 10)) / usable, 0, 1);
        double next = min_ + f * (max_ - min_);
        if (step_ > 0) next = min_ + std::round((next - min_) / step_) * step_;
        next = clamp_value(next, min_, max_);
        if (std::abs(next - value_) < 1e-9) return;
        value_ = next;
        if (on_preview) on_preview(value_);
        if (schedule_apply) schedule_apply_now();
    }
    void schedule_apply_now() {
        auto& scheduler = ui::ctx().sched;
        scheduler.wake(&debouncer_);
        debouncer_.due = anim::now_ms() + debounce_ms_;
    }
    void apply_pending() { if (on_apply) on_apply(value_); }
public:
    std::function<void(double)> on_preview;
    std::function<void(double)> on_apply;

    Slider(double min_value = 0, double max_value = 100, double initial = 0)
        : min_(std::min(min_value, max_value)), max_(std::max(min_value, max_value)),
          value_(clamp_value(initial, std::min(min_value, max_value), std::max(min_value, max_value))) {
        debouncer_.owner = this;
    }
    Slider(const Slider&) = delete;
    Slider& operator=(const Slider&) = delete;
    ~Slider() { ui::ctx().sched.remove(&debouncer_); debouncer_.owner = nullptr; }

    void set_rect(const ui::Rect& r) { rect_ = r; }
    const ui::Rect& rect() const { return rect_; }
    double value() const { return value_; }
    void set_step(double s) { step_ = std::max(0.0, s); }
    void set_precision(int p) { precision_ = std::clamp(p, 0, 6); }
    void set_unit(std::string u) { unit_ = std::move(u); }
    void set_ticks(std::vector<double> ticks) { ticks_ = std::move(ticks); }
    void set_debounce(unsigned ms) { debounce_ms_ = std::min(ms, 5000u); }
    void set_enabled(bool e) { enabled_ = e; if (!e) { dragging_ = false; ui::ctx().sched.remove(&debouncer_); } }
    void set_value(double v, bool notify = false) {
        value_ = clamp_value(v, min_, max_);
        if (step_ > 0) value_ = min_ + std::round((value_ - min_) / step_) * step_;
        value_ = clamp_value(value_, min_, max_);
        if (notify) { if (on_preview) on_preview(value_); schedule_apply_now(); }
    }
    bool handle_press(int x, int y, unsigned button = Button1) {
        if (!enabled_ || button != Button1 || !rect_.contains(x, y)) return false;
        dragging_ = true; update_from_x(x, true); return true;
    }
    bool handle_motion(int x, int y) {
        (void)y;
        if (!dragging_) return false;
        update_from_x(x, true); return true;
    }
    bool handle_release(unsigned button = Button1) {
        if (!dragging_ || button != Button1) return false;
        dragging_ = false;
        schedule_apply_now();
        return true;
    }
    bool handle_key(KeySym key) {
        if (!enabled_) return false;
        double delta = step_ > 0 ? step_ : (max_ - min_) / 100.0;
        if (key == XK_Left || key == XK_Down) delta = -delta;
        else if (key != XK_Right && key != XK_Up) return false;
        set_value(value_ + delta, true); return true;
    }
    bool handle_wheel(int button) {
        if (!enabled_ || (button != Button4 && button != Button5)) return false;
        const double d = (step_ > 0 ? step_ : (max_ - min_) / 100.0) * (button == Button4 ? 1 : -1);
        set_value(value_ + d, true); return true;
    }
    void draw(cairo_t* cr) const {
        fw::Cairo c(cr);
        const auto& t = tokens();
        const double cy = rect_.y + rect_.h * .58;
        const double x0 = rect_.x + 10, x1 = rect_.x + rect_.w - 10;
        const double f = max_ > min_ ? (value_ - min_) / (max_ - min_) : 0;
        const double x = x0 + (x1 - x0) * f;
        c.line(x0, cy, x1, cy, 4, t.surface_pressed, enabled_ ? 1 : .5);
        c.line(x0, cy, x, cy, 4, enabled_ ? t.accent : t.text_disabled);
        for (double tick : ticks_) {
            if (tick < min_ || tick > max_) continue;
            const double tx = x0 + (x1 - x0) * ((tick - min_) / std::max(1e-9, max_ - min_));
            c.fill_circle(tx, cy, 2, t.text_muted);
        }
        c.fill_circle(x, cy, 7, enabled_ ? t.accent : t.text_disabled);
        c.stroke_circle(x, cy, 7, 1.5, t.surface_base);
        const std::string value_label = number_text(value_, precision_) + (unit_.empty() ? "" : " " + unit_);
        c.text(rect_.x, rect_.y + 12, value_label, 10.5 * t.text_scale,
               enabled_ ? t.text_primary : t.text_disabled, true);
    }
};

// -----------------------------------------------------------------------------
// Segmented option selector

class SegmentedControl {
    ui::Rect rect_{};
    std::vector<std::string> options_;
    size_t selected_ = 0;
    bool enabled_ = true;
    anim::Animated indicator_{0, 0, 0, 0, 0, anim::Ease::OutCubic, false};
public:
    std::function<void(size_t)> on_change;
    SegmentedControl() = default;
    explicit SegmentedControl(std::vector<std::string> options, size_t selected = 0)
        : options_(std::move(options)), selected_(options_.empty() ? 0 : std::min(selected, options_.size() - 1)) {
        indicator_.set((double)selected_);
    }
    void set_rect(const ui::Rect& r) { rect_ = r; }
    void set_options(std::vector<std::string> options) {
        options_ = std::move(options);
        selected_ = options_.empty() ? 0 : std::min(selected_, options_.size() - 1);
        indicator_.set((double)selected_);
    }
    size_t selected() const { return selected_; }
    void set_enabled(bool v) { enabled_ = v; }
    void set_selected(size_t index, bool notify = false) {
        if (options_.empty()) return;
        selected_ = std::min(index, options_.size() - 1);
        indicator_.go((double)selected_, 160);
        if (notify && on_change) on_change(selected_);
    }
    bool handle_press(int x, int y) {
        if (!enabled_ || options_.empty() || !rect_.contains(x, y)) return false;
        size_t index = std::min(options_.size() - 1,
            (size_t)std::max(0, (x - rect_.x) * (int)options_.size() / std::max(1, rect_.w)));
        set_selected(index, true); return true;
    }
    bool handle_key(KeySym key) {
        if (!enabled_ || options_.empty()) return false;
        if (key == XK_Left && selected_ > 0) { set_selected(selected_ - 1, true); return true; }
        if (key == XK_Right && selected_ + 1 < options_.size()) { set_selected(selected_ + 1, true); return true; }
        return false;
    }
    bool step(double now) { return indicator_.step(now); }
    void draw(cairo_t* cr) const {
        fw::Cairo c(cr);
        const auto& t = tokens();
        c.fill_rounded_rect(rect_.x, rect_.y, rect_.w, rect_.h, t.radius_medium, t.surface_sunken);
        if (options_.empty()) return;
        const double sw = (double)rect_.w / options_.size();
        const double px = rect_.x + indicator_.v * sw;
        c.fill_rounded_rect(px + 2, rect_.y + 2, std::max(0.0, sw - 4), std::max(0, rect_.h - 4),
                            std::max(2.0, t.radius_medium - 1), enabled_ ? t.surface_elevated : t.surface_pressed);
        for (size_t i = 0; i < options_.size(); ++i) {
            ui::Rect part{(int)(rect_.x + i * sw), rect_.y, (int)std::ceil(sw), rect_.h};
            c.text_centered(part, options_[i], 10.5 * t.text_scale,
                            enabled_ ? (i == selected_ ? t.text_primary : t.text_secondary) : t.text_disabled,
                            i == selected_);
        }
    }
};

// -----------------------------------------------------------------------------
// Dropdown/list picker with optional embedded InputBox filter. The owner popup
// forwards X events to handle_xevent() while the menu is open.

class DropdownListPicker {
public:
    struct Item { std::string label; std::string value; bool enabled = true; };
private:
    ui::Rect anchor_{};
    ui::Rect menu_{};
    std::vector<Item> items_;
    std::vector<size_t> visible_;
    size_t selected_ = 0, cursor_ = 0, first_visible_ = 0;
    bool open_ = false, filter_enabled_ = false;
    fw::InputBox filter_;
    int row_h_ = 30;
    size_t max_rows_ = 7;

    void rebuild_visible() {
        visible_.clear();
        std::string q = filter_enabled_ ? filter_.text() : std::string{};
        std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        for (size_t i = 0; i < items_.size(); ++i) {
            std::string label = items_[i].label;
            std::transform(label.begin(), label.end(), label.begin(), [](unsigned char c) { return (char)std::tolower(c); });
            if (q.empty() || label.find(q) != std::string::npos) visible_.push_back(i);
        }
        cursor_ = visible_.empty() ? 0 : std::min(cursor_, visible_.size() - 1);
        first_visible_ = visible_.empty() ? 0 : std::min(first_visible_, visible_.size() - 1);
        ensure_cursor_visible();
    }
    void ensure_cursor_visible() {
        if (visible_.empty()) { first_visible_ = 0; return; }
        const size_t page = std::max<size_t>(1, max_rows_);
        if (cursor_ < first_visible_) first_visible_ = cursor_;
        else if (cursor_ >= first_visible_ + page) first_visible_ = cursor_ - page + 1;
        const size_t max_first = visible_.size() > page ? visible_.size() - page : 0;
        first_visible_ = std::min(first_visible_, max_first);
    }
    ui::Rect filter_rect() const { return {menu_.x + 8, menu_.y + 8, menu_.w - 16, 30}; }
    size_t menu_rows_y(int y) const {
        const int top = menu_.y + 8 + (filter_enabled_ ? 38 : 0);
        return (size_t)std::max(0, (y - top) / row_h_);
    }
    void choose_cursor() {
        if (cursor_ >= visible_.size()) return;
        size_t idx = visible_[cursor_];
        if (!items_[idx].enabled) return;
        selected_ = idx; open_ = false; filter_.clear(false); filter_.set_focused(false);
        if (on_change) on_change(items_[idx]);
    }
public:
    std::function<void(const Item&)> on_change;
    DropdownListPicker() {
        filter_.set_placeholder("Filter options...");
        filter_.on_change = [this](const std::string&) { rebuild_visible(); };
    }
    DropdownListPicker(const DropdownListPicker&) = delete;
    DropdownListPicker& operator=(const DropdownListPicker&) = delete;
    void set_anchor(const ui::Rect& r) { anchor_ = r; }
    void set_items(std::vector<Item> items) {
        items_ = std::move(items); selected_ = std::min(selected_, items_.empty() ? size_t(0) : items_.size() - 1);
        rebuild_visible();
    }
    void set_filter_enabled(bool v) { filter_enabled_ = v; }
    void set_max_rows(size_t n) { max_rows_ = std::clamp<size_t>(n, 1, 20); }
    bool is_open() const { return open_; }
    size_t selected_index() const { return selected_; }
    const Item* selected_item() const { return selected_ < items_.size() ? &items_[selected_] : nullptr; }
    void open(const ui::Rect& bounds) {
        if (items_.empty()) return;
        const int width = std::max(anchor_.w, 180);
        const int wanted_h = 16 + (int)std::min(max_rows_, items_.size()) * row_h_ + (filter_enabled_ ? 38 : 0);
        menu_ = {std::clamp(anchor_.x, bounds.x, std::max(bounds.x, bounds.x + bounds.w - width)),
                 anchor_.y + anchor_.h, width, wanted_h};
        if (menu_.y + menu_.h > bounds.y + bounds.h) menu_.y = std::max(bounds.y, anchor_.y - menu_.h);
        menu_.w = std::min(menu_.w, bounds.w);
        open_ = true; filter_.clear(false); filter_.set_rect(filter_rect());
        rebuild_visible();
        auto selected = std::find(visible_.begin(), visible_.end(), selected_);
        cursor_ = selected == visible_.end() ? 0 : (size_t)(selected - visible_.begin());
        first_visible_ = 0;
        ensure_cursor_visible();
        filter_.set_focused(filter_enabled_);
    }
    void close() { open_ = false; filter_.clear(false); filter_.set_focused(false); }
    bool handle_key(KeySym key) {
        if (!open_) return false;
        if (key == XK_Escape) { close(); return true; }
        if (key == XK_Down && !visible_.empty()) {
            cursor_ = std::min(cursor_ + 1, visible_.size() - 1);
            ensure_cursor_visible();
            return true;
        }
        if (key == XK_Up && !visible_.empty()) {
            if (cursor_ > 0) --cursor_;
            ensure_cursor_visible();
            return true;
        }
        if (key == XK_Return || key == XK_KP_Enter) { choose_cursor(); return true; }
        return false;
    }
    bool handle_xevent(Display* dpy, Window win, XEvent& ev) {
        if (!open_) return false;
        if (ev.type == KeyPress) {
            KeySym key = NoSymbol; char tmp[8]; XLookupString(&ev.xkey, tmp, sizeof(tmp), &key, nullptr);
            if (handle_key(key)) return true;
            if (filter_enabled_ && filter_.handle_xevent(dpy, win, ev)) { rebuild_visible(); return true; }
            return false;
        }
        if (filter_enabled_ && (ev.type == SelectionRequest || ev.type == SelectionNotify ||
                                ev.type == SelectionClear) && filter_.handle_xevent(dpy, win, ev)) return true;
        if (ev.type == ButtonPress) {
            const int x = ev.xbutton.x, y = ev.xbutton.y;
            if (!menu_.contains(x, y)) { close(); return true; }
            if (filter_enabled_ && filter_rect().contains(x, y)) return filter_.handle_xevent(dpy, win, ev);
            if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                const size_t page = std::max<size_t>(1, max_rows_);
                const size_t max_first = visible_.size() > page ? visible_.size() - page : 0;
                first_visible_ = ev.xbutton.button == Button4
                    ? (first_visible_ > 0 ? first_visible_ - 1 : 0)
                    : std::min(first_visible_ + 1, max_first);
                return true;
            }
            const int rows_top = menu_.y + 8 + (filter_enabled_ ? 38 : 0);
            if (y < rows_top) return true;
            const size_t row = menu_rows_y(y);
            if (row < std::min(max_rows_, visible_.size() - std::min(first_visible_, visible_.size()))) {
                cursor_ = first_visible_ + row;
                choose_cursor();
            }
            return true;
        }
        if (ev.type == MotionNotify || ev.type == ButtonRelease) return filter_.handle_xevent(dpy, win, ev);
        return false;
    }
    void draw(cairo_t* cr) {
        fw::Cairo c(cr);
        const auto& t = tokens();
        if (!items_.empty() && selected_ < items_.size()) {
            c.text(anchor_.x + 8, anchor_.y + anchor_.h * .65, items_[selected_].label, 11 * t.text_scale, t.text_primary);
            c.stroke_rounded_rect(anchor_.x, anchor_.y, anchor_.w, anchor_.h, t.radius_small, 1, t.border);
            c.text(anchor_.x + anchor_.w - 18, anchor_.y + anchor_.h * .66, "▾", 11, t.text_muted);
        }
        if (!open_) return;
        c.fill_rounded_rect(menu_.x, menu_.y, menu_.w, menu_.h, t.radius_medium, t.surface_popup);
        c.stroke_rounded_rect(menu_.x, menu_.y, menu_.w, menu_.h, t.radius_medium, 1, t.border_strong);
        if (filter_enabled_) filter_.draw(cr);
        const int top = menu_.y + 8 + (filter_enabled_ ? 38 : 0);
        const size_t count = std::min(max_rows_, visible_.size() - std::min(first_visible_, visible_.size()));
        for (size_t i = 0; i < count; ++i) {
            const size_t visible_index = first_visible_ + i;
            const Item& item = items_[visible_[visible_index]];
            ui::Rect row{menu_.x + 6, top + (int)i * row_h_, menu_.w - 12, row_h_};
            if (visible_index == cursor_) c.fill_rounded_rect(row.x, row.y, row.w, row.h, t.radius_small, t.surface_selected);
            if (visible_[visible_index] == selected_) c.text(row.x + row.w - 18, row.y + 20, "✓", 10, t.accent, true);
            c.text(row.x + 9, row.y + 20, item.label, 10.5 * t.text_scale,
                   item.enabled ? t.text_primary : t.text_disabled);
        }
        if (visible_.empty()) c.text(menu_.x + 12, top + 20, "No matching options", 10, t.text_muted);
    }
};

// -----------------------------------------------------------------------------
// Checkbox / radio primitives

class Checkbox {
    ui::Rect rect_{};
    bool checked_ = false, indeterminate_ = false, enabled_ = true, focused_ = false;
public:
    std::string label;
    std::function<void(bool)> on_change;
    explicit Checkbox(std::string label_ = {}, bool checked = false)
        : checked_(checked), label(std::move(label_)) {}
    void set_rect(const ui::Rect& r) { rect_ = r; }
    bool checked() const { return checked_; }
    bool indeterminate() const { return indeterminate_; }
    bool is_focused() const { return focused_; }
    void set_enabled(bool e) { enabled_ = e; }
    void set_focused(bool f) { focused_ = f && enabled_; }
    void set_checked(bool v, bool notify = false) { checked_ = v; indeterminate_ = false; if (notify && on_change) on_change(v); }
    void set_indeterminate(bool v) { indeterminate_ = v; }
    bool handle_press(int x, int y) {
        if (!enabled_ || !rect_.contains(x, y)) return false;
        set_checked(!checked_, true); return true;
    }
    bool handle_key(KeySym key) { if (!enabled_ || !key_activate(key)) return false; set_checked(!checked_, true); return true; }
    void draw(cairo_t* cr) const {
        fw::Cairo c(cr); const auto& t = tokens();
        const int sz = std::min(18, std::max(14, rect_.h - 6));
        const int y = rect_.y + (rect_.h - sz) / 2;
        c.fill_rounded_rect(rect_.x, y, sz, sz, 4, enabled_ ? t.surface_base : t.surface_sunken);
        c.stroke_rounded_rect(rect_.x, y, sz, sz, 4, 1.2, enabled_ ? t.border_strong : t.border_subtle);
        if (checked_) {
            c.fill_rounded_rect(rect_.x + 2, y + 2, sz - 4, sz - 4, 3, t.accent);
            c.line(rect_.x + 4, y + sz * .52, rect_.x + sz * .43, y + sz - 5, 1.8, t.on_accent);
            c.line(rect_.x + sz * .43, y + sz - 5, rect_.x + sz - 4, y + 5, 1.8, t.on_accent);
        } else if (indeterminate_) c.fill_rounded_rect(rect_.x + 4, y + sz / 2 - 1, sz - 8, 2, 1, t.accent);
        if (!label.empty()) c.text(rect_.x + sz + 9, center_y(rect_) + 4, label, 11 * t.text_scale,
                                   enabled_ ? t.text_primary : t.text_disabled);
        if (focused_) c.stroke_rounded_rect(rect_.x, rect_.y, rect_.w, rect_.h,
                                            t.radius_small, 2, t.focus_ring, 0.8);
    }
};

class RadioButton {
    ui::Rect rect_{};
    bool checked_ = false, enabled_ = true, focused_ = false;
public:
    std::string label;
    std::function<void()> on_change;
    explicit RadioButton(std::string label_ = {}, bool checked = false)
        : checked_(checked), label(std::move(label_)) {}
    void set_rect(const ui::Rect& r) { rect_ = r; }
    bool checked() const { return checked_; }
    bool is_focused() const { return focused_; }
    void set_enabled(bool e) { enabled_ = e; }
    void set_focused(bool f) { focused_ = f && enabled_; }
    void set_checked(bool v, bool notify = false) { checked_ = v; if (notify && on_change) on_change(); }
    bool handle_press(int x, int y) { if (!enabled_ || !rect_.contains(x, y)) return false; set_checked(true, true); return true; }
    bool handle_key(KeySym key) { if (!enabled_ || !key_activate(key)) return false; set_checked(true, true); return true; }
    void draw(cairo_t* cr) const {
        fw::Cairo c(cr); const auto& t = tokens();
        const double radius = std::min(8.0, std::max(6.0, (rect_.h - 4) * .35));
        const double cx = rect_.x + radius + 2, cy = center_y(rect_);
        c.stroke_circle(cx, cy, radius, 1.3, enabled_ ? t.border_strong : t.border_subtle);
        if (checked_) c.fill_circle(cx, cy, radius * .55, enabled_ ? t.accent : t.text_disabled);
        if (!label.empty()) c.text(rect_.x + radius * 2 + 10, cy + 4, label, 11 * t.text_scale,
                                   enabled_ ? t.text_primary : t.text_disabled);
        if (focused_) c.stroke_rounded_rect(rect_.x, rect_.y, rect_.w, rect_.h,
                                            t.radius_small, 2, t.focus_ring, 0.8);
    }
};

class RadioGroup {
    std::vector<std::string> labels_;
    size_t selected_ = 0;
    ui::Rect rect_{};
    bool enabled_ = true, focused_ = false;
public:
    std::function<void(size_t)> on_change;
    explicit RadioGroup(std::vector<std::string> labels = {}, size_t selected = 0)
        : labels_(std::move(labels)), selected_(labels_.empty() ? 0 : std::min(selected, labels_.size() - 1)) {}
    void set_rect(const ui::Rect& r) { rect_ = r; }
    size_t selected() const { return selected_; }
    bool is_focused() const { return focused_; }
    void set_enabled(bool e) { enabled_ = e; }
    void set_focused(bool f) { focused_ = f && enabled_; }
    void set_selected(size_t i, bool notify = false) {
        if (labels_.empty()) return;
        selected_ = std::min(i, labels_.size() - 1);
        if (notify && on_change) on_change(selected_);
    }
    bool handle_press(int x, int y) {
        if (!enabled_ || !rect_.contains(x, y) || labels_.empty()) return false;
        size_t idx = std::min(labels_.size() - 1,
            (size_t)std::max(0, (y - rect_.y) * (int)labels_.size() / std::max(1, rect_.h)));
        set_selected(idx, true); return true;
    }
    bool handle_key(KeySym key) {
        if (!enabled_ || labels_.empty()) return false;
        if (key == XK_Up && selected_ > 0) { set_selected(selected_ - 1, true); return true; }
        if (key == XK_Down && selected_ + 1 < labels_.size()) { set_selected(selected_ + 1, true); return true; }
        return false;
    }
    void draw(cairo_t* cr) const {
        fw::Cairo c(cr); const auto& t = tokens();
        if (labels_.empty()) return;
        if (focused_) c.stroke_rounded_rect(rect_.x, rect_.y, rect_.w, rect_.h,
                                            t.radius_small, 2, t.focus_ring, 0.8);
        const double rh = (double)rect_.h / labels_.size();
        for (size_t i = 0; i < labels_.size(); ++i) {
            ui::Rect row{rect_.x, (int)(rect_.y + i * rh), rect_.w, (int)std::ceil(rh)};
            const double rad = 7, cx = rect_.x + 10, cy = center_y(row);
            c.stroke_circle(cx, cy, rad, 1.2, enabled_ ? t.border_strong : t.border_subtle);
            if (i == selected_) c.fill_circle(cx, cy, 3.8, enabled_ ? t.accent : t.text_disabled);
            c.text(rect_.x + 26, cy + 4, labels_[i], 11 * t.text_scale,
                   enabled_ ? t.text_primary : t.text_disabled);
        }
    }
};

// -----------------------------------------------------------------------------
// Action/device row and standard capability/async states

enum class DeviceStatus { Connected, Available, Busy, Disabled, Error, Unsupported };
class ActionDeviceRow {
    ui::Rect last_rect_{};
public:
    std::string title, metadata, status_text, leading_icon;
    DeviceStatus status = DeviceStatus::Available;
    bool enabled = true;
    std::vector<std::pair<std::string, std::function<void()>>> actions;
    bool handle_press(int x, int y) {
        if (!enabled || !last_rect_.contains(x, y)) return false;
        int right = last_rect_.x + last_rect_.w - 12;
        for (auto it = actions.rbegin(); it != actions.rend(); ++it) {
            const int w = 66; right -= w;
            ui::Rect button{right, (int)center_y(last_rect_) - 13, w - 4, 26};
            if (button.contains(x, y)) { if (it->second) it->second(); return true; }
            right -= 6;
        }
        return false;
    }
    void draw(cairo_t* cr, const ui::Rect& r) {
        last_rect_ = r;
        fw::Cairo c(cr); const auto& t = tokens();
        if (!leading_icon.empty()) c.text(r.x + 12, center_y(r) + 5, leading_icon, 18, t.text_secondary);
        int x = r.x + (leading_icon.empty() ? 12 : 42);
        c.text(x, r.y + r.h * .44, title, 11.5 * t.text_scale, enabled ? t.text_primary : t.text_disabled, true);
        if (!metadata.empty()) raw_text(cr, x, r.y + r.h * .73, metadata, 9.5 * t.text_scale, t.text_muted);
        ui::Color status_color = t.info;
        if (status == DeviceStatus::Connected) status_color = t.success;
        else if (status == DeviceStatus::Busy) status_color = t.warning;
        else if (status == DeviceStatus::Error) status_color = t.error;
        else if (status == DeviceStatus::Disabled || status == DeviceStatus::Unsupported) status_color = t.text_muted;
        const int action_width = (int)actions.size() * 72;
        if (!status_text.empty()) {
            const int sx = r.x + r.w - action_width - 94;
            c.fill_rounded_rect(sx, center_y(r) - 10, 82, 20, 10, status_color, .13);
            std::string status_icon = status == DeviceStatus::Connected ? "✓" :
                                      status == DeviceStatus::Busy ? "…" :
                                      status == DeviceStatus::Error ? "!" :
                                      status == DeviceStatus::Unsupported ? "–" : "•";
            c.text(sx + 8, center_y(r) + 3, status_icon, 10, status_color, true);
            c.text(sx + 22, center_y(r) + 3, status_text, 8.5, status_color, true);
        }
        int right = r.x + r.w - 12;
        for (auto it = actions.rbegin(); it != actions.rend(); ++it) {
            const int w = 66; right -= w;
            c.stroke_rounded_rect(right, center_y(r) - 13, w - 4, 26, 6, 1, enabled ? t.border : t.border_subtle);
            c.text_centered({right, (int)center_y(r) - 13, w - 4, 26}, it->first, 9.5, enabled ? t.text_primary : t.text_disabled);
            right -= 6;
        }
    }
};

enum class StateKind {
    Loading, Discovering, Empty, Unsupported, ServiceUnavailable, ServiceStopped,
    PermissionRequired, AuthenticationCanceled, InvalidInput, OperationFailed, RecoveryCountdown
};

class StateView {
    ui::Rect rect_{};
    StateKind kind_ = StateKind::Empty;
    bool details_open_ = false;
    double countdown_ = 0;
    anim::Animated activity_{0, 0, 0, 0, 0, anim::Ease::InOutCubic, false};
public:
    std::string title, message, technical_details, retry_label = "Retry", details_label = "Details";
    std::function<void()> on_retry, on_revert;
    explicit StateView(StateKind kind = StateKind::Empty) : kind_(kind) {}
    void set_rect(const ui::Rect& r) { rect_ = r; }
    void set_kind(StateKind k) { kind_ = k; }
    StateKind kind() const { return kind_; }
    void set_countdown(double fraction) { countdown_ = clamp_value(fraction, 0, 1); }
    bool step(double now) {
        if ((kind_ != StateKind::Loading && kind_ != StateKind::Discovering) || anim::reduced_motion()) {
            if (activity_.running || activity_.v != 0) { activity_.set(0); return true; }
            return false;
        }
        if (!activity_.running) { activity_.set(0); activity_.go(1, 900, anim::Ease::InOutCubic, now); }
        bool changed = activity_.step(now);
        if (!activity_.running) activity_.set(0);
        return changed || activity_.running;
    }
    bool handle_press(int x, int y) {
        if (!rect_.contains(x, y)) return false;
        if ((kind_ == StateKind::OperationFailed || !technical_details.empty()) &&
            ui::Rect{rect_.x + rect_.w - 92, rect_.y + rect_.h - 34, 80, 26}.contains(x, y)) {
            details_open_ = !details_open_; return true;
        }
        if (kind_ == StateKind::RecoveryCountdown &&
            ui::Rect{rect_.x + rect_.w - 104, rect_.y + rect_.h - 36, 92, 28}.contains(x, y)) {
            if (on_revert) on_revert();
            return true;
        }
        if (on_retry && ui::Rect{rect_.x + rect_.w - 104, rect_.y + rect_.h - 36, 92, 28}.contains(x, y)) {
            on_retry(); return true;
        }
        return false;
    }
    void draw(cairo_t* cr) const {
        fw::Cairo c(cr); const auto& t = tokens();
        ui::Color fg = t.info, bg = t.info_bg;
        std::string default_title;
        switch (kind_) {
        case StateKind::Loading: default_title = "Loading"; break;
        case StateKind::Discovering: default_title = "Discovering"; break;
        case StateKind::Empty: default_title = "Nothing here yet"; fg = t.text_secondary; bg = t.surface_sunken; break;
        case StateKind::Unsupported: default_title = "Not supported"; fg = t.text_secondary; bg = t.surface_sunken; break;
        case StateKind::ServiceUnavailable: default_title = "Service unavailable"; fg = t.error; bg = t.error_bg; break;
        case StateKind::ServiceStopped: default_title = "Service stopped"; fg = t.warning; bg = t.warning_bg; break;
        case StateKind::PermissionRequired: default_title = "Permission required"; fg = t.warning; bg = t.warning_bg; break;
        case StateKind::AuthenticationCanceled: default_title = "Authentication canceled"; fg = t.warning; bg = t.warning_bg; break;
        case StateKind::InvalidInput: default_title = "Check your input"; fg = t.error; bg = t.error_bg; break;
        case StateKind::OperationFailed: default_title = "Operation failed"; fg = t.error; bg = t.error_bg; break;
        case StateKind::RecoveryCountdown: default_title = "Reverting changes"; fg = t.warning; bg = t.warning_bg; break;
        }
        c.fill_rounded_rect(rect_.x, rect_.y, rect_.w, rect_.h, t.radius_medium, bg);
        c.fill_circle(rect_.x + 18, rect_.y + 22, 4, fg);
        c.text(rect_.x + 32, rect_.y + 25, title.empty() ? default_title : title, 11.5 * t.text_scale, fg, true);
        if (!message.empty()) raw_text(cr, rect_.x + 32, rect_.y + 45, message, 9.8 * t.text_scale, t.text_secondary);
        if (kind_ == StateKind::Loading || kind_ == StateKind::Discovering) {
            // The caller schedules step() while active. Reduced motion keeps a
            // stable mark and never asks the scheduler for another frame.
            const double pulse = anim::reduced_motion() ? 0.0 : activity_.v;
            c.stroke_circle(rect_.x + rect_.w - 22, rect_.y + 22, 5.5 + pulse * 2.0, 1.5, fg, 1.0 - pulse * .35);
            c.fill_circle(rect_.x + rect_.w - 22, rect_.y + 22, 2, fg);
        }
        if (kind_ == StateKind::RecoveryCountdown) {
            c.fill_rounded_rect(rect_.x + 12, rect_.y + rect_.h - 18, rect_.w - 128, 5, 2, t.surface_pressed);
            c.fill_rounded_rect(rect_.x + 12, rect_.y + rect_.h - 18, (rect_.w - 128) * countdown_, 5, 2, t.warning);
        }
        if (details_open_ && !technical_details.empty())
            raw_text(cr, rect_.x + 32, rect_.y + rect_.h - 42, technical_details, 8.8, t.text_muted);
        const bool show_retry = (bool)on_retry && kind_ != StateKind::RecoveryCountdown;
        const bool show_revert = (bool)on_revert && kind_ == StateKind::RecoveryCountdown;
        if (show_retry || show_revert) {
            const std::string label = show_revert ? "Revert" : retry_label;
            c.fill_rounded_rect(rect_.x + rect_.w - 104, rect_.y + rect_.h - 36, 92, 28, 6, t.surface_elevated);
            c.stroke_rounded_rect(rect_.x + rect_.w - 104, rect_.y + rect_.h - 36, 92, 28, 6, 1, t.border);
            c.text_centered({rect_.x + rect_.w - 104, rect_.y + rect_.h - 36, 92, 28}, label, 9.5, t.text_primary);
        } else if (!technical_details.empty()) {
            c.text_centered({rect_.x + rect_.w - 92, rect_.y + rect_.h - 34, 80, 26}, details_open_ ? "Hide details" : details_label, 8.8, t.text_secondary);
        }
    }
};

// -----------------------------------------------------------------------------
// Tooltip positioning and modal layout helpers

struct TooltipLayout {
    static ui::Rect place(const ui::Rect& anchor, int width, int height,
                          const ui::Rect& monitor, int gap = 8) {
        width = std::min(width, monitor.w); height = std::min(height, monitor.h);
        int x = anchor.x + (anchor.w - width) / 2;
        int y = anchor.y + anchor.h + gap;
        if (y + height > monitor.y + monitor.h) y = anchor.y - height - gap;
        x = std::clamp(x, monitor.x, std::max(monitor.x, monitor.x + monitor.w - width));
        y = std::clamp(y, monitor.y, std::max(monitor.y, monitor.y + monitor.h - height));
        return {x, y, width, height};
    }
};

inline ui::Rect clamp_to_monitor(const ui::Rect& rect, const ui::Rect& monitor) {
    const int w = std::min(rect.w, monitor.w), h = std::min(rect.h, monitor.h);
    return {std::clamp(rect.x, monitor.x, std::max(monitor.x, monitor.x + monitor.w - w)),
            std::clamp(rect.y, monitor.y, std::max(monitor.y, monitor.y + monitor.h - h)), w, h};
}
inline ui::Rect tooltip_rect(const ui::Rect& anchor, int width, int height,
                             const ui::Rect& monitor, int gap = 8) {
    return TooltipLayout::place(anchor, width, height, monitor, gap);
}

struct ModalLayout {
    ui::Rect bounds{}, panel{}, content{}, footer{};
    static ModalLayout centered(const ui::Rect& monitor, int width, int height, int footer_h = 58) {
        ModalLayout m;
        width = std::max(0, std::min(width, monitor.w - 32));
        height = std::max(0, std::min(height, monitor.h - 32));
        m.bounds = monitor;
        m.panel = {monitor.x + (monitor.w - width) / 2, monitor.y + (monitor.h - height) / 2, width, height};
        m.footer = {m.panel.x, m.panel.y + height - footer_h, width, footer_h};
        m.content = {m.panel.x + 20, m.panel.y + 54, width - 40, std::max(0, height - footer_h - 66)};
        return m;
    }
    static ModalLayout confirmation(const ui::Rect& monitor) { return centered(monitor, 430, 220, 60); }
    static ModalLayout alert(const ui::Rect& monitor) { return centered(monitor, 390, 190, 56); }
    static ModalLayout password_prompt(const ui::Rect& monitor) { return centered(monitor, 420, 230, 62); }
    ui::Rect primary_button(int width = 104, int margin = 14) const {
        return {footer.x + footer.w - width - margin, footer.y + (footer.h - 32) / 2, width, 32};
    }
    ui::Rect secondary_button(int width = 104, int margin = 10) const {
        return {primary_button(width, margin).x - width - 8, footer.y + (footer.h - 32) / 2, width, 32};
    }
};

} // namespace ui::controls
