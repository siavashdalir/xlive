// file_explorer.hpp - Native tabbed File Explorer for Xlight with per-directory view memory,
// 7-Zip integration, thumbnails, keyboard shortcuts, and retained-mode Cairo UI.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "explorer_dnd.hpp"
#include "explorer_ops.hpp"
#include "explorer_types.hpp"
#include "framework.hpp"
#include "popup_explorer_ctx.hpp"
#include "popup_explorer_props.hpp"
#include "wm_types.hpp"

namespace xfiles {

struct ExplorerTab {
    std::string path;
    bool in_archive = false;
    std::string archive_path;
    std::string archive_subpath;

    std::vector<std::string> history;
    int hist_idx = -1;

    DirViewPrefs prefs{};
    std::vector<FileEntry> all_entries;
    std::vector<FileEntry> visible_entries;
    std::vector<FileEntry> archive_all_entries;

    int scroll_y = 0;
    int content_h = 0;
    int focus_idx = -1;
    int anchor_idx = -1;
    int hover_idx = -1;
    std::string load_error;

    std::string title() const {
        if (in_archive) {
            if (archive_subpath.empty()) return basename_of(archive_path);
            return basename_of(archive_subpath);
        }
        return basename_of(path);
    }

    bool can_back() const { return !in_archive && hist_idx > 0; }
    bool can_fwd()  const { return !in_archive && hist_idx >= 0 && hist_idx + 1 < (int)history.size(); }
    bool can_up()   const { return in_archive || path != "/"; }
};

enum class ModalKind {
    NoModal = 0,
    NewFolder,
    NewFile,
    Rename,
    Compress7z,
    ConfirmDelete,
    ConfirmOverwrite,
    AuthPrompt
};

class ExplorerWindow {
public:
    using PickerCallback = std::function<void(bool accepted, const std::vector<std::string>& paths, int filter_idx)>;

    static constexpr int TAB_H        = 34;
    static constexpr int TOOLBAR_H    = 40;
    static constexpr int STATUS_H     = 26;
    static constexpr int PICKER_BAR_H = 44;
    static constexpr int SIDEBAR_W    = 188;
    static constexpr int ARCH_BAN_H   = 30;
    static constexpr int LIST_HDR_H   = 26;
    static constexpr int LIST_ROW_H   = 28;

    ExplorerWindow() = default;
    ~ExplorerWindow();

    bool open(const std::string& initial_path = "");
    bool open_picker(const PickerRequest& req, PickerCallback cb);
    void cancel_picker_external();
    void close();
    bool is_open() const { return open_; }
    bool is_picker() const { return picker_.mode != PickerMode::Disabled; }
    Window window() const { return win_; }
    bool owns_window(Window w) const { return open_ && w != 0 && (w == win_ || props_win_.owns_window(w)); }
    void raise_and_focus();
    void open_or_select_tab(const std::string& raw_target, bool open_props = false);

    bool handle_xevent(XEvent& ev);

private:
    Window win_ = 0;
    bool open_ = false;
    int w_ = 980, h_ = 640;
    std::unique_ptr<ui::Canvas> cv_;

    ExplorerOps ops_;
    ThumbCache thumbs_;
    ExplorerCtxPopup ctx_;
    ExplorerPropsWindow props_win_;
    ExplorerDnd dnd_;

    std::vector<ExplorerTab> tabs_;
    int active_tab_ = 0;
    std::vector<std::string> closed_tabs_;

    std::vector<SidebarItem> sidebar_items_;
    int side_scroll_y_ = 0;
    int side_hover_ = -1;

    bool editing_path_ = false;
    fw::InputBox path_input_;
    fw::InputBox search_input_;

    // External paste tracking
    bool pending_paste_ = false;
    int paste_stage_ = 0; // 0 = gnome, 1 = uri-list, 2 = utf8
    std::string pending_paste_dir_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

    // Tab drag / marquee selection / scrollbar drag
    bool tab_dragging_ = false;
    int drag_tab_idx_ = -1;
    int tab_drag_start_x_ = 0;

    bool marquee_active_ = false;
    int mq_x0_ = 0, mq_y0_ = 0, mq_x1_ = 0, mq_y1_ = 0;

    // Drag & Drop state
    bool drag_cand_ = false;
    bool drag_ctrl_toggle_ = false;
    bool drag_was_mod_ = false;
    int drag_press_idx_ = -1;
    int drag_x0_ = 0, drag_y0_ = 0;
    int drag_cur_x_ = 0, drag_cur_y_ = 0;
    int drop_tab_ = -1, drop_side_ = -1, drop_item_ = -1;

    bool sb_dragging_ = false;
    int sb_drag_off_ = 0;

    // Double click & type-ahead
    unsigned long last_click_ms_ = 0;
    int last_click_idx_ = -1;
    std::string type_buf_;
    unsigned long type_last_ms_ = 0;

    // Toast feedback
    std::string toast_msg_;

    // Modal state
    ModalKind modal_ = ModalKind::NoModal;
    std::string modal_title_;
    std::string modal_target_path_;
    fw::InputBox modal_input_;

    // Compress7z modal
    fw::InputBox comp_name_input_;
    fw::InputBox comp_pass_input_;
    std::string comp_format_ = "7z";
    int comp_level_ = 5;
    bool comp_enc_hdr_ = true;
    int comp_focus_field_ = 0; // 0 = name, 1 = pass
    std::string comp_base_dir_;
    std::vector<std::string> comp_items_;

    // Confirm delete / overwrite modal
    std::vector<std::string> del_targets_;
    std::string overwrite_target_;

    // Picker / FileChooser mode
    PickerRequest picker_{};
    PickerCallback picker_cb_;
    bool picker_done_ = false;
    int picker_filter_idx_ = -1;
    fw::InputBox picker_name_input_;
    ui::Rect r_picker_bar_{}, r_pick_filter_{}, r_pick_ok_{}, r_pick_cancel_{};

    // AuthPrompt modal (password-only; uses current user for sudo or root for su)
    fw::InputBox auth_pass_input_;
    bool auth_use_sudo_ = true;
    bool auth_capture_mode_ = false;
    std::string auth_action_desc_;
    std::string auth_pending_cmd_;
    std::string auth_error_msg_;
    std::string modal_copy_notice_;
    std::function<void(bool ok, const std::string& msg)> auth_pending_cb_;
    
    // Computed layout rectangles
    ui::Rect r_tab_bar_{}, r_new_tab_{};
    std::vector<ui::Rect> r_tabs_, r_tab_closes_;

    ui::Rect r_toolbar_{}, r_back_{}, r_fwd_{}, r_up_{}, r_refresh_{};
    ui::Rect r_path_bar_{}, r_new_folder_{}, r_view_btn_{}, r_sort_btn_{}, r_hidden_btn_{}, r_term_btn_{};
    struct CrumbRect { ui::Rect r; std::string label; std::string full_path; };
    std::vector<CrumbRect> r_crumbs_;

    ui::Rect r_sidebar_{};
    std::vector<ui::Rect> r_side_items_;

    ui::Rect r_arch_banner_{}, r_arch_ext_all_{}, r_arch_ext_sel_{}, r_arch_back_{};
    ui::Rect r_list_hdr_{}, r_col_name_{}, r_col_size_{}, r_col_date_{}, r_col_type_{};
    ui::Rect r_content_{}, r_scrollbar_{}, r_sb_thumb_{};
    std::vector<ui::Rect> r_items_;

    ui::Rect r_status_{};
    ui::Rect r_view_chips_[4]{};

    ui::Rect r_modal_box_{}, r_modal_ok_{}, r_modal_cancel_{};
    ui::Rect r_fmt_chips_[4]{}, r_lvl_chips_[5]{}, r_enc_hdr_chk_{};

    ExplorerTab& cur() { return tabs_[(size_t)active_tab_]; }
    const ExplorerTab& cur() const { return tabs_[(size_t)active_tab_]; }

    void invalidate() { if (cv_) cv_->invalidate_all(); }
    void init_widgets();
    void update_window_title();
    void focus_self();
    void refresh_sidebar();
    void navigate_to(const std::string& raw_path, bool push_history = true);
    void reload_current_dir(bool prompt_on_perm = false);
    void open_privileged_dir(const std::string& dir_path, bool push_history);
    void enter_archive_view(const std::string& arch_path, const std::string& subpath = "");
    void rebuild_archive_level();
    void apply_filter();
    void save_tab_prefs();

    void new_tab(const std::string& path = "");
    void close_tab(int idx);
    void reopen_closed_tab();
    void switch_tab(int idx);
    void go_back();
    void go_forward();
    void go_up();

    std::vector<const FileEntry*> selected_entries() const;
    std::vector<std::string> selected_paths() const;
    void clear_selection();
    void select_all();
    void select_single(int idx, bool ensure_vis = true);
    void ensure_visible(int idx);
    int item_at_point(int x, int y) const;

    void activate_item(int idx);
    void copy_selection(bool cut);
    void copy_selected_paths();
    void paste_to_current(const std::string& target_dir = "");
    void start_new_folder();
    void start_new_file();
    void start_rename();
    void start_trash_selected();
    void start_perm_delete_selected();
    void start_compress_modal(const std::vector<std::string>& item_names,
                              const std::string& base_dir, const std::string& default_name);
    void open_auth_modal(const std::string& action_desc, const std::string& cmd,
                         std::function<void(bool ok, const std::string& msg)> cb,
                         const std::string& err_msg = "", bool capture_mode = false);
    void open_properties_modal();
    void accept_picker();
    void cancel_picker();
    void finish_picker_accept(const std::vector<std::string>& paths);
    void open_picker_filter_menu(int rx, int ry);
    void submit_modal();
    void close_modal();

    void open_item_context_menu(int rx, int ry);
    void open_empty_context_menu(int rx, int ry);
    void open_tab_context_menu(int tab_idx, int rx, int ry);
    void open_sidebar_context_menu(int side_idx, int rx, int ry);
    std::vector<CtxItem> build_view_submenu();
    std::vector<CtxItem> build_sort_submenu();

    void layout_rects();
    int max_scroll() const;

    bool handle_key_press(XKeyEvent& e);
    bool handle_button_press(XButtonEvent& e);
    bool handle_motion(XMotionEvent& e);
    bool handle_button_release(XButtonEvent& e);
    void handle_modal_click(int x, int y);
    void update_internal_drop_hover(int x, int y);
    void perform_drop_to_target(const std::vector<std::string>& paths, bool move_op,
                                int drop_tab, int drop_side, int drop_item);
    void clear_drop_hover();

    void draw_all(cairo_t* cr);
    void draw_entry_icon(cairo_t* cr, const FileEntry& fe, double x, double y, double sz);
    void draw_tab_bar(cairo_t* cr);
    void draw_toolbar(cairo_t* cr);
    void draw_sidebar(cairo_t* cr);
    void draw_content(cairo_t* cr);
    void draw_status_bar(cairo_t* cr);
    void draw_picker_bar(cairo_t* cr);
    void draw_modal(cairo_t* cr);
};

// ------------------------------------------------------------------ Part 1 Implementations
inline ExplorerWindow::~ExplorerWindow() {
    close();
}

inline void ExplorerWindow::init_widgets() {
    path_input_.bg_color = ui::Color::hex(0x101218);
    path_input_.font_size = 12.0;
    path_input_.corner_radius = 6.0;
    path_input_.set_placeholder("Enter path...");
    path_input_.on_redraw = [this]() { invalidate(); };
    path_input_.on_submit = [this](const std::string& txt) {
        editing_path_ = false;
        path_input_.set_focused(false);
        navigate_to(txt, true);
    };

    search_input_.bg_color = ui::Color::hex(0x101218);
    search_input_.font_size = 11.5;
    search_input_.corner_radius = 6.0;
    search_input_.set_placeholder("Filter...");
    search_input_.on_redraw = [this]() { invalidate(); };
    search_input_.on_change = [this](const std::string&) {
        cur().scroll_y = 0;
        apply_filter();
        invalidate();
    };
    search_input_.on_submit = [this](const std::string&) {
        search_input_.set_focused(false);
        invalidate();
    };

    modal_input_.bg_color = ui::Color::hex(0x101218);
    modal_input_.font_size = 12.5;
    modal_input_.corner_radius = 6.0;
    modal_input_.on_redraw = [this]() { invalidate(); };
    modal_input_.on_submit = [this](const std::string&) { submit_modal(); };

    comp_name_input_.bg_color = ui::Color::hex(0x101218);
    comp_name_input_.font_size = 12.0;
    comp_name_input_.corner_radius = 6.0;
    comp_name_input_.on_redraw = [this]() { invalidate(); };
    comp_name_input_.on_submit = [this](const std::string&) { submit_modal(); };

    comp_pass_input_.bg_color = ui::Color::hex(0x101218);
    comp_pass_input_.font_size = 12.0;
    comp_pass_input_.corner_radius = 6.0;
    comp_pass_input_.set_placeholder("Optional password...");
    comp_pass_input_.on_redraw = [this]() { invalidate(); };
    comp_pass_input_.on_submit = [this](const std::string&) { submit_modal(); };

    auth_pass_input_.bg_color = ui::Color::hex(0x101218);
    auth_pass_input_.font_size = 12.0;
    auth_pass_input_.corner_radius = 6.0;
    auth_pass_input_.set_placeholder("Enter password...");
    auth_pass_input_.on_redraw = [this]() { invalidate(); };
    auth_pass_input_.on_submit = [this](const std::string&) { submit_modal(); };

    picker_name_input_.bg_color = ui::Color::hex(0x101218);
    picker_name_input_.font_size = 12.0;
    picker_name_input_.corner_radius = 6.0;
    picker_name_input_.set_placeholder("Enter file name...");
    picker_name_input_.on_redraw = [this]() { invalidate(); };
    picker_name_input_.on_submit = [this](const std::string&) { accept_picker(); };

    ops_.on_state_changed = [this]() {
        toast_msg_ = ops_.status_msg;
        invalidate();
    };
    ops_.on_perm_denied = [this, al = alive_](const std::string& desc, const std::string& cmd,
                                               std::function<void(bool ok, const std::string& msg)> cb) {
        if (!*al || !open_) return;
        open_auth_modal(desc, cmd, std::move(cb));
    };
    thumbs_.on_thumb_ready = [this]() {
        invalidate();
    };
    props_win_.on_perms_changed = [this]() {
        reload_current_dir();
    };
}

inline bool ExplorerWindow::open(const std::string& initial_path) {
    if (open_) return true;
    Display* dpy = wm().dpy;
    if (!dpy) return false;

    init_widgets();

    XSetWindowAttributes a{};
    a.background_pixel = theme::frame_bg.pixel();
    a.event_mask = ExposureMask | StructureNotifyMask | PropertyChangeMask |
                   KeyPressMask | ButtonPressMask | ButtonReleaseMask |
                   PointerMotionMask | EnterWindowMask | LeaveWindowMask;

    win_ = XCreateWindow(dpy, wm().root, 120, 80, (unsigned)w_, (unsigned)h_, 0,
                         ui::ctx().depth, InputOutput, ui::ctx().vis,
                         CWBackPixel | CWEventMask, &a);

    XClassHint ch{};
    char rname[] = "files";
    char rclass[] = "Files";
    ch.res_name = rname;
    ch.res_class = rclass;
    XSetClassHint(dpy, win_, &ch);

    XSizeHints sh{};
    sh.flags = PMinSize;
    sh.min_width = 580;
    sh.min_height = 380;
    XSetWMNormalHints(dpy, win_, &sh);

    Atom wm_del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win_, &wm_del, 1);
    dnd_.init_window(dpy, win_);

    cv_ = std::make_unique<ui::Canvas>(win_, w_, h_);
    cv_->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) {
        draw_all(cr);
    };

    open_ = true;
    alive_ = std::make_shared<bool>(true);
    tabs_.clear();
    active_tab_ = 0;

    ops_.detect_sudo_access();
    refresh_sidebar();
    open_or_select_tab(initial_path.empty() ? home_dir() : initial_path, false);

    // A portal chooser is independent of its requesting application's
    // visibility. Do not make it transient for the owner window: some window
    // managers minimize or hide transient dialogs with their owner.
    //
    // When this ExplorerWindow lives inside the Xlight WM process, explicitly
    // adopt it as a managed client. In the standalone xlight-files process the
    // callback is absent and the external WM will manage the mapped window.
    if (!wm().manage_client_window || !wm().manage_client_window(win_)) {
        XMapWindow(dpy, win_);
    }
    XFlush(dpy);
    return true;
}

