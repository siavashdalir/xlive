// display_manager.hpp - RandR-backed monitor discovery, guarded layout changes, and brightness capabilities.
// Xlight owns the UI; this module owns the display-service state and rollback contract.
#pragma once

#include <X11/Xlib.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <chrono>
#include <dirent.h>

#if defined(HAVE_XRANDR)
#include <X11/extensions/Xrandr.h>
#endif

namespace xlight::display {

enum class DisplayStatus { Ok, Unsupported, Unavailable, Invalid, PermissionDenied, Failed, PreviewActive };
struct Result {
    DisplayStatus status = DisplayStatus::Ok;
    std::string message;
    explicit operator bool() const { return status == DisplayStatus::Ok; }
};

struct Mode {
    unsigned long id = 0;
    int width = 0, height = 0;
    double refresh_hz = 0.0;
    bool current = false;
};
struct Monitor {
    unsigned long id = 0;
    std::string connector;
    std::string identity;
    std::string label;
    bool connected = false;
    bool primary = false;
    bool active = false;
    int x = 0, y = 0, width = 0, height = 0;
    unsigned int rotation = 1;
    unsigned int supported_rotations = 1;
    std::vector<Mode> modes;
};
struct CrtcLayout {
    unsigned long crtc = 0;
    unsigned long mode = 0;
    std::vector<unsigned long> outputs;
    int x = 0, y = 0;
    unsigned int rotation = 1;
    bool primary = false;
};
struct BacklightDevice {
    std::string name;
    std::string brightness_path;
    std::string max_path;
    long current = 0, maximum = 0;
    bool writable_by_user = false;
};
struct BrightnessCapabilities {
    std::vector<BacklightDevice> internal_backlights;
    bool ddcutil_installed = false; // Installation is not proof that a monitor exposes DDC/CI.
    bool software_gamma_available = false;
};

class DisplayManager {
public:
    explicit DisplayManager(Display* display = nullptr) : dpy_(display) {}
    ~DisplayManager() {
#if defined(HAVE_XRANDR)
        restore_all_software_gamma();
        release_resources();
#endif
    }
    DisplayManager(const DisplayManager&) = delete;
    DisplayManager& operator=(const DisplayManager&) = delete;

    void set_display(Display* display) {
        if (dpy_ == display) return;
#if defined(HAVE_XRANDR)
        restore_all_software_gamma();
        release_resources();
        root_ = 0;
        event_base_ = -1;
        preview_active_ = false;
        clear_snapshot();
        gamma_original_.clear();
#endif
        dpy_ = display;
    }
    bool available() const {
#if defined(HAVE_XRANDR)
        int ev = 0, err = 0;
        return dpy_ && XRRQueryExtension(dpy_, &ev, &err);
#else
        return false;
#endif
    }

