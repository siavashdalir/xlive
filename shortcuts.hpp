// shortcuts.hpp - Unified keyboard, XF86 media/hardware, and extra mouse button shortcut manager.
// Persists user bindings in ~/.config/xlight/shortcuts.json and supports tap-only modifiers
// (e.g., Super_L/R tap for Start Menu, Alt+Right-Shift tap for language switch) without breaking combos.
#pragma once
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/XF86keysym.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "gpu_launcher.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

namespace shortcuts {

enum class TriggerKind { Empty, Key, Mouse };

struct Trigger {
    TriggerKind kind = TriggerKind::Empty;
    unsigned int mods = 0;   // ControlMask | Mod1Mask | ShiftMask | Mod4Mask
    KeySym ks = NoSymbol;     // retained for display and legacy config migration
    unsigned int button = 0; // X11 button number (1..32)
    unsigned int keycode = 0; // physical X11 keycode; matching is layout-independent

    bool empty() const { return kind == TriggerKind::Empty; }
    bool operator==(const Trigger& o) const {
        if (kind != o.kind) return false;
        if (kind == TriggerKind::Empty) return true;
        if (kind == TriggerKind::Key) {
            if (keycode && o.keycode) return mods == o.mods && keycode == o.keycode;
            return mods == o.mods && ks == o.ks;
        }
        return mods == o.mods && button == o.button;
    }
};

enum class ActionId {
    ToggleStartMenu = 0,
    OpenSettings,
    ShowDesktop,
    RunLauncher,
    LockScreen,
    ScreenshotFull,
    ScreenshotArea,
    ReloadWM,
    QuitWM,

    SwitchWindows,
    CloseWindow,
    MaximizeWindow,
    MinimizeWindow,
    SnapLeft,
    SnapRight,
    ToggleFullscreen,

    SwitchLanguage,

    VolumeUp,
    VolumeDown,
    VolumeMute,
    MicMute,
    MediaPlayPause,
    MediaNext,
    MediaPrev,
    MediaStop,
    BrightnessUp,
    BrightnessDown,

    LaunchTerminal,
    LaunchFiles,
    LaunchBrowser,
    LaunchCalculator,