inline bool ExplorerWindow::open_picker(const PickerRequest& req, PickerCallback cb) {
    picker_ = req;
    picker_cb_ = std::move(cb);
    picker_done_ = false;
    picker_filter_idx_ = -1;
    if (!picker_.filters.empty()) {
        if (picker_.current_filter_idx >= 0 && picker_.current_filter_idx < (int)picker_.filters.size()) {
            picker_filter_idx_ = picker_.current_filter_idx;
        } else {
            picker_filter_idx_ = 0;
        }
    }

    w_ = 900;
    h_ = 600;
    std::string start_dir = picker_.initial_folder;
    if (start_dir.empty()) start_dir = home_dir();
    struct stat st{};
    if (stat(start_dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
        std::string par = parent_path(start_dir);
        if (stat(par.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) start_dir = par;
        else start_dir = home_dir();
    }

    if (!open(start_dir)) return false;

    if (picker_.mode == PickerMode::SaveFile) {
        picker_name_input_.set_text(picker_.initial_filename, true);
        picker_name_input_.select_all();
        picker_name_input_.set_focused(true);
    } else {
        picker_name_input_.set_text("", true);
        picker_name_input_.set_focused(false);
    }
    invalidate();
    return true;
}

inline void ExplorerWindow::cancel_picker_external() {
    if (!open_) return;
    picker_done_ = true;
    picker_cb_ = nullptr;
    close();
}

inline void ExplorerWindow::raise_and_focus() {
    if (!open_ || !wm().dpy || !win_) return;
    Display* dpy = wm().dpy;
    Atom net_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win_;
    ev.xclient.message_type = net_active;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = 1;
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, wm().root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XRaiseWindow(dpy, win_);
    XFlush(dpy);
}

inline void ExplorerWindow::open_or_select_tab(const std::string& raw_target, bool open_props) {
    std::string target = raw_target;
    if (target.rfind("file://", 0) == 0) target = url_decode_uri(target);
    target = target.empty() ? home_dir() : normalize_path(target);

    struct stat st{};
    if (stat(target.c_str(), &st) != 0) {
        if (tabs_.empty()) new_tab(home_dir());
        toast_msg_ = "Not found: " + target;
        invalidate();
        raise_and_focus();
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        new_tab(target);
        if (open_props) open_properties_modal();
        raise_and_focus();
        return;
    }

    std::string dir = parent_path(target);
    std::string base = basename_of(target);
    new_tab(dir);
    if (!base.empty() && base[0] == '.' && !cur().prefs.show_hidden) {
        cur().prefs.show_hidden = true;
        save_tab_prefs();
        reload_current_dir();
    }
    for (int i = 0; i < (int)cur().visible_entries.size(); i++) {
        if (cur().visible_entries[(size_t)i].name == base) {
            select_single(i, true);
            break;
        }
    }
    if (open_props) open_properties_modal();
    raise_and_focus();
}

inline void ExplorerWindow::close() {
    if (!open_) return;
    // Do not leave an active XDND pointer grab behind when a window closes.
    dnd_.cancel_drag(wm().dpy, win_);
    if (is_picker() && !picker_done_) {
        picker_done_ = true;
        auto cb = std::move(picker_cb_);
        if (cb) cb(false, {}, -1);
    }
    if (alive_) *alive_ = false;
    if (wm().active_popup == &ctx_) wm().close_popup(&ctx_);
    props_win_.close();
    ctx_.close();
    open_ = false;
    cv_.reset();
    if (wm().dpy && win_) {
        XDestroyWindow(wm().dpy, win_);
    }
    win_ = 0;
    tabs_.clear();
}

inline void ExplorerWindow::update_window_title() {
    if (!open_ || !wm().dpy || !win_ || tabs_.empty()) return;
    std::string title;
    if (is_picker()) {
        if (!picker_.title.empty()) title = picker_.title;
        else if (picker_.mode == PickerMode::SaveFile) title = "Save File";
        else if (picker_.mode == PickerMode::SaveFiles) title = "Save Files";
        else if (picker_.mode == PickerMode::SelectFolder) title = "Select Folder";
        else if (picker_.mode == PickerMode::OpenMultiple) title = "Open Files";
        else title = "Open File";
    } else {
        title = cur().title() + " — Files";
    }
    XStoreName(wm().dpy, win_, title.c_str());
    Atom utf8 = XInternAtom(wm().dpy, "UTF8_STRING", False);
    Atom net_name = XInternAtom(wm().dpy, "_NET_WM_NAME", False);
    XChangeProperty(wm().dpy, win_, net_name, utf8, 8, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(title.c_str()), (int)title.size());
}

inline void ExplorerWindow::focus_self() {
    if (!open_ || !wm().dpy || !win_) return;
    XWindowAttributes wa{};
    if (XGetWindowAttributes(wm().dpy, win_, &wa) && wa.map_state == IsViewable) {
        XSetInputFocus(wm().dpy, win_, RevertToParent, CurrentTime);
        XFlush(wm().dpy);
    }
}

inline void ExplorerWindow::refresh_sidebar() {
    sidebar_items_ = collect_sidebar_items();
}

inline void ExplorerWindow::save_tab_prefs() {
    if (tabs_.empty() || cur().in_archive) return;
    explorer_config().set_prefs(cur().path, cur().prefs);
}

inline void ExplorerWindow::apply_filter() {
    auto& t = cur();
    t.visible_entries.clear();
    std::string q = sysutil::lower_str(sysutil::trim(search_input_.text()));
    bool use_flt = is_picker() && picker_.mode != PickerMode::SelectFolder &&
                   picker_filter_idx_ >= 0 && picker_filter_idx_ < (int)picker_.filters.size();
    for (const auto& e : t.all_entries) {
        if (is_picker() && picker_.mode == PickerMode::SelectFolder && !e.is_dir) continue;
        if (use_flt && !picker_entry_matches_filter(e, picker_.filters[(size_t)picker_filter_idx_])) continue;
        if (!q.empty() && sysutil::lower_str(e.name).find(q) == std::string::npos) continue;
        t.visible_entries.push_back(e);
    }
    t.focus_idx = std::clamp(t.focus_idx, -1, (int)t.visible_entries.size() - 1);
    layout_rects();
}

inline void ExplorerWindow::open_privileged_dir(const std::string& dir_path, bool push_history) {
    DirViewPrefs prefs = explorer_config().prefs_for(dir_path);
    std::string cmd = ExplorerOps::build_list_dir_cmd(dir_path, prefs.show_hidden);
    open_auth_modal("Open folder " + dir_path, cmd,
                    [this, al = alive_, dir_path, push_history](bool ok, const std::string& raw) {
        if (!*al || !open_ || !ok) return;
        auto& t = cur();
        t.in_archive = false;
        t.archive_path.clear();
        t.archive_subpath.clear();
        t.archive_all_entries.clear();
        t.path = dir_path;
        t.scroll_y = 0;
        t.prefs = explorer_config().prefs_for(dir_path);
        search_input_.set_text("", true);
        if (push_history) {
            if (t.hist_idx + 1 < (int)t.history.size()) {
                t.history.resize((size_t)t.hist_idx + 1);
            }
            if (t.history.empty() || t.history.back() != dir_path) {
                t.history.push_back(dir_path);
                t.hist_idx = (int)t.history.size() - 1;
            }
        }
        editing_path_ = false;
        path_input_.set_focused(false);
        std::string err;
        ExplorerOps::parse_privileged_dir_listing(dir_path, t.prefs, raw, t.all_entries, err);
        t.load_error = err;
        t.focus_idx = -1;
        t.anchor_idx = -1;
        apply_filter();
        update_window_title();
        invalidate();
    }, "", true);
}

inline void ExplorerWindow::reload_current_dir(bool prompt_on_perm) {
    if (tabs_.empty()) return;
    auto& t = cur();
    if (t.in_archive) {
        rebuild_archive_level();
        return;
    }
    t.prefs = explorer_config().prefs_for(t.path);
    std::string err;
    bool ok = read_directory(t.path, t.prefs, t.all_entries, err);
    t.load_error = err;
    t.focus_idx = -1;
    t.anchor_idx = -1;
    apply_filter();
    update_window_title();
    invalidate();
    if (!ok && prompt_on_perm && is_perm_error(err)) {
        open_privileged_dir(t.path, false);
    }
}

inline void ExplorerWindow::navigate_to(const std::string& raw_path, bool push_history) {
    std::string np = normalize_path(raw_path);
    struct stat st{};
    if (stat(np.c_str(), &st) != 0) {
        if (errno == EACCES || errno == EPERM) {
            open_privileged_dir(np, push_history);
            return;
        }
        toast_msg_ = "Folder not accessible: " + np;
        invalidate();
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        toast_msg_ = "Folder not accessible: " + np;
        invalidate();
        return;
    }
    auto& t = cur();
    t.in_archive = false;
    t.archive_path.clear();
    t.archive_subpath.clear();
    t.archive_all_entries.clear();
    t.path = np;
    t.scroll_y = 0;
    search_input_.set_text("", true);
    if (push_history) {
        if (t.hist_idx + 1 < (int)t.history.size()) {
            t.history.resize((size_t)t.hist_idx + 1);
        }
        if (t.history.empty() || t.history.back() != np) {
            t.history.push_back(np);
            t.hist_idx = (int)t.history.size() - 1;
        }
    }
    editing_path_ = false;
    path_input_.set_focused(false);
    reload_current_dir(true);
}

inline void ExplorerWindow::enter_archive_view(const std::string& arch_path, const std::string& subpath) {
    auto& t = cur();
    t.in_archive = true;
    t.archive_path = arch_path;
    t.archive_subpath = subpath;
    t.scroll_y = 0;
    t.load_error.clear();
    t.all_entries.clear();
    t.visible_entries.clear();
    search_input_.set_text("", true);
    update_window_title();
    invalidate();

    ops_.list_7z(arch_path, [this, arch_path](bool ok, std::vector<FileEntry> entries) {
        if (!open_ || tabs_.empty()) return;
        if (cur().in_archive && cur().archive_path == arch_path) {
            if (!ok) {
                cur().load_error = "Could not open archive (or 7z missing)";
            } else {
                cur().archive_all_entries = std::move(entries);
                rebuild_archive_level();
            }
            invalidate();
        }
    });
}

inline void ExplorerWindow::rebuild_archive_level() {
    auto& t = cur();
    t.all_entries.clear();
    std::string prefix = t.archive_subpath;
    if (!prefix.empty() && prefix.back() != '/') prefix += '/';

    std::vector<std::string> seen_dirs;
    for (const auto& e : t.archive_all_entries) {
        if (!prefix.empty() && e.archive_rel.rfind(prefix, 0) != 0) continue;
        std::string rest = e.archive_rel.substr(prefix.size());
        if (rest.empty()) continue;
        size_t sl = rest.find('/');
        if (sl == std::string::npos) {
            FileEntry item = e;
            item.name = rest;
            t.all_entries.push_back(std::move(item));
        } else {
            std::string dname = rest.substr(0, sl);
            if (std::find(seen_dirs.begin(), seen_dirs.end(), dname) == seen_dirs.end()) {
                seen_dirs.push_back(dname);
                FileEntry dir_item;
                dir_item.name = dname;
                dir_item.full_path = t.archive_path;
                dir_item.archive_rel = prefix + dname;
                dir_item.is_dir = true;
                t.all_entries.push_back(std::move(dir_item));
            }
        }
    }
    sort_entries(t.all_entries, t.prefs.sort_by, t.prefs.sort_asc, true);
    apply_filter();
}

inline void ExplorerWindow::new_tab(const std::string& path) {
    ExplorerTab t;
    std::string dest = path.empty() ? (tabs_.empty() ? home_dir() : cur().path) : normalize_path(path);
    tabs_.push_back(std::move(t));
    active_tab_ = (int)tabs_.size() - 1;
    navigate_to(dest, true);
}

inline void ExplorerWindow::close_tab(int idx) {
    if (idx < 0 || idx >= (int)tabs_.size()) return;
    if (tabs_.size() == 1) { close(); return; }
    if (!tabs_[(size_t)idx].path.empty()) {
        closed_tabs_.push_back(tabs_[(size_t)idx].path);
        if (closed_tabs_.size() > 20) closed_tabs_.erase(closed_tabs_.begin());
    }
    tabs_.erase(tabs_.begin() + idx);
    if (active_tab_ >= (int)tabs_.size()) active_tab_ = (int)tabs_.size() - 1;
    update_window_title();
    layout_rects();
    invalidate();
}

inline void ExplorerWindow::reopen_closed_tab() {
    if (closed_tabs_.empty()) return;
    std::string p = closed_tabs_.back();
    closed_tabs_.pop_back();
    new_tab(p);
}

inline void ExplorerWindow::switch_tab(int idx) {
    if (idx < 0 || idx >= (int)tabs_.size() || idx == active_tab_) return;
    active_tab_ = idx;
    editing_path_ = false;
    path_input_.set_focused(false);
    update_window_title();
    layout_rects();
    invalidate();
}

inline void ExplorerWindow::go_back() {
    if (!cur().can_back()) return;
    cur().hist_idx--;
    navigate_to(cur().history[(size_t)cur().hist_idx], false);
}

inline void ExplorerWindow::go_forward() {
    if (!cur().can_fwd()) return;
    cur().hist_idx++;
    navigate_to(cur().history[(size_t)cur().hist_idx], false);
}

inline void ExplorerWindow::go_up() {
    if (cur().in_archive) {
        if (cur().archive_subpath.empty()) {
            navigate_to(parent_path(cur().archive_path), true);
        } else {
            size_t sl = cur().archive_subpath.find_last_of('/');
            cur().archive_subpath = (sl == std::string::npos) ? "" : cur().archive_subpath.substr(0, sl);
            cur().scroll_y = 0;
            rebuild_archive_level();
            update_window_title();
            invalidate();
        }
        return;
    }
    if (cur().path != "/") navigate_to(parent_path(cur().path), true);
}

inline std::vector<const FileEntry*> ExplorerWindow::selected_entries() const {
    std::vector<const FileEntry*> res;
    for (const auto& e : cur().visible_entries) if (e.selected) res.push_back(&e);
    return res;
}

inline std::vector<std::string> ExplorerWindow::selected_paths() const {
    std::vector<std::string> res;
    for (const auto& e : cur().visible_entries) if (e.selected) res.push_back(e.full_path);
    return res;
}

inline void ExplorerWindow::clear_selection() {
    for (auto& e : cur().visible_entries) e.selected = false;
}

inline void ExplorerWindow::select_all() {
    for (auto& e : cur().visible_entries) e.selected = true;
    invalidate();
}

inline void ExplorerWindow::ensure_visible(int idx) {
    if (idx < 0 || idx >= (int)r_items_.size()) return;
    const auto& rc = r_items_[(size_t)idx];
    int top_y = r_content_.y + (cur().prefs.view == ViewMode::List ? LIST_HDR_H : 0);
    int bot_y = r_content_.y + r_content_.h;
    if (rc.y < top_y) cur().scroll_y -= (top_y - rc.y + 6);
    else if (rc.y + rc.h > bot_y) cur().scroll_y += (rc.y + rc.h - bot_y + 6);
    cur().scroll_y = std::clamp(cur().scroll_y, 0, max_scroll());
    layout_rects();
}

inline void ExplorerWindow::select_single(int idx, bool ensure_vis) {
    clear_selection();
    if (idx >= 0 && idx < (int)cur().visible_entries.size()) {
        cur().visible_entries[(size_t)idx].selected = true;
        cur().focus_idx = idx;
        cur().anchor_idx = idx;
        if (ensure_vis) ensure_visible(idx);
    }
    invalidate();
}

inline int ExplorerWindow::item_at_point(int x, int y) const {
    if (!r_content_.contains(x, y)) return -1;
    if (cur().prefs.view == ViewMode::List && y < r_content_.y + LIST_HDR_H) return -1;
    for (int i = 0; i < (int)r_items_.size(); i++) {
        if (r_items_[(size_t)i].contains(x, y)) return i;
    }
    return -1;
}

inline void ExplorerWindow::activate_item(int idx) {
    if (idx < 0 || idx >= (int)cur().visible_entries.size()) return;
    const FileEntry fe = cur().visible_entries[(size_t)idx];
    if (is_picker() && !cur().in_archive) {
        if (fe.is_dir) {
            navigate_to(fe.full_path, true);
        } else if (picker_.mode == PickerMode::SaveFile) {
            picker_name_input_.set_text(fe.name, true);
            accept_picker();
        } else if (picker_.mode == PickerMode::OpenFile || picker_.mode == PickerMode::OpenMultiple) {
            select_single(idx, false);
            accept_picker();
        }
        return;
    }
    if (cur().in_archive) {
        if (fe.is_dir) {
            cur().archive_subpath = fe.archive_rel;
            cur().scroll_y = 0;
            rebuild_archive_level();
            update_window_title();
            invalidate();
        } else {
            ops_.extract_7z_entries(cur().archive_path, {fe.archive_rel}, "/tmp",
                                    [fe](bool ok, const std::string&) {
                if (ok) open_default("/tmp/" + fe.archive_rel);
            });
        }
        return;
    }
    if (fe.is_dir) navigate_to(fe.full_path, true);
    else if (fe.is_archive) enter_archive_view(fe.full_path);
    else open_default(fe.full_path);
}

inline void ExplorerWindow::copy_selection(bool cut) {
    focus_self();
    if (cur().in_archive) return;
    auto paths = selected_paths();
    if (paths.empty()) return;
    explorer_clipboard().set(wm().dpy, win_, paths, cut);
    toast_msg_ = (cut ? "Cut " : "Copied ") + std::to_string(paths.size()) + " item(s)";
    invalidate();
}

inline void ExplorerWindow::copy_selected_paths() {
    focus_self();
    auto paths = selected_paths();
    std::string out;
    if (paths.empty()) out = cur().in_archive ? cur().archive_path : cur().path;
    else {
        for (size_t i = 0; i < paths.size(); i++) {
            if (i > 0) out += "\n";
            out += paths[i];
        }
    }
    explorer_clipboard().active_on_win = false;
    fw::Clipboard::copy(wm().dpy, win_, out, false);
    toast_msg_ = "Path copied to clipboard";
    invalidate();
}

inline void ExplorerWindow::paste_to_current(const std::string& target_dir) {
    focus_self();
    if (cur().in_archive) return;
    std::string dest = target_dir.empty() ? cur().path : target_dir;
    Display* dpy = wm().dpy;
    Atom clip = XInternAtom(dpy, "CLIPBOARD", False);
    Window owner = XGetSelectionOwner(dpy, clip);
    if (owner == win_ && explorer_clipboard().active_on_win && !explorer_clipboard().empty()) {
        bool is_cut = explorer_clipboard().is_cut;
        auto paths = explorer_clipboard().paths;
        if (is_cut) explorer_clipboard().clear();
        ops_.copy_or_move(paths, dest, is_cut, [this, al = alive_](bool, const std::string&) {
            if (*al) reload_current_dir();
        });
        return;
    }
    if (owner != None) {
        Atom gnome = XInternAtom(dpy, "x-special/gnome-copied-files", False);
        Atom prop  = XInternAtom(dpy, "XLIGHT_EXPLORER_PASTE", False);
        pending_paste_ = true;
        paste_stage_ = 0;
        pending_paste_dir_ = dest;
        XConvertSelection(dpy, clip, gnome, prop, win_, CurrentTime);
        XFlush(dpy);
    } else if (explorer_clipboard().active_on_win && !explorer_clipboard().empty()) {
        bool is_cut = explorer_clipboard().is_cut;
        auto paths = explorer_clipboard().paths;
        if (is_cut) explorer_clipboard().clear();
        ops_.copy_or_move(paths, dest, is_cut, [this, al = alive_](bool, const std::string&) {
            if (*al) reload_current_dir();
        });
    }
}

inline void ExplorerWindow::start_new_folder() {
    focus_self();
    if (cur().in_archive) return;
    editing_path_ = false;
    path_input_.set_focused(false);
    search_input_.set_focused(false);
    modal_ = ModalKind::NewFolder;
    modal_title_ = "New Folder";
    modal_input_.set_placeholder("Folder name");
    modal_input_.set_text("New Folder", true);
    modal_input_.select_all();
    modal_input_.set_focused(true);
    layout_rects();
    invalidate();
}

inline void ExplorerWindow::start_new_file() {
    focus_self();
    if (cur().in_archive) return;
    editing_path_ = false;
    path_input_.set_focused(false);
    search_input_.set_focused(false);
    modal_ = ModalKind::NewFile;
    modal_title_ = "New Empty File";
    modal_input_.set_placeholder("File name");
    modal_input_.set_text("untitled.txt", true);
    modal_input_.select_all();
    modal_input_.set_focused(true);
    layout_rects();
    invalidate();
}

inline void ExplorerWindow::start_rename() {
    focus_self();
    if (cur().in_archive) return;
    auto sel = selected_entries();
    if (sel.size() != 1) return;
    editing_path_ = false;
    path_input_.set_focused(false);
    search_input_.set_focused(false);
    modal_ = ModalKind::Rename;
    modal_title_ = "Rename";
    modal_target_path_ = sel[0]->full_path;
    modal_input_.set_placeholder("New name");
    modal_input_.set_text(sel[0]->name, true);
    modal_input_.select_all();
    modal_input_.set_focused(true);
    layout_rects();
    invalidate();
}

inline void ExplorerWindow::start_trash_selected() {
    focus_self();
    if (cur().in_archive) return;
    auto paths = selected_paths();
    if (paths.empty()) return;
    if (cur().path == trash_files_dir()) {
        start_perm_delete_selected();
        return;
    }
    ops_.move_to_trash(paths, [this, al = alive_](bool, const std::string&) {
        if (*al) reload_current_dir();
    });
}

inline void ExplorerWindow::start_perm_delete_selected() {
    focus_self();
    if (cur().in_archive) return;
    auto paths = selected_paths();
    if (paths.empty()) return;
    editing_path_ = false;
    path_input_.set_focused(false);
    search_input_.set_focused(false);
    del_targets_ = std::move(paths);
    modal_ = ModalKind::ConfirmDelete;
    modal_title_ = "Delete Permanently";
    layout_rects();
    invalidate();
}

inline void ExplorerWindow::start_compress_modal(const std::vector<std::string>& item_names,
                                                  const std::string& base_dir,
                                                  const std::string& default_name) {
    focus_self();
    if (item_names.empty()) return;
    editing_path_ = false;
    path_input_.set_focused(false);
    search_input_.set_focused(false);
    comp_base_dir_ = base_dir;
    comp_items_ = item_names;
    comp_format_ = "7z";
    comp_level_ = 5;
    comp_enc_hdr_ = true;
    comp_focus_field_ = 0;
    comp_name_input_.set_text(default_name, true);
    comp_name_input_.select_all();
    comp_name_input_.set_focused(true);
    comp_pass_input_.set_text("", true);
    comp_pass_input_.set_focused(false);
    modal_ = ModalKind::Compress7z;
    modal_title_ = "Compress with 7-Zip";
    layout_rects();
    invalidate();
}

inline void ExplorerWindow::open_auth_modal(const std::string& action_desc, const std::string& cmd,
                                             std::function<void(bool ok, const std::string& msg)> cb,
                                             const std::string& err_msg, bool capture_mode) {
    if (!ops_.sudo_checked) {
        ops_.detect_sudo_access([this, al = alive_, action_desc, cmd, cb, err_msg, capture_mode](bool) {
            if (!*al || !open_) return;
            open_auth_modal(action_desc, cmd, cb, err_msg, capture_mode);
        });
        return;
    }
    focus_self();
    editing_path_ = false;
    path_input_.set_focused(false);
    search_input_.set_focused(false);
    auth_use_sudo_ = ops_.has_sudo;
    auth_capture_mode_ = capture_mode;
    auth_action_desc_ = action_desc;
    auth_pending_cmd_ = cmd;
    auth_pending_cb_ = std::move(cb);
    auth_error_msg_ = err_msg;
    auth_pass_input_.set_text("", true);
    auth_pass_input_.set_focused(true);
    modal_title_ = "Permission Required";
    auth_pass_input_.set_placeholder(auth_use_sudo_
        ? ("Password for " + current_username() + "...")
        : "Root password (su)...");
    modal_ = ModalKind::AuthPrompt;
    layout_rects();
    invalidate();
}

inline void ExplorerWindow::open_properties_modal() {
    focus_self();
    props_win_.open_for(win_, cur().in_archive ? cur().archive_path : cur().path,
                        selected_entries(), cur().in_archive, ops_);
}

inline void ExplorerWindow::finish_picker_accept(const std::vector<std::string>& paths) {
    if (picker_done_) return;
    picker_done_ = true;
    int fidx = picker_filter_idx_;
    auto cb = std::move(picker_cb_);
    if (cb) cb(true, paths, fidx);
    close();
}

inline void ExplorerWindow::cancel_picker() {
    if (picker_done_) return;
    picker_done_ = true;
    auto cb = std::move(picker_cb_);
    if (cb) cb(false, {}, -1);
    close();
}

inline void ExplorerWindow::accept_picker() {
    if (!is_picker() || tabs_.empty()) return;
    if (cur().in_archive) {
        toast_msg_ = "Exit archive before selecting";
        invalidate();
        return;
    }
    if (picker_.mode == PickerMode::OpenFile || picker_.mode == PickerMode::OpenMultiple) {
        auto sel = selected_entries();
        std::vector<std::string> files, dirs;
        for (const auto* e : sel) {
            if (e->is_dir) dirs.push_back(e->full_path);
            else files.push_back(e->full_path);
        }
        if (files.empty() && dirs.size() == 1) {
            navigate_to(dirs[0], true);
            return;
        }
        if (!files.empty()) {
            if (picker_.mode == PickerMode::OpenFile && files.size() > 1) files.resize(1);
            finish_picker_accept(files);
            return;
        }
        toast_msg_ = "Select a file first";
        invalidate();
        return;
    }
    if (picker_.mode == PickerMode::SelectFolder) {
        auto sel = selected_entries();
        std::vector<std::string> dirs;
        for (const auto* e : sel) {
            if (e->is_dir) dirs.push_back(e->full_path);
        }
        if (!dirs.empty()) {
            finish_picker_accept({dirs[0]});
        } else {
            finish_picker_accept({cur().path});
        }
        return;
    }
    if (picker_.mode == PickerMode::SaveFile) {
        std::string nm = sysutil::trim(picker_name_input_.text());        if (nm.empty()) {
            toast_msg_ = "Enter a file name";
            invalidate();
            return;
        }
        std::string full = (nm[0] == '/') ? normalize_path(nm) : join_path(cur().path, nm);
        struct stat st{};
        if (stat(full.c_str(), &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                navigate_to(full, true);
                return;
            }
            overwrite_target_ = full;
            modal_ = ModalKind::ConfirmOverwrite;
            modal_title_ = "Replace File";
            layout_rects();
            invalidate();
            return;
        }
        finish_picker_accept({full});
        return;
    }
    if (picker_.mode == PickerMode::SaveFiles) {
        auto sel = selected_entries();
        std::string dir = cur().path;
        for (const auto* e : sel) {
            if (e->is_dir) { dir = e->full_path; break; }
        }
        if (!picker_.save_files.empty()) {
            std::vector<std::string> out;
            for (const auto& sf : picker_.save_files) {
                std::string bn = basename_of(sf);
                if (!bn.empty()) out.push_back(join_path(dir, bn));
            }
            if (!out.empty()) {
                finish_picker_accept(out);
                return;
            }
        }
        finish_picker_accept({dir});
    }
}

inline void ExplorerWindow::open_picker_filter_menu(int rx, int ry) {
    if (picker_.filters.empty()) return;
    std::vector<CtxItem> items;
    for (int i = 0; i < (int)picker_.filters.size(); i++) {
        items.push_back(CtxItem::chk(picker_.filters[(size_t)i].label, picker_filter_idx_ == i,
                                     [this, i]() {
            picker_filter_idx_ = i;
            cur().scroll_y = 0;
            apply_filter();
            invalidate();
        }));
    }
    items.push_back(CtxItem::sep());
    items.push_back(CtxItem::chk("All Files (*)", picker_filter_idx_ < 0, [this]() {
        picker_filter_idx_ = -1;
        cur().scroll_y = 0;
        apply_filter();
        invalidate();
    }));
    ctx_.open_at(rx, ry, std::move(items));
}

inline void ExplorerWindow::submit_modal() {
    if (modal_ == ModalKind::NewFolder) {
        std::string nm = sysutil::trim(modal_input_.text());
        if (!nm.empty() && nm.find('/') == std::string::npos) {
            std::string dst = join_path(cur().path, nm);
            if (mkdir(dst.c_str(), 0755) != 0) {
                int err = errno;
                if (err == EACCES || err == EPERM) {
                    close_modal();
                    std::string cmd = "mkdir -p -- " + sysutil::shell_quote(dst) + " 2>&1";
                    open_auth_modal("Create folder " + nm, cmd,
                                    [this, al = alive_, nm](bool ok, const std::string&) {
                        if (!*al) return;
                        reload_current_dir();
                        if (ok) {
                            for (int i = 0; i < (int)cur().visible_entries.size(); i++) {
                                if (cur().visible_entries[(size_t)i].name == nm) { select_single(i, true); break; }
                            }
                        }
                    });
                    return;
                }
                toast_msg_ = std::strerror(err);
            } else {
                toast_msg_ = "Created folder " + nm;
            }
            close_modal();
            reload_current_dir();
            for (int i = 0; i < (int)cur().visible_entries.size(); i++) {
                if (cur().visible_entries[(size_t)i].name == nm) { select_single(i, true); break; }
            }
        }
    } else if (modal_ == ModalKind::NewFile) {
        std::string nm = sysutil::trim(modal_input_.text());
        if (!nm.empty() && nm.find('/') == std::string::npos) {
            std::string dst = join_path(cur().path, nm);
            struct stat st{};
            if (lstat(dst.c_str(), &st) == 0) {
                toast_msg_ = "Already exists: " + nm;
                invalidate();
                return;
            }
            std::ofstream f(dst);
            if (!f) {
                int err = errno;
                if (err == EACCES || err == EPERM) {
                    close_modal();
                    std::string cmd = "touch -- " + sysutil::shell_quote(dst) + " 2>&1";
                    open_auth_modal("Create file " + nm, cmd,
                                    [this, al = alive_, nm](bool ok, const std::string&) {
                        if (!*al) return;
                        reload_current_dir();
                        if (ok) {
                            for (int i = 0; i < (int)cur().visible_entries.size(); i++) {
                                if (cur().visible_entries[(size_t)i].name == nm) { select_single(i, true); break; }
                            }
                        }
                    });
                    return;
                }
                toast_msg_ = "Could not create file";
            } else {
                toast_msg_ = "Created " + nm;
            }
            close_modal();
            reload_current_dir();
            for (int i = 0; i < (int)cur().visible_entries.size(); i++) {
                if (cur().visible_entries[(size_t)i].name == nm) { select_single(i, true); break; }
            }
        }
    } else if (modal_ == ModalKind::Rename) {
        std::string nm = sysutil::trim(modal_input_.text());
        if (!nm.empty() && nm.find('/') == std::string::npos) {
            std::string dst = join_path(parent_path(modal_target_path_), nm);
            if (dst == modal_target_path_) {
                close_modal();
                return;
            }
            struct stat st{};
            if (lstat(dst.c_str(), &st) == 0) {
                toast_msg_ = "Target already exists: " + nm;
                invalidate();
                return;
            }
            if (rename(modal_target_path_.c_str(), dst.c_str()) != 0) {
                int err = errno;
                if (err == EACCES || err == EPERM) {
                    std::string src = modal_target_path_;
                    close_modal();
                    std::string cmd = "mv -f -- " + sysutil::shell_quote(src) + " " +
                                      sysutil::shell_quote(dst) + " 2>&1";
                    open_auth_modal("Rename to " + nm, cmd,
                                    [this, al = alive_, nm](bool ok, const std::string&) {
                        if (!*al) return;
                        reload_current_dir();
                        if (ok) {
                            for (int i = 0; i < (int)cur().visible_entries.size(); i++) {
                                if (cur().visible_entries[(size_t)i].name == nm) { select_single(i, true); break; }
                            }
                        }
                    });
                    return;
                }
                toast_msg_ = std::strerror(err);
            } else {
                toast_msg_ = "Renamed to " + nm;
            }
            close_modal();
            reload_current_dir();
            for (int i = 0; i < (int)cur().visible_entries.size(); i++) {
                if (cur().visible_entries[(size_t)i].name == nm) { select_single(i, true); break; }
            }
        }
    } else if (modal_ == ModalKind::Compress7z) {
        std::string nm = sysutil::trim(comp_name_input_.text());
        if (nm.empty()) return;
        std::string ext = "." + comp_format_;
        if (nm.size() <= ext.size() || sysutil::lower_str(nm.substr(nm.size() - ext.size())) != ext) {
            nm += ext;
        }
        std::string out_arch = join_path(comp_base_dir_, nm);
        std::string pw = comp_pass_input_.text();
        auto items = comp_items_;
        std::string base = comp_base_dir_;
        std::string fmt = comp_format_;
        int lvl = comp_level_;
        bool eh = comp_enc_hdr_;
        close_modal();
        ops_.compress_7z(base, items, out_arch, fmt, lvl, pw, eh, [this, al = alive_](bool, const std::string&) {
            if (*al) reload_current_dir();
        });
    } else if (modal_ == ModalKind::ConfirmDelete) {
        auto targets = del_targets_;
        close_modal();
        ops_.delete_permanently(targets, [this, al = alive_](bool, const std::string&) {
            if (*al) reload_current_dir();
        });
    } else if (modal_ == ModalKind::ConfirmOverwrite) {
        std::string target = overwrite_target_;
        close_modal();
        finish_picker_accept({target});
    } else if (modal_ == ModalKind::AuthPrompt) {
        std::string pw = auth_pass_input_.text();
        if (pw.empty()) {
            auth_error_msg_ = "Password cannot be empty";
            invalidate();
            return;
        }
        bool use_sudo    = auth_use_sudo_;
        bool cap_mode    = auth_capture_mode_;
        std::string acc  = use_sudo ? current_username() : "root";
        std::string desc = auth_action_desc_;
        std::string cmd  = auth_pending_cmd_;
        auto cb          = std::move(auth_pending_cb_);
        close_modal();
        if (cap_mode) {
            ops_.run_privileged_raw(acc, pw, use_sudo, desc, cmd,
                                    [this, al = alive_, desc, cmd, cb](bool auth_failed, const std::string& raw) {
                if (!*al) return;
                if (auth_failed) {
                    open_auth_modal(desc, cmd, cb, raw, true);
                    return;
                }
                if (cb) cb(true, raw);
            });
        } else {
            ops_.run_privileged(acc, pw, use_sudo, desc, cmd,
                                [this, al = alive_, desc, cmd, cb](bool ok, bool auth_failed, const std::string& msg) {
                if (!*al) return;
                if (auth_failed) {
                    open_auth_modal(desc, cmd, cb, msg, false);
                    return;
                }
                if (cb) cb(ok, msg);
                else reload_current_dir();
            });
        }
    } else {
        close_modal();
    }
}

inline void ExplorerWindow::close_modal() {
    modal_ = ModalKind::NoModal;
    modal_input_.set_focused(false);
    comp_name_input_.set_focused(false);
    comp_pass_input_.set_focused(false);
    auth_pass_input_.set_focused(false);
    auth_capture_mode_ = false;
    auth_pending_cmd_.clear();
    auth_pending_cb_ = nullptr;
    auth_error_msg_.clear();
    modal_copy_notice_.clear();
    del_targets_.clear();
    overwrite_target_.clear();
    invalidate();
}
inline std::vector<CtxItem> ExplorerWindow::build_view_submenu() {
    auto& p = cur().prefs;
    auto set_v = [this](ViewMode m) {
        cur().prefs.view = m;
        cur().scroll_y = 0;
        save_tab_prefs();
        layout_rects();
        invalidate();
    };
    auto set_sz = [this](int sz) {
        cur().prefs.icon_size = sz;
        save_tab_prefs();
        layout_rects();
        invalidate();
    };
    return {
        CtxItem::chk("List (Details)", p.view == ViewMode::List, [set_v]() { set_v(ViewMode::List); }),
        CtxItem::chk("Grid (Icons)",   p.view == ViewMode::Grid, [set_v]() { set_v(ViewMode::Grid); }),
        CtxItem::chk("Thumbnails",     p.view == ViewMode::Thumbnails, [set_v]() { set_v(ViewMode::Thumbnails); }),
        CtxItem::chk("Compact",        p.view == ViewMode::Compact, [set_v]() { set_v(ViewMode::Compact); }),
        CtxItem::sep(),
        CtxItem::chk("Small Icons (32px)",       p.icon_size == 32, [set_sz]() { set_sz(32); }),
        CtxItem::chk("Medium Icons (48px)",      p.icon_size == 48, [set_sz]() { set_sz(48); }),
        CtxItem::chk("Large Icons (64px)",       p.icon_size == 64, [set_sz]() { set_sz(64); }),
        CtxItem::chk("Extra Large Icons (96px)", p.icon_size == 96, [set_sz]() { set_sz(96); }),
    };
}

inline std::vector<CtxItem> ExplorerWindow::build_sort_submenu() {
    auto& p = cur().prefs;
    auto set_s = [this](SortBy by) {
        cur().prefs.sort_by = by;
        sort_entries(cur().all_entries, cur().prefs.sort_by, cur().prefs.sort_asc, cur().prefs.folders_first);
        save_tab_prefs();
        apply_filter();
        invalidate();
    };
    auto set_dir = [this](bool asc) {
        cur().prefs.sort_asc = asc;
        sort_entries(cur().all_entries, cur().prefs.sort_by, cur().prefs.sort_asc, cur().prefs.folders_first);
        save_tab_prefs();
        apply_filter();
        invalidate();
    };
    return {
        CtxItem::chk("Name",          p.sort_by == SortBy::Name,     [set_s]() { set_s(SortBy::Name); }),
        CtxItem::chk("Size",          p.sort_by == SortBy::Size,     [set_s]() { set_s(SortBy::Size); }),
        CtxItem::chk("Date Modified", p.sort_by == SortBy::Modified, [set_s]() { set_s(SortBy::Modified); }),
        CtxItem::chk("Type",          p.sort_by == SortBy::Type,     [set_s]() { set_s(SortBy::Type); }),
        CtxItem::sep(),
        CtxItem::chk("Ascending",     p.sort_asc,  [set_dir]() { set_dir(true); }),
        CtxItem::chk("Descending",    !p.sort_asc, [set_dir]() { set_dir(false); }),
        CtxItem::sep(),
        CtxItem::chk("Folders First", p.folders_first, [this]() {
            cur().prefs.folders_first = !cur().prefs.folders_first;
            sort_entries(cur().all_entries, cur().prefs.sort_by, cur().prefs.sort_asc, cur().prefs.folders_first);
            save_tab_prefs();
            apply_filter();
            invalidate();
        }),
    };
}

inline void ExplorerWindow::open_item_context_menu(int rx, int ry) {
    auto sel = selected_entries();
    if (sel.empty()) { open_empty_context_menu(rx, ry); return; }

    std::vector<CtxItem> menu;
    if (cur().in_archive) {
        std::vector<std::string> rels;
        for (const auto* e : sel) rels.push_back(e->archive_rel);
        std::string arch = cur().archive_path;
        std::string dest = parent_path(arch);
        menu.push_back(CtxItem::act("Extract Selected to " + archive_stem(basename_of(arch)) + "/",
                                    [this, arch, rels, dest]() {
            std::string sub = join_path(dest, archive_stem(basename_of(arch)));
            ops_.extract_7z_entries(arch, rels, sub, [this](bool, const std::string&) { invalidate(); });
        }));
        menu.push_back(CtxItem::act("Extract All Here", [this, arch, dest]() {
            ops_.extract_7z(arch, dest, false, [this](bool, const std::string&) { invalidate(); });
        }));
        menu.push_back(CtxItem::sep());
        menu.push_back(CtxItem::act("Back to Folder", [this]() { navigate_to(parent_path(cur().archive_path), true); }));
        ctx_.open_at(rx, ry, std::move(menu));
        return;
    }

    if (sel.size() == 1) {
        const FileEntry fe = *sel[0];
        menu.push_back(CtxItem::act("Open", [this, idx = cur().focus_idx]() { activate_item(idx); }, "Enter"));
        bool can_paste = (explorer_clipboard().active_on_win && !explorer_clipboard().empty()) ||
                         (XGetSelectionOwner(wm().dpy, XInternAtom(wm().dpy, "CLIPBOARD", False)) != None);
        if (fe.is_dir) {
            menu.push_back(CtxItem::act("Open in New Tab", [this, p = fe.full_path]() { new_tab(p); }));
            if (can_paste) {
                menu.push_back(CtxItem::act("Paste into Folder", [this, p = fe.full_path]() { paste_to_current(p); }));
            }
        } else if (fe.is_archive) {
            menu.push_back(CtxItem::act("Browse Archive", [this, p = fe.full_path]() { enter_archive_view(p); }));
        }

        // Open With submenu
        auto apps = find_apps_for_entry(fe);
        std::vector<CtxItem> ow_kids;
        for (const auto& a : apps) {
            ow_kids.push_back(CtxItem::act(a.name, [ex = a.exec, p = fe.full_path]() { open_with_command(ex, p); }));
        }
        if (!ow_kids.empty()) menu.push_back(CtxItem::sub("Open With", std::move(ow_kids)));
        if (fe.is_dir) {
            menu.push_back(CtxItem::act("Open Terminal Here", [p = fe.full_path]() { open_terminal_in(p); }));
        }
        menu.push_back(CtxItem::sep());
        menu.push_back(CtxItem::act("Cut",       [this]() { copy_selection(true); },  "Ctrl+X"));
        menu.push_back(CtxItem::act("Copy",      [this]() { copy_selection(false); }, "Ctrl+C"));
        menu.push_back(CtxItem::act("Copy Path", [this]() { copy_selected_paths(); }, "Ctrl+Shift+C"));
        if (!fe.is_dir && can_paste) {
            menu.push_back(CtxItem::act("Paste", [this]() { paste_to_current(); }, "Ctrl+V"));
        }
        menu.push_back(CtxItem::act("Duplicate", [this, p = fe.full_path]() {
            focus_self();
            ops_.duplicate_items({p}, cur().path, [this, al = alive_](bool, const std::string&) {
                if (*al) reload_current_dir();
            });
        }));
        menu.push_back(CtxItem::sep());

        // 7-Zip submenu
        std::vector<CtxItem> z_kids;
        std::string cur_dir = cur().path;
        if (fe.is_archive) {
            z_kids.push_back(CtxItem::act("Browse Archive", [this, p = fe.full_path]() { enter_archive_view(p); }));
            z_kids.push_back(CtxItem::act("Extract Here", [this, p = fe.full_path, cur_dir]() {
                ops_.extract_7z(p, cur_dir, false, [this](bool, const std::string&) { reload_current_dir(); });
            }));
            z_kids.push_back(CtxItem::act("Extract to \"" + archive_stem(fe.name) + "/\"",
                                          [this, p = fe.full_path, cur_dir]() {
                ops_.extract_7z(p, cur_dir, true, [this](bool, const std::string&) { reload_current_dir(); });
            }));
            z_kids.push_back(CtxItem::act("Test Archive", [this, p = fe.full_path]() {
                ops_.test_7z(p, [this](bool, const std::string&) { invalidate(); });
            }));
            z_kids.push_back(CtxItem::sep());
        }
        std::string stem = fe.is_dir ? fe.name : archive_stem(fe.name);
        z_kids.push_back(CtxItem::act("Add to \"" + stem + ".7z\"",
                                      [this, nm = fe.name, cur_dir, stem]() {
            ops_.compress_7z(cur_dir, {nm}, join_path(cur_dir, stem + ".7z"), "7z", 5, "", false,
                             [this](bool, const std::string&) { reload_current_dir(); });
        }));
        z_kids.push_back(CtxItem::act("Add to \"" + stem + ".zip\"",
                                      [this, nm = fe.name, cur_dir, stem]() {
            ops_.compress_7z(cur_dir, {nm}, join_path(cur_dir, stem + ".zip"), "zip", 5, "", false,
                             [this](bool, const std::string&) { reload_current_dir(); });
        }));
        z_kids.push_back(CtxItem::act("Compress with options...", [this, nm = fe.name, cur_dir, stem]() {
            start_compress_modal({nm}, cur_dir, stem);
        }));
        menu.push_back(CtxItem::sub("7-Zip", std::move(z_kids)));

        if (fe.is_dir) {
            bool pinned = explorer_config().is_pinned(fe.full_path);
            menu.push_back(CtxItem::act(pinned ? "Unpin from Sidebar" : "Pin to Sidebar",
                                        [this, p = fe.full_path]() {
                explorer_config().toggle_pin(p);
                refresh_sidebar();
                layout_rects();
                invalidate();
            }));
        }
        menu.push_back(CtxItem::sep());
        menu.push_back(CtxItem::act("Rename",             [this]() { start_rename(); },             "F2"));
        menu.push_back(CtxItem::act("Move to Trash",      [this]() { start_trash_selected(); },     "Del"));
        menu.push_back(CtxItem::act("Delete Permanently", [this]() { start_perm_delete_selected(); }, "Shift+Del"));
        menu.push_back(CtxItem::sep());
        menu.push_back(CtxItem::act("Properties",         [this]() { open_properties_modal(); },    "Alt+Enter"));
    } else {
        std::vector<std::string> names;
        std::vector<std::string> dirs;
        bool all_arch = true;
        for (const auto* e : sel) {
            names.push_back(e->name);
            if (e->is_dir) dirs.push_back(e->full_path);
            if (!e->is_archive) all_arch = false;
        }
        if (!dirs.empty()) {
            menu.push_back(CtxItem::act("Open Folders in New Tabs", [this, dirs]() {
                for (const auto& d : dirs) new_tab(d);
            }));
            menu.push_back(CtxItem::sep());
        }
        menu.push_back(CtxItem::act("Cut",        [this]() { copy_selection(true); },  "Ctrl+X"));
        menu.push_back(CtxItem::act("Copy",       [this]() { copy_selection(false); }, "Ctrl+C"));
        menu.push_back(CtxItem::act("Copy Paths", [this]() { copy_selected_paths(); }, "Ctrl+Shift+C"));
        menu.push_back(CtxItem::sep());

        std::string cur_dir = cur().path;
        std::string base_nm = basename_of(cur_dir);
        if (base_nm == "/" || base_nm.empty()) base_nm = "archive";
        std::vector<CtxItem> z_kids;
        z_kids.push_back(CtxItem::act("Add to \"" + base_nm + ".7z\"",
                                      [this, names, cur_dir, base_nm]() {
            ops_.compress_7z(cur_dir, names, join_path(cur_dir, base_nm + ".7z"), "7z", 5, "", false,
                             [this](bool, const std::string&) { reload_current_dir(); });
        }));
        z_kids.push_back(CtxItem::act("Add to \"" + base_nm + ".zip\"",
                                      [this, names, cur_dir, base_nm]() {
            ops_.compress_7z(cur_dir, names, join_path(cur_dir, base_nm + ".zip"), "zip", 5, "", false,
                             [this](bool, const std::string&) { reload_current_dir(); });
        }));
        z_kids.push_back(CtxItem::act("Compress with options...", [this, names, cur_dir, base_nm]() {
            start_compress_modal(names, cur_dir, base_nm);
        }));
        if (all_arch) {
            auto paths = selected_paths();
            z_kids.push_back(CtxItem::sep());
            z_kids.push_back(CtxItem::act("Extract Each to Subfolder", [this, paths, cur_dir]() {
                for (const auto& p : paths) {
                    ops_.extract_7z(p, cur_dir, true, [this](bool, const std::string&) { reload_current_dir(); });
                }
            }));
        }
        menu.push_back(CtxItem::sub("7-Zip", std::move(z_kids)));
        menu.push_back(CtxItem::sep());
        std::string cnt = std::to_string(sel.size()) + " items";
        menu.push_back(CtxItem::act("Move to Trash (" + cnt + ")",      [this]() { start_trash_selected(); },     "Del"));
        menu.push_back(CtxItem::act("Delete Permanently (" + cnt + ")", [this]() { start_perm_delete_selected(); }, "Shift+Del"));
        menu.push_back(CtxItem::sep());
        menu.push_back(CtxItem::act("Properties", [this]() { open_properties_modal(); }, "Alt+Enter"));
    }

    ctx_.open_at(rx, ry, std::move(menu));
}

inline void ExplorerWindow::open_empty_context_menu(int rx, int ry) {
    if (cur().in_archive) {
        std::string arch = cur().archive_path;
        std::string dest = parent_path(arch);
        ctx_.open_at(rx, ry, {
            CtxItem::act("Extract All Here", [this, arch, dest]() {
                ops_.extract_7z(arch, dest, false, [this](bool, const std::string&) { invalidate(); });
            }),
            CtxItem::act("Extract to \"" + archive_stem(basename_of(arch)) + "/\"", [this, arch, dest]() {
                ops_.extract_7z(arch, dest, true, [this](bool, const std::string&) { invalidate(); });
            }),
            CtxItem::sep(),
            CtxItem::sub("View", build_view_submenu()),
            CtxItem::sub("Sort By", build_sort_submenu()),
            CtxItem::sep(),
            CtxItem::act("Back to Folder", [this, dest]() { navigate_to(dest, true); }),
        });
        return;
    }

    bool can_paste = (explorer_clipboard().active_on_win && !explorer_clipboard().empty()) ||
                     (XGetSelectionOwner(wm().dpy, XInternAtom(wm().dpy, "CLIPBOARD", False)) != None);

    std::vector<CtxItem> menu;
    menu.push_back(CtxItem::act("New Folder",     [this]() { start_new_folder(); }, "Ctrl+Shift+N"));
    menu.push_back(CtxItem::act("New Empty File", [this]() { start_new_file(); }));
    menu.push_back(CtxItem::sep());
    menu.push_back(CtxItem::act("Paste",          [this]() { paste_to_current(); }, "Ctrl+V", can_paste));
    menu.push_back(CtxItem::act("Select All",     [this]() { select_all(); },       "Ctrl+A"));
    menu.push_back(CtxItem::sep());
    menu.push_back(CtxItem::sub("View",    build_view_submenu()));
    menu.push_back(CtxItem::sub("Sort By", build_sort_submenu()));
    menu.push_back(CtxItem::chk("Show Hidden Files", cur().prefs.show_hidden, [this]() {
        cur().prefs.show_hidden = !cur().prefs.show_hidden;
        save_tab_prefs();
        reload_current_dir();
    }, "Ctrl+H"));
    menu.push_back(CtxItem::sep());
    menu.push_back(CtxItem::act("Open Terminal Here", [p = cur().path]() { open_terminal_in(p); }));
    menu.push_back(CtxItem::act("Refresh",            [this]() { reload_current_dir(); }, "F5"));
    menu.push_back(CtxItem::act("Properties",         [this]() { clear_selection(); open_properties_modal(); }, "Alt+Enter"));
    ctx_.open_at(rx, ry, std::move(menu));
}

inline void ExplorerWindow::open_tab_context_menu(int tab_idx, int rx, int ry) {
    if (tab_idx < 0 || tab_idx >= (int)tabs_.size()) return;
    std::string tpath = tabs_[(size_t)tab_idx].path;
    ctx_.open_at(rx, ry, {
        CtxItem::act("New Tab", [this]() { new_tab(); }, "Ctrl+T"),
        CtxItem::act("Duplicate Tab", [this, tpath]() { new_tab(tpath); }),
        CtxItem::sep(),
        CtxItem::act("Close Tab", [this, tab_idx]() { close_tab(tab_idx); }, "Ctrl+W"),
        CtxItem::act("Close Other Tabs", [this, tab_idx]() {
            ExplorerTab keep = tabs_[(size_t)tab_idx];
            tabs_.clear();
            tabs_.push_back(std::move(keep));
            active_tab_ = 0;
            update_window_title();
            layout_rects();
            invalidate();
        }, "", tabs_.size() > 1),
        CtxItem::act("Close Tabs to the Right", [this, tab_idx]() {
            if (tab_idx + 1 < (int)tabs_.size()) {
                tabs_.resize((size_t)tab_idx + 1);
                if (active_tab_ >= (int)tabs_.size()) active_tab_ = (int)tabs_.size() - 1;
                update_window_title();
                layout_rects();
                invalidate();
            }
        }, "", tab_idx + 1 < (int)tabs_.size()),
    });
}

inline void ExplorerWindow::open_sidebar_context_menu(int side_idx, int rx, int ry) {
    if (side_idx < 0 || side_idx >= (int)sidebar_items_.size()) return;
    const auto item = sidebar_items_[(size_t)side_idx];
    std::vector<CtxItem> menu;
    menu.push_back(CtxItem::act("Open", [this, p = item.path]() { navigate_to(p, true); }));
    menu.push_back(CtxItem::act("Open in New Tab", [this, p = item.path]() { new_tab(p); }));
    if (item.kind == SidebarItem::Kind::Pin) {
        menu.push_back(CtxItem::sep());
        menu.push_back(CtxItem::act("Unpin from Sidebar", [this, p = item.path]() {
            explorer_config().toggle_pin(p);
            refresh_sidebar();
            layout_rects();
            invalidate();
        }));
    } else if (item.kind == SidebarItem::Kind::Trash) {
        menu.push_back(CtxItem::sep());
        menu.push_back(CtxItem::act("Empty Trash", [this]() {
            ops_.empty_trash([this](bool, const std::string&) {
                if (cur().path == trash_files_dir()) reload_current_dir();
            });
        }));
    } else if (item.kind == SidebarItem::Kind::Drive && item.path != "/") {
        menu.push_back(CtxItem::sep());
        menu.push_back(CtxItem::act("Unmount", [this, mp = item.path]() {
            wm().async.run("umount " + sysutil::shell_quote(mp) + " 2>&1", [this](const std::string& out) {
                toast_msg_ = out.empty() ? "Unmounted" : sysutil::trim(out);
                refresh_sidebar();
                layout_rects();
                invalidate();
            });
        }));
    }
    ctx_.open_at(rx, ry, std::move(menu));
}

inline int ExplorerWindow::max_scroll() const {
    if (tabs_.empty()) return 0;
    int view_h = r_content_.h - (cur().prefs.view == ViewMode::List ? LIST_HDR_H : 0);
    return std::max(0, cur().content_h - std::max(1, view_h));
}

inline void ExplorerWindow::layout_rects() {
    if (tabs_.empty()) return;

    // Picker mode is a single-action dialog, not a tabbed Explorer session.
    const int top_h = is_picker() ? 0 : TAB_H;
    if (is_picker()) {
        r_tab_bar_ = {};
        r_new_tab_ = {};
        r_tabs_.clear();
        r_tab_closes_.clear();
    } else {
        r_tab_bar_ = {0, 0, w_, TAB_H};
        int nt_w = 28;
        int avail_tw = std::max(60, w_ - nt_w - 16);
        int n_tabs = (int)tabs_.size();
        int tw = std::clamp(avail_tw / std::max(1, n_tabs), 88, 210);
        r_tabs_.resize((size_t)n_tabs);
        r_tab_closes_.resize((size_t)n_tabs);
        int tx = 8;
        for (int i = 0; i < n_tabs; i++) {
            r_tabs_[(size_t)i] = {tx, 4, tw - 4, TAB_H - 4};
            r_tab_closes_[(size_t)i] = {tx + tw - 24, 10, 16, 16};
            tx += tw;
        }
        r_new_tab_ = {tx + 2, 6, 24, 24};
    }

    // 2. Toolbar
    r_toolbar_ = {0, top_h, w_, TOOLBAR_H};
    int y_tb = top_h + 6;
    int bh = 28;
    int x = 8;
    r_back_    = {x, y_tb, 28, bh}; x += 31;
    r_fwd_     = {x, y_tb, 28, bh}; x += 31;
    r_up_      = {x, y_tb, 28, bh}; x += 31;
    r_refresh_ = {x, y_tb, 28, bh}; x += 35;

    int right_tools_w = 28 * 5 + 16 + 170; // 5 tool btns + search box
    int rx = w_ - 8;
    r_term_btn_   = {rx - 28, y_tb, 28, bh}; rx -= 32;
    r_hidden_btn_ = {rx - 28, y_tb, 28, bh}; rx -= 32;
    r_sort_btn_   = {rx - 28, y_tb, 28, bh}; rx -= 32;
    r_view_btn_   = {rx - 28, y_tb, 28, bh}; rx -= 32;
    r_new_folder_ = {rx - 28, y_tb, 28, bh}; rx -= 34;

    int search_w = std::clamp(w_ / 5, 130, 210);
    if (x + 120 + search_w > rx) search_w = std::max(80, rx - x - 120);
    search_input_.set_rect({rx - search_w, y_tb, search_w, bh});
    rx -= (search_w + 8);
    (void)right_tools_w;

    r_path_bar_ = {x, y_tb, std::max(80, rx - x), bh};
    path_input_.set_rect(r_path_bar_);

    // Breadcrumbs
    r_crumbs_.clear();
    if (!editing_path_ && !cur().in_archive) {
        std::string p = cur().path;
        std::vector<std::pair<std::string, std::string>> segs;
        segs.push_back({"/", "/"});
        if (p != "/") {
            std::stringstream ss(p);
            std::string seg, acc;
            while (std::getline(ss, seg, '/')) {
                if (seg.empty()) continue;
                acc += "/" + seg;
                segs.push_back({seg, acc});
            }
        }
        cairo_surface_t* tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t* cr = cairo_create(tmp);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 12.0);
        int cx = r_path_bar_.x + 6;
        for (size_t i = 0; i < segs.size(); i++) {
            cairo_text_extents_t te{};
            cairo_text_extents(cr, segs[i].first.c_str(), &te);
            int sw = std::min((int)te.x_advance + 14, 150);
            if (cx + sw > r_path_bar_.x + r_path_bar_.w - 8) break;
            r_crumbs_.push_back({{cx, r_path_bar_.y + 2, sw, r_path_bar_.h - 4}, segs[i].first, segs[i].second});
            cx += sw + 10;
        }
        cairo_destroy(cr);
        cairo_surface_destroy(tmp);
    }

    // 3. Body & Sidebar & Content
    int bot_h = STATUS_H + (is_picker() ? PICKER_BAR_H : 0);
    int body_y = top_h + TOOLBAR_H;
    int body_h = std::max(80, h_ - body_y - bot_h);
    bool show_sb = explorer_config().show_sidebar && w_ >= 620;
    int sb_w = show_sb ? SIDEBAR_W : 0;

    r_sidebar_ = {0, body_y, sb_w, body_h};
    r_side_items_.resize(sidebar_items_.size());
    int sy = body_y + 8 - side_scroll_y_;
    for (size_t i = 0; i < sidebar_items_.size(); i++) {
        int ih = (sidebar_items_[i].kind == SidebarItem::Kind::Drive) ? 46 : 30;
        r_side_items_[i] = {show_sb ? 6 : -100, sy, std::max(0, sb_w - 12), ih};
        sy += ih + 2;
    }

    int cx0 = sb_w;
    int cw  = std::max(120, w_ - cx0);
    int cy0 = body_y;
    int ch  = body_h;

    if (cur().in_archive) {
        r_arch_banner_ = {cx0, cy0, cw, ARCH_BAN_H};
        r_arch_back_    = {cx0 + cw - 110, cy0 + 4, 102, 22};
        r_arch_ext_all_ = {cx0 + cw - 208, cy0 + 4, 92, 22};
        r_arch_ext_sel_ = {cx0 + cw - 320, cy0 + 4, 106, 22};
        cy0 += ARCH_BAN_H;
        ch  = std::max(40, ch - ARCH_BAN_H);
    } else {
        r_arch_banner_ = {};
    }

    int sb_track_w = 10;
    r_content_   = {cx0, cy0, cw - sb_track_w, ch};
    r_scrollbar_ = {cx0 + cw - sb_track_w, cy0, sb_track_w, ch};

    auto& t = cur();
    int n_items = (int)t.visible_entries.size();
    r_items_.resize((size_t)n_items);

    int list_top = cy0;
    if (t.prefs.view == ViewMode::List) {
        r_list_hdr_ = {cx0, cy0, cw - sb_track_w, LIST_HDR_H};
        int col_date_w = 132;
        int col_type_w = 90;
        int col_size_w = 88;
        int col_name_w = std::max(140, r_list_hdr_.w - col_date_w - col_type_w - col_size_w - 12);
        r_col_name_ = {cx0, cy0, col_name_w, LIST_HDR_H};
        r_col_size_ = {cx0 + col_name_w, cy0, col_size_w, LIST_HDR_H};
        r_col_date_ = {cx0 + col_name_w + col_size_w, cy0, col_date_w, LIST_HDR_H};
        r_col_type_ = {cx0 + col_name_w + col_size_w + col_date_w, cy0, col_type_w, LIST_HDR_H};
        list_top += LIST_HDR_H;
    } else {
        r_list_hdr_ = {};
    }

    if (t.prefs.view == ViewMode::List) {
        t.content_h = n_items * LIST_ROW_H + 10;
        t.scroll_y = std::clamp(t.scroll_y, 0, max_scroll());
        for (int i = 0; i < n_items; i++) {
            r_items_[(size_t)i] = {cx0 + 6, list_top + 4 + i * LIST_ROW_H - t.scroll_y,
                                   r_content_.w - 30, LIST_ROW_H - 2};
        }
    } else if (t.prefs.view == ViewMode::Compact) {
        int col_w = 210;
        int row_h = 26;
        int cols = std::max(1, (r_content_.w - 16) / col_w);
        int rows = (n_items + cols - 1) / cols;
        t.content_h = rows * row_h + 12;
        t.scroll_y = std::clamp(t.scroll_y, 0, max_scroll());
        for (int i = 0; i < n_items; i++) {
            int col = i % cols;
            int row = i / cols;
            r_items_[(size_t)i] = {cx0 + 8 + col * col_w, list_top + 6 + row * row_h - t.scroll_y,
                                   col_w - 6, row_h - 2};
        }
    } else {
        int icon_sz = t.prefs.icon_size;
        int cell_w = std::max(84, icon_sz + 36);
        int cell_h = icon_sz + 40;
        int cols = std::max(1, (r_content_.w - 16) / cell_w);
        int extra_x = std::max(0, ((r_content_.w - 16) - cols * cell_w) / std::max(1, cols));
        cell_w += extra_x;
        int rows = (n_items + cols - 1) / cols;
        t.content_h = rows * cell_h + 16;
        t.scroll_y = std::clamp(t.scroll_y, 0, max_scroll());
        for (int i = 0; i < n_items; i++) {
            int col = i % cols;
            int row = i / cols;
            r_items_[(size_t)i] = {cx0 + 8 + col * cell_w, list_top + 8 + row * cell_h - t.scroll_y,
                                   cell_w - 6, cell_h - 6};
        }
    }

    int ms = max_scroll();
    if (ms > 0) {
        int view_h = r_content_.h - (t.prefs.view == ViewMode::List ? LIST_HDR_H : 0);
        int th = std::max(28, (int)((double)view_h * view_h / std::max(1, t.content_h)));
        int ty = list_top + (int)((double)t.scroll_y / ms * std::max(1, view_h - th));
        r_sb_thumb_ = {r_scrollbar_.x + 2, ty, r_scrollbar_.w - 4, th};
    } else {
        r_sb_thumb_ = {};
    }

    // 4. Status bar & Picker bar
    int status_y = h_ - bot_h;
    r_status_ = {0, status_y, w_, STATUS_H};
    int vx = w_ - 8;
    for (int i = 3; i >= 0; i--) {
        r_view_chips_[i] = {vx - 52, status_y + 4, 48, STATUS_H - 8};
        vx -= 54;
    }

    if (is_picker()) {
        int py = h_ - PICKER_BAR_H;
        r_picker_bar_  = {0, py, w_, PICKER_BAR_H};
        r_pick_ok_     = {w_ - 104, py + 8, 92, 28};
        r_pick_cancel_ = {w_ - 204, py + 8, 92, 28};
        int left_limit = r_pick_cancel_.x - 12;
        if (!picker_.filters.empty() && picker_.mode != PickerMode::SelectFolder) {
            int fw = std::min(190, std::max(110, w_ / 5));
            r_pick_filter_ = {r_pick_cancel_.x - fw - 10, py + 8, fw, 28};
            left_limit = r_pick_filter_.x - 12;
        } else {
            r_pick_filter_ = {};
        }
        if (picker_.mode == PickerMode::SaveFile) {
            picker_name_input_.set_rect({64, py + 8, std::max(100, left_limit - 64), 28});
        }
    } else {
        r_picker_bar_ = r_pick_filter_ = r_pick_ok_ = r_pick_cancel_ = {};
    }

    // 5. Modal rects
    if (modal_ != ModalKind::NoModal) {
        int mw = (modal_ == ModalKind::Compress7z) ? 430 :
                 (modal_ == ModalKind::AuthPrompt) ? 380 : 360;
        int mh = (modal_ == ModalKind::Compress7z) ? 310 :
                 (modal_ == ModalKind::AuthPrompt) ? 186 :
                 (modal_ == ModalKind::ConfirmDelete || modal_ == ModalKind::ConfirmOverwrite) ? 150 : 146;
        int mx = (w_ - mw) / 2;
        int my = (h_ - mh) / 2;
        r_modal_box_    = {mx, my, mw, mh};
        int ok_w        = (modal_ == ModalKind::AuthPrompt) ? 104 : 88;
        r_modal_ok_     = {mx + mw - ok_w - 16, my + mh - 40, ok_w, 28};
        r_modal_cancel_ = {mx + mw - ok_w - 112, my + mh - 40, 88, 28};

        if (modal_ == ModalKind::NewFolder || modal_ == ModalKind::NewFile || modal_ == ModalKind::Rename) {
            modal_input_.set_rect({mx + 18, my + 54, mw - 36, 30});
        } else if (modal_ == ModalKind::Compress7z) {
            comp_name_input_.set_rect({mx + 18, my + 56, mw - 36, 28});
            int fx = mx + 18;
            for (int i = 0; i < 4; i++) { r_fmt_chips_[i] = {fx, my + 108, 72, 24}; fx += 78; }
            int lx = mx + 18;
            for (int i = 0; i < 5; i++) { r_lvl_chips_[i] = {lx, my + 156, 74, 24}; lx += 78; }
            comp_pass_input_.set_rect({mx + 18, my + 206, mw - 36, 28});
            r_enc_hdr_chk_ = {mx + 18, my + 242, 210, 22};
        } else if (modal_ == ModalKind::AuthPrompt) {
            auth_pass_input_.set_rect({mx + 18, my + 86, mw - 36, 28});
        }
    }
}

inline bool ExplorerWindow::handle_xevent(XEvent& ev) {
    if (!open_) return false;
    if (props_win_.owns_window(ev.xany.window)) return props_win_.handle_xevent(ev);
    Display* dpy = wm().dpy;

    if (ev.type == SelectionRequest && ev.xselectionrequest.owner == win_) {
        if (dnd_.handle_selection_request(dpy, ev.xselectionrequest)) return true;
        Atom clip_atom  = XInternAtom(dpy, "CLIPBOARD", False);
        Atom gnome_atom = XInternAtom(dpy, "x-special/gnome-copied-files", False);
        Atom uri_atom   = XInternAtom(dpy, "text/uri-list", False);
        bool want_files = (ev.xselectionrequest.target == gnome_atom || ev.xselectionrequest.target == uri_atom);
        if (ev.xselectionrequest.selection == clip_atom &&
            (want_files || explorer_clipboard().active_on_win) &&
            !explorer_clipboard().empty()) {
            if (explorer_clipboard().handle_selection_request(dpy, ev.xselectionrequest)) return true;
        }
        return fw::Clipboard::handle_selection_request(dpy, ev.xselectionrequest);
    }

    if (ev.type == SelectionClear && ev.xselectionclear.window == win_) {
        if (editing_path_) path_input_.handle_xevent(dpy, win_, ev);
        search_input_.handle_xevent(dpy, win_, ev);
        if (is_picker()) picker_name_input_.handle_xevent(dpy, win_, ev);
        modal_input_.handle_xevent(dpy, win_, ev);
        auth_pass_input_.handle_xevent(dpy, win_, ev);
        return true;
    }

    if (ev.type == SelectionNotify && ev.xselection.requestor == win_) {
        std::vector<std::string> dnd_paths;
        bool dnd_move = false;
        if (dnd_.handle_selection_notify(dpy, win_, ev.xselection, dnd_paths, dnd_move)) {
            if (!dnd_paths.empty()) {
                perform_drop_to_target(dnd_paths, dnd_move, drop_tab_, drop_side_, drop_item_);
            }
            if (!dnd_.drop_pending()) clear_drop_hover();
            return true;
        }
        if (pending_paste_) {
            Atom uri_atom = XInternAtom(dpy, "text/uri-list", False);
            Atom utf8_atom = XInternAtom(dpy, "UTF8_STRING", False);
            Atom clip     = XInternAtom(dpy, "CLIPBOARD", False);
            Atom prop     = XInternAtom(dpy, "XLIGHT_EXPLORER_PASTE", False);
            if (ev.xselection.property == None) {
                if (paste_stage_ == 0) {
                    paste_stage_ = 1;
                    XConvertSelection(dpy, clip, uri_atom, prop, win_, CurrentTime);
                    XFlush(dpy);
                    return true;
                }
                if (paste_stage_ == 1) {
                    paste_stage_ = 2;
                    XConvertSelection(dpy, clip, utf8_atom, prop, win_, CurrentTime);
                    XFlush(dpy);
                    return true;
                }
                pending_paste_ = false;
                return true;
            }
            pending_paste_ = false;
            std::string raw;
            if (fw::Clipboard::read_selection_property(dpy, win_, ev.xselection.property, raw)) {
                std::string dest = pending_paste_dir_.empty() ? cur().path : pending_paste_dir_;
                if (paste_stage_ == 2 && explorer_clipboard().active_on_win && !explorer_clipboard().empty() &&
                    sysutil::trim(raw) == sysutil::trim(explorer_clipboard().paths_as_text())) {
                    bool is_cut = explorer_clipboard().is_cut;
                    auto paths = explorer_clipboard().paths;
                    if (is_cut) explorer_clipboard().clear();
                    ops_.copy_or_move(paths, dest, is_cut, [this, al = alive_](bool, const std::string&) {
                        if (*al) reload_current_dir();
                    });
                    return true;
                }
                std::vector<std::string> paths;
                bool is_cut = false;
                if (ExplorerClipboard::parse_clipboard_payload(raw, paste_stage_ == 0, paths, is_cut,
                                                               paste_stage_ == 2)) {
                    ops_.copy_or_move(paths, dest, is_cut, [this, al = alive_](bool, const std::string&) {
                        if (*al) reload_current_dir();
                    });
                }
            }
            return true;
        }
        if (editing_path_ && path_input_.handle_xevent(dpy, win_, ev)) return true;
        if (search_input_.handle_xevent(dpy, win_, ev)) return true;
        if (is_picker() && picker_.mode == PickerMode::SaveFile &&
            picker_name_input_.handle_xevent(dpy, win_, ev)) return true;
        if (modal_ != ModalKind::NoModal) {
            if (modal_input_.handle_xevent(dpy, win_, ev)) return true;
            if (comp_name_input_.handle_xevent(dpy, win_, ev)) return true;
            if (comp_pass_input_.handle_xevent(dpy, win_, ev)) return true;
            if (auth_pass_input_.handle_xevent(dpy, win_, ev)) return true;
        }
        return true;
    }

    if (ev.type == ClientMessage && ev.xclient.window == win_) {
        Atom wm_del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
        if ((Atom)ev.xclient.data.l[0] == wm_del) {
            close();
            return true;
        }
        if (dnd_.handle_client_message(
                dpy, win_, ev.xclient,
                [this](int rx, int ry) {
                    Window child = None; int lx = 0, ly = 0;
                    XTranslateCoordinates(wm().dpy, wm().root, win_, rx, ry, &lx, &ly, &child);
                    update_internal_drop_hover(lx, ly);
                },
                [this]() { clear_drop_hover(); })) {
            return true;
        }
        return false;
    }

    if (ev.type == ConfigureNotify && ev.xconfigure.window == win_) {
        if (ev.xconfigure.width != w_ || ev.xconfigure.height != h_) {
            w_ = std::max(300, ev.xconfigure.width);
            h_ = std::max(240, ev.xconfigure.height);
            if (cv_) cv_->resize(w_, h_);
            layout_rects();
            invalidate();
        }
        return true;
    }

    if (ev.type == Expose && ev.xexpose.window == win_) {
        if (cv_) cv_->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
        return true;
    }

    if (ev.type == LeaveNotify && ev.xcrossing.window == win_) {
        if (!tabs_.empty() && cur().hover_idx != -1) {
            cur().hover_idx = -1;
            invalidate();
        }
        side_hover_ = -1;
        return true;
    }

    if (ev.type == ButtonPress && ev.xbutton.window == win_)   return handle_button_press(ev.xbutton);
    if (ev.type == MotionNotify && ev.xmotion.window == win_)  return handle_motion(ev.xmotion);
    if (ev.type == ButtonRelease && ev.xbutton.window == win_) return handle_button_release(ev.xbutton);
    if (ev.type == KeyPress)                                   return handle_key_press(ev.xkey);
    return false;
}

inline bool ExplorerWindow::handle_key_press(XKeyEvent& e) {
    Display* dpy = wm().dpy;
    KeySym ks = XLookupKeysym(&e, 0);
    bool ctrl  = (e.state & ControlMask) != 0;
    bool shift = (e.state & ShiftMask) != 0;
    bool alt   = (e.state & Mod1Mask) != 0;

    // 1. Modal focus
    if (modal_ != ModalKind::NoModal) {
        if (ks == XK_Escape) { close_modal(); return true; }
        if (ks == XK_Return || ks == XK_KP_Enter) { submit_modal(); return true; }
        if (ctrl && (ks == XK_c || ks == XK_C || ks == XK_x || ks == XK_X)) {
            explorer_clipboard().active_on_win = false;
        }
        if (modal_ == ModalKind::Compress7z) {
            if (ks == XK_Tab) {
                comp_focus_field_ = 1 - comp_focus_field_;
                comp_name_input_.set_focused(comp_focus_field_ == 0);
                comp_pass_input_.set_focused(comp_focus_field_ == 1);
                invalidate();
                return true;
            }
            if (comp_focus_field_ == 0 && comp_name_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
            if (comp_focus_field_ == 1 && comp_pass_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
        } else if (modal_ == ModalKind::AuthPrompt) {
            if (auth_pass_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
        } else if (modal_ == ModalKind::NewFolder || modal_ == ModalKind::NewFile || modal_ == ModalKind::Rename) {
            if (modal_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
        }
        return true;
    }

    // 2. Path InputBox
    if (editing_path_) {
        if (ks == XK_Escape) {
            editing_path_ = false;
            path_input_.set_focused(false);
            layout_rects();
            invalidate();
            return true;
        }
        if (ks == XK_KP_Enter) {
            editing_path_ = false;
            path_input_.set_focused(false);
            navigate_to(path_input_.text(), true);
            return true;
        }
        if (ctrl && (ks == XK_c || ks == XK_C || ks == XK_x || ks == XK_X)) {
            explorer_clipboard().active_on_win = false;
        }
        if (path_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
    }

    // 3. Search InputBox
    if (search_input_.is_focused()) {
        if (ks == XK_Escape) {
            if (!search_input_.text().empty()) {
                search_input_.set_text("", true);
                apply_filter();
            }
            search_input_.set_focused(false);
            invalidate();
            return true;
        }
        if (ctrl && (ks == XK_c || ks == XK_C || ks == XK_x || ks == XK_X)) {
            explorer_clipboard().active_on_win = false;
        }
        if (search_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
    }

    // 3b. SaveFile name InputBox
    if (is_picker() && picker_.mode == PickerMode::SaveFile && picker_name_input_.is_focused()) {
        if (ks == XK_Escape) {
            picker_name_input_.set_focused(false);
            invalidate();
            return true;
        }
        if (ks == XK_KP_Enter) { accept_picker(); return true; }
        if (ctrl && (ks == XK_c || ks == XK_C || ks == XK_x || ks == XK_X)) {
            explorer_clipboard().active_on_win = false;
        }
        if (picker_name_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
    }

    if (is_picker() && ks == XK_Escape && !ctrl && !alt) {
        cancel_picker();
        return true;
    }

    // 4. Explorer Global/Content Shortcuts
    if (ctrl && !shift && !alt && (ks == XK_l || ks == XK_L)) {
        if (!cur().in_archive) {
            editing_path_ = true;
            path_input_.set_text(cur().path, true);
            path_input_.select_all();
            path_input_.set_focused(true);
            search_input_.set_focused(false);
            invalidate();
        }
        return true;
    }
    if (ks == XK_F4 && !alt && !ctrl) {
        if (!cur().in_archive) {
            editing_path_ = true;
            path_input_.set_text(cur().path, true);
            path_input_.select_all();
            path_input_.set_focused(true);
            invalidate();
        }
        return true;
    }
    if (ctrl && !shift && (ks == XK_f || ks == XK_F)) {
        search_input_.set_focused(true);
        search_input_.select_all();
        editing_path_ = false;
        invalidate();
        return true;
    }
    if (!is_picker() && ctrl && !shift && (ks == XK_t || ks == XK_T)) { new_tab(); return true; }
    if (!is_picker() && ctrl && shift && (ks == XK_t || ks == XK_T))  { reopen_closed_tab(); return true; }
    if (!is_picker() && ctrl && !shift && (ks == XK_w || ks == XK_W)) { close_tab(active_tab_); return true; }
    if (!is_picker() && ctrl && (ks == XK_Tab || ks == XK_ISO_Left_Tab)) {
        int n = (int)tabs_.size();
        if (n > 1) switch_tab((active_tab_ + (shift ? n - 1 : 1)) % n);
        return true;
    }
    if (!is_picker() && ctrl && ks >= XK_1 && ks <= XK_9) {
        int tidx = (int)(ks - XK_1);
        if (tidx < (int)tabs_.size()) switch_tab(tidx);
        return true;
    }
    if (ctrl && !shift && (ks == XK_b || ks == XK_B)) {
        explorer_config().show_sidebar = !explorer_config().show_sidebar;
        explorer_config().save();
        layout_rects();
        invalidate();
        return true;
    }
    if (ctrl && !shift && (ks == XK_h || ks == XK_H)) {
        cur().prefs.show_hidden = !cur().prefs.show_hidden;
        save_tab_prefs();
        reload_current_dir();
        return true;
    }
    if (ctrl && shift && (ks == XK_n || ks == XK_N)) { start_new_folder(); return true; }
    if (ctrl && shift && (ks == XK_c || ks == XK_C)) { copy_selected_paths(); return true; }
    if (ctrl && !shift && (ks == XK_c || ks == XK_C)) { copy_selection(false); return true; }
    if (ctrl && !shift && (ks == XK_x || ks == XK_X)) { copy_selection(true); return true; }
    if (ctrl && !shift && (ks == XK_v || ks == XK_V)) { paste_to_current(); return true; }
    if (ctrl && !shift && (ks == XK_a || ks == XK_A)) { select_all(); return true; }
    if (ctrl && (ks == XK_r || ks == XK_R))           { reload_current_dir(); return true; }
    if (ks == XK_F5)                                   { reload_current_dir(); return true; }
    if (ks == XK_F2)                                   { start_rename(); return true; }
    if (ks == XK_Delete && !shift)                     { start_trash_selected(); return true; }
    if (ks == XK_Delete && shift)                      { start_perm_delete_selected(); return true; }
    if (alt && (ks == XK_Return || ks == XK_KP_Enter)) { open_properties_modal(); return true; }
    if (alt && ks == XK_Left)                          { go_back(); return true; }
    if (alt && ks == XK_Right)                         { go_forward(); return true; }
    if ((alt && ks == XK_Up) || ks == XK_BackSpace)    { go_up(); return true; }

    if (ctrl && (ks == XK_plus || ks == XK_equal || ks == XK_KP_Add)) {
        int sizes[] = {32, 48, 64, 96};
        for (int s : sizes) if (s > cur().prefs.icon_size) { cur().prefs.icon_size = s; break; }
        save_tab_prefs(); layout_rects(); invalidate();
        return true;
    }
    if (ctrl && (ks == XK_minus || ks == XK_KP_Subtract)) {
        int sizes[] = {96, 64, 48, 32};
        for (int s : sizes) if (s < cur().prefs.icon_size) { cur().prefs.icon_size = s; break; }
        save_tab_prefs(); layout_rects(); invalidate();
        return true;
    }

    // Navigation inside content list/grid
    int n = (int)cur().visible_entries.size();
    if (n > 0) {
        int cols = 1;
        if (cur().prefs.view == ViewMode::Grid || cur().prefs.view == ViewMode::Thumbnails) {
            int cw = std::max(84, cur().prefs.icon_size + 36);
            cols = std::max(1, (r_content_.w - 16) / cw);
        } else if (cur().prefs.view == ViewMode::Compact) {
            cols = std::max(1, (r_content_.w - 16) / 210);
        }

        int next = cur().focus_idx;
        bool nav = true;
        if (ks == XK_Down)       next = (next < 0) ? 0 : std::min(n - 1, next + cols);
        else if (ks == XK_Up)    next = (next < 0) ? 0 : std::max(0, next - cols);
        else if (ks == XK_Right) next = (next < 0) ? 0 : std::min(n - 1, next + 1);
        else if (ks == XK_Left)  next = (next < 0) ? 0 : std::max(0, next - 1);
        else if (ks == XK_Home)  next = 0;
        else if (ks == XK_End)   next = n - 1;
        else if (ks == XK_Page_Down) next = std::min(n - 1, (next < 0 ? 0 : next) + cols * 5);
        else if (ks == XK_Page_Up)   next = std::max(0, (next < 0 ? 0 : next) - cols * 5);
        else nav = false;
        if (nav) {
            if (shift && cur().anchor_idx >= 0) {
                clear_selection();
                int a = std::min(cur().anchor_idx, next);
                int b = std::max(cur().anchor_idx, next);
                for (int i = a; i <= b; i++) cur().visible_entries[(size_t)i].selected = true;
                cur().focus_idx = next;
                ensure_visible(next);
                invalidate();
            } else {
                select_single(next, true);
            }
            return true;
        }

        if (ks == XK_Return || ks == XK_KP_Enter) {
            if (cur().focus_idx >= 0) activate_item(cur().focus_idx);
            return true;
        }

        // Type-ahead jump
        if (!ctrl && !alt) {
            char buf[16];
            KeySym dummy = NoSymbol;
            int len = XLookupString(&e, buf, sizeof(buf) - 1, &dummy, nullptr);
            if (len > 0 && (unsigned char)buf[0] >= 0x20 && (unsigned char)buf[0] != 0x7f) {
                if (e.time - type_last_ms_ > 900) type_buf_.clear();
                type_last_ms_ = e.time;
                type_buf_.append(buf, (size_t)len);
                std::string q = sysutil::lower_str(type_buf_);
                for (int i = 0; i < n; i++) {
                    if (sysutil::lower_str(cur().visible_entries[(size_t)i].name).rfind(q, 0) == 0) {
                        select_single(i, true);
                        break;
                    }
                }
                return true;
            }
        }
    }
    return true;
}

inline void ExplorerWindow::handle_modal_click(int x, int y) {
    Display* dpy = wm().dpy;
    if (r_modal_cancel_.contains(x, y) || !r_modal_box_.contains(x, y)) {
        close_modal();
        return;
    }
    if (r_modal_ok_.contains(x, y)) {
        submit_modal();
        return;
    }
    if (modal_ == ModalKind::Compress7z) {
        if (comp_name_input_.rect().contains(x, y)) {
            comp_focus_field_ = 0;
            comp_name_input_.set_focused(true);
            comp_pass_input_.set_focused(false);
        } else if (comp_pass_input_.rect().contains(x, y)) {
            comp_focus_field_ = 1;
            comp_name_input_.set_focused(false);
            comp_pass_input_.set_focused(true);
        }
        const char* fmts[4] = {"7z", "zip", "tar.gz", "tar.xz"};
        for (int i = 0; i < 4; i++) {
            if (r_fmt_chips_[i].contains(x, y)) { comp_format_ = fmts[i]; invalidate(); return; }
        }
        const int lvls[5] = {0, 1, 5, 7, 9};
        for (int i = 0; i < 5; i++) {
            if (r_lvl_chips_[i].contains(x, y)) { comp_level_ = lvls[i]; invalidate(); return; }
        }
        if (r_enc_hdr_chk_.contains(x, y)) {
            comp_enc_hdr_ = !comp_enc_hdr_;
            invalidate();
            return;
        }
    }
    (void)dpy;
}

inline bool ExplorerWindow::handle_button_press(XButtonEvent& e) {
    Display* dpy = wm().dpy;
    int x = e.x, y = e.y;
    focus_self();

    // 1. Modal intercepts clicks
    if (modal_ != ModalKind::NoModal) {
        if (modal_ == ModalKind::Compress7z) {
            if (comp_name_input_.rect().contains(x, y) &&
                comp_name_input_.handle_xevent(dpy, win_, (XEvent&)e)) {
                comp_focus_field_ = 0; comp_pass_input_.set_focused(false); return true;
            }
            if (comp_pass_input_.rect().contains(x, y) &&
                comp_pass_input_.handle_xevent(dpy, win_, (XEvent&)e)) {
                comp_focus_field_ = 1; comp_name_input_.set_focused(false); return true;
            }
        } else if (modal_ == ModalKind::AuthPrompt) {
            if (auth_pass_input_.rect().contains(x, y) &&
                auth_pass_input_.handle_xevent(dpy, win_, (XEvent&)e)) {
                return true;
            }
        } else if (modal_ == ModalKind::NewFolder || modal_ == ModalKind::NewFile || modal_ == ModalKind::Rename) {
            if (modal_input_.rect().contains(x, y) &&
                modal_input_.handle_xevent(dpy, win_, (XEvent&)e)) {
                return true;
            }
        }
        if (e.button == Button3) {
            std::string message_text;
            ui::Rect message_rect{};
            if (modal_ == ModalKind::AuthPrompt) {
                message_text = auth_error_msg_.empty()
                    ? ("Action: " + auth_action_desc_) : auth_error_msg_;
                message_rect = {r_modal_box_.x + 18, r_modal_box_.y + 34,
                                r_modal_box_.w - 36, 24};
            } else if (modal_ == ModalKind::ConfirmDelete) {
                message_text = "Permanently delete " + std::to_string(del_targets_.size()) +
                    (del_targets_.size() == 1
                        ? (" \"" + basename_of(del_targets_[0]) + "\"?")
                        : " selected items?") + "\nThis cannot be undone.";
                message_rect = {r_modal_box_.x + 12, r_modal_box_.y + 60,
                                r_modal_box_.w - 24, 42};
            } else if (modal_ == ModalKind::ConfirmOverwrite) {
                message_text = "Replace existing \"" + basename_of(overwrite_target_) +
                    "\"?\nThe existing file will be overwritten.";
                message_rect = {r_modal_box_.x + 12, r_modal_box_.y + 60,
                                r_modal_box_.w - 24, 42};
            }
            if (fw::copy_text_on_right_click(dpy, win_, e, message_rect, message_text,
                    [this]() { modal_copy_notice_ = "copied to clipboard"; invalidate(); })) return true;
        }
        if (e.button == Button1) handle_modal_click(x, y);
        return true;
    }

    // Copy operation status/toast without intercepting view chips.
    const ui::Rect status_copy_rect{10, r_status_.y,
        std::max(0, r_view_chips_[0].x - 16), r_status_.h};
    const std::string status_copy_text = ops_.running_count > 0 ? ops_.status_msg : toast_msg_;
    if (fw::copy_text_on_right_click(dpy, win_, e, status_copy_rect,
            status_copy_text, [this]() { toast_msg_ = "copied to clipboard"; invalidate(); })) return true;

    // 2. Back / Forward mouse side buttons
    if (e.button == 8) { go_back(); return true; }
    if (e.button == 9) { go_forward(); return true; }

    // 3. Scroll wheel
    if (e.button == Button4 || e.button == Button5) {
        if (editing_path_ && path_input_.rect().contains(x, y)) return path_input_.handle_xevent(dpy, win_, (XEvent&)e);
        if (search_input_.rect().contains(x, y)) return search_input_.handle_xevent(dpy, win_, (XEvent&)e);
        if ((e.state & ControlMask) && r_content_.contains(x, y)) {
            int sizes[] = {32, 48, 64, 96};
            if (e.button == Button4) {
                for (int s : sizes) if (s > cur().prefs.icon_size) { cur().prefs.icon_size = s; break; }
            } else {
                for (int i = 3; i >= 0; i--) if (sizes[i] < cur().prefs.icon_size) { cur().prefs.icon_size = sizes[i]; break; }
            }
            save_tab_prefs(); layout_rects(); invalidate();
            return true;
        }
        if (r_sidebar_.contains(x, y)) {
            int max_sb = std::max(0, (int)sidebar_items_.size() * 32 - r_sidebar_.h + 24);
            side_scroll_y_ = std::clamp(side_scroll_y_ + (e.button == Button4 ? -32 : 32), 0, max_sb);
            layout_rects(); invalidate();
            return true;
        }
        if (r_content_.contains(x, y) || r_scrollbar_.contains(x, y)) {
            cur().scroll_y = std::clamp(cur().scroll_y + (e.button == Button4 ? -48 : 48), 0, max_scroll());
            layout_rects(); invalidate();
            return true;
        }
        return true;
    }

    // 4. InputBoxes focus/unfocus
    if (editing_path_) {
        if (path_input_.rect().contains(x, y)) {
            search_input_.set_focused(false);
            return path_input_.handle_xevent(dpy, win_, (XEvent&)e);
        }
        editing_path_ = false;
        path_input_.set_focused(false);
    }
    if (search_input_.rect().contains(x, y)) {
        if (is_picker()) picker_name_input_.set_focused(false);
        return search_input_.handle_xevent(dpy, win_, (XEvent&)e);
    }
    search_input_.set_focused(false);

    if (is_picker() && r_picker_bar_.contains(x, y)) {
        if (picker_.mode == PickerMode::SaveFile && picker_name_input_.rect().contains(x, y)) {
            return picker_name_input_.handle_xevent(dpy, win_, (XEvent&)e);
        }
        picker_name_input_.set_focused(false);
        if (e.button == Button1) {
            if (r_pick_cancel_.contains(x, y)) { cancel_picker(); return true; }
            if (r_pick_ok_.contains(x, y)) { accept_picker(); return true; }
            if (!r_pick_filter_.empty() && r_pick_filter_.contains(x, y)) {
                open_picker_filter_menu(e.x_root, e.y_root);
                return true;
            }
        }
        return true;
    }
    if (is_picker()) picker_name_input_.set_focused(false);

    // 5. Tab bar
    if (r_tab_bar_.contains(x, y)) {
        if (e.button == Button1 && r_new_tab_.contains(x, y)) { new_tab(); return true; }
        for (int i = 0; i < (int)tabs_.size(); i++) {
            if (r_tabs_[(size_t)i].contains(x, y)) {
                if (e.button == Button2) { close_tab(i); return true; }
                if (e.button == Button3) { open_tab_context_menu(i, e.x_root, e.y_root); return true; }
                if (e.button == Button1) {
                    if (r_tab_closes_[(size_t)i].contains(x, y)) { close_tab(i); return true; }
                    switch_tab(i);
                    tab_dragging_ = true;
                    drag_tab_idx_ = i;
                    tab_drag_start_x_ = x;
                    return true;
                }
            }
        }
        return true;
    }

    // 6. Toolbar
    if (r_toolbar_.contains(x, y) && e.button == Button1) {
        if (r_back_.contains(x, y))       { go_back(); return true; }
        if (r_fwd_.contains(x, y))        { go_forward(); return true; }
        if (r_up_.contains(x, y))         { go_up(); return true; }
        if (r_refresh_.contains(x, y))    { reload_current_dir(); return true; }
        if (r_new_folder_.contains(x, y)) { start_new_folder(); return true; }
        if (r_view_btn_.contains(x, y))   { ctx_.open_at(e.x_root, e.y_root, build_view_submenu()); return true; }
        if (r_sort_btn_.contains(x, y))   { ctx_.open_at(e.x_root, e.y_root, build_sort_submenu()); return true; }
        if (r_hidden_btn_.contains(x, y)) {
            cur().prefs.show_hidden = !cur().prefs.show_hidden;
            save_tab_prefs(); reload_current_dir();
            return true;
        }
        if (r_term_btn_.contains(x, y)) {
            open_terminal_in(cur().in_archive ? parent_path(cur().archive_path) : cur().path);
            return true;
        }
        if (r_path_bar_.contains(x, y)) {
            for (const auto& cr : r_crumbs_) {
                if (cr.r.contains(x, y)) { navigate_to(cr.full_path, true); return true; }
            }
            if (!cur().in_archive) {
                editing_path_ = true;
                path_input_.set_text(cur().path, true);
                path_input_.select_all();
                path_input_.set_focused(true);
                invalidate();
            }
            return true;
        }
        return true;
    }

    // 7. Archive banner
    if (cur().in_archive && r_arch_banner_.contains(x, y) && e.button == Button1) {
        std::string arch = cur().archive_path;
        std::string dest = parent_path(arch);
        if (r_arch_back_.contains(x, y)) { navigate_to(dest, true); return true; }
        if (r_arch_ext_all_.contains(x, y)) {
            ops_.extract_7z(arch, dest, true, [this](bool, const std::string&) { invalidate(); });
            return true;
        }
        if (r_arch_ext_sel_.contains(x, y)) {
            auto sel = selected_entries();
            if (!sel.empty()) {
                std::vector<std::string> rels;
                for (const auto* s : sel) rels.push_back(s->archive_rel);
                ops_.extract_7z_entries(arch, rels, join_path(dest, archive_stem(basename_of(arch))),
                                        [this](bool, const std::string&) { invalidate(); });
            }
            return true;
        }
        return true;
    }

    // 8. Sidebar
    if (r_sidebar_.contains(x, y)) {
        for (int i = 0; i < (int)sidebar_items_.size(); i++) {
            if (r_side_items_[(size_t)i].contains(x, y)) {
                if (e.button == Button1) navigate_to(sidebar_items_[(size_t)i].path, true);
                else if (e.button == Button2) new_tab(sidebar_items_[(size_t)i].path);
                else if (e.button == Button3) open_sidebar_context_menu(i, e.x_root, e.y_root);
                return true;
            }
        }
        return true;
    }

    // 9. Status bar quick view chips
    if (r_status_.contains(x, y) && e.button == Button1) {
        for (int i = 0; i < 4; i++) {
            if (r_view_chips_[i].contains(x, y)) {
                cur().prefs.view = (ViewMode)i;
                cur().scroll_y = 0;
                save_tab_prefs(); layout_rects(); invalidate();
                return true;
            }
        }
        return true;
    }

    // 10. Scrollbar
    if (r_scrollbar_.contains(x, y) && e.button == Button1 && !r_sb_thumb_.empty()) {
        if (r_sb_thumb_.contains(x, y)) {
            sb_dragging_ = true;
            sb_drag_off_ = y - r_sb_thumb_.y;
        } else {
            int top = (cur().prefs.view == ViewMode::List ? r_content_.y + LIST_HDR_H : r_content_.y);
            int view_h = std::max(1, r_content_.h - (cur().prefs.view == ViewMode::List ? LIST_HDR_H : 0));
            double ratio = std::clamp((double)(y - top) / view_h, 0.0, 1.0);
            cur().scroll_y = (int)(ratio * max_scroll());
            layout_rects(); invalidate();
        }
        return true;
    }

    // 11. List Header sort click
    if (cur().prefs.view == ViewMode::List && r_list_hdr_.contains(x, y) && e.button == Button1) {
        SortBy want = cur().prefs.sort_by;
        if (r_col_name_.contains(x, y)) want = SortBy::Name;
        else if (r_col_size_.contains(x, y)) want = SortBy::Size;
        else if (r_col_date_.contains(x, y)) want = SortBy::Modified;
        else if (r_col_type_.contains(x, y)) want = SortBy::Type;
        if (cur().prefs.sort_by == want) cur().prefs.sort_asc = !cur().prefs.sort_asc;
        else { cur().prefs.sort_by = want; cur().prefs.sort_asc = true; }
        sort_entries(cur().all_entries, cur().prefs.sort_by, cur().prefs.sort_asc, cur().prefs.folders_first);
        save_tab_prefs(); apply_filter(); invalidate();
        return true;
    }

    // 12. Content Area items & marquee
    if (r_content_.contains(x, y)) {
        int hit = item_at_point(x, y);
        bool ctrl  = (e.state & ControlMask) != 0;
        bool shift = (e.state & ShiftMask) != 0;

        if (e.button == Button2 && hit >= 0 && cur().visible_entries[(size_t)hit].is_dir && !cur().in_archive) {
            new_tab(cur().visible_entries[(size_t)hit].full_path);
            return true;
        }
        if (e.button == Button3 && !cur().load_error.empty()) {
            if (fw::copy_text_on_right_click(dpy, win_, e, r_content_,
                    cur().load_error, [this]() { toast_msg_ = "copied to clipboard"; invalidate(); })) return true;
        }
        if (e.button == Button3) {
            if (hit >= 0) {
                if (!cur().visible_entries[(size_t)hit].selected) select_single(hit, false);
                open_item_context_menu(e.x_root, e.y_root);
            } else {
                clear_selection();
                invalidate();
                open_empty_context_menu(e.x_root, e.y_root);
            }
            return true;
        }
        if (e.button == Button1) {
            bool single_only = (is_picker() && picker_.mode == PickerMode::OpenFile);
            if (single_only) { ctrl = false; shift = false; }
            if (hit >= 0) {
                if (is_picker() && picker_.mode == PickerMode::SaveFile &&
                    !cur().visible_entries[(size_t)hit].is_dir) {
                    picker_name_input_.set_text(cur().visible_entries[(size_t)hit].name, true);
                }
                drag_was_mod_ = (ctrl || shift);
                if (shift && cur().anchor_idx >= 0) {
                    if (!cur().visible_entries[(size_t)hit].selected) {
                        clear_selection();
                        int a = std::min(cur().anchor_idx, hit);
                        int b = std::max(cur().anchor_idx, hit);
                        for (int i = a; i <= b; i++) cur().visible_entries[(size_t)i].selected = true;
                        cur().focus_idx = hit;
                    }
                    if (!cur().in_archive) {
                        drag_cand_ = true; drag_press_idx_ = hit; drag_x0_ = x; drag_y0_ = y;
                    }
                } else if (ctrl) {
                    bool was_sel = cur().visible_entries[(size_t)hit].selected;
                    if (!was_sel) {
                        cur().visible_entries[(size_t)hit].selected = true;
                        cur().focus_idx = hit;
                        cur().anchor_idx = hit;
                        drag_ctrl_toggle_ = false;
                    } else {
                        drag_ctrl_toggle_ = true;
                    }
                    if (!cur().in_archive) {
                        drag_cand_ = true; drag_press_idx_ = hit; drag_x0_ = x; drag_y0_ = y;
                    }
                } else {
                    bool was_sel = cur().visible_entries[(size_t)hit].selected;
                    size_t sel_cnt = selected_entries().size();
                    if (std::getenv("XLIGHT_DND_DEBUG")) {
                        std::fprintf(stderr, "[dnd] press hit=%d was_sel=%d sel_cnt=%zu\n", hit, was_sel ? 1 : 0, sel_cnt);
                    }
                    if (sel_cnt <= 1 && hit == last_click_idx_ && (e.time - last_click_ms_) < 380) {
                        last_click_idx_ = -1;
                        activate_item(hit);
                        return true;
                    }
                    if (!was_sel) select_single(hit, false);
                    last_click_idx_ = hit;
                    last_click_ms_ = e.time;
                    if (!cur().in_archive) {
                        drag_cand_ = true; drag_press_idx_ = hit; drag_x0_ = x; drag_y0_ = y;
                    }
                }
                invalidate();
            } else {
                if (!ctrl) clear_selection();
                marquee_active_ = true;
                mq_x0_ = mq_x1_ = x;
                mq_y0_ = mq_y1_ = y;
                invalidate();
            }
            return true;
        }
    }
    return true;
}

inline void ExplorerWindow::clear_drop_hover() {
    if (drop_tab_ != -1 || drop_side_ != -1 || drop_item_ != -1) {
        drop_tab_ = drop_side_ = drop_item_ = -1;
        invalidate();
    }
}

inline void ExplorerWindow::update_internal_drop_hover(int x, int y) {
    int nt = -1, ns = -1, ni = -1;
    if (r_tab_bar_.contains(x, y)) {
        for (int i = 0; i < (int)tabs_.size(); i++) {
            if (i != active_tab_ && !tabs_[(size_t)i].in_archive && r_tabs_[(size_t)i].contains(x, y)) {
                nt = i; break;
            }
        }
    } else if (r_sidebar_.contains(x, y)) {
        for (int i = 0; i < (int)sidebar_items_.size(); i++) {
            if (r_side_items_[(size_t)i].contains(x, y)) { ns = i; break; }
        }
    } else if (r_content_.contains(x, y)) {
        int hit = item_at_point(x, y);
        if (hit >= 0 && cur().visible_entries[(size_t)hit].is_dir &&
            !cur().visible_entries[(size_t)hit].selected) {
            ni = hit;
        }
    }
    if (nt != drop_tab_ || ns != drop_side_ || ni != drop_item_) {
        drop_tab_ = nt; drop_side_ = ns; drop_item_ = ni;
        invalidate();
    }
}

inline void ExplorerWindow::perform_drop_to_target(const std::vector<std::string>& paths, bool move_op,
                                                    int d_tab, int d_side, int d_item) {
    if (paths.empty()) return;
    std::string dest;
    if (d_tab >= 0 && d_tab < (int)tabs_.size() && !tabs_[(size_t)d_tab].in_archive) {
        dest = tabs_[(size_t)d_tab].path;
    } else if (d_side >= 0 && d_side < (int)sidebar_items_.size()) {
        if (sidebar_items_[(size_t)d_side].kind == SidebarItem::Kind::Trash) {
            ops_.move_to_trash(paths, [this](bool, const std::string&) { reload_current_dir(); });
            return;
        }
        dest = sidebar_items_[(size_t)d_side].path;
    } else if (d_item >= 0 && d_item < (int)cur().visible_entries.size() &&
               cur().visible_entries[(size_t)d_item].is_dir) {
        dest = cur().visible_entries[(size_t)d_item].full_path;
    } else if (!cur().in_archive) {
        dest = cur().path;
    }
    if (dest.empty()) return;
    ops_.copy_or_move(paths, dest, move_op, [this](bool, const std::string&) {
        reload_current_dir();
    });
}

inline bool ExplorerWindow::handle_motion(XMotionEvent& e) {
    Display* dpy = wm().dpy;
    int x = e.x, y = e.y;

    if (modal_ != ModalKind::NoModal) {
        if (modal_ == ModalKind::Compress7z) {
            if (comp_name_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
            if (comp_pass_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
        } else if (modal_ == ModalKind::AuthPrompt) {
            if (auth_pass_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
        } else if (modal_ == ModalKind::NewFolder || modal_ == ModalKind::NewFile || modal_ == ModalKind::Rename) {
            if (modal_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
        }
        return true;
    }

    if (editing_path_ && path_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
    if (search_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
    if (is_picker() && picker_.mode == PickerMode::SaveFile &&
        picker_name_input_.handle_xevent(dpy, win_, (XEvent&)e)) return true;
    if (drag_cand_) {
        if (std::abs(x - drag_x0_) + std::abs(y - drag_y0_) > 6) {
            drag_cand_ = false;
            drag_ctrl_toggle_ = false;
            drag_was_mod_ = false;
            auto paths = selected_paths();
            if (!paths.empty()) {
                drag_cur_x_ = x;
                drag_cur_y_ = y;
                dnd_.begin_drag(dpy, win_, paths, (e.state & ControlMask) != 0, e.time);
                if (!dnd_.is_dragging()) {
                    invalidate();
                    return true;
                }
            } else {
                return true;
            }
        }
        if (!dnd_.is_dragging()) return true;
    }

    if (dnd_.is_dragging()) {
        bool inside_self = (x >= 0 && y >= 0 && x < w_ && y < h_);
        bool was_inside = (drag_cur_x_ >= 0 && drag_cur_y_ >= 0 && drag_cur_x_ < w_ && drag_cur_y_ < h_);
        drag_cur_x_ = x;
        drag_cur_y_ = y;
        dnd_.update_external_hover(dpy, wm().root, win_, e.x_root, e.y_root,
                                   inside_self, e.time, (e.state & ControlMask) != 0);
        if (inside_self) update_internal_drop_hover(x, y);
        else clear_drop_hover();
        if (inside_self || was_inside) invalidate();
        return true;
    }

    if (tab_dragging_ && drag_tab_idx_ >= 0) {
        for (int i = 0; i < (int)r_tabs_.size(); i++) {
            if (i != drag_tab_idx_ && r_tabs_[(size_t)i].contains(x, r_tab_bar_.y + 10)) {
                std::swap(tabs_[(size_t)i], tabs_[(size_t)drag_tab_idx_]);
                drag_tab_idx_ = i;
                active_tab_ = i;
                layout_rects(); invalidate();
                break;
            }
        }
        return true;
    }

    if (sb_dragging_) {
        int top = (cur().prefs.view == ViewMode::List ? r_content_.y + LIST_HDR_H : r_content_.y);
        int view_h = std::max(1, r_content_.h - (cur().prefs.view == ViewMode::List ? LIST_HDR_H : 0));
        int avail = std::max(1, view_h - r_sb_thumb_.h);
        double ratio = std::clamp((double)(y - sb_drag_off_ - top) / avail, 0.0, 1.0);
        cur().scroll_y = (int)(ratio * max_scroll());
        layout_rects(); invalidate();
        return true;
    }

    if (marquee_active_) {
        mq_x1_ = std::clamp(x, r_content_.x, r_content_.x + r_content_.w);
        mq_y1_ = std::clamp(y, r_content_.y, r_content_.y + r_content_.h);
        ui::Rect mq{std::min(mq_x0_, mq_x1_), std::min(mq_y0_, mq_y1_),
                    std::abs(mq_x1_ - mq_x0_), std::abs(mq_y1_ - mq_y0_)};
        for (int i = 0; i < (int)r_items_.size(); i++) {
            cur().visible_entries[(size_t)i].selected = r_items_[(size_t)i].intersects(mq);
        }
        invalidate();
        return true;
    }

    int nhov = item_at_point(x, y);
    int nside = -1;
    if (r_sidebar_.contains(x, y)) {
        for (int i = 0; i < (int)sidebar_items_.size(); i++) {
            if (r_side_items_[(size_t)i].contains(x, y)) { nside = i; break; }
        }
    }
    if (nhov != cur().hover_idx || nside != side_hover_) {
        cur().hover_idx = nhov;
        side_hover_ = nside;
        invalidate();
    }
    return true;
}

inline bool ExplorerWindow::handle_button_release(XButtonEvent& e) {
    Display* dpy = wm().dpy;
    if (dnd_.is_dragging()) {
        bool inside_self = (e.x >= 0 && e.y >= 0 && e.x < w_ && e.y < h_);
        bool copy_op = (e.state & ControlMask) != 0;
        if (inside_self) update_internal_drop_hover(e.x, e.y);
        if (dnd_.finish_drag(dpy, win_, inside_self, e.time)) {
            if (drop_tab_ >= 0 || drop_side_ >= 0 || drop_item_ >= 0) {
                perform_drop_to_target(dnd_.source_paths(), !copy_op, drop_tab_, drop_side_, drop_item_);
            }
        }
        clear_drop_hover();
        invalidate();
        return true;
    }
    if (drag_cand_) {
        drag_cand_ = false;
        if (drag_press_idx_ >= 0 && drag_press_idx_ < (int)cur().visible_entries.size()) {
            if (drag_ctrl_toggle_) {
                cur().visible_entries[(size_t)drag_press_idx_].selected = false;
                invalidate();
            } else if (!drag_was_mod_ && !(e.state & ControlMask) && !(e.state & ShiftMask)) {
                select_single(drag_press_idx_, false);
            }
        }
        drag_ctrl_toggle_ = false;
        drag_was_mod_ = false;
        drag_press_idx_ = -1;
    }
    if (modal_ != ModalKind::NoModal) {
        if (modal_ == ModalKind::Compress7z) {
            comp_name_input_.handle_xevent(dpy, win_, (XEvent&)e);
            comp_pass_input_.handle_xevent(dpy, win_, (XEvent&)e);
        } else if (modal_ == ModalKind::AuthPrompt) {
            auth_pass_input_.handle_xevent(dpy, win_, (XEvent&)e);
        } else if (modal_ == ModalKind::NewFolder || modal_ == ModalKind::NewFile || modal_ == ModalKind::Rename) {
            modal_input_.handle_xevent(dpy, win_, (XEvent&)e);
        }
        return true;
    }
    path_input_.handle_xevent(dpy, win_, (XEvent&)e);
    search_input_.handle_xevent(dpy, win_, (XEvent&)e);
    if (is_picker() && picker_.mode == PickerMode::SaveFile) {
        picker_name_input_.handle_xevent(dpy, win_, (XEvent&)e);
    }
    tab_dragging_ = false;
    drag_tab_idx_ = -1;
    sb_dragging_ = false;
    if (marquee_active_) {
        marquee_active_ = false;
        invalidate();
    }
    return true;
}

inline std::string fit_ellipsis(cairo_t* cr, std::string s, double maxw) {
    if (maxw <= 8) return "";
    cairo_text_extents_t te{};
    cairo_text_extents(cr, s.c_str(), &te);
    if (te.x_advance <= maxw) return s;
    while (!s.empty()) {
        do { s.pop_back(); } while (!s.empty() && (s.back() & 0xC0) == 0x80);
        std::string t = s + "\xE2\x80\xA6";
        cairo_text_extents(cr, t.c_str(), &te);
        if (te.x_advance <= maxw) return t;
    }
    return "";
}

inline void ExplorerWindow::draw_entry_icon(cairo_t* cr, const FileEntry& fe, double x, double y, double sz) {
    fw::Cairo c(cr);
    if (fe.is_dir) {
        ui::Color tab_col = fe.is_hidden ? ui::Color::hex(0x4E6891) : ui::Color::hex(0x4A7FD4);
        ui::Color body_col = fe.is_hidden ? ui::Color::hex(0x5E7AA6) : theme::accent;
        c.fill_rounded_rect(x + sz * 0.08, y + sz * 0.16, sz * 0.42, sz * 0.24, sz * 0.07, tab_col);
        c.fill_rounded_rect(x + sz * 0.08, y + sz * 0.26, sz * 0.84, sz * 0.60, sz * 0.10, body_col);
        c.line(x + sz * 0.14, y + sz * 0.36, x + sz * 0.86, y + sz * 0.36, 1.0, ui::Color::hex(0x9BC0FF), 0.35);
    } else if (fe.is_archive) {
        c.fill_stroke_rounded_rect(x + sz * 0.16, y + sz * 0.12, sz * 0.68, sz * 0.78, sz * 0.09,
                                   ui::Color::hex(0x2B241A), ui::Color::hex(0xD99B38), 1.3);
        c.fill_rounded_rect(x + sz * 0.22, y + sz * 0.46, sz * 0.56, sz * 0.30, 3.0, ui::Color::hex(0xD99B38));
        c.text_centered({(int)(x + sz * 0.18), (int)(y + sz * 0.46), (int)(sz * 0.64), (int)(sz * 0.30)},
                        "7Z", std::max(7.5, sz * 0.24), ui::Color::hex(0x161410), true);
    } else {
        ui::Color accent_col = ui::Color::hex(0x6D758C);
        if (is_image_ext(fe.ext)) accent_col = ui::Color::hex(0x47B881);
        else if (is_video_ext(fe.ext)) accent_col = ui::Color::hex(0xC964CF);
        else if (fe.ext == "pdf") accent_col = ui::Color::hex(0xE5484D);
        else if (fe.is_exec) accent_col = ui::Color::hex(0x4FB87C);
        else if (is_text_ext(fe.ext)) accent_col = ui::Color::hex(0x5B8DEF);

        c.fill_stroke_rounded_rect(x + sz * 0.18, y + sz * 0.10, sz * 0.64, sz * 0.80, sz * 0.08,
                                   ui::Color::hex(0x222530), accent_col, 1.2);
        c.fill_rect(x + sz * 0.28, y + sz * 0.34, sz * 0.44, std::max(1.5, sz * 0.07), accent_col, 0.75);
        c.fill_rect(x + sz * 0.28, y + sz * 0.48, sz * 0.32, std::max(1.5, sz * 0.06), theme::text_inactive, 0.55);
        if (!fe.ext.empty() && sz >= 24) {
            std::string badge = fe.ext.substr(0, 4);
            for (char& ch : badge) ch = (char)std::toupper((unsigned char)ch);
            c.text_centered({(int)(x + sz * 0.18), (int)(y + sz * 0.58), (int)(sz * 0.64), (int)(sz * 0.28)},
                            badge, std::max(6.5, sz * 0.19), accent_col, true);
        }
    }

    if (fe.is_symlink) {
        double bs = std::max(8.0, sz * 0.30);
        c.fill_circle(x + sz - bs * 0.45, y + sz - bs * 0.45, bs * 0.45, ui::Color::hex(0x161820));
        c.stroke_circle(x + sz - bs * 0.45, y + sz - bs * 0.45, bs * 0.45, 1.0, theme::accent);
    }
}

inline void ExplorerWindow::draw_all(cairo_t* cr) {
    fw::Cairo c(cr);
    c.fill_rect(0, 0, w_, h_, theme::frame_bg);
    if (tabs_.empty()) return;

    if (!is_picker()) draw_tab_bar(cr);
    draw_toolbar(cr);
    if (r_sidebar_.w > 0) draw_sidebar(cr);
    draw_content(cr);
    draw_status_bar(cr);
    if (is_picker()) draw_picker_bar(cr);
    if (modal_ != ModalKind::NoModal) draw_modal(cr);
    if (dnd_.is_dragging() && drag_cur_x_ >= 0 && drag_cur_y_ >= 0 &&
        drag_cur_x_ < w_ && drag_cur_y_ < h_) {
        std::string pill = std::to_string(dnd_.source_paths().size()) +
                           (dnd_.source_paths().size() == 1 ? " item" : " items");
        int px = std::clamp(drag_cur_x_ + 14, 4, std::max(4, w_ - 96));
        int py = std::clamp(drag_cur_y_ + 14, 4, std::max(4, h_ - 30));
        c.fill_stroke_rounded_rect(px, py, 84, 24, 6.0, ui::Color::hex(0x232B3E), theme::accent, 1.2);
        c.text_centered({px, py, 84, 24}, pill, 11.0, ui::Color::hex(0xFFFFFF), true);
    }
}

inline void ExplorerWindow::draw_tab_bar(cairo_t* cr) {
    fw::Cairo c(cr);
    c.fill_rect(r_tab_bar_.x, r_tab_bar_.y, r_tab_bar_.w, r_tab_bar_.h, ui::Color::hex(0x101116));
    c.line(0, TAB_H - 0.5, w_, TAB_H - 0.5, 1.0, ui::Color::hex(0x272A34));

    for (int i = 0; i < (int)tabs_.size(); i++) {
        const auto& tr = r_tabs_[(size_t)i];
        bool act = (i == active_tab_);
        c.fill_rounded_rect(tr.x, tr.y, tr.w, tr.h + 4, 6.0,
                            act ? ui::Color::hex(0x1D202A) : ui::Color::hex(0x15171E));
        if (i == drop_tab_) {
            c.stroke_rounded_rect(tr.x + 1, tr.y + 1, tr.w - 2, tr.h, 6.0, 1.6, theme::accent);
        }
        if (act) {
            c.fill_rect(tr.x + 8, tr.y + tr.h - 2, tr.w - 16, 2, theme::accent);
        }

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                               act ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 11.5);
        std::string ttl = fit_ellipsis(cr, tabs_[(size_t)i].title(), std::max(20, tr.w - 34));
        c.text(tr.x + 10, tr.y + 19, ttl, 11.5,
               act ? theme::text_active : theme::text_inactive, act);

        const auto& crb = r_tab_closes_[(size_t)i];
        double cx = crb.x + crb.w / 2.0, cy = crb.y + crb.h / 2.0;
        c.line(cx - 3.5, cy - 3.5, cx + 3.5, cy + 3.5, 1.3, theme::text_inactive, 0.85, CAIRO_LINE_CAP_ROUND);
        c.line(cx + 3.5, cy - 3.5, cx - 3.5, cy + 3.5, 1.3, theme::text_inactive, 0.85, CAIRO_LINE_CAP_ROUND);
    }

    c.fill_rounded_rect(r_new_tab_.x, r_new_tab_.y, r_new_tab_.w, r_new_tab_.h, 5.0, ui::Color::hex(0x1C1E27));
    double nx = r_new_tab_.x + r_new_tab_.w / 2.0, ny = r_new_tab_.y + r_new_tab_.h / 2.0;
    c.line(nx - 4.5, ny, nx + 4.5, ny, 1.6, theme::text_active, 0.9, CAIRO_LINE_CAP_ROUND);
    c.line(nx, ny - 4.5, nx, ny + 4.5, 1.6, theme::text_active, 0.9, CAIRO_LINE_CAP_ROUND);
}


enum class ExplorerGlyph {
    Back, Forward, Up, Refresh, NewFolder, Grid, Sort, Eye, Terminal,
    Folder, Trash, Pin, Drive, ChevronUp, ChevronDown
};

inline void draw_explorer_glyph(cairo_t* cr, const ui::Rect& r, ExplorerGlyph glyph,
                                const ui::Color& color, double alpha = 1.0) {
    fw::Cairo c(cr);
    const double cx = r.x + r.w * 0.5, cy = r.y + r.h * 0.5;
    const double u = std::min(r.w, r.h) / 20.0;
    auto line = [&](double x1, double y1, double x2, double y2, double width = 1.65) {
        c.line(cx + x1 * u, cy + y1 * u, cx + x2 * u, cy + y2 * u,
               width * u, color, alpha, CAIRO_LINE_CAP_ROUND);
    };
    switch (glyph) {
        case ExplorerGlyph::Back:
            line(5, 0, -4, 0); line(-4, 0, 2, -6); line(-4, 0, 2, 6); break;
        case ExplorerGlyph::Forward:
            line(-5, 0, 4, 0); line(4, 0, -2, -6); line(4, 0, -2, 6); break;
        case ExplorerGlyph::Up:
            line(0, 5, 0, -5); line(0, -5, -6, 1); line(0, -5, 6, 1); break;
        case ExplorerGlyph::Refresh:
            c.stroke_arc(cx, cy, 6.0 * u, -0.78 * M_PI, 0.72 * M_PI,
                         1.7 * u, color, alpha, CAIRO_LINE_CAP_ROUND);
            line(5.0, -4.5, 6.0, 1.0); line(5.0, -4.5, -0.5, -4.0); break;
        case ExplorerGlyph::NewFolder:
            c.fill_rounded_rect(cx - 7*u, cy - 4*u, 14*u, 10*u, 1.8*u, color, alpha * 0.16);
            c.stroke_rounded_rect(cx - 7*u, cy - 4*u, 14*u, 10*u, 1.8*u, 1.35*u, color, alpha);
            line(-2.5, 1, 2.5, 1, 1.4); line(0, -1.5, 0, 3.5, 1.4); break;
        case ExplorerGlyph::Grid:
            for (int yy = 0; yy < 2; ++yy) for (int xx = 0; xx < 2; ++xx)
                c.fill_rounded_rect(cx + (-6.0 + xx * 8.0) * u, cy + (-6.0 + yy * 8.0) * u,
                                    5*u, 5*u, 1.0*u, color, alpha);
            break;
        case ExplorerGlyph::Sort:
            line(-6, -5, 6, -5); line(-6, 0, 3, 0); line(-6, 5, 0, 5);
            line(5, -1, 5, 6); line(5, 6, 2.5, 3.5); line(5, 6, 7.5, 3.5); break;
        case ExplorerGlyph::Eye:
            c.stroke_arc(cx, cy, 6.0*u, 0.18*M_PI, 0.82*M_PI, 1.4*u, color, alpha, CAIRO_LINE_CAP_ROUND);
            c.stroke_arc(cx, cy, 6.0*u, 1.18*M_PI, 1.82*M_PI, 1.4*u, color, alpha, CAIRO_LINE_CAP_ROUND);
            c.stroke_circle(cx, cy, 2.0*u, 1.3*u, color, alpha); break;
        case ExplorerGlyph::Terminal:
            line(-6, -4, -2, 0); line(-2, 0, -6, 4); line(0, 4, 6, 4, 1.5); break;
        case ExplorerGlyph::Folder:
            line(-7, -3, -2, -3); line(-2, -3, 0, -1); line(0, -1, 7, -1);
            line(7, -1, 6, 6); line(6, 6, -7, 6); line(-7, 6, -7, -3);
            line(-7, -3, -7, -5); line(-7, -5, -2, -5); line(-2, -5, 0, -3); break;
        case ExplorerGlyph::Trash:
            line(-5, -4, 5, -4); line(-2, -6, 2, -6); line(-4, -3, -3, 6);
            line(4, -3, 3, 6); line(-3, 6, 3, 6); line(-1.5, -1, -1, 4, 1.1);
            line(1.5, -1, 1, 4, 1.1); break;
        case ExplorerGlyph::Pin:
            line(-4, -5, 4, -5); line(-3, -5, -2, 1); line(3, -5, 2, 1);
            line(-2, 1, 2, 1); line(0, 1, 0, 7); break;
        case ExplorerGlyph::Drive:
            c.stroke_rounded_rect(cx - 7*u, cy - 5*u, 14*u, 10*u, 2*u, 1.35*u, color, alpha);
            line(-5, 1, 5, 1, 1.1); c.fill_circle(cx + 4*u, cy - 2*u, 0.9*u, color, alpha); break;
        case ExplorerGlyph::ChevronUp:
            line(-4, 2, 0, -2); line(0, -2, 4, 2); break;
        case ExplorerGlyph::ChevronDown:
            line(-4, -2, 0, 2); line(0, 2, 4, -2); break;
    }
}

inline void ExplorerWindow::draw_toolbar(cairo_t* cr) {
    fw::Cairo c(cr);
    c.fill_rect(r_toolbar_.x, r_toolbar_.y, r_toolbar_.w, r_toolbar_.h, ui::Color::hex(0x181A22));
    c.line(0, r_toolbar_.y + r_toolbar_.h - 0.5, w_, r_toolbar_.y + r_toolbar_.h - 0.5,
           1.0, ui::Color::hex(0x272A34));

    auto draw_btn = [&](const ui::Rect& r, ExplorerGlyph glyph, bool en = true, bool active = false) {
        c.fill_stroke_rounded_rect(r.x, r.y, r.w, r.h, 6.0,
                                   active ? ui::Color::hex(0x26354E) : ui::Color::hex(0x202530),
                                   active ? theme::accent : ui::Color::hex(0x303746), 1.0);
        draw_explorer_glyph(cr, r, glyph,
                            en ? theme::text_active : ui::Color::hex(0x626979),
                            en ? 0.96 : 0.55);
    };

    draw_btn(r_back_, ExplorerGlyph::Back, cur().can_back());
    draw_btn(r_fwd_, ExplorerGlyph::Forward, cur().can_fwd());
    draw_btn(r_up_, ExplorerGlyph::Up, cur().can_up());
    draw_btn(r_refresh_, ExplorerGlyph::Refresh, true);

    if (editing_path_) {
        path_input_.draw(cr);
    } else {
        c.fill_stroke_rounded_rect(r_path_bar_.x, r_path_bar_.y, r_path_bar_.w, r_path_bar_.h, 6.0,
                                   ui::Color::hex(0x101218), ui::Color::hex(0x2D313E), 1.0);
        if (cur().in_archive) {
            std::string lbl = "7Z: " + basename_of(cur().archive_path) +
                              (cur().archive_subpath.empty() ? "" : ("/" + cur().archive_subpath));
            c.text(r_path_bar_.x + 10, r_path_bar_.y + 18,
                   fit_ellipsis(cr, lbl, r_path_bar_.w - 20), 12.0, ui::Color::hex(0xE8B45A), true);
        } else {
            for (size_t i = 0; i < r_crumbs_.size(); i++) {
                const auto& crb = r_crumbs_[i];
                c.fill_rounded_rect(crb.r.x, crb.r.y, crb.r.w, crb.r.h, 4.0, ui::Color::hex(0x1C1F29));
                c.text_centered(crb.r, crb.label, 11.5, theme::text_active);
                if (i + 1 < r_crumbs_.size()) {
                    c.text(crb.r.x + crb.r.w + 2, crb.r.y + 17, "/", 11.0, theme::text_inactive);
                }
            }
        }
    }

    search_input_.draw(cr);
    draw_btn(r_new_folder_, ExplorerGlyph::NewFolder, !cur().in_archive);
    draw_btn(r_view_btn_, ExplorerGlyph::Grid, true);
    draw_btn(r_sort_btn_, ExplorerGlyph::Sort, true);
    draw_btn(r_hidden_btn_, ExplorerGlyph::Eye, !cur().in_archive, cur().prefs.show_hidden);
    draw_btn(r_term_btn_, ExplorerGlyph::Terminal, true);
}

inline void ExplorerWindow::draw_sidebar(cairo_t* cr) {
    fw::Cairo c(cr);
    c.fill_rect(r_sidebar_.x, r_sidebar_.y, r_sidebar_.w, r_sidebar_.h, ui::Color::hex(0x14161D));
    c.line(r_sidebar_.w - 0.5, r_sidebar_.y, r_sidebar_.w - 0.5, r_sidebar_.y + r_sidebar_.h,
           1.0, ui::Color::hex(0x272A34));

    cairo_save(cr);
    cairo_rectangle(cr, r_sidebar_.x, r_sidebar_.y, r_sidebar_.w, r_sidebar_.h);
    cairo_clip(cr);

    for (int i = 0; i < (int)sidebar_items_.size(); i++) {
        const auto& item = sidebar_items_[(size_t)i];
        const auto& sr = r_side_items_[(size_t)i];
        bool act = (!cur().in_archive && cur().path == item.path);
        bool hov = (i == side_hover_);
        bool drp = (i == drop_side_);

        if (drp) {
            c.fill_stroke_rounded_rect(sr.x, sr.y, sr.w, sr.h, 5.0,
                                       theme::accent, theme::accent, 1.4, 0.25, 0.9);
        } else if (act || hov) {
            c.fill_rounded_rect(sr.x, sr.y, sr.w, sr.h, 5.0,
                                act ? theme::accent : ui::Color::hex(0x222531),
                                act ? 0.24 : 1.0);
        }

        ui::Color badge = ui::Color::hex(0x4F7FD6);
        ExplorerGlyph glyph = ExplorerGlyph::Folder;
        if (item.kind == SidebarItem::Kind::Trash) { badge = ui::Color::hex(0xD65D5D); glyph = ExplorerGlyph::Trash; }
        else if (item.kind == SidebarItem::Kind::Pin) { badge = ui::Color::hex(0xD99B38); glyph = ExplorerGlyph::Pin; }
        else if (item.kind == SidebarItem::Kind::Drive) { badge = ui::Color::hex(0x47B881); glyph = ExplorerGlyph::Drive; }

        c.fill_rounded_rect(sr.x + 6, sr.y + 5, 16, 16, 4.0, badge, 0.16);
        draw_explorer_glyph(cr, {sr.x + 6, sr.y + 5, 16, 16}, glyph, badge, 0.98);

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                               act ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 11.5);
        std::string lbl = fit_ellipsis(cr, item.label, sr.w - 34);
        c.text(sr.x + 28, sr.y + 17, lbl, 11.5,
               act ? ui::Color::hex(0xFFFFFF) : theme::text_active, act);

        if (item.kind == SidebarItem::Kind::Drive && item.total_bytes > 0) {
            const uint64_t used_bytes = item.total_bytes > item.free_bytes
                ? item.total_bytes - item.free_bytes : 0;
            const double used = (double)used_bytes / (double)item.total_bytes;
            const std::string capacity = human_size(used_bytes) + " / " + human_size(item.total_bytes);
            c.text(sr.x + 28, sr.y + 32, capacity, 9.0, theme::text_inactive);
            c.fill_rounded_rect(sr.x + 28, sr.y + 37, sr.w - 36, 4, 2.0, ui::Color::hex(0x252834));
            c.fill_rounded_rect(sr.x + 28, sr.y + 37, (sr.w - 36) * std::clamp(used, 0.0, 1.0), 4, 2.0,
                                used > 0.9 ? ui::Color::hex(0xE5484D) : theme::accent);
        }
    }

    cairo_restore(cr);
}

inline void ExplorerWindow::draw_content(cairo_t* cr) {
    fw::Cairo c(cr);
    const auto& t = cur();

    if (t.in_archive) {
        c.fill_rect(r_arch_banner_.x, r_arch_banner_.y, r_arch_banner_.w, r_arch_banner_.h,
                    ui::Color::hex(0x241F16));
        c.text(r_arch_banner_.x + 12, r_arch_banner_.y + 19,
               "Archive Mode (7-Zip): " + basename_of(t.archive_path),
               11.5, ui::Color::hex(0xF0C36D), true);
        c.fill_rounded_rect(r_arch_ext_sel_.x, r_arch_ext_sel_.y, r_arch_ext_sel_.w, r_arch_ext_sel_.h, 4.0,
                            ui::Color::hex(0x323746));
        c.text_centered(r_arch_ext_sel_, "Extract Sel.", 10.5, theme::text_active, true);
        c.fill_rounded_rect(r_arch_ext_all_.x, r_arch_ext_all_.y, r_arch_ext_all_.w, r_arch_ext_all_.h, 4.0,
                            theme::accent);
        c.text_centered(r_arch_ext_all_, "Extract All", 10.5, ui::Color::hex(0xFFFFFF), true);
        c.fill_rounded_rect(r_arch_back_.x, r_arch_back_.y, r_arch_back_.w, r_arch_back_.h, 4.0,
                            ui::Color::hex(0x2B2E3A));
        c.text_centered(r_arch_back_, "Exit Archive", 10.5, theme::text_active, true);
    }

    c.fill_rect(r_content_.x, r_content_.y, r_content_.w, r_content_.h, theme::frame_bg);

    if (t.prefs.view == ViewMode::List) {
        c.fill_rect(r_list_hdr_.x, r_list_hdr_.y, r_list_hdr_.w, r_list_hdr_.h, ui::Color::hex(0x181A22));
        c.line(r_list_hdr_.x, r_list_hdr_.y + r_list_hdr_.h - 0.5,
               r_list_hdr_.x + r_list_hdr_.w, r_list_hdr_.y + r_list_hdr_.h - 0.5, 1.0, ui::Color::hex(0x272A34));
        auto hdr_lbl = [&](const ui::Rect& col, const char* name, SortBy s) {
            const bool active = t.prefs.sort_by == s;
            c.text(col.x + 8, col.y + 17, name, 11.0,
                   active ? theme::text_active : theme::text_inactive, active);
            if (active) {
                const ui::Rect arrow{col.x + col.w - 17, col.y + 3, 14, 18};
                draw_explorer_glyph(cr, arrow,
                    t.prefs.sort_asc ? ExplorerGlyph::ChevronUp : ExplorerGlyph::ChevronDown,
                    theme::accent, 1.0);
            }
        };
        hdr_lbl(r_col_name_, "Name", SortBy::Name);
        hdr_lbl(r_col_size_, "Size", SortBy::Size);
        hdr_lbl(r_col_date_, "Modified", SortBy::Modified);
        hdr_lbl(r_col_type_, "Type", SortBy::Type);
    }

    int clip_y = r_content_.y + (t.prefs.view == ViewMode::List ? LIST_HDR_H : 0);
    int clip_h = std::max(0, r_content_.h - (t.prefs.view == ViewMode::List ? LIST_HDR_H : 0));
    cairo_save(cr);
    cairo_rectangle(cr, r_content_.x, clip_y, r_content_.w, clip_h);
    cairo_clip(cr);

    if (!t.load_error.empty()) {
        c.text_centered(r_content_, t.load_error, 13.0, ui::Color::hex(0xE57373));
    } else if (t.visible_entries.empty()) {
        c.text_centered(r_content_, t.in_archive ? "Loading or empty archive..." : "This folder is empty",
                        13.0, theme::text_inactive);
    } else {
        for (int i = 0; i < (int)t.visible_entries.size(); i++) {
            const auto& ir = r_items_[(size_t)i];
            if (ir.y + ir.h < clip_y || ir.y > clip_y + clip_h) continue;
            const auto& fe = t.visible_entries[(size_t)i];
            bool sel = fe.selected;
            bool hov = (i == t.hover_idx);
            bool foc = (i == t.focus_idx);

            if (i == drop_item_) {
                c.fill_stroke_rounded_rect(ir.x, ir.y, ir.w, ir.h, 5.0,
                                           theme::accent, theme::accent, 1.5, 0.24, 0.95);
            } else if (sel) {
                c.fill_stroke_rounded_rect(ir.x, ir.y, ir.w, ir.h, 5.0,
                                           theme::accent, theme::accent, 1.0, 0.28, 0.65);
            } else if (hov) {
                c.fill_rounded_rect(ir.x, ir.y, ir.w, ir.h, 5.0, ui::Color::hex(0x21242E));
            } else if (foc) {
                c.stroke_rounded_rect(ir.x, ir.y, ir.w, ir.h, 5.0, 1.0, ui::Color::hex(0x3B4254));
            }

            if (t.prefs.view == ViewMode::List) {
                draw_entry_icon(cr, fe, ir.x + 6, ir.y + 3, 20);
                cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
                cairo_set_font_size(cr, 12.0);
                std::string nm = fit_ellipsis(cr, fe.name, std::max(40, r_col_name_.w - 38));
                c.text(ir.x + 32, ir.y + 18, nm, 12.0,
                       fe.is_hidden ? theme::text_inactive : theme::text_active);
                c.text(r_col_size_.x + 8, ir.y + 18, fe.is_dir ? "-" : human_size(fe.size),
                       11.0, theme::text_inactive);
                c.text(r_col_date_.x + 8, ir.y + 18, format_time(fe.mtime), 11.0, theme::text_inactive);
                c.text(r_col_type_.x + 8, ir.y + 18, entry_type_label(fe), 11.0, theme::text_inactive);
            } else if (t.prefs.view == ViewMode::Compact) {
                draw_entry_icon(cr, fe, ir.x + 5, ir.y + 3, 18);
                cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
                cairo_set_font_size(cr, 11.5);
                std::string nm = fit_ellipsis(cr, fe.name, std::max(30, ir.w - 34));
                c.text(ir.x + 28, ir.y + 16, nm, 11.5,
                       fe.is_hidden ? theme::text_inactive : theme::text_active);
            } else {
                int isz = t.prefs.icon_size;
                double ix = ir.x + (ir.w - isz) / 2.0;
                double iy = ir.y + 6;

                SharedSurface thumb;
                if (!t.in_archive && (t.prefs.view == ViewMode::Thumbnails ||
                                      is_image_ext(fe.ext) || is_video_ext(fe.ext))) {
                    thumb = thumbs_.lookup_or_request(fe, isz);
                }
                if (thumb) {
                    int tw = cairo_image_surface_get_width(thumb.get());
                    int th = cairo_image_surface_get_height(thumb.get());
                    double tx = ir.x + (ir.w - tw) / 2.0;
                    double ty = iy + (isz - th) / 2.0;
                    c.fill_rounded_rect(tx - 2, ty - 2, tw + 4, th + 4, 4.0, ui::Color::hex(0x1E212B));
                    cairo_save(cr);
                    cairo_set_source_surface(cr, thumb.get(), std::round(tx), std::round(ty));
                    cairo_paint(cr);
                    cairo_restore(cr);
                } else {
                    draw_entry_icon(cr, fe, ix, iy, isz);
                }

                cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
                cairo_set_font_size(cr, 11.0);
                std::string nm = fit_ellipsis(cr, fe.name, std::max(28, ir.w - 10));
                c.text_centered({ir.x + 4, ir.y + isz + 10, ir.w - 8, 22}, nm, 11.0,
                                fe.is_hidden ? theme::text_inactive : theme::text_active);
            }
        }
    }

    if (marquee_active_) {
        int mx = std::min(mq_x0_, mq_x1_), my = std::min(mq_y0_, mq_y1_);
        int mw = std::abs(mq_x1_ - mq_x0_), mh = std::abs(mq_y1_ - mq_y0_);
        c.fill_rect(mx, my, mw, mh, theme::accent, 0.18);
        c.stroke_rect(mx + 0.5, my + 0.5, mw, mh, 1.0, theme::accent, 0.85);
    }

    cairo_restore(cr);

    // Scrollbar
    c.fill_rect(r_scrollbar_.x, r_scrollbar_.y, r_scrollbar_.w, r_scrollbar_.h, ui::Color::hex(0x14161D));
    if (!r_sb_thumb_.empty()) {
        c.fill_rounded_rect(r_sb_thumb_.x, r_sb_thumb_.y, r_sb_thumb_.w, r_sb_thumb_.h,
                            3.0, ui::Color::hex(0x3B4050));
    }
}

inline void ExplorerWindow::draw_status_bar(cairo_t* cr) {
    fw::Cairo c(cr);
    c.fill_rect(r_status_.x, r_status_.y, r_status_.w, r_status_.h, ui::Color::hex(0x181A22));
    c.line(0, r_status_.y + 0.5, w_, r_status_.y + 0.5, 1.0, ui::Color::hex(0x272A34));

    auto sel = selected_entries();
    std::ostringstream st;
    st << cur().visible_entries.size() << " items";
    if (!sel.empty()) {
        uint64_t bytes = 0;
        for (const auto* e : sel) if (!e->is_dir) bytes += e->size;
        st << "   |   " << sel.size() << " selected";
        if (bytes > 0) st << " (" << human_size(bytes) << ")";
    }
    if (!cur().in_archive) {
        uint64_t tot = 0, fr = 0;
        if (fs_space(cur().path, tot, fr)) st << "   |   Free: " << human_size(fr);
    }
    if (ops_.running_count > 0) st << "   |   " << ops_.status_msg;
    else if (!toast_msg_.empty()) st << "   |   " << toast_msg_;

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 11.0);
    std::string msg = fit_ellipsis(cr, st.str(), std::max(60, r_view_chips_[0].x - 20));
    c.text(10, r_status_.y + 17, msg, 11.0,
           ops_.running_count > 0 ? theme::accent : theme::text_inactive);

    const char* vnames[4] = {"List", "Grid", "Thumb", "Cmp"};
    for (int i = 0; i < 4; i++) {
        bool act = ((int)cur().prefs.view == i);
        c.fill_rounded_rect(r_view_chips_[i].x, r_view_chips_[i].y,
                            r_view_chips_[i].w, r_view_chips_[i].h, 4.0,
                            act ? theme::accent : ui::Color::hex(0x232632), act ? 0.28 : 1.0);
        c.text_centered(r_view_chips_[i], vnames[i], 10.0,
                        act ? ui::Color::hex(0xFFFFFF) : theme::text_inactive, act);
    }
}

inline void ExplorerWindow::draw_picker_bar(cairo_t* cr) {
    fw::Cairo c(cr);
    c.fill_rect(r_picker_bar_.x, r_picker_bar_.y, r_picker_bar_.w, r_picker_bar_.h, ui::Color::hex(0x14161D));
    c.line(0, r_picker_bar_.y + 0.5, w_, r_picker_bar_.y + 0.5, 1.0, ui::Color::hex(0x2B3040));

    if (picker_.mode == PickerMode::SaveFile) {
        c.text(12, r_picker_bar_.y + 26, "Name:", 11.5, theme::text_inactive, true);
        picker_name_input_.draw(cr);
    } else {
        std::string info;
        auto sel = selected_entries();
        if (picker_.mode == PickerMode::SelectFolder) {
            std::string dir = cur().path;
            for (const auto* e : sel) if (e->is_dir) { dir = e->full_path; break; }
            info = "Folder: " + dir;
        } else if (sel.empty()) {
            info = (picker_.mode == PickerMode::OpenMultiple) ? "Select one or more files" : "Select a file";
        } else if (sel.size() == 1) {
            info = "Selected: " + sel[0]->name;
        } else {
            info = std::to_string(sel.size()) + " files selected";
        }
        int max_w = (r_pick_filter_.w > 0 ? r_pick_filter_.x : r_pick_cancel_.x) - 24;
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 11.5);
        c.text(12, r_picker_bar_.y + 26, fit_ellipsis(cr, info, std::max(40, max_w)),
               11.5, theme::text_active);
    }

    if (!r_pick_filter_.empty()) {
        std::string flbl = (picker_filter_idx_ >= 0 && picker_filter_idx_ < (int)picker_.filters.size())
                           ? picker_.filters[(size_t)picker_filter_idx_].label
                           : "All Files (*)";
        c.fill_stroke_rounded_rect(r_pick_filter_.x, r_pick_filter_.y, r_pick_filter_.w, r_pick_filter_.h,
                                   6.0, ui::Color::hex(0x21242E), ui::Color::hex(0x323746));
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 11.0);
        c.text(r_pick_filter_.x + 10, r_pick_filter_.y + 18,
               fit_ellipsis(cr, flbl, r_pick_filter_.w - 28), 11.0, theme::text_active);
         draw_explorer_glyph(cr, {r_pick_filter_.x + r_pick_filter_.w - 22, r_pick_filter_.y + 4, 16, 16},
                             ExplorerGlyph::ChevronDown, theme::text_inactive, 0.9);
    }

    c.fill_stroke_rounded_rect(r_pick_cancel_.x, r_pick_cancel_.y, r_pick_cancel_.w, r_pick_cancel_.h,
                               6.0, ui::Color::hex(0x252834), ui::Color::hex(0x35394A));
    c.text_centered(r_pick_cancel_, "Cancel", 11.5, theme::text_active);

    std::string ok_lbl = picker_.accept_label;
    if (ok_lbl == "gtk-open") ok_lbl = "Open";
    else if (ok_lbl == "gtk-save") ok_lbl = "Save";
    else if (ok_lbl == "gtk-save-as") ok_lbl = "Save As";
    else if (ok_lbl == "gtk-ok") ok_lbl = "OK";
    else if (ok_lbl == "gtk-apply") ok_lbl = "Apply";
    else if (ok_lbl == "gtk-add") ok_lbl = "Add";
    else if (ok_lbl == "gtk-yes") ok_lbl = "Yes";
    else if (ok_lbl == "gtk-directory") ok_lbl = "Select";
    else if (ok_lbl.rfind("gtk-", 0) == 0) ok_lbl.clear();
    else {
        // Strip any accelerator mnemonics (e.g. "_Open" -> "Open")
        std::string clean;
        clean.reserve(ok_lbl.size());
        for (size_t i = 0; i < ok_lbl.size(); ++i) {
            if (ok_lbl[i] == '_') {
                if (i + 1 < ok_lbl.size() && ok_lbl[i + 1] == '_') {
                    clean.push_back('_');
                    ++i;
                }
                continue;
            }
            clean.push_back(ok_lbl[i]);
        }
        ok_lbl = std::move(clean);
    }
    if (ok_lbl.empty()) {
        if (picker_.mode == PickerMode::SaveFile || picker_.mode == PickerMode::SaveFiles) ok_lbl = "Save";
        else if (picker_.mode == PickerMode::SelectFolder) ok_lbl = "Select";
        else ok_lbl = "Open";
    }
    c.fill_rounded_rect(r_pick_ok_.x, r_pick_ok_.y, r_pick_ok_.w, r_pick_ok_.h, 6.0, theme::accent);
    c.text_centered(r_pick_ok_, ok_lbl, 11.5, ui::Color::hex(0xFFFFFF), true);
}

inline void ExplorerWindow::draw_modal(cairo_t* cr) {
    fw::Cairo c(cr);
    c.fill_rect(0, 0, w_, h_, ui::Color::hex(0x000000), 0.52);
    c.fill_stroke_rounded_rect(r_modal_box_.x, r_modal_box_.y, r_modal_box_.w, r_modal_box_.h, 10.0,
                               ui::Color::hex(0x1B1D26), ui::Color::hex(0x3A3F50), 1.2);
    c.text(r_modal_box_.x + 18, r_modal_box_.y + 30, modal_title_, 14.0, theme::text_active, true);

    if (modal_ == ModalKind::NewFolder || modal_ == ModalKind::NewFile || modal_ == ModalKind::Rename) {
        modal_input_.draw(cr);
    } else if (modal_ == ModalKind::Compress7z) {
        c.text(r_modal_box_.x + 18, r_modal_box_.y + 49, "Archive Name", 11.0, theme::text_inactive);
        comp_name_input_.draw(cr);

        c.text(r_modal_box_.x + 18, r_modal_box_.y + 101, "Format", 11.0, theme::text_inactive);
        const char* fmts[4] = {"7z", "zip", "tar.gz", "tar.xz"};
        for (int i = 0; i < 4; i++) {
            bool act = (comp_format_ == fmts[i]);
            c.fill_stroke_rounded_rect(r_fmt_chips_[i].x, r_fmt_chips_[i].y, r_fmt_chips_[i].w, r_fmt_chips_[i].h,
                                       5.0, act ? ui::Color::hex(0x283854) : ui::Color::hex(0x222530),
                                       act ? theme::accent : ui::Color::hex(0x343846));
            c.text_centered(r_fmt_chips_[i], fmts[i], 11.0, act ? ui::Color::hex(0xFFFFFF) : theme::text_active, act);
        }

        c.text(r_modal_box_.x + 18, r_modal_box_.y + 149, "Compression Level", 11.0, theme::text_inactive);
        const char* lnames[5] = {"Store", "Fast", "Normal", "Max", "Ultra"};
        const int lvls[5] = {0, 1, 5, 7, 9};
        for (int i = 0; i < 5; i++) {
            bool act = (comp_level_ == lvls[i]);
            c.fill_stroke_rounded_rect(r_lvl_chips_[i].x, r_lvl_chips_[i].y, r_lvl_chips_[i].w, r_lvl_chips_[i].h,
                                       5.0, act ? ui::Color::hex(0x283854) : ui::Color::hex(0x222530),
                                       act ? theme::accent : ui::Color::hex(0x343846));
            c.text_centered(r_lvl_chips_[i], lnames[i], 10.5, act ? ui::Color::hex(0xFFFFFF) : theme::text_active, act);
        }

        c.text(r_modal_box_.x + 18, r_modal_box_.y + 199, "Password (optional)", 11.0, theme::text_inactive);
        comp_pass_input_.draw(cr);

        c.fill_stroke_rounded_rect(r_enc_hdr_chk_.x, r_enc_hdr_chk_.y + 3, 15, 15, 3.0,
                                   comp_enc_hdr_ ? theme::accent : ui::Color::hex(0x161820),
                                   theme::border_inactive);
        c.text(r_enc_hdr_chk_.x + 22, r_enc_hdr_chk_.y + 15, "Encrypt filenames (7z only)", 11.0, theme::text_active);
    } else if (modal_ == ModalKind::ConfirmDelete) {        std::string msg = "Permanently delete " + std::to_string(del_targets_.size()) +
                          (del_targets_.size() == 1 ? (" \"" + basename_of(del_targets_[0]) + "\"?") : " selected items?");
        c.text(r_modal_box_.x + 18, r_modal_box_.y + 68,
               fit_ellipsis(cr, modal_copy_notice_.empty() ? msg : modal_copy_notice_,
                            r_modal_box_.w - 36), 12.0, theme::text_active);
        c.text(r_modal_box_.x + 18, r_modal_box_.y + 90, "This cannot be undone.", 11.0, ui::Color::hex(0xE57373));
    } else if (modal_ == ModalKind::ConfirmOverwrite) {
        std::string msg = "Replace existing \"" + basename_of(overwrite_target_) + "\"?";
        c.text(r_modal_box_.x + 18, r_modal_box_.y + 68,
               fit_ellipsis(cr, modal_copy_notice_.empty() ? msg : modal_copy_notice_,
                            r_modal_box_.w - 36), 12.0, theme::text_active);
        c.text(r_modal_box_.x + 18, r_modal_box_.y + 90, "The existing file will be overwritten.",
               11.0, ui::Color::hex(0xE5B567));
    } else if (modal_ == ModalKind::AuthPrompt) {
        std::string sub = auth_error_msg_.empty() ? ("Action: " + auth_action_desc_) : auth_error_msg_;
        ui::Color sub_col = auth_error_msg_.empty() ? theme::text_inactive : ui::Color::hex(0xE57373);
        c.text(r_modal_box_.x + 18, r_modal_box_.y + 50,
               fit_ellipsis(cr, modal_copy_notice_.empty() ? sub : modal_copy_notice_,
                            r_modal_box_.w - 36), 11.0,
               modal_copy_notice_.empty() ? sub_col : theme::text_inactive);

        std::string pw_lbl = auth_use_sudo_
            ? ("Sudo password for " + current_username())
            : "Root password (su)";
        c.text(r_modal_box_.x + 18, r_modal_box_.y + 77, pw_lbl, 11.0, theme::text_active);
        auth_pass_input_.draw(cr);
    }

    c.fill_rounded_rect(r_modal_cancel_.x, r_modal_cancel_.y, r_modal_cancel_.w, r_modal_cancel_.h,
                        6.0, ui::Color::hex(0x272A36));
    c.text_centered(r_modal_cancel_, "Cancel", 11.5, theme::text_active);

    ui::Color ok_col = (modal_ == ModalKind::ConfirmDelete || modal_ == ModalKind::ConfirmOverwrite)
                           ? ui::Color::hex(0xD64545) : theme::accent;
    const char* ok_lbl = (modal_ == ModalKind::ConfirmDelete) ? "Delete" :
                         (modal_ == ModalKind::ConfirmOverwrite) ? "Replace" :
                         (modal_ == ModalKind::Compress7z) ? "Compress" :
                         (modal_ == ModalKind::AuthPrompt) ? "Authenticate" : "OK";
    c.fill_rounded_rect(r_modal_ok_.x, r_modal_ok_.y, r_modal_ok_.w, r_modal_ok_.h, 6.0, ok_col);
    c.text_centered(r_modal_ok_, ok_lbl, 11.5, ui::Color::hex(0xFFFFFF), true);
}

// ------------------------------------------------------------------ Multi-window Manager
class ExplorerManager {
    std::vector<std::unique_ptr<ExplorerWindow>> windows_;
    bool closing_all_ = false;

    void prune_closed() {
        windows_.erase(
            std::remove_if(windows_.begin(), windows_.end(),
                           [](const std::unique_ptr<ExplorerWindow>& w) { return !w || !w->is_open(); }),
            windows_.end());
    }

public:
    void open_new(const std::string& path = "") {
        if (closing_all_) return;
        prune_closed();
        auto w = std::make_unique<ExplorerWindow>();
        if (w->open(path)) windows_.push_back(std::move(w));
    }

    ExplorerWindow* open_picker(const PickerRequest& req, ExplorerWindow::PickerCallback cb) {
        if (closing_all_) return nullptr;
        prune_closed();
        auto w = std::make_unique<ExplorerWindow>();
        ExplorerWindow* raw = w.get();
        if (w->open_picker(req, std::move(cb))) {
            windows_.push_back(std::move(w));
            return raw;
        }
        return nullptr;
    }

    void cancel_picker_window(ExplorerWindow* target) {
        // Do not call into a window while iterating windows_: closing its
        // context popup can invoke restore_wm_focus(), which calls back into
        // this manager and may prune the vector.
        ExplorerWindow* found = nullptr;
        for (const auto& w : windows_) {
            if (w && w.get() == target) {
                found = w.get();
                break;
            }
        }
        if (found) found->cancel_picker_external();
        prune_closed();
    }

    bool owns_window(Window win) const {
        if (!win) return false;
        for (const auto& w : windows_) if (w && w->owns_window(win)) return true;
        return false;
    }

    bool handle_xevent(XEvent& ev) {
        prune_closed();
        const Window target = ev.xany.window;

        // Picker completion callbacks can open the next queued picker from
        // inside ExplorerWindow::handle_xevent(). Resolve the owning object
        // first, then invoke it after the vector iteration has ended so a
        // windows_ reallocation cannot invalidate an active iterator.
        ExplorerWindow* target_window = nullptr;
        for (const auto& w : windows_) {
            if (w && w->owns_window(target)) {
                target_window = w.get();
                break;
            }
        }
        return target_window ? target_window->handle_xevent(ev) : false;
    }
    void open_or_select_in_existing(const std::string& target, bool open_props = false) {
        prune_closed();
        if (windows_.empty()) {
            open_new(target);
            if (open_props && !windows_.empty()) windows_.front()->open_or_select_tab(target, true);
        } else {
            windows_.front()->open_or_select_tab(target, open_props);
        }
    }
    bool has_open() {
        prune_closed();
        return !windows_.empty();
    }

    Window active_window() {
        prune_closed();
        return windows_.empty() ? 0 : windows_.front()->window();
    }

    void close_all() {
        // Shutdown is terminal for this manager. Move ownership out before
        // closing windows so focus callbacks cannot invalidate this iteration
        // or accidentally enqueue another picker during teardown.
        closing_all_ = true;
        auto closing = std::move(windows_);
        windows_.clear();
        for (auto& w : closing) if (w) w->close();
    }
};

inline ExplorerManager& explorer_mgr() {
    static ExplorerManager mgr;
    return mgr;
}

} // namespace xfiles