    Result refresh() {
#if !defined(HAVE_XRANDR)
        monitors_.clear();
        last_refresh_ = {DisplayStatus::Unsupported, "Xlight was built without the XRandR development library."};
        return last_refresh_;
#else
        if (!dpy_) { last_refresh_ = {DisplayStatus::Unavailable, "The X11 display connection is not available."}; return last_refresh_; }
        int event_base = 0, error_base = 0;
        if (!XRRQueryExtension(dpy_, &event_base, &error_base)) {
            last_refresh_ = {DisplayStatus::Unsupported, "The active X server does not expose the RandR extension."};
            return last_refresh_;
        }
        release_resources();
        root_ = DefaultRootWindow(dpy_);
        event_base_ = event_base;
        XRRSelectInput(dpy_, root_, RRScreenChangeNotifyMask | RRCrtcChangeNotifyMask |
                                      RROutputChangeNotifyMask | RROutputPropertyNotifyMask);
        resources_ = XRRGetScreenResourcesCurrent(dpy_, root_);
        if (!resources_) { last_refresh_ = {DisplayStatus::Failed, "RandR could not read the current screen resources."}; return last_refresh_; }
        const RROutput primary = XRRGetOutputPrimary(dpy_, root_);
        monitors_.clear();
        for (int i = 0; i < resources_->noutput; ++i) {
            XRROutputInfo* oi = XRRGetOutputInfo(dpy_, resources_, resources_->outputs[i]);
            if (!oi) continue;
            Monitor m;
            m.id = resources_->outputs[i];
            m.connector.assign(oi->name ? oi->name : "", oi->nameLen > 0 ? (size_t)oi->nameLen : 0);
            m.label = m.connector.empty() ? "Display" : m.connector;
            m.connected = oi->connection == RR_Connected;
            m.primary = m.id == primary;
            m.rotation = RR_Rotate_0;
            m.identity = read_edid_identity(m.id);
            if (m.identity.empty()) m.identity = m.connector;
            for (int j = 0; j < oi->nmode; ++j) {
                const XRRModeInfo* mi = find_mode(oi->modes[j]);
                if (!mi) continue;
                Mode mode;
                mode.id = mi->id;
                mode.width = (int)mi->width;
                mode.height = (int)mi->height;
                mode.refresh_hz = mode_refresh(*mi);
                mode.current = oi->crtc != None && mode.id == current_mode(oi->crtc);
                m.modes.push_back(mode);
            }
            if (oi->crtc != None) {
                XRRCrtcInfo* ci = XRRGetCrtcInfo(dpy_, resources_, oi->crtc);
                if (ci) {
                    m.active = ci->mode != None;
                    m.x = ci->x; m.y = ci->y;
                    m.width = (int)ci->width; m.height = (int)ci->height;
                    m.rotation = ci->rotation;
                    m.supported_rotations = ci->rotations;
                    XRRFreeCrtcInfo(ci);
                }
            }
            std::sort(m.modes.begin(), m.modes.end(), [](const Mode& a, const Mode& b) {
                if (a.width != b.width) return a.width > b.width;
                if (a.height != b.height) return a.height > b.height;
                return a.refresh_hz > b.refresh_hz;
            });
            monitors_.push_back(std::move(m));
            XRRFreeOutputInfo(oi);
        }
        last_refresh_ = {DisplayStatus::Ok, {}};
        return last_refresh_;
#endif
    }

    const std::vector<Monitor>& monitors() const { return monitors_; }
    const Result& last_refresh_result() const { return last_refresh_; }

    // Route XRandR events from the owner's existing X event loop here.
    bool handle_event(XEvent& event) {
#if defined(HAVE_XRANDR)
        if (!dpy_ || event_base_ < 0) return false;
        if (event.type == event_base_ + RRScreenChangeNotify) {
            XRRUpdateConfiguration(&event);
            refresh();
            return true;
        }
        if (event.type == event_base_ + RRNotify) {
            refresh();
            return true;
        }
#else
        (void)event;
#endif
        return false;
    }