    CustomCommand
};

struct ShortcutEntry {
    std::string id;
    std::string category;
    std::string name;
    ActionId action = ActionId::CustomCommand;
    Trigger primary{};
    Trigger secondary{};
    bool has_command = false;
    std::string command;
    bool is_custom = false;
};

inline unsigned int normalize_mods(unsigned int state) {
    return state & (ControlMask | Mod1Mask | ShiftMask | Mod4Mask);
}

inline KeySym normalize_keysym(KeySym ks) {
    if (ks == XK_ISO_Left_Tab) return XK_Tab;
    if (ks == XK_KP_Enter) return XK_Return;
    if (ks >= XK_A && ks <= XK_Z) return ks - XK_A + XK_a;
    return ks;
}

inline bool is_modifier_keysym(KeySym ks);

inline bool valid_x11_keycode(unsigned int kc) {
    return kc > 0 && kc <= 255;
}

inline KeySym keycode_to_sym(Display* dpy, unsigned int kc) {
    if (!dpy || !valid_x11_keycode(kc)) return NoSymbol;
    XKeyEvent fake{};
    fake.display = dpy;
    fake.keycode = kc;
    fake.state = 0;
    return normalize_keysym(XLookupKeysym(&fake, 0));
}

inline KeySym modifier_keysym_for_keycode(Display* dpy, unsigned int kc) {
    if (!dpy || !valid_x11_keycode(kc)) return NoSymbol;
    const KeyCode x_keycode = static_cast<KeyCode>(kc);
    for (unsigned int group = 0; group < 4; ++group) {
        for (unsigned int level = 0; level < 8; ++level) {
            const KeySym candidate = XkbKeycodeToKeysym(dpy, x_keycode, group, level);
            if (is_modifier_keysym(candidate)) return candidate;
        }
    }
    return NoSymbol;
}

// Standard XKB physical key names for the US-QWERTY positions used by
// Xlight's built-in defaults. This fallback is important for single-layout
// Persian maps, whose letter keys may contain no Latin KeySyms at any level.
inline const char* standard_xkb_key_name(KeySym ks) {
    switch (normalize_keysym(ks)) {
    case XK_q: return "AD01"; case XK_w: return "AD02";
    case XK_e: return "AD03"; case XK_r: return "AD04";
    case XK_t: return "AD05"; case XK_y: return "AD06";
    case XK_u: return "AD07"; case XK_i: return "AD08";
    case XK_o: return "AD09"; case XK_p: return "AD10";
    case XK_a: return "AC01"; case XK_s: return "AC02";
    case XK_d: return "AC03"; case XK_f: return "AC04";
    case XK_g: return "AC05"; case XK_h: return "AC06";
    case XK_j: return "AC07"; case XK_k: return "AC08";
    case XK_l: return "AC09";
    case XK_z: return "AB01"; case XK_x: return "AB02";
    case XK_c: return "AB03"; case XK_v: return "AB04";
    case XK_b: return "AB05"; case XK_n: return "AB06";
    case XK_m: return "AB07";
    case XK_Escape: return "ESC";
    case XK_Tab: return "TAB";
    case XK_Return: return "RTRN";
    case XK_BackSpace: return "BKSP";
    case XK_space: return "SPCE";
    case XK_Shift_L: return "LFSH";
    case XK_Shift_R: return "RTSH";
    case XK_Control_L: return "LCTL";
    case XK_Control_R: return "RCTL";
    case XK_Alt_L: return "LALT";
    case XK_Alt_R: return "RALT";
    case XK_Super_L: return "LWIN";
    case XK_Super_R: return "RWIN";
    case XK_Up: return "UP";
    case XK_Down: return "DOWN";
    case XK_Left: return "LEFT";
    case XK_Right: return "RGHT";
    case XK_Print: return "PRSC";
    case XK_F1: return "FK01"; case XK_F2: return "FK02";
    case XK_F3: return "FK03"; case XK_F4: return "FK04";
    case XK_F5: return "FK05"; case XK_F6: return "FK06";
    case XK_F7: return "FK07"; case XK_F8: return "FK08";
    case XK_F9: return "FK09"; case XK_F10: return "FK10";
    case XK_F11: return "FK11"; case XK_F12: return "FK12";
    default: return nullptr;
    }
}

inline KeyCode resolve_keycode_by_xkb_name(Display* dpy, const char* wanted_name) {
    if (!dpy || !wanted_name) return 0;
    struct NameCache {
        Display* display = nullptr;
        std::vector<std::pair<std::string, KeyCode>> keys;
    };
    static NameCache cache;
    if (cache.display != dpy) {
        cache.display = dpy;
        cache.keys.clear();
        XkbDescPtr xkb = XkbGetMap(dpy, 0, XkbUseCoreKbd);
        if (xkb) {
            if (XkbGetNames(dpy, XkbKeyNamesMask, xkb) == Success &&
                xkb->names && xkb->names->keys) {
                for (int code = xkb->min_key_code; code <= xkb->max_key_code; ++code) {
                    const char* name = xkb->names->keys[code].name;
                    if (name[0]) cache.keys.emplace_back(std::string(name, 4), static_cast<KeyCode>(code));
                }
            }
            XkbFreeKeyboard(xkb, 0, True);
        }
    }
    for (const auto& entry : cache.keys) {
        if (entry.first == wanted_name) return entry.second;
    }
    return 0;
}

// Resolve symbolic defaults across all XKB groups/levels. For example, the
// English S binding still resolves to the physical S key while Persian is active.
inline KeyCode resolve_keycode_for_keysym(Display* dpy, KeySym wanted) {
    if (!dpy || wanted == NoSymbol) return 0;
    wanted = normalize_keysym(wanted);
    int min_code = 0, max_code = 0;
    XDisplayKeycodes(dpy, &min_code, &max_code);
    for (int code = min_code; code <= max_code; ++code) {
        for (unsigned int group = 0; group < 4; ++group) {
            for (unsigned int level = 0; level < 8; ++level) {
                const KeySym candidate = normalize_keysym(
                    XkbKeycodeToKeysym(dpy, static_cast<KeyCode>(code), group, level));
                if (candidate == wanted) return static_cast<KeyCode>(code);
            }
        }
    }
    if (const char* physical_name = standard_xkb_key_name(wanted)) {
        if (KeyCode physical_code = resolve_keycode_by_xkb_name(dpy, physical_name))
            return physical_code;
    }
    return XKeysymToKeycode(dpy, wanted);
}

inline bool is_modifier_keysym(KeySym ks) {
    switch (ks) {
    case XK_Super_L: case XK_Super_R:
    case XK_Alt_L:   case XK_Alt_R:
    case XK_Meta_L:  case XK_Meta_R:
    case XK_Shift_L: case XK_Shift_R:
    case XK_Control_L: case XK_Control_R:
    case XK_Caps_Lock:
        return true;
    default:
        return false;
    }
}

inline unsigned int modifier_bit_for_keysym(KeySym ks) {
    switch (ks) {
    case XK_Super_L: case XK_Super_R: return Mod4Mask;
    case XK_Alt_L:   case XK_Alt_R:
    case XK_Meta_L:  case XK_Meta_R:  return Mod1Mask;
    case XK_Shift_L: case XK_Shift_R: return ShiftMask;
    case XK_Control_L: case XK_Control_R: return ControlMask;
    default: return 0;
    }
}

inline bool is_unsafe_mouse_trigger(const Trigger& t) {
    // Prevent locking out bare Left or Right mouse click globally
    return t.kind == TriggerKind::Mouse && t.mods == 0 && (t.button == Button1 || t.button == Button3);
}

inline std::string mods_to_str(unsigned int mods) {
    std::string s;
    if (mods & Mod4Mask)    s += "Super+";
    if (mods & ControlMask) s += "Ctrl+";
    if (mods & Mod1Mask)    s += "Alt+";
    if (mods & ShiftMask)   s += "Shift+";
    return s;
}

inline std::string pretty_keysym(KeySym ks) {
    switch (ks) {
    case XK_Super_L: return "Super";
    case XK_Super_R: return "Super (R)";
    case XK_Alt_L:   return "Alt";
    case XK_Alt_R:   return "Alt (R)";
    case XK_Shift_L: return "Shift";
    case XK_Shift_R: return "Shift (R)";
    case XK_Control_L: return "Ctrl";
    case XK_Control_R: return "Ctrl (R)";
    case XK_Return:  return "Enter";
    case XK_Escape:  return "Esc";
    case XK_BackSpace: return "BackSpace";
    case XK_space:   return "Space";
    case XK_Tab:     return "Tab";
    case XK_Print:   return "Print";
    case XK_Delete:  return "Del";
    case XK_Prior:   return "PgUp";
    case XK_Next:    return "PgDn";
#ifdef XF86XK_AudioRaiseVolume
    case XF86XK_AudioRaiseVolume: return "Vol Up";
#endif
#ifdef XF86XK_AudioLowerVolume
    case XF86XK_AudioLowerVolume: return "Vol Down";
#endif
#ifdef XF86XK_AudioMute
    case XF86XK_AudioMute:        return "Mute";
#endif
#ifdef XF86XK_AudioMicMute
    case XF86XK_AudioMicMute:     return "Mic Mute";
#endif
#ifdef XF86XK_AudioPlay
    case XF86XK_AudioPlay:        return "Play/Pause";
#endif
#ifdef XF86XK_AudioPause
    case XF86XK_AudioPause:       return "Pause";
#endif
#ifdef XF86XK_AudioStop
    case XF86XK_AudioStop:        return "Stop";
#endif
#ifdef XF86XK_AudioNext
    case XF86XK_AudioNext:        return "Next";
#endif
#ifdef XF86XK_AudioPrev
    case XF86XK_AudioPrev:        return "Prev";
#endif
#ifdef XF86XK_MonBrightnessUp
    case XF86XK_MonBrightnessUp:  return "Bright +";
#endif
#ifdef XF86XK_MonBrightnessDown
    case XF86XK_MonBrightnessDown:return "Bright -";
#endif
#ifdef XF86XK_Calculator
    case XF86XK_Calculator:       return "Calc";
#endif
    default: break;
    }
    if (ks >= XK_a && ks <= XK_z) return std::string(1, (char)std::toupper((int)ks));
    const char* raw = XKeysymToString(ks);
    if (!raw) return "?";
    std::string s(raw);
    if (s.rfind("XF86", 0) == 0) s = s.substr(4);
    return s;
}

inline std::string pretty_mouse_btn(unsigned int b) {
    switch (b) {
    case 1: return "Mouse Left";
    case 2: return "Mouse Mid";
    case 3: return "Mouse Right";
    case 4: return "Wheel Up";
    case 5: return "Wheel Down";
    case 6: return "Wheel Left";
    case 7: return "Wheel Right";
    case 8: return "Mouse Back";
    case 9: return "Mouse Fwd";
    default: return "Mouse B" + std::to_string(b);
    }
}

inline std::string format_trigger(const Trigger& t) {
    if (t.kind == TriggerKind::Empty) return "Unbound";
    if (t.kind == TriggerKind::Mouse) return mods_to_str(t.mods) + pretty_mouse_btn(t.button);
    if (t.ks == NoSymbol && t.keycode) return mods_to_str(t.mods) + "Keycode " + std::to_string(t.keycode);
    return mods_to_str(t.mods) + pretty_keysym(t.ks);
}

inline std::string serialize_trigger(const Trigger& t) {
    if (t.kind == TriggerKind::Empty) return "";
    std::string s = mods_to_str(t.mods);
    if (t.kind == TriggerKind::Mouse) return s + "Mouse" + std::to_string(t.button);
    if (t.keycode) return s + "Keycode" + std::to_string(t.keycode);
    const char* ks_str = XKeysymToString(t.ks);
    if (!ks_str) return "";
    return s + ks_str;
}

inline Trigger parse_trigger(const std::string& raw) {
    Trigger t;
    std::string s = sysutil::trim(raw);
    if (s.empty()) return t;

    std::vector<std::string> parts;
    std::stringstream ss(s);
    std::string tok;
    while (std::getline(ss, tok, '+')) {
        tok = sysutil::trim(tok);
        if (!tok.empty()) parts.push_back(tok);
    }
    if (parts.empty()) return t;

    for (size_t i = 0; i + 1 < parts.size(); i++) {
        std::string l = sysutil::lower_str(parts[i]);
        if (l == "super" || l == "mod4" || l == "win") t.mods |= Mod4Mask;
        else if (l == "ctrl" || l == "control") t.mods |= ControlMask;
        else if (l == "alt" || l == "mod1") t.mods |= Mod1Mask;
        else if (l == "shift") t.mods |= ShiftMask;
    }

    const std::string& last = parts.back();
    std::string llast = sysutil::lower_str(last);
    if (llast.rfind("mouse", 0) == 0 && last.size() > 5) {
        int b = std::atoi(last.c_str() + 5);
        if (b >= 1 && b <= 32) {
            t.kind = TriggerKind::Mouse;
            t.button = (unsigned int)b;
            return t;
        }
    }
    if (llast.rfind("keycode", 0) == 0 && last.size() > 7) {
        int code = std::atoi(last.c_str() + 7);
        if (code >= 1 && code <= 255) {
            t.kind = TriggerKind::Key;
            t.keycode = static_cast<KeyCode>(code);
            return t;
        }
    }
    KeySym ks = XStringToKeysym(last.c_str());
    if (ks != NoSymbol) {
        t.kind = TriggerKind::Key;
        t.ks = normalize_keysym(ks);
    }
    return t;
}

class ShortcutManager {
    std::vector<ShortcutEntry> entries;
    bool recording_ = false;

    // Modifier-only tap state (Super_L/R tap, Alt+Shift tap, etc.)
    bool tap_active = false;
    unsigned int tap_kc = 0;
    Trigger tap_trigger{};
    bool tap_used = false;

public:
    ShortcutManager() { reset_defaults(); }

    const std::vector<ShortcutEntry>& items() const { return entries; }
    std::vector<ShortcutEntry>& items_mut() { return entries; }

    void set_recording(bool r, Display* dpy, Window root) {
        recording_ = r;
        tap_active = false;
        tap_used = false;
        if (!dpy || !root) return;
        if (r) ungrab_all(dpy, root);
        else grab_all(dpy, root);
    }

    bool is_recording() const { return recording_; }

    static Trigger key_trig(unsigned int mods, KeySym ks) {
        if (ks == NoSymbol) return {};
        return {TriggerKind::Key, normalize_mods(mods), normalize_keysym(ks), 0};
    }

    static Trigger xf86_trig(const char* name) {
        KeySym ks = XStringToKeysym(name);
        if (ks == NoSymbol) return {};
        return {TriggerKind::Key, 0, normalize_keysym(ks), 0};
    }

    void reset_defaults() {
        entries.clear();
        auto add = [&](const char* id, const char* cat, const char* name, ActionId act,
                       Trigger p, Trigger s = {}, bool has_cmd = false, const char* cmd = "") {
            entries.push_back({id, cat, name, act, p, s, has_cmd, cmd ? cmd : "", false});
        };

        // System & Desktop
        add("toggle_start",   "System", "Open Start Menu",        ActionId::ToggleStartMenu,
            key_trig(0, XK_Super_L), key_trig(0, XK_Super_R));
        add("open_settings",  "System", "Open Settings",          ActionId::OpenSettings,
            key_trig(Mod4Mask, XK_i));
        add("show_desktop",   "System", "Show Desktop",           ActionId::ShowDesktop,
            key_trig(Mod4Mask, XK_d));
        add("run_launcher",   "System", "Search / Run Apps",      ActionId::RunLauncher,
            key_trig(Mod4Mask, XK_r), key_trig(Mod1Mask, XK_F2));
        add("lock_screen",    "System", "Lock Screen",            ActionId::LockScreen,
            key_trig(Mod4Mask, XK_l), {}, true,
            "xlock || i3lock || slock || loginctl lock-session");
        add("screenshot_full","System", "Screenshot (Full)",      ActionId::ScreenshotFull,
            key_trig(0, XK_Print), {}, true,
            "dir=\"${XDG_PICTURES_DIR:-$HOME/Pictures}\"; mkdir -p \"$dir\"; file=\"$dir/Screenshot-$(date +%Y%m%d-%H%M%S).png\"; "
            "if command -v flameshot >/dev/null 2>&1 && flameshot full -p \"$dir\"; then :; "
            "elif command -v spectacle >/dev/null 2>&1 && spectacle -b -n -o \"$file\"; then :; "
            "elif command -v gnome-screenshot >/dev/null 2>&1 && gnome-screenshot -f \"$file\"; then :; "
            "elif command -v xfce4-screenshooter >/dev/null 2>&1 && xfce4-screenshooter -f -s \"$file\"; then :; "
            "elif command -v scrot >/dev/null 2>&1 && scrot \"$file\"; then :; "
            "elif command -v maim >/dev/null 2>&1 && maim \"$file\"; then :; "
            "elif command -v import >/dev/null 2>&1 && import -window root \"$file\"; then :; "
            "else command -v notify-send >/dev/null 2>&1 && notify-send 'Screenshot unavailable' 'Install a supported screenshot utility.'; fi");
        add("screenshot_area","System", "Screenshot (Area)",      ActionId::ScreenshotArea,
            key_trig(Mod4Mask | ShiftMask, XK_s), {}, true,
            "flameshot gui || scrot -s || maim -s");
        add("reload_wm",      "System", "Reload Xlight WM",       ActionId::ReloadWM,
            key_trig(Mod4Mask | ShiftMask, XK_r));
        add("quit_wm",        "System", "Quit Xlight WM",         ActionId::QuitWM,
            key_trig(Mod1Mask | ShiftMask, XK_q));

        // Window Management
        add("switch_windows", "Window", "Switch Windows",         ActionId::SwitchWindows,
            key_trig(Mod1Mask, XK_Tab));
        add("close_window",   "Window", "Close Window",           ActionId::CloseWindow,
            key_trig(Mod1Mask, XK_F4), key_trig(Mod4Mask, XK_q));
        add("max_window",     "Window", "Maximize / Restore",     ActionId::MaximizeWindow,
            key_trig(Mod4Mask, XK_Up), key_trig(Mod1Mask, XK_F10));
        add("min_window",     "Window", "Minimize Window",        ActionId::MinimizeWindow,
            key_trig(Mod4Mask, XK_Down), key_trig(Mod1Mask, XK_F9));
        add("snap_left",      "Window", "Snap Window Left",       ActionId::SnapLeft,
            key_trig(Mod4Mask, XK_Left));
        add("snap_right",     "Window", "Snap Window Right",      ActionId::SnapRight,
            key_trig(Mod4Mask, XK_Right));
        add("fullscreen",     "Window", "Toggle Fullscreen",      ActionId::ToggleFullscreen,
            key_trig(0, XK_F11), key_trig(Mod4Mask, XK_f));

        // Language & Input
        add("switch_lang",    "Language", "Switch Input Language", ActionId::SwitchLanguage,
            key_trig(Mod1Mask, XK_Shift_R), key_trig(Mod4Mask, XK_space));

        // Media & Hardware
        add("vol_up",         "Media", "Volume Up",               ActionId::VolumeUp,
            xf86_trig("XF86AudioRaiseVolume"));
        add("vol_down",       "Media", "Volume Down",             ActionId::VolumeDown,
            xf86_trig("XF86AudioLowerVolume"));
        add("vol_mute",       "Media", "Mute Volume",             ActionId::VolumeMute,
            xf86_trig("XF86AudioMute"));
        add("mic_mute",       "Media", "Mute Microphone",         ActionId::MicMute,
            xf86_trig("XF86AudioMicMute"));
        add("media_play",     "Media", "Media Play / Pause",      ActionId::MediaPlayPause,
            xf86_trig("XF86AudioPlay"), xf86_trig("XF86AudioPause"));
        add("media_next",     "Media", "Media Next Track",        ActionId::MediaNext,
            xf86_trig("XF86AudioNext"));
        add("media_prev",     "Media", "Media Previous Track",    ActionId::MediaPrev,
            xf86_trig("XF86AudioPrev"));
        add("media_stop",     "Media", "Media Stop",              ActionId::MediaStop,
            xf86_trig("XF86AudioStop"));
        add("bright_up",      "Media", "Brightness Up",           ActionId::BrightnessUp,
            xf86_trig("XF86MonBrightnessUp"));
        add("bright_down",    "Media", "Brightness Down",         ActionId::BrightnessDown,
            xf86_trig("XF86MonBrightnessDown"));

        // Apps
        add("launch_term",    "Apps", "Open Terminal",            ActionId::LaunchTerminal,
            key_trig(Mod1Mask, XK_Return), key_trig(Mod4Mask, XK_Return), true,
            "x-terminal-emulator || xterm");
        add("launch_files",   "Apps", "Open File Manager",        ActionId::LaunchFiles,
            key_trig(Mod4Mask, XK_e), {}, true,
            "xlight-files");
        add("launch_browser", "Apps", "Open Web Browser",         ActionId::LaunchBrowser,
            key_trig(Mod4Mask, XK_b), {}, true,
            "xdg-open https://");
        add("launch_calc",    "Apps", "Open Calculator",          ActionId::LaunchCalculator,
            xf86_trig("XF86Calculator"), {}, true,
            "xcalc || gnome-calculator || kcalc || galculator");
    }