    Result begin_preview(const std::vector<CrtcLayout>& layout, int timeout_seconds = 15) {
#if !defined(HAVE_XRANDR)
        (void)layout; (void)timeout_seconds;
        return {DisplayStatus::Unsupported, "Display layout changes require XRandR support at build time."};
#else
        if (!dpy_ || !resources_) {
            Result r = refresh();
            if (!r) return r;
        }
        if (preview_active_) return {DisplayStatus::PreviewActive, "A display change is already awaiting confirmation."};
        if (layout.empty() || timeout_seconds < 5 || timeout_seconds > 120)
            return {DisplayStatus::Invalid, "The proposed display layout or confirmation timeout is invalid."};
        Result validation = validate_layout(layout);
        if (!validation) return validation;
        if (!capture_snapshot()) return {DisplayStatus::Failed, "Could not capture the current display layout for rollback."};
        restore_all_software_gamma();

        int min_w = 0, min_h = 0, max_w = 0, max_h = 0;
        XRRGetScreenSizeRange(dpy_, root_, &min_w, &min_h, &max_w, &max_h);
        int target_w = min_w, target_h = min_h;
        for (const auto& c : layout) {
            const Mode* mode = mode_by_id(c.mode);
            if (!mode) { clear_snapshot(); return {DisplayStatus::Invalid, "A selected monitor mode is no longer available."}; }
            const bool rotated = (c.rotation & (RR_Rotate_90 | RR_Rotate_270)) != 0;
            const int w = rotated ? mode->height : mode->width;
            const int h = rotated ? mode->width : mode->height;
            target_w = std::max(target_w, c.x + w);
            target_h = std::max(target_h, c.y + h);
        }
        if (target_w > max_w || target_h > max_h) {
            clear_snapshot();
            return {DisplayStatus::Invalid, "The requested monitor arrangement exceeds the X server's screen-size limits."};
        }

        const int old_w = DisplayWidth(dpy_, DefaultScreen(dpy_));
        const int old_h = DisplayHeight(dpy_, DefaultScreen(dpy_));
        const int old_mmw = DisplayWidthMM(dpy_, DefaultScreen(dpy_));
        const int old_mmh = DisplayHeightMM(dpy_, DefaultScreen(dpy_));
        if (target_w > old_w || target_h > old_h) {
            XRRSetScreenSize(dpy_, root_, target_w, target_h,
                             std::max(1, old_mmw * target_w / std::max(1, old_w)),
                             std::max(1, old_mmh * target_h / std::max(1, old_h)));
            XSync(dpy_, False);
            refresh_resource_snapshot();
        }

        std::set<RRCrtc> changed;
        for (const auto& c : layout) {
            const int rc = set_crtc(c);
            if (rc != Success) {
                restore_snapshot();
                clear_snapshot();
                return {DisplayStatus::Failed, "The X server rejected a monitor mode or arrangement. The previous layout was restored."};
            }
            changed.insert((RRCrtc)c.crtc);
        }
        // Disable CRTCs not present in the requested layout. An empty layout is never accepted.
        for (const auto& old : snapshot_) {
            if (changed.count((RRCrtc)old.crtc)) continue;
            const int disable_rc = XRRSetCrtcConfig(dpy_, resources_, (RRCrtc)old.crtc, resources_->configTimestamp,
                                 0, 0, None, RR_Rotate_0, nullptr, 0);
            refresh_resource_snapshot();
            if (disable_rc != Success) {
                restore_snapshot();
                clear_snapshot();
                return {DisplayStatus::Failed, "The X server could not disable an unused display output. The previous layout was restored."};
            }
        }
        const int final_w = std::max(min_w, target_w);
        const int final_h = std::max(min_h, target_h);
        if (final_w != DisplayWidth(dpy_, DefaultScreen(dpy_)) || final_h != DisplayHeight(dpy_, DefaultScreen(dpy_))) {
            XRRSetScreenSize(dpy_, root_, final_w, final_h,
                             std::max(1, old_mmw * final_w / std::max(1, old_w)),
                             std::max(1, old_mmh * final_h / std::max(1, old_h)));
            XSync(dpy_, False);
            refresh_resource_snapshot();
        }
        unsigned long new_primary = 0;
        for (const auto& c : layout) if (c.primary && !c.outputs.empty()) new_primary = c.outputs.front();
        if (new_primary) XRRSetOutputPrimary(dpy_, root_, (RROutput)new_primary);
        XSync(dpy_, False);
        preview_active_ = true;
        deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds);
        pending_layout_ = layout;
        refresh();
        return {DisplayStatus::Ok, "Display changes are in preview. Keep them before the countdown expires."};
#endif
    }

    Result keep_preview() {
#if !defined(HAVE_XRANDR)
        return {DisplayStatus::Unsupported, "XRandR is unavailable."};
#else
        if (!preview_active_) return {DisplayStatus::Invalid, "There is no display preview to keep."};
        preview_active_ = false;
        deadline_ = {};
        save_layout(pending_layout_);
        clear_snapshot();
        refresh();
        return {DisplayStatus::Ok, "The display layout was confirmed and saved."};
#endif
    }