    int add_custom(const std::string& name, const std::string& cmd) {
        int n = 1;
        for (const auto& e : entries) if (e.is_custom) n++;
        ShortcutEntry se;
        se.id = "custom_" + std::to_string(n) + "_" + std::to_string(entries.size());
        se.category = "Custom";
        se.name = name.empty() ? ("Custom " + std::to_string(n)) : name;
        se.action = ActionId::CustomCommand;
        se.has_command = true;
        se.command = cmd;
        se.is_custom = true;
        entries.push_back(std::move(se));
        return (int)entries.size() - 1;
    }

    void remove_custom(int idx) {
        if (idx < 0 || idx >= (int)entries.size()) return;
        if (!entries[(size_t)idx].is_custom) return;
        entries.erase(entries.begin() + idx);
    }

    int find_conflict(const Trigger& t, int ignore_idx, int ignore_slot) const {
        if (t.empty()) return -1;
        for (int i = 0; i < (int)entries.size(); i++) {
            if (!(i == ignore_idx && ignore_slot == 0) && entries[(size_t)i].primary == t) return i;
            if (!(i == ignore_idx && ignore_slot == 1) && entries[(size_t)i].secondary == t) return i;
        }
        return -1;
    }

    // ---- Persistence (~/.config/xlight/shortcuts.json)
    static std::string config_path() { return sysutil::config_dir() + "/shortcuts.json"; }

    void load() {
        reset_defaults();
        std::ifstream f(config_path());
        if (!f) return;
        std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        sysutil::JsonParser p{raw};
        auto root = p.parse();
        if (root.type != sysutil::JsonVal::Obj) return;

        if (root.obj.count("shortcuts") && root.obj["shortcuts"].type == sysutil::JsonVal::Obj) {
            const auto& m = root.obj["shortcuts"].obj;
            for (auto& e : entries) {
                auto it = m.find(e.id);
                if (it == m.end() || it->second.type != sysutil::JsonVal::Obj) continue;
                const auto& o = it->second.obj;
                if (o.count("primary")) e.primary = parse_trigger(o.at("primary").str);
                if (o.count("secondary")) e.secondary = parse_trigger(o.at("secondary").str);
                if (e.has_command && o.count("command") && !o.at("command").str.empty())
                    e.command = o.at("command").str;
                if (e.id == "screenshot_full" && e.command == "scrot || flameshot full || import -window root ~/screenshot.png")
                    e.command = "dir=\"$HOME/Pictures\"; mkdir -p \"$dir\"; file=\"$dir/Screenshot-$(date +%Y%m%d-%H%M%S).png\"; "
                        "if command -v flameshot >/dev/null 2>&1 && flameshot full -p \"$dir\"; then :; "
                        "elif command -v spectacle >/dev/null 2>&1 && spectacle -b -n -o \"$file\"; then :; "
                        "elif command -v gnome-screenshot >/dev/null 2>&1 && gnome-screenshot -f \"$file\"; then :; "
                        "elif command -v xfce4-screenshooter >/dev/null 2>&1 && xfce4-screenshooter -f -s \"$file\"; then :; "
                        "elif command -v scrot >/dev/null 2>&1 && scrot \"$file\"; then :; "
                        "elif command -v maim >/dev/null 2>&1 && maim \"$file\"; then :; "
                        "elif command -v import >/dev/null 2>&1 && import -window root \"$file\"; then :; "
                        "else command -v notify-send >/dev/null 2>&1 && notify-send 'Screenshot unavailable' 'Install a supported screenshot utility.'; fi";
            }
        }
        if (root.obj.count("custom") && root.obj["custom"].type == sysutil::JsonVal::Arr) {
            for (const auto& v : root.obj["custom"].arr) {
                if (v.type != sysutil::JsonVal::Obj) continue;
                ShortcutEntry se;
                se.id = v.obj.count("id") ? v.obj.at("id").str : ("custom_" + std::to_string(entries.size()));
                se.category = "Custom";
                se.name = v.obj.count("name") ? v.obj.at("name").str : "Custom Shortcut";
                se.action = ActionId::CustomCommand;
                if (v.obj.count("primary")) se.primary = parse_trigger(v.obj.at("primary").str);
                if (v.obj.count("secondary")) se.secondary = parse_trigger(v.obj.at("secondary").str);
                se.has_command = true;
                if (v.obj.count("command")) se.command = v.obj.at("command").str;
                se.is_custom = true;
                entries.push_back(std::move(se));
            }
        }
    }