    Result revert_preview() {
#if !defined(HAVE_XRANDR)
        return {DisplayStatus::Unsupported, "XRandR is unavailable."};
#else
        if (!preview_active_) return {DisplayStatus::Invalid, "There is no display preview to revert."};
        restore_snapshot();
        preview_active_ = false;
        deadline_ = {};
        clear_snapshot();
        refresh();
        return {DisplayStatus::Ok, "The previous display layout was restored."};
#endif
    }

    // Call from the Xlight event loop. Returns true when a timeout-triggered rollback occurred.
    bool tick() {
#if defined(HAVE_XRANDR)
        if (preview_active_ && std::chrono::steady_clock::now() >= deadline_) {
            revert_preview();
            return true;
        }
#endif
        return false;
    }
    bool preview_active() const { return preview_active_; }
    int preview_seconds_remaining() const {
        if (!preview_active_) return 0;
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - std::chrono::steady_clock::now()).count();
        return std::max(0, (int)((ms + 999) / 1000));
    }
    int timeout_ms() const {
        if (!preview_active_) return -1;
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - std::chrono::steady_clock::now()).count();
        return std::max(0, (int)ms);
    }

    BrightnessCapabilities detect_brightness_capabilities() const {
        BrightnessCapabilities out;
#if defined(HAVE_XRANDR)
        if (dpy_ && resources_) {
            for (const auto& monitor : monitors_) {
                if (!monitor.active) continue;
                const RRCrtc crtc = output_crtc((RROutput)monitor.id);
                if (crtc && XRRGetCrtcGammaSize(dpy_, crtc) > 0) { out.software_gamma_available = true; break; }
            }
        }
#endif
        const char* base = "/sys/class/backlight";
        DIR* dir = opendir(base);
        if (dir) {
            while (dirent* ent = readdir(dir)) {
                if (ent->d_name[0] == '.') continue;
                BacklightDevice b;
                b.name = ent->d_name;
                const std::string root = std::string(base) + "/" + ent->d_name;
                b.brightness_path = root + "/brightness";
                b.max_path = root + "/max_brightness";
                b.current = read_integer(b.brightness_path);
                b.maximum = read_integer(b.max_path);
                b.writable_by_user = access(b.brightness_path.c_str(), W_OK) == 0;
                if (b.maximum > 0) out.internal_backlights.push_back(std::move(b));
            }
            closedir(dir);
        }
        out.ddcutil_installed = access("/usr/bin/ddcutil", X_OK) == 0 || access("/usr/local/bin/ddcutil", X_OK) == 0;
        return out;
    }