    void save() const {
        std::ofstream f(config_path());
        if (!f) return;
        f << "{\n  \"shortcuts\": {\n";
        bool first = true;
        for (const auto& e : entries) {
            if (e.is_custom) continue;
            if (!first) f << ",\n";
            first = false;
            f << "    " << sysutil::json_escape(e.id) << ": {"
              << "\"primary\": " << sysutil::json_escape(serialize_trigger(e.primary))
              << ", \"secondary\": " << sysutil::json_escape(serialize_trigger(e.secondary));
            if (e.has_command) f << ", \"command\": " << sysutil::json_escape(e.command);
            f << "}";
        }
        f << "\n  },\n  \"custom\": [\n";
        bool first_c = true;
        for (const auto& e : entries) {
            if (!e.is_custom) continue;
            if (!first_c) f << ",\n";
            first_c = false;
            f << "    {\"id\": " << sysutil::json_escape(e.id)
              << ", \"name\": " << sysutil::json_escape(e.name)
              << ", \"primary\": " << sysutil::json_escape(serialize_trigger(e.primary))
              << ", \"secondary\": " << sysutil::json_escape(serialize_trigger(e.secondary))
              << ", \"command\": " << sysutil::json_escape(e.command) << "}";
        }
        f << "\n  ]\n}\n";
    }

    // ---- X11 passive grabbing
    void ungrab_all(Display* dpy, Window root) {
        if (!dpy || !root) return;
        XUngrabKey(dpy, AnyKey, AnyModifier, root);
        XUngrabButton(dpy, AnyButton, AnyModifier, root);
        XSync(dpy, False);
    }

    void grab_all(Display* dpy, Window root) {
        if (!dpy || !root) return;
        migrate_language_switch_bindings(dpy);
        ungrab_all(dpy, root);
        if (recording_) return;

        static const unsigned int locks[4] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
        auto grab_key_trigger = [&](Trigger& t, bool also_shift) {
            if (t.kind != TriggerKind::Key) return;
            if (!t.keycode) t.keycode = resolve_keycode_for_keysym(dpy, t.ks);
            if (t.keycode && t.ks == NoSymbol) t.ks = keycode_to_sym(dpy, t.keycode);
            if (!valid_x11_keycode(t.keycode)) return;
            const int kc = static_cast<int>(t.keycode);

            for (unsigned int lk : locks) {
                XGrabKey(dpy, kc, t.mods | lk, root, False, GrabModeAsync, GrabModeAsync);
                if (also_shift && !(t.mods & ShiftMask))
                    XGrabKey(dpy, kc, t.mods | ShiftMask | lk, root, False, GrabModeAsync, GrabModeAsync);
            }

            // Modifier-only bindings remain interchangeable across left/right
            // modifier keys, while the ordinary key is tracked by its KeyCode.
            auto grab_keysym = [&](KeySym alternate) {
                if (KeyCode alternate_code = resolve_keycode_for_keysym(dpy, alternate)) {
                    for (unsigned int lk : locks)
                        XGrabKey(dpy, alternate_code, t.mods | lk, root, False,
                                 GrabModeAsync, GrabModeAsync);
                }
            };
            if (t.ks == XK_Shift_L || t.ks == XK_Shift_R)
                grab_keysym(t.ks == XK_Shift_L ? XK_Shift_R : XK_Shift_L);
            if (t.ks == XK_Alt_L || t.ks == XK_Alt_R)
                grab_keysym(t.ks == XK_Alt_L ? XK_Alt_R : XK_Alt_L);

            // Also allow Shift-before-Alt for the Alt+Shift language binding.
            if (t.mods == Mod1Mask && (t.ks == XK_Shift_L || t.ks == XK_Shift_R)) {
                for (KeySym alt : {XK_Alt_L, XK_Alt_R}) {
                    if (KeyCode alt_code = resolve_keycode_for_keysym(dpy, alt)) {
                        for (unsigned int lk : locks)
                            XGrabKey(dpy, alt_code, ShiftMask | lk, root, False,
                                     GrabModeAsync, GrabModeAsync);
                    }
                }
            }
        };

        auto grab_mouse_trigger = [&](const Trigger& t) {
            if (t.kind != TriggerKind::Mouse || t.button == 0 || is_unsafe_mouse_trigger(t)) return;
            for (unsigned int lk : locks) {
                XGrabButton(dpy, t.button, t.mods | lk, root, False,
                            ButtonPressMask | ButtonReleaseMask,
                            GrabModeAsync, GrabModeAsync, None, None);
            }
        };

        for (auto& e : entries) {
            const bool is_switch_windows = (e.action == ActionId::SwitchWindows);
            grab_key_trigger(e.primary, is_switch_windows);
            grab_key_trigger(e.secondary, is_switch_windows);
            grab_mouse_trigger(e.primary);
            grab_mouse_trigger(e.secondary);
        }
        XSync(dpy, False);
    }

    // ---- Event matching & execution
    // ---- Event matching & execution
    bool handle_key_press(Display* dpy, XKeyEvent& e) {
        if (recording_ || !valid_x11_keycode(e.keycode)) return false;
        const unsigned int mods = normalize_mods(e.state);
        KeySym ks = modifier_keysym_for_keycode(dpy, e.keycode);
        if (ks == NoSymbol) ks = keycode_to_sym(dpy, e.keycode);

        // 1. Direct non-modifier shortcut match by physical X11 keycode.
        if (!is_modifier_keysym(ks)) {
            tap_used = true;
            Trigger cur{TriggerKind::Key, mods, ks, 0, e.keycode};
            if (const ShortcutEntry* hit = find_by_trigger(cur)) {
                execute(*hit, false);
                return true;
            }
            // Allow SwitchWindows + Shift (e.g. Alt+Shift+Tab) for reverse switching.
            if (mods & ShiftMask) {
                Trigger no_shift{TriggerKind::Key, mods & ~ShiftMask, ks, 0, e.keycode};
                if (const ShortcutEntry* hit = find_by_trigger(no_shift)) {
                    if (hit->action == ActionId::SwitchWindows) {
                        execute(*hit, true);
                        return true;
                    }
                }
            }
            return false;
        }

        // 2. Modifier-only tap candidate (Super_L/R, Alt+Shift, etc.)
        Trigger matched_trig;
        if (find_modifier_tap(mods, ks, e.keycode, matched_trig)) {
            tap_active = true;
            tap_kc = e.keycode;
            tap_trigger = matched_trig;
            tap_used = false;
            return true;
        }
        if (tap_active) tap_used = true;
        return false;
    }

    bool handle_key_release(XKeyEvent& e) {
        if (recording_) return false;
        if (tap_active && e.keycode == tap_kc) {
            bool fire = !tap_used;
            Trigger trig = tap_trigger;
            tap_active = false;
            tap_kc = 0;
            tap_used = false;
            if (fire) {
                if (const ShortcutEntry* hit = find_by_trigger(trig)) {
                    execute(*hit, false);
                    return true;
                }
            }
        }
        return false;
    }

    bool handle_button_press(XButtonEvent& e) {
        if (recording_) return false;
        tap_used = true;
        Trigger cur{TriggerKind::Mouse, normalize_mods(e.state), NoSymbol, e.button};
        if (const ShortcutEntry* hit = find_by_trigger(cur)) {
            execute(*hit, false);
            return true;
        }
        return false;
    }

    void execute(const ShortcutEntry& e, bool reverse) const {
        auto& api = wm();
        switch (e.action) {
        case ActionId::ToggleStartMenu:  if (api.toggle_start_menu) api.toggle_start_menu(); break;
        case ActionId::OpenSettings:     if (api.open_settings) api.open_settings(); break;
        case ActionId::RunLauncher:      if (api.focus_launcher) api.focus_launcher(); break;
        case ActionId::ShowDesktop:      if (api.show_desktop) api.show_desktop(); break;
        case ActionId::ReloadWM:         if (api.reload_wm) api.reload_wm(); break;
        case ActionId::QuitWM:           if (api.quit_wm) api.quit_wm(); break;

        case ActionId::SwitchWindows:    if (api.start_alt_tab) api.start_alt_tab(reverse); break;
        case ActionId::CloseWindow:      if (api.close_focused) api.close_focused(); break;
        case ActionId::MaximizeWindow:   if (api.maximize_focused) api.maximize_focused(); break;
        case ActionId::MinimizeWindow:   if (api.minimize_focused) api.minimize_focused(); break;
        case ActionId::SnapLeft:         if (api.snap_focused) api.snap_focused(false); break;
        case ActionId::SnapRight:        if (api.snap_focused) api.snap_focused(true); break;
        case ActionId::ToggleFullscreen: if (api.fullscreen_focused) api.fullscreen_focused(); break;

        case ActionId::SwitchLanguage:   if (api.cycle_language) api.cycle_language(); break;

        case ActionId::VolumeUp:         if (api.step_volume) api.step_volume(5); break;
        case ActionId::VolumeDown:       if (api.step_volume) api.step_volume(-5); break;
        case ActionId::VolumeMute:       if (api.toggle_mute) api.toggle_mute(); break;
        case ActionId::MicMute:
            api.async.run(
                "if command -v wpctl >/dev/null 2>&1; then wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle; "
                "elif command -v pactl >/dev/null 2>&1; then pactl set-source-mute @DEFAULT_SOURCE@ toggle; "
                "elif command -v amixer >/dev/null 2>&1; then amixer -q sset Capture toggle; fi", nullptr);
            break;
        case ActionId::MediaPlayPause:
            api.async.run("playerctl play-pause 2>/dev/null || true", nullptr); break;
        case ActionId::MediaNext:
            api.async.run("playerctl next 2>/dev/null || true", nullptr); break;
        case ActionId::MediaPrev:
            api.async.run("playerctl previous 2>/dev/null || true", nullptr); break;
        case ActionId::MediaStop:
            api.async.run("playerctl stop 2>/dev/null || true", nullptr); break;
        case ActionId::BrightnessUp:
            api.async.run("brightnessctl set +5% 2>/dev/null || xbacklight -inc 5 2>/dev/null || true", nullptr); break;
        case ActionId::BrightnessDown:
            api.async.run("brightnessctl set 5%- 2>/dev/null || xbacklight -dec 5 2>/dev/null || true", nullptr); break;

        case ActionId::LockScreen:
        case ActionId::ScreenshotFull:
        case ActionId::ScreenshotArea:
            if (!e.command.empty() && api.spawn) api.spawn(e.command.c_str());
            break;
        case ActionId::LaunchBrowser:
            if (!e.command.empty() && api.spawn) {
                const std::string cmd = (e.command == "xdg-open https://")
                    ? xlight::graphics::launcher::wrap_argv_with_gpu_launcher({"xdg-open", "https://"})
                    : xlight::graphics::launcher::wrap_shell_command_with_gpu_launcher(e.command);
                api.spawn(cmd.c_str());
            }
            break;
        case ActionId::LaunchTerminal:
        case ActionId::LaunchCalculator:
        case ActionId::CustomCommand:
            if (!e.command.empty() && api.spawn) {
                const std::string cmd =
                    xlight::graphics::launcher::wrap_shell_command_with_gpu_launcher(e.command);
                api.spawn(cmd.c_str());
            }
            break;
        case ActionId::LaunchFiles:
            if (!api.spawn) break;
            if (e.command.empty() || e.command == "xlight-files" ||
                e.command == "xdg-open \"$HOME\"" ||
                e.command.find("xlight-files") != std::string::npos) {
                char buf[1024];
                ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
                std::string cand;
                if (n > 0) {
                    buf[n] = '\0';
                    std::string p(buf, (size_t)n);
                    size_t sl = p.find_last_of('/');
                    if (sl != std::string::npos) {
                        std::string c = p.substr(0, sl + 1) + "xlight-files";
                        if (access(c.c_str(), X_OK) == 0) cand = sysutil::shell_quote(c);
                    }
                }
                if (cand.empty()) cand = "command -v xlight-files >/dev/null 2>&1 && xlight-files || ./xlight-files";
                api.spawn(cand.c_str());
            } else {
                api.spawn(e.command.c_str());
            }
            break;
		}
    }

private:
    static bool is_ctrl_shift_language_trigger(Display* dpy, const Trigger& trigger) {
        if (trigger.kind != TriggerKind::Key) return false;

        // Recording the last modifier pressed can serialize either:
        // Ctrl+Shift_R (Ctrl first), or Shift+Ctrl_R (Shift first).
        if (trigger.mods == ControlMask) {
            if (trigger.ks == XK_Shift_L || trigger.ks == XK_Shift_R) return true;
            if (dpy && trigger.keycode) {
                const KeyCode left_shift = resolve_keycode_for_keysym(dpy, XK_Shift_L);
                const KeyCode right_shift = resolve_keycode_for_keysym(dpy, XK_Shift_R);
                if (trigger.keycode == left_shift || trigger.keycode == right_shift) return true;
            }
        }
        if (trigger.mods == ShiftMask) {
            if (trigger.ks == XK_Control_L || trigger.ks == XK_Control_R) return true;
            if (dpy && trigger.keycode) {
                const KeyCode left_control = resolve_keycode_for_keysym(dpy, XK_Control_L);
                const KeyCode right_control = resolve_keycode_for_keysym(dpy, XK_Control_R);
                if (trigger.keycode == left_control || trigger.keycode == right_control) return true;
            }
        }
        return false;
    }