#if defined(HAVE_XRANDR)
    Result set_software_gamma(const std::string& connector, double brightness, double warmth = 0.0) {
        if (!dpy_ || !resources_) return {DisplayStatus::Unavailable, "RandR resources are not initialized."};
        if (!std::isfinite(brightness) || brightness < 0.15 || brightness > 1.0 ||
            !std::isfinite(warmth) || warmth < 0.0 || warmth > 1.0)
            return {DisplayStatus::Invalid, "Software brightness or warmth is outside the supported range."};
        auto it = std::find_if(monitors_.begin(), monitors_.end(), [&](const Monitor& m) { return m.connector == connector; });
        if (it == monitors_.end() || !it->active) return {DisplayStatus::Unavailable, "The selected display is not active."};
        RRCrtc crtc = output_crtc((RROutput)it->id);
        if (!crtc) return {DisplayStatus::Unavailable, "No active RandR CRTC was found for this display."};
        XRRCrtcGamma* gamma = XRRGetCrtcGamma(dpy_, crtc);
        if (!gamma) return {DisplayStatus::Failed, "The X server did not provide a gamma ramp."};
        if (!gamma_original_.count(crtc)) {
            GammaRamp base;
            base.red.assign(gamma->red, gamma->red + gamma->size);
            base.green.assign(gamma->green, gamma->green + gamma->size);
            base.blue.assign(gamma->blue, gamma->blue + gamma->size);
            gamma_original_[crtc] = std::move(base);
        }
        const auto& base = gamma_original_[crtc];
        const double red_gain = brightness;
        const double green_gain = brightness * (1.0 - 0.18 * warmth);
        const double blue_gain = brightness * (1.0 - 0.42 * warmth);
        for (int i = 0; i < gamma->size; ++i) {
            gamma->red[i] = (unsigned short)std::clamp((double)base.red[i] * red_gain, 0.0, 65535.0);
            gamma->green[i] = (unsigned short)std::clamp((double)base.green[i] * green_gain, 0.0, 65535.0);
            gamma->blue[i] = (unsigned short)std::clamp((double)base.blue[i] * blue_gain, 0.0, 65535.0);
        }
        XRRSetCrtcGamma(dpy_, crtc, gamma);
        XRRFreeGamma(gamma);
        XFlush(dpy_);
        return {DisplayStatus::Ok, "Software gamma adjustment applied. This does not change the panel backlight."};
    }

    Result reset_software_gamma(const std::string& connector) {
        if (!dpy_ || !resources_) return {DisplayStatus::Unavailable, "RandR resources are not initialized."};
        auto it = std::find_if(monitors_.begin(), monitors_.end(), [&](const Monitor& m) { return m.connector == connector; });
        if (it == monitors_.end()) return {DisplayStatus::Unavailable, "The selected display is not connected."};
        RRCrtc crtc = output_crtc((RROutput)it->id);
        auto saved = gamma_original_.find(crtc);
        if (saved == gamma_original_.end()) return {DisplayStatus::Ok, "No software gamma override is active."};
        XRRCrtcGamma* gamma = XRRAllocGamma((int)saved->second.red.size());
        if (!gamma) return {DisplayStatus::Failed, "Could not allocate a gamma ramp."};
        std::copy(saved->second.red.begin(), saved->second.red.end(), gamma->red);
        std::copy(saved->second.green.begin(), saved->second.green.end(), gamma->green);
        std::copy(saved->second.blue.begin(), saved->second.blue.end(), gamma->blue);
        XRRSetCrtcGamma(dpy_, crtc, gamma);
        XRRFreeGamma(gamma);
        gamma_original_.erase(saved);
        XFlush(dpy_);
        return {DisplayStatus::Ok, "The original software gamma ramp was restored."};
    }
#endif

private:
    Display* dpy_ = nullptr;
    Result last_refresh_{DisplayStatus::Unavailable, "Display discovery has not run yet."};
    std::vector<Monitor> monitors_;
    bool preview_active_ = false;
    std::chrono::steady_clock::time_point deadline_{};
    static long read_integer(const std::string& p) {
        std::ifstream in(p); long n = -1; in >> n; return in ? n : -1;
    }