    void migrate_language_switch_bindings(Display* dpy) {
        bool changed = false;
        for (auto& entry : entries) {
            if (entry.action != ActionId::SwitchLanguage) continue;

            // Alt+Right-Shift is the sole modifier-based language switch.
            // Migrate temporary Ctrl+Shift assignments even if they were saved
            // in the secondary slot or serialized as physical KeycodeNN values.
            if (is_ctrl_shift_language_trigger(dpy, entry.primary)) {
                entry.primary = key_trig(Mod1Mask, XK_Shift_R);
                changed = true;
            } else if (entry.primary == key_trig(Mod1Mask, XK_Shift_L)) {
                entry.primary = key_trig(Mod1Mask, XK_Shift_R);
                changed = true;
            }

            if (is_ctrl_shift_language_trigger(dpy, entry.secondary)) {
                entry.secondary = key_trig(Mod4Mask, XK_space);
                changed = true;
            }
        }
        if (changed) save();
    }

    const ShortcutEntry* find_by_trigger(const Trigger& t) const {
        if (t.empty()) return nullptr;
        for (const auto& e : entries) {
            if (e.primary == t || e.secondary == t) return &e;
        }
        return nullptr;
    }

    bool find_modifier_tap(unsigned int mods, KeySym ks, KeyCode event_keycode,
                           Trigger& matched) const {
        Trigger exact{TriggerKind::Key, mods, ks, 0, event_keycode};
        if (find_by_trigger(exact)) { matched = exact; return true; }

        // Treat Shift_L / Shift_R as interchangeable for Alt+Shift-style taps
        if (ks == XK_Shift_L || ks == XK_Shift_R) {
            for (KeySym sks : {XK_Shift_L, XK_Shift_R}) {
                Trigger alt_shift{TriggerKind::Key, Mod1Mask, sks, 0};
                if (find_by_trigger(alt_shift)) { matched = alt_shift; return true; }
            }
        }
        // Allow Shift-before-Alt when bound to Alt+Shift
        if (mods == ShiftMask && (ks == XK_Alt_L || ks == XK_Alt_R)) {
            for (KeySym sks : {XK_Shift_L, XK_Shift_R}) {
                Trigger alt_shift{TriggerKind::Key, Mod1Mask, sks, 0};
                if (find_by_trigger(alt_shift)) { matched = alt_shift; return true; }
            }
        }
        return false;
    }
};

inline ShortcutManager& manager() {
    static ShortcutManager mgr;
    return mgr;
}

} // namespace shortcuts