#if defined(HAVE_XRANDR)
    struct SavedCrtc {
        unsigned long crtc = 0;
        int x = 0, y = 0;
        unsigned long mode = 0;
        unsigned int rotation = RR_Rotate_0;
        std::vector<unsigned long> outputs;
    };
    struct GammaRamp { std::vector<unsigned short> red, green, blue; };
    Window root_ = 0;
    XRRScreenResources* resources_ = nullptr;
    std::vector<SavedCrtc> snapshot_;
    std::vector<CrtcLayout> pending_layout_;
    std::map<RRCrtc, GammaRamp> gamma_original_;
    unsigned long primary_output_ = 0;
    int snapshot_width_ = 0, snapshot_height_ = 0;
    int snapshot_width_mm_ = 0, snapshot_height_mm_ = 0;
    int event_base_ = -1;
    void release_resources() {
        if (resources_) XRRFreeScreenResources(resources_);
        resources_ = nullptr;
    }
    void restore_all_software_gamma() {
        if (!dpy_ || gamma_original_.empty()) return;
        for (const auto& item : gamma_original_) {
            const auto& saved = item.second;
            if (saved.red.empty() || saved.red.size() != saved.green.size() || saved.red.size() != saved.blue.size()) continue;
            XRRCrtcGamma* gamma = XRRAllocGamma((int)saved.red.size());
            if (!gamma) continue;
            std::copy(saved.red.begin(), saved.red.end(), gamma->red);
            std::copy(saved.green.begin(), saved.green.end(), gamma->green);
            std::copy(saved.blue.begin(), saved.blue.end(), gamma->blue);
            XRRSetCrtcGamma(dpy_, item.first, gamma);
            XRRFreeGamma(gamma);
        }
        gamma_original_.clear();
        XFlush(dpy_);
    }
    const XRRModeInfo* find_mode(RRMode id) const {
        if (!resources_) return nullptr;
        for (int i = 0; i < resources_->nmode; ++i) if (resources_->modes[i].id == id) return &resources_->modes[i];
        return nullptr;
    }
    RRMode current_mode(RRCrtc crtc) const {
        XRRCrtcInfo* ci = XRRGetCrtcInfo(dpy_, resources_, crtc);
        if (!ci) return None;
        RRMode id = ci->mode;
        XRRFreeCrtcInfo(ci);
        return id;
    }
    double mode_refresh(const XRRModeInfo& m) const {
        if (!m.hTotal || !m.vTotal) return 0.0;
        double hz = (double)m.dotClock / ((double)m.hTotal * (double)m.vTotal);
        if (m.modeFlags & RR_Interlace) hz *= 2.0;
        if (m.modeFlags & RR_DoubleScan) hz *= 0.5;
        return hz;
    }
    const Mode* mode_by_id(unsigned long id) const {
        for (const auto& m : monitors_) for (const auto& mode : m.modes) if (mode.id == id) return &mode;
        return nullptr;
    }
    std::string read_edid_identity(RROutput output) const {
        Atom edid = XInternAtom(dpy_, "EDID", True);
        if (edid == None) return {};
        Atom actual = None; int format = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
        int rc = XRRGetOutputProperty(dpy_, output, edid, 0, 128, False, False, AnyPropertyType,
                                      &actual, &format, &n, &after, &data);
        std::string id;
        if (rc == Success && data && format == 8 && n >= 16) {
            // The EDID manufacturer/product bytes plus a stable hash avoid persisting enumeration order.
            unsigned long hash = 2166136261UL;
            for (unsigned long i = 0; i < n; ++i) hash = (hash ^ data[i]) * 16777619UL;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%02X%02X-%02X%02X-%08lX", data[8], data[9], data[10], data[11], hash);
            id = buf;
        }
        if (data) XFree(data);
        return id;
    }
    Result validate_layout(const std::vector<CrtcLayout>& layout) const {
        std::set<unsigned long> crtcs;
        std::set<unsigned long> outputs_seen;
        bool active = false;
        for (const auto& c : layout) {
            if (!c.crtc || !c.mode || c.outputs.empty() || c.x < 0 || c.y < 0 ||
                (c.rotation != RR_Rotate_0 && c.rotation != RR_Rotate_90 && c.rotation != RR_Rotate_180 && c.rotation != RR_Rotate_270))
                return {DisplayStatus::Invalid, "Each enabled display needs a valid CRTC, mode, output, non-negative position, and rotation."};
            if (!crtcs.insert(c.crtc).second) return {DisplayStatus::Invalid, "A CRTC cannot be configured more than once."};
            const Mode* mode = mode_by_id(c.mode);
            if (!mode) return {DisplayStatus::Invalid, "A requested display mode is no longer available."};
            const bool rotated = (c.rotation & (RR_Rotate_90 | RR_Rotate_270)) != 0;
            const long long mode_w = rotated ? mode->height : mode->width;
            const long long mode_h = rotated ? mode->width : mode->height;
            for (auto output : c.outputs) {
                if (!outputs_seen.insert(output).second)
                    return {DisplayStatus::Invalid, "A physical output cannot be assigned to more than one CRTC."};
                auto m = std::find_if(monitors_.begin(), monitors_.end(), [&](const Monitor& item) { return item.id == output; });
                if (m == monitors_.end() || !m->connected)
                    return {DisplayStatus::Invalid, "The layout references a disconnected or unknown output."};
                if (std::none_of(m->modes.begin(), m->modes.end(), [&](const Mode& candidate) { return candidate.id == c.mode; }))
                    return {DisplayStatus::Invalid, "The selected mode is not supported by one of the grouped outputs."};
            }
            const long long extent_x = (long long)c.x + mode_w;
            const long long extent_y = (long long)c.y + mode_h;
            if (extent_x > 32768 || extent_y > 32768)
                return {DisplayStatus::Invalid, "The display layout exceeds the X server coordinate range."};
            active = true;
        }
        if (!active) return {DisplayStatus::Invalid, "At least one display must remain enabled."};
        if (std::count_if(layout.begin(), layout.end(), [](const CrtcLayout& c) { return c.primary; }) != 1)
            return {DisplayStatus::Invalid, "Choose exactly one primary display."};
        return {DisplayStatus::Ok, {}};
    }
    bool capture_snapshot() {
        snapshot_.clear();
        if (!resources_) return false;
        const int screen = DefaultScreen(dpy_);
        snapshot_width_ = DisplayWidth(dpy_, screen);
        snapshot_height_ = DisplayHeight(dpy_, screen);
        snapshot_width_mm_ = DisplayWidthMM(dpy_, screen);
        snapshot_height_mm_ = DisplayHeightMM(dpy_, screen);
        primary_output_ = XRRGetOutputPrimary(dpy_, root_);
        for (int i = 0; i < resources_->ncrtc; ++i) {
            RRCrtc id = resources_->crtcs[i];
            XRRCrtcInfo* ci = XRRGetCrtcInfo(dpy_, resources_, id);
            if (!ci) continue;
            SavedCrtc s; s.crtc = id; s.x = ci->x; s.y = ci->y; s.mode = ci->mode; s.rotation = ci->rotation;
            for (int j = 0; j < ci->noutput; ++j) s.outputs.push_back(ci->outputs[j]);
            snapshot_.push_back(std::move(s));
            XRRFreeCrtcInfo(ci);
        }
        return !snapshot_.empty();
    }
    void clear_snapshot() {
        snapshot_.clear(); pending_layout_.clear();
        snapshot_width_ = snapshot_height_ = 0;
        snapshot_width_mm_ = snapshot_height_mm_ = 0;
        primary_output_ = 0;
    }
    int set_crtc(const CrtcLayout& c) {
        if (!resources_) return RRSetConfigInvalidConfigTime;
        const int rc = XRRSetCrtcConfig(dpy_, resources_, (RRCrtc)c.crtc, resources_->configTimestamp,
                                        c.x, c.y, (RRMode)c.mode, (Rotation)c.rotation,
                                        reinterpret_cast<RROutput*>(const_cast<unsigned long*>(c.outputs.data())),
                                        (int)c.outputs.size());
        refresh_resource_snapshot();
        return rc;
    }
    void refresh_resource_snapshot() {
        if (!dpy_) return;
        XRRScreenResources* fresh = XRRGetScreenResourcesCurrent(dpy_, root_);
        if (!fresh) return;
        if (resources_) XRRFreeScreenResources(resources_);
        resources_ = fresh;
    }
    void restore_snapshot() {
        if (!dpy_ || !resources_ || snapshot_.empty()) return;
        int need_w = DisplayWidth(dpy_, DefaultScreen(dpy_));
        int need_h = DisplayHeight(dpy_, DefaultScreen(dpy_));
        for (const auto& s : snapshot_) {
            const Mode* mode = mode_by_id(s.mode);
            if (!mode) continue;
            const bool rotated = (s.rotation & (RR_Rotate_90 | RR_Rotate_270)) != 0;
            const int w = rotated ? mode->height : mode->width;
            const int h = rotated ? mode->width : mode->height;
            need_w = std::max(need_w, s.x + w);
            need_h = std::max(need_h, s.y + h);
        }
        need_w = std::max(need_w, snapshot_width_);
        need_h = std::max(need_h, snapshot_height_);
        const int base_w = std::max(1, snapshot_width_);
        const int base_h = std::max(1, snapshot_height_);
        const int base_mmw = std::max(1, snapshot_width_mm_);
        const int base_mmh = std::max(1, snapshot_height_mm_);
        XRRSetScreenSize(dpy_, root_, need_w, need_h,
                         std::max(1, base_mmw * need_w / base_w),
                         std::max(1, base_mmh * need_h / base_h));
        XSync(dpy_, False);
        refresh_resource_snapshot();
        for (const auto& s : snapshot_) {
            XRRSetCrtcConfig(dpy_, resources_, (RRCrtc)s.crtc, resources_->configTimestamp,
                             s.x, s.y, (RRMode)s.mode, (Rotation)s.rotation,
                             reinterpret_cast<RROutput*>(const_cast<unsigned long*>(s.outputs.data())),
                             (int)s.outputs.size());
            refresh_resource_snapshot();
        }
        if (primary_output_) XRRSetOutputPrimary(dpy_, root_, (RROutput)primary_output_);
        XRRSetScreenSize(dpy_, root_, base_w, base_h, base_mmw, base_mmh);
        XSync(dpy_, False);
        refresh_resource_snapshot();
    }
    RRCrtc output_crtc(RROutput output) const {
        if (!resources_) return None;
        XRROutputInfo* oi = XRRGetOutputInfo(dpy_, resources_, output);
        if (!oi) return None;
        RRCrtc crtc = oi->crtc;
        XRRFreeOutputInfo(oi);
        return crtc;
    }
    static std::string json_escape(const std::string& value) {
        std::string out;
        for (unsigned char ch : value) {
            if (ch == '\\' || ch == '"') { out.push_back('\\'); out.push_back((char)ch); }
            else if (ch >= 0x20) out.push_back((char)ch);
        }
        return out;
    }
    void save_layout(const std::vector<CrtcLayout>& layout) const {
        const char* xdg = std::getenv("XDG_CONFIG_HOME");
        const char* home = std::getenv("HOME");
        std::string base = (xdg && *xdg) ? xdg : ((home && *home) ? std::string(home) + "/.config" : ".");
        std::string dir = base + "/xlight";
        auto ensure_dir = [](const std::string& p) {
            if (p.empty() || p == "/") return;
            std::string current;
            for (size_t i = 0; i < p.size(); ++i) {
                current.push_back(p[i]);
                if (p[i] == '/' || i + 1 == p.size()) {
                    if (!current.empty() && current != "/") mkdir(current.c_str(), 0755);
                }
            }
        };
        ensure_dir(dir);
        std::string path = dir + "/display-layout.json";
        std::string tmp = path + ".tmp";
        const mode_t old_mask = umask(0077);
        std::ofstream out(tmp, std::ios::trunc);
        umask(old_mask);
        if (!out) return;
        out << "{\n  \"schema_version\": 1,\n  \"layout\": [\n";
        for (size_t i = 0; i < layout.size(); ++i) {
            const auto& c = layout[i];
            const Mode* mode = mode_by_id(c.mode);
            out << "    {\"x\": " << c.x << ", \"y\": " << c.y
                << ", \"rotation\": " << c.rotation << ", \"primary\": " << (c.primary ? "true" : "false")
                << ", \"mode_width\": " << (mode ? mode->width : 0)
                << ", \"mode_height\": " << (mode ? mode->height : 0)
                << ", \"refresh_hz\": " << (mode ? mode->refresh_hz : 0.0)
                << ", \"outputs\": [";
            for (size_t j = 0; j < c.outputs.size(); ++j) {
                if (j) out << ", ";
                auto mi = std::find_if(monitors_.begin(), monitors_.end(), [&](const Monitor& m) { return m.id == c.outputs[j]; });
                out << "\"" << (mi == monitors_.end() ? "" : json_escape(mi->identity.empty() ? mi->connector : mi->identity)) << "\"";
            }
            out << "]}" << (i + 1 == layout.size() ? "\n" : ",\n");
        }
        out << "  ]\n}\n";
        out.close();
        if (out) rename(tmp.c_str(), path.c_str()); else unlink(tmp.c_str());
    }
#endif
};

} // namespace xlight::display
