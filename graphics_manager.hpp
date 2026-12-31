#pragma once
// Xlive Graphics Management — small policy, inventory, integration & validation layer
// above native Linux DRM/KMS, Mesa/vendor drivers, PRIME, and switcheroo-control.
//
// Design boundaries:
// - Does NOT replace DRM/KMS, PRIME, Mesa DRI_PRIME, vendor offload, or switcheroo-control.
// - Does NOT export global GPU environment variables or mutate drivers/modules/ACLs.
// - Does NOT claim arbitrary CPU workloads (e.g., JS/DOM/layout) can be offloaded to GPU.
// - Keeps inventory (Layer A) cheap/sysfs-based and validation probes (Layer B/C)
//   bounded, optional, and decoupled from the single-threaded X11 event loop.

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>


namespace xlight::graphics {

enum class CapabilityState {
    Supported, Available, Validated, Failed, Unknown, NotApplicable, NotTested
};

inline const char* to_string(CapabilityState s) {
    switch (s) {
        case CapabilityState::Supported:     return "supported";
        case CapabilityState::Available:     return "available";
        case CapabilityState::Validated:     return "validated";
        case CapabilityState::Failed:        return "failed";
        case CapabilityState::Unknown:       return "unknown";
        case CapabilityState::NotApplicable: return "not_applicable";
        case CapabilityState::NotTested:     return "not_tested";
    }
    return "unknown";
}

enum class ProbeStatus {
    NotRun, Succeeded, Failed, TimedOut, ToolMissing, Inconclusive
};

inline const char* to_string(ProbeStatus s) {
    switch (s) {
        case ProbeStatus::NotRun:       return "not_run";
        case ProbeStatus::Succeeded:    return "succeeded";
        case ProbeStatus::Failed:       return "failed";
        case ProbeStatus::TimedOut:     return "timed_out";
        case ProbeStatus::ToolMissing:  return "tool_missing";
        case ProbeStatus::Inconclusive: return "inconclusive";
    }
    return "not_run";
}

enum class DriverFamily {
    Unknown, IntelMesa, AmdMesa, NouveauMesa, NvidiaProprietary,
    NvidiaLegacyProprietary, NvidiaProprietaryUnknown, VmVirt, Software, Other
};

inline const char* to_string(DriverFamily f) {
    switch (f) {
        case DriverFamily::Unknown:                 return "unknown";
        case DriverFamily::IntelMesa:               return "intel_mesa";
        case DriverFamily::AmdMesa:                 return "amd_mesa";
        case DriverFamily::NouveauMesa:             return "nouveau_mesa";
        case DriverFamily::NvidiaProprietary:       return "nvidia_proprietary";
        case DriverFamily::NvidiaLegacyProprietary: return "nvidia_legacy_proprietary";
        case DriverFamily::NvidiaProprietaryUnknown: return "nvidia_proprietary_unknown";
        case DriverFamily::VmVirt:                  return "vm_virtual";
        case DriverFamily::Software:                return "software";
        case DriverFamily::Other:                   return "other";
    }
    return "unknown";
}

enum class GpuRole {
    Unknown, Integrated, Discrete
};

inline const char* to_string(GpuRole r) {
    switch (r) {
        case GpuRole::Unknown:    return "unknown";
        case GpuRole::Integrated: return "integrated";
        case GpuRole::Discrete:   return "discrete";
    }
    return "unknown";
}

enum class DefaultGpuPolicy {
    SystemDefault, PowerSaving, HighPerformance, SpecificGpu
};

inline const char* to_string(DefaultGpuPolicy p) {
    switch (p) {
        case DefaultGpuPolicy::SystemDefault:   return "system_default";
        case DefaultGpuPolicy::PowerSaving:     return "power_saving";
        case DefaultGpuPolicy::HighPerformance: return "high_performance";
        case DefaultGpuPolicy::SpecificGpu:     return "specific_gpu";
    }
    return "system_default";
}

inline DefaultGpuPolicy parse_default_gpu_policy(const std::string& s) {
    if (s == "power_saving")     return DefaultGpuPolicy::PowerSaving;
    if (s == "high_performance") return DefaultGpuPolicy::HighPerformance;
    if (s == "specific_gpu")     return DefaultGpuPolicy::SpecificGpu;
    return DefaultGpuPolicy::SystemDefault;
}

enum class OffloadMethod {
    SystemDefault, SwitcherooControl, MesaDriPrime, NvidiaPrimeOffload, Unsupported
};

inline const char* to_string(OffloadMethod m) {
    switch (m) {
        case OffloadMethod::SystemDefault:      return "system_default";
        case OffloadMethod::SwitcherooControl:  return "switcheroo_control";
        case OffloadMethod::MesaDriPrime:       return "mesa_dri_prime";
        case OffloadMethod::NvidiaPrimeOffload: return "nvidia_prime_offload";
        case OffloadMethod::Unsupported:        return "unsupported";
    }
    return "unsupported";
}

inline const std::vector<std::string>& managed_gpu_env_keys() {
    static const std::vector<std::string> kKeys = {
        "DRI_PRIME",
        "VK_LOADER_DRIVERS_SELECT",
        "VK_ICD_FILENAMES",
        "VK_DRIVER_FILES",
        "MESA_VK_DEVICE_SELECT",
        "__NV_PRIME_RENDER_OFFLOAD",
        "__NV_PRIME_RENDER_OFFLOAD_PROVIDER",
        "__GLX_VENDOR_LIBRARY_NAME",
        "__VK_LAYER_NV_optimus",
        "__EGL_VENDOR_LIBRARY_FILENAMES"
    };
    return kKeys;
}

inline bool is_allowed_switcheroo_env_key(const std::string& key) {
    const auto& keys = managed_gpu_env_keys();
    return std::find(keys.begin(), keys.end(), key) != keys.end();
}

inline std::map<std::string, std::string> parse_switcheroo_env_vars(const std::string& environment) {
    std::map<std::string, std::string> out;
    std::istringstream iss(environment);
    std::string token;
    while (iss >> token) {
        const size_t eq = token.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string key = token.substr(0, eq);
        if (!is_allowed_switcheroo_env_key(key)) continue;
        std::string val = token.substr(eq + 1);
        if (val.size() >= 2 &&
            ((val.front() == '"' && val.back() == '"') ||
             (val.front() == '\'' && val.back() == '\''))) {
            val = val.substr(1, val.size() - 2);
        }
        if (val.empty() || val.find_first_of("\r\n\t ") != std::string::npos) continue;
        out[std::move(key)] = std::move(val);
    }
    return out;
}

namespace detail {

inline std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

inline std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline std::string read_small_file(const std::filesystem::path& p, size_t max_bytes = 4096) {
    if (max_bytes == 0) return {};
    std::ifstream ifs(p);
    if (!ifs) return {};
    std::string out;
    out.resize(max_bytes);
    ifs.read(&out[0], static_cast<std::streamsize>(max_bytes));
    out.resize(static_cast<size_t>(ifs.gcount()));
    return trim(out);
}

inline std::string read_symlink_basename(const std::filesystem::path& link_path) {
    std::error_code ec;
    if (!std::filesystem::is_symlink(link_path, ec)) return {};
    auto target = std::filesystem::read_symlink(link_path, ec);
    if (ec) return {};
    return target.filename().string();
}

inline std::string strip_hex_prefix(std::string s) {
    s = to_lower(trim(s));
    if (s.rfind("0x", 0) == 0) s = s.substr(2);
    return s;
}

inline std::string iso_timestamp_now() {
    std::time_t now = std::time(nullptr);
    std::tm utc{};
    gmtime_r(&now, &utc);
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return std::string(buf);
}

inline std::string cap_excerpt(const std::string& s, size_t max_bytes = 2048) {
    if (s.size() <= max_bytes) return s;
    return s.substr(0, max_bytes) + "\n...[truncated]";
}

inline bool is_software_renderer_string(const std::string& lower_text) {
    return lower_text.find("llvmpipe") != std::string::npos ||
           lower_text.find("softpipe") != std::string::npos ||
           lower_text.find("swrast") != std::string::npos ||
           lower_text.find("lavapipe") != std::string::npos ||
           lower_text.find("swiftshader") != std::string::npos;
}

inline std::string pci_to_dri_prime_token(const std::string& pci_addr, bool vulkan_single_device = false) {
    std::string out = "pci-";
    out.reserve(pci_addr.size() + 6);
    for (char c : pci_addr) {
        if (c == ':' || c == '.') out.push_back('_');
        else out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (vulkan_single_device) out.push_back('!');
    return out;
}

inline bool is_valid_pci_address(const std::string& addr) {
    if (addr.size() != 12) return false;
    auto is_hex = [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; };
    for (size_t i = 0; i < addr.size(); ++i) {
        if (i == 4 || i == 7) { if (addr[i] != ':') return false; }
        else if (i == 10)     { if (addr[i] != '.') return false; }
        else if (!is_hex(addr[i])) return false;
    }
    return true;
}

inline std::optional<int> parse_major_version(const std::string& ver) {
    std::string t = trim(ver);
    size_t i = 0;
    while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) ++i;
    if (i == 0) return std::nullopt;
    try { return std::stoi(t.substr(0, i)); }
    catch (...) { return std::nullopt; }
}

} // namespace detail

struct ProbeEvidence {
    std::string probe_command;
    std::string timestamp;
    std::string target_pci_address;
    ProbeStatus status = ProbeStatus::NotRun;
    int exit_code = -1;
    std::string excerpt;
    std::string message;
};

struct CapabilityRecord {
    std::string name;
    CapabilityState state = CapabilityState::NotTested;
    bool is_software = false;
    std::string detail;
    std::vector<std::string> items;
    ProbeEvidence evidence;
};

struct DrmNodeInfo {
    std::string node_name;
    std::string dev_path;
    std::string sysfs_path;
    bool is_render_node = false;
    bool node_exists = false;
    bool readable = false;
    bool writable = false;
    std::vector<std::string> connected_connectors;
};

struct GpuDevice {
    std::string pci_address, vendor_id, device_id, subsystem_vendor_id, subsystem_device_id;
    std::string pci_class, model_name, name_source, bound_driver, driver_version;
    std::vector<std::string> available_modules;
    DriverFamily driver_family = DriverFamily::Unknown;
    std::vector<DrmNodeInfo> drm_nodes;
    bool drives_display = false;
    bool is_boot_vga = false;
    GpuRole role = GpuRole::Unknown;
    std::string role_source = "unknown";
    bool render_node_accessible = false;
    bool has_render_node = false;
    bool legacy_no_modern_nvidia_offload = false;
    std::vector<OffloadMethod> supported_offload_methods;
    std::string offload_reason;

};

struct SwitcherooGpu {
    unsigned index = 0;
    std::string name;
    bool is_default = false;
    bool is_discrete = false;
    std::optional<bool> is_discrete_reported;
    std::string environment;
    std::map<std::string, std::string> env_vars;
    std::string pci_address;
};

struct SwitcherooStatus {
    bool binary_present = false, service_queried = false, service_available = false;
    bool query_failed = false, has_dual_gpu = false;
    CapabilityState state = CapabilityState::Unknown;
    std::string error_message;
    std::vector<std::string> gpu_names;
    std::vector<SwitcherooGpu> devices;
    std::map<std::string, unsigned> gpu_indices;
};

struct CompositorStatus {
    bool running = false, vsync_enabled = false;
    bool config_exists = false;
    bool config_overridden_by_cli = false;
    std::string name = "picom", version, config_path, configured_backend;
    std::string effective_backend, backend_source, process_args;
    CapabilityState backend_state = CapabilityState::NotTested;
    std::string note, fallback_guidance;
    ProbeEvidence evidence;
};

struct AppGpuPreference {
    std::string app_id, exec_path, target_pci_address;
    std::vector<std::string> args;
    OffloadMethod method = OffloadMethod::SystemDefault;
    bool vulkan_restrict_device = false;
};

struct LaunchPlan {
    bool allowed = true;
    OffloadMethod effective_method = OffloadMethod::SystemDefault;
    std::string exec_path, explanation;
    std::string target_pci_address;
    std::string decision_source = "system_default";
    std::vector<std::string> args;
    std::vector<std::string> env_unset;
    std::map<std::string, std::string> env_overrides;
    std::map<std::string, std::string> preview_env;
};

struct SessionEnvPlan {
    bool active = false;
    std::string decision_source = "system_default";
    std::string target_pci_address;
    std::string reason;
    std::map<std::string, std::string> env_set;
    std::vector<std::string> env_unset;
};

struct GraphicsReport {
    std::vector<GpuDevice> gpus;
    CapabilityRecord active_glx;
    CapabilityRecord vulkan;
    CapabilityRecord media_vaapi;
    SwitcherooStatus switcheroo;
    CompositorStatus compositor;
    std::string timestamp;
    std::string cpu_boundary_note =
        "GPU acceleration accelerates rendering, rasterization, compositing, supported media "
        "decode/encode, and compute APIs. It cannot transparently offload arbitrary JavaScript, "
        "DOM mutation, style calculation, or layout work to the GPU.";
};

inline DriverFamily classify_driver_family(const std::string& /*vendor_hex*/,
                                           const std::string& /*device_hex*/,
                                           const std::string& bound_driver,
                                           const std::string& driver_version = {}) {
    const std::string d = detail::to_lower(detail::trim(bound_driver));
    if (d.empty()) return DriverFamily::Unknown;
    if (d == "nvidia" || d == "nvidia-drm") {
        auto maj = detail::parse_major_version(driver_version);
        if (!maj) return DriverFamily::NvidiaProprietaryUnknown;
        return *maj < 435 ? DriverFamily::NvidiaLegacyProprietary
                          : DriverFamily::NvidiaProprietary;
    }
    if (d == "nouveau") return DriverFamily::NouveauMesa;
    if (d == "i915" || d == "xe") return DriverFamily::IntelMesa;
    if (d == "amdgpu" || d == "radeon") return DriverFamily::AmdMesa;
    if (d == "virtio-pci" || d == "virtio_gpu" || d == "vmwgfx" || d == "qxl" || d == "vboxvideo")
        return DriverFamily::VmVirt;
    if (d == "simpledrm" || d == "efifb" || d == "vesafb" || d == "llvmpipe")
        return DriverFamily::Software;
    return DriverFamily::Other;
}

inline std::string vendor_label(const std::string& vendor_hex) {
    const std::string v = detail::strip_hex_prefix(vendor_hex);
    if (v == "8086") return "Intel";
    if (v == "1002") return "AMD";
    if (v == "10de") return "NVIDIA";
    if (v == "1af4") return "Red Hat/VirtIO";
    if (v == "15ad") return "VMware";
    if (v == "1234") return "QEMU";
    return "Vendor " + (v.empty() ? std::string("unknown") : v);
}

inline bool is_graphics_pci_class(const std::string& raw_class) {
    std::string c = detail::strip_hex_prefix(raw_class);
    return c.size() >= 2 && c.rfind("03", 0) == 0;
}

struct InventoryOptions {
    std::filesystem::path sysfs_root = "/sys";
    std::filesystem::path dev_dri_root = "/dev/dri";
    std::function<std::array<bool, 3>(const std::string&)> access_checker;
};

inline std::array<bool, 3> default_access_checker(const std::string& dev_path) {
    struct stat st{};
    if (::stat(dev_path.c_str(), &st) != 0 || !S_ISCHR(st.st_mode)) return {false, false, false};
    return {true, ::access(dev_path.c_str(), R_OK) == 0, ::access(dev_path.c_str(), W_OK) == 0};
}

inline std::vector<GpuDevice> discover_gpus(const InventoryOptions& opts = {}) {
    std::vector<GpuDevice> gpus;
    const auto access_fn = opts.access_checker ? opts.access_checker : default_access_checker;
    const auto pci_dir = opts.sysfs_root / "bus" / "pci" / "devices";
    std::error_code ec;
    if (!std::filesystem::exists(pci_dir, ec) || !std::filesystem::is_directory(pci_dir, ec)) return gpus;

    std::map<std::string, size_t> pci_index;
    std::vector<std::string> entries;
    for (const auto& entry : std::filesystem::directory_iterator(pci_dir, ec)) {
        if (ec) break;
        entries.push_back(entry.path().filename().string());
    }
    std::sort(entries.begin(), entries.end());

    for (const auto& pci_addr : entries) {
        const auto dev_dir = pci_dir / pci_addr;
        const std::string cls = detail::read_small_file(dev_dir / "class");
        if (!is_graphics_pci_class(cls)) continue;

        GpuDevice gpu;
        gpu.pci_address = detail::to_lower(pci_addr);
        gpu.pci_class = detail::strip_hex_prefix(cls);
        gpu.vendor_id = detail::strip_hex_prefix(detail::read_small_file(dev_dir / "vendor"));
        gpu.device_id = detail::strip_hex_prefix(detail::read_small_file(dev_dir / "device"));
        gpu.subsystem_vendor_id = detail::strip_hex_prefix(detail::read_small_file(dev_dir / "subsystem_vendor"));
        gpu.subsystem_device_id = detail::strip_hex_prefix(detail::read_small_file(dev_dir / "subsystem_device"));
        gpu.bound_driver = detail::read_symlink_basename(dev_dir / "driver");
        if (!gpu.bound_driver.empty()) {
            gpu.driver_version = detail::read_small_file(opts.sysfs_root / "module" / gpu.bound_driver / "version");
            gpu.available_modules.push_back(gpu.bound_driver);
        }
        gpu.driver_family = classify_driver_family(gpu.vendor_id, gpu.device_id, gpu.bound_driver, gpu.driver_version);
        gpu.model_name = vendor_label(gpu.vendor_id) + " Graphics [" + gpu.vendor_id + ":" + gpu.device_id + "]";
        gpu.name_source = "sysfs_ids";
        gpu.is_boot_vga = (detail::read_small_file(dev_dir / "boot_vga") == "1");
        if (gpu.pci_class.rfind("0302", 0) == 0) {
            gpu.role = GpuRole::Discrete;
            gpu.role_source = "pci_class_3d_controller";
        } else if (gpu.driver_family == DriverFamily::NvidiaProprietary ||
                   gpu.driver_family == DriverFamily::NvidiaLegacyProprietary ||
                   gpu.driver_family == DriverFamily::NvidiaProprietaryUnknown ||
                   gpu.driver_family == DriverFamily::NouveauMesa) {
            gpu.role = GpuRole::Discrete;
            gpu.role_source = "driver_architecture";
        }
        if (gpu.vendor_id == "10de") {
            gpu.legacy_no_modern_nvidia_offload =
                gpu.driver_family == DriverFamily::NouveauMesa ||
                gpu.driver_family == DriverFamily::NvidiaLegacyProprietary ||
                gpu.driver_family == DriverFamily::NvidiaProprietaryUnknown;
        }
        pci_index[gpu.pci_address] = gpus.size();
        gpus.push_back(std::move(gpu));
    }

    const auto drm_dir = opts.sysfs_root / "class" / "drm";
    if (std::filesystem::exists(drm_dir, ec) && std::filesystem::is_directory(drm_dir, ec)) {
        std::vector<std::string> drm_entries;
        for (const auto& entry : std::filesystem::directory_iterator(drm_dir, ec)) {
            if (ec) break;
            drm_entries.push_back(entry.path().filename().string());
        }
        std::sort(drm_entries.begin(), drm_entries.end());
        for (const auto& name : drm_entries) {
            const bool is_render = (name.rfind("renderD", 0) == 0);
            const bool is_card = (name.rfind("card", 0) == 0 && name.find('-') == std::string::npos);
            if (!is_render && !is_card) continue;
            const auto node_sysfs = drm_dir / name;
            auto it = pci_index.find(detail::to_lower(detail::read_symlink_basename(node_sysfs / "device")));
            if (it == pci_index.end()) continue;

            GpuDevice& gpu = gpus[it->second];
            DrmNodeInfo node;
            node.node_name = name;
            node.dev_path = (opts.dev_dri_root / name).string();
            node.sysfs_path = node_sysfs.string();
            node.is_render_node = is_render;
            auto acc = access_fn(node.dev_path);
            node.node_exists = acc[0]; node.readable = acc[1]; node.writable = acc[2];
            if (is_render) {
                gpu.has_render_node = true;
                if (node.node_exists && node.readable && node.writable) gpu.render_node_accessible = true;
            }
            if (is_card) {
                for (const auto& sub : std::filesystem::directory_iterator(node_sysfs, ec)) {
                    if (ec) break;
                    std::string sub_name = sub.path().filename().string();
                    if (sub_name.rfind(name + "-", 0) != 0) continue;
                    if (detail::to_lower(detail::read_small_file(sub.path() / "status")) == "connected") {
                        node.connected_connectors.push_back(sub_name);
                        gpu.drives_display = true;
                    }
                }
            }
            gpu.drm_nodes.push_back(std::move(node));
        }
    }

    const size_t usable_gpu_count = static_cast<size_t>(std::count_if(gpus.begin(), gpus.end(),
        [](const GpuDevice& g) { return !g.bound_driver.empty() && g.has_render_node && g.render_node_accessible; }));
    const bool multi_gpu = usable_gpu_count >= 2;
    for (auto& g : gpus) {
        g.supported_offload_methods.clear();
        if (g.bound_driver.empty()) {
            g.supported_offload_methods.push_back(OffloadMethod::Unsupported);
            g.offload_reason = "No kernel graphics driver is currently bound to this device.";
        } else if (!g.has_render_node || !g.render_node_accessible) {
            g.supported_offload_methods.push_back(OffloadMethod::Unsupported);
            g.offload_reason = !g.has_render_node
                ? "No DRM render node is associated with this GPU; offload is not advertised."
                : "DRM render node exists but current session lacks read/write access; no automatic group/ACL change performed.";
        } else if (!multi_gpu) {
            g.supported_offload_methods.push_back(OffloadMethod::SystemDefault);
            g.offload_reason = "Single GPU detected; system default applies (offload selection not applicable).";
        } else if (g.driver_family == DriverFamily::IntelMesa ||
                   g.driver_family == DriverFamily::AmdMesa ||
                   g.driver_family == DriverFamily::NouveauMesa) {
            g.supported_offload_methods.push_back(OffloadMethod::MesaDriPrime);
            g.offload_reason = (g.driver_family == DriverFamily::NouveauMesa)
                ? "Mesa DRI_PRIME may be available depending on Nouveau/Mesa support; modern proprietary NVIDIA PRIME Render Offload does not apply."
                : "Mesa DRI_PRIME (PCI-address syntax) supported for compatible Mesa OpenGL/Vulkan paths.";
        } else if (g.driver_family == DriverFamily::NvidiaProprietary) {
            g.supported_offload_methods.push_back(OffloadMethod::NvidiaPrimeOffload);
            g.offload_reason = "NVIDIA PRIME Render Offload supported on compatible proprietary driver/device generations.";
        } else if (g.driver_family == DriverFamily::NvidiaLegacyProprietary ||
                   g.driver_family == DriverFamily::NvidiaProprietaryUnknown) {
            g.supported_offload_methods.push_back(OffloadMethod::Unsupported);
            g.offload_reason = g.driver_family == DriverFamily::NvidiaLegacyProprietary
                ? "Loaded NVIDIA driver is older than 435; modern proprietary PRIME Render Offload is not supported."
                : "NVIDIA driver version could not be verified; modern PRIME Render Offload is not advertised.";
        } else {
            g.supported_offload_methods.push_back(OffloadMethod::Unsupported);
            g.offload_reason = "No validated offload mechanism available for this driver family.";
        }
    }
    return gpus;
}

struct ProbeRunResult {
    ProbeStatus status = ProbeStatus::NotRun;
    int exit_code = -1;
    std::string output, error_message;
};

inline ProbeRunResult run_probe_bounded(const std::vector<std::string>& argv,
                                        int timeout_ms = 2000,
                                        size_t max_output_bytes = 65536,
                                        const std::map<std::string, std::string>& env_overrides = {}) {
    ProbeRunResult res;
    if (argv.empty() || argv[0].empty() || timeout_ms <= 0) {
        res.status = ProbeStatus::Failed;
        res.error_message = argv.empty() || argv[0].empty() ? "Empty probe command" : "Invalid probe timeout";
        return res;
    }

    int pipefd[2]{-1, -1};
    if (::pipe(pipefd) != 0) {
        res.status = ProbeStatus::Failed; res.error_message = "pipe() failed"; return res;
    }
    for (int i = 0; i < 2; ++i) {
        if (pipefd[i] <= STDERR_FILENO) {
            const int moved_fd = ::fcntl(pipefd[i], F_DUPFD, STDERR_FILENO + 1);
            if (moved_fd < 0) {
                ::close(pipefd[0]); ::close(pipefd[1]);
                res.status = ProbeStatus::Failed; res.error_message = "Could not reserve probe pipe descriptors";
                return res;
            }
            ::close(pipefd[i]);
            pipefd[i] = moved_fd;
        }
    }
    for (int fd : pipefd) {
        const int descriptor_flags = ::fcntl(fd, F_GETFD, 0);
        if (descriptor_flags < 0 || ::fcntl(fd, F_SETFD, descriptor_flags | FD_CLOEXEC) < 0) {
            ::close(pipefd[0]); ::close(pipefd[1]);
            res.status = ProbeStatus::Failed; res.error_message = "fcntl(FD_CLOEXEC) failed"; return res;
        }
    }
    const int read_flags = ::fcntl(pipefd[0], F_GETFL, 0);
    if (read_flags < 0 || ::fcntl(pipefd[0], F_SETFL, read_flags | O_NONBLOCK) < 0) {
        ::close(pipefd[0]); ::close(pipefd[1]);
        res.status = ProbeStatus::Failed; res.error_message = "fcntl(O_NONBLOCK) failed"; return res;
    }

    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (const auto& arg : argv) cargv.push_back(const_cast<char*>(arg.c_str()));
    cargv.push_back(nullptr);

    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]); ::close(pipefd[1]);
        res.status = ProbeStatus::Failed; res.error_message = "fork() failed"; return res;
    }
    if (pid == 0) {
        if (::setpgid(0, 0) != 0) _exit(126);
        ::close(pipefd[0]);
        if (::dup2(pipefd[1], STDOUT_FILENO) < 0 || ::dup2(pipefd[1], STDERR_FILENO) < 0) _exit(126);
        ::close(pipefd[1]);
        for (const auto& kv : env_overrides) {
            if (::setenv(kv.first.c_str(), kv.second.c_str(), 1) != 0) _exit(126);
        }
        ::execvp(cargv[0], cargv.data());
        _exit(errno == ENOENT ? 127 : 126);
    }

    ::setpgid(pid, pid);
    ::close(pipefd[1]);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool pipe_open = true, timed_out = false, child_exited = false, wait_failed = false, io_failed = false;
    int wait_status = 0;
    std::array<char, 4096> buf{};
    while (pipe_open || !child_exited) {
        const int remaining_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count());
        if (remaining_ms <= 0) {
            timed_out = true;
            ::kill(-pid, SIGKILL);
            break;
        }
        if (pipe_open) {
            struct pollfd pfd{pipefd[0], POLLIN | POLLHUP | POLLERR, 0};
            const int poll_rc = ::poll(&pfd, 1, std::min(remaining_ms, 100));
            if (poll_rc > 0) {
                while (true) {
                    const ssize_t n = ::read(pipefd[0], buf.data(), buf.size());
                    if (n > 0) {
                        const size_t avail = res.output.size() < max_output_bytes
                            ? max_output_bytes - res.output.size() : 0;
                        if (avail > 0) res.output.append(buf.data(), std::min(avail, static_cast<size_t>(n)));
                    } else if (n == 0) {
                        pipe_open = false;
                        break;
                    } else if (errno == EINTR) {
                        continue;
                    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    } else {
                        pipe_open = false;
                        io_failed = true;
                        break;
                    }
                }
            } else if (poll_rc < 0 && errno != EINTR) {
                pipe_open = false;
                io_failed = true;
            }
        }

        if (!child_exited) {
            const pid_t waited = ::waitpid(pid, &wait_status, WNOHANG);
            if (waited == pid) child_exited = true;
            else if (waited < 0 && errno != EINTR) {
                wait_failed = true;
                child_exited = true;
                ::kill(-pid, SIGKILL);
            }
        }
        if (!pipe_open && !child_exited) {
            (void)::poll(nullptr, 0, std::min(remaining_ms, 50));
        }
    }

    ::close(pipefd[0]);
    if (!child_exited) {
        while (true) {
            const pid_t waited = ::waitpid(pid, &wait_status, 0);
            if (waited == pid) { child_exited = true; break; }
            if (waited < 0 && errno == EINTR) continue;
            wait_failed = true;
            break;
        }
    }
    if (timed_out) {
        res.status = ProbeStatus::TimedOut;
        res.error_message = "Probe exceeded timeout (" + std::to_string(timeout_ms) + " ms) and was terminated.";
        return res;
    }
    if (wait_failed || io_failed) {
        res.status = ProbeStatus::Inconclusive;
        res.error_message = wait_failed ? "Could not collect the probe process exit status."
                                        : "Could not reliably read the probe output pipe.";
        return res;
    }
    if (WIFEXITED(wait_status)) {
        res.exit_code = WEXITSTATUS(wait_status);
        if (res.exit_code == 127) {
            res.status = ProbeStatus::ToolMissing;
            res.error_message = "Optional diagnostic tool '" + argv[0] + "' is not installed.";
        } else if (res.exit_code == 0) res.status = ProbeStatus::Succeeded;
        else { res.status = ProbeStatus::Failed; res.error_message = "Probe exited with code " + std::to_string(res.exit_code); }
    } else if (WIFSIGNALED(wait_status)) {
        res.status = ProbeStatus::Failed; res.exit_code = 128 + WTERMSIG(wait_status);
        res.error_message = "Probe terminated by signal " + std::to_string(WTERMSIG(wait_status));
    } else res.status = ProbeStatus::Inconclusive;
    return res;
}

inline CapabilityRecord parse_glxinfo_output(const ProbeRunResult& run, const std::string& target_pci = {}) {
    CapabilityRecord rec;
    rec.name = "OpenGL/GLX";
    rec.evidence = {"glxinfo -B", detail::iso_timestamp_now(), target_pci, run.status, run.exit_code, detail::cap_excerpt(run.output), run.error_message};
    if (run.status == ProbeStatus::ToolMissing || run.status == ProbeStatus::NotRun) { rec.state = CapabilityState::NotTested; rec.detail = "glxinfo was not available for this optional diagnostic; validation not run."; return rec; }
    if (run.status == ProbeStatus::TimedOut) { rec.state = CapabilityState::Failed; rec.detail = "glxinfo timed out."; return rec; }
    if (run.status == ProbeStatus::Inconclusive) { rec.state = CapabilityState::Unknown; rec.evidence.status = ProbeStatus::Inconclusive; rec.detail = run.error_message.empty() ? "glxinfo probe could not be bounded or its result was inconclusive." : run.error_message; return rec; }
    if (run.status != ProbeStatus::Succeeded) { rec.state = CapabilityState::Failed; rec.detail = "glxinfo failed for active X display."; return rec; }
    std::string renderer, direct_rendering, line;
    std::istringstream iss(run.output);
    while (std::getline(iss, line)) {
        std::string t = detail::trim(line);
        if (t.rfind("OpenGL renderer string:", 0) == 0) renderer = detail::trim(t.substr(23));
        else if (t.rfind("direct rendering:", 0) == 0) direct_rendering = detail::to_lower(detail::trim(t.substr(17)));
    }
    if (renderer.empty()) { rec.state = CapabilityState::Unknown; rec.evidence.status = ProbeStatus::Inconclusive; rec.detail = "glxinfo succeeded but did not report an OpenGL renderer string."; return rec; }
    rec.is_software = detail::is_software_renderer_string(detail::to_lower(renderer));
    if (rec.is_software) { rec.state = CapabilityState::Validated; rec.detail = "Software rendering active on X display (" + renderer + ")."; }
    else if (direct_rendering == "no") { rec.state = CapabilityState::Failed; rec.detail = "Indirect rendering only (" + renderer + ")."; }
    else if (direct_rendering != "yes") { rec.state = CapabilityState::Unknown; rec.evidence.status = ProbeStatus::Inconclusive; rec.detail = "glxinfo did not confirm direct rendering; hardware GLX remains unvalidated."; }
    else { rec.state = CapabilityState::Validated; rec.detail = "Hardware GLX context on active X display: " + renderer + " (validates active display context, not every installed GPU)."; }
    return rec;
}

inline CapabilityRecord parse_vulkaninfo_output(const ProbeRunResult& run, const std::string& target_pci = {}) {
    CapabilityRecord rec;
    rec.name = "Vulkan";
    rec.evidence = {"vulkaninfo --summary", detail::iso_timestamp_now(), target_pci, run.status, run.exit_code, detail::cap_excerpt(run.output), run.error_message};
    if (run.status == ProbeStatus::ToolMissing || run.status == ProbeStatus::NotRun) { rec.state = CapabilityState::NotTested; rec.detail = "vulkaninfo was not available for this optional diagnostic; validation not run."; return rec; }
    if (run.status == ProbeStatus::TimedOut) { rec.state = CapabilityState::Failed; rec.detail = "vulkaninfo timed out."; return rec; }
    if (run.status == ProbeStatus::Inconclusive) { rec.state = CapabilityState::Unknown; rec.evidence.status = ProbeStatus::Inconclusive; rec.detail = run.error_message.empty() ? "Vulkan probe could not be bounded or its result was inconclusive." : run.error_message; return rec; }
    if (run.status != ProbeStatus::Succeeded) { rec.state = CapabilityState::Failed; rec.detail = "Vulkan loader/ICD initialization failed (loader present does not mean Vulkan works)."; return rec; }
    std::string low = detail::to_lower(run.output);
    if (low.find("vk_error_incompatible_driver") != std::string::npos || low.find("failed to find any gpus") != std::string::npos ||
        low.find("no physical devices") != std::string::npos || low.find("cannot create instance") != std::string::npos) {
        rec.state = CapabilityState::Failed; rec.detail = "Vulkan loader installed, but no usable ICD or physical device was found."; return rec;
    }
    std::istringstream iss(run.output);
    std::string line; bool all_sw = true; int gpu_count = 0;
    while (std::getline(iss, line)) {
        std::string t = detail::trim(line);
        if (t.rfind("deviceName", 0) == 0) {
            auto eq = t.find('=');
            if (eq != std::string::npos) {
                std::string name = detail::trim(t.substr(eq + 1));
                rec.items.push_back(name); ++gpu_count;
                if (!detail::is_software_renderer_string(detail::to_lower(name))) all_sw = false;
            }
        }
    }
    if (gpu_count == 0) { rec.state = CapabilityState::Failed; rec.detail = "Vulkan reported zero physical devices (loader installed without usable ICD/device)."; return rec; }
    rec.is_software = all_sw; rec.state = CapabilityState::Validated;
    rec.detail = all_sw ? ("Only software Vulkan device(s) enumerated (" + std::to_string(gpu_count) + ").")
                        : ("Vulkan enumerated " + std::to_string(gpu_count) + " device(s).");
    return rec;
}

inline CapabilityRecord parse_vainfo_output(const ProbeRunResult& run, const std::string& target_pci = {}) {
    CapabilityRecord rec;
    rec.name = "VA-API";
    rec.evidence = {"vainfo", detail::iso_timestamp_now(), target_pci, run.status, run.exit_code, detail::cap_excerpt(run.output), run.error_message};
    if (run.status == ProbeStatus::ToolMissing || run.status == ProbeStatus::NotRun) { rec.state = CapabilityState::NotTested; rec.detail = "vainfo was not available for this optional diagnostic; media validation not run."; return rec; }
    if (run.status == ProbeStatus::TimedOut) { rec.state = CapabilityState::Failed; rec.detail = "vainfo timed out."; return rec; }
    if (run.status == ProbeStatus::Inconclusive) { rec.state = CapabilityState::Unknown; rec.evidence.status = ProbeStatus::Inconclusive; rec.detail = run.error_message.empty() ? "VA-API probe could not be bounded or its result was inconclusive." : run.error_message; return rec; }
    if (run.status != ProbeStatus::Succeeded) { rec.state = CapabilityState::Failed; rec.detail = "VA-API initialization failed (graphics support does not imply media decode/encode)."; return rec; }
    std::istringstream iss(run.output); std::string line;
    while (std::getline(iss, line)) {
        std::string t = detail::trim(line);
        if (t.rfind("VAProfile", 0) == 0 && t.find("VAEntrypoint") != std::string::npos) rec.items.push_back(t);
    }
    if (rec.items.empty()) { rec.state = CapabilityState::Unknown; rec.evidence.status = ProbeStatus::Inconclusive; rec.detail = "vainfo exited cleanly but listed no codec profiles."; }
    else { rec.state = CapabilityState::Validated; rec.detail = "VA-API reported " + std::to_string(rec.items.size()) + " codec/entrypoint capability record(s)."; }
    return rec;
}

inline bool vaapi_supports_codec(const CapabilityRecord& vaapi, const std::string& profile_substr) {
    if (vaapi.state != CapabilityState::Validated) return false;
    std::string needle = detail::to_lower(profile_substr);
    for (const auto& item : vaapi.items) if (detail::to_lower(item).find(needle) != std::string::npos) return true;
    return false;
}

inline std::string pci_from_dri_prime_environment(const std::string& environment) {
    const std::string marker = "DRI_PRIME=pci-";
    const size_t pos = environment.find(marker);
    if (pos == std::string::npos) return {};
    const size_t begin = pos + marker.size();
    const size_t end = environment.find_first_of(" \t", begin);
    std::string token = environment.substr(begin, end == std::string::npos ? end : end - begin);
    if (!token.empty() && token.back() == '!') token.pop_back();
    for (char& c : token) if (c == '_') c = ':';
    const size_t last_colon = token.rfind(':');
    if (last_colon != std::string::npos) token[last_colon] = '.';
    return detail::is_valid_pci_address(token) ? detail::to_lower(token) : std::string();
}

inline SwitcherooStatus parse_switcherooctl_list_output(const std::string& output,
                                                         const std::vector<GpuDevice>& gpus) {
    SwitcherooStatus st;
    st.binary_present = true;
    st.service_queried = true;
    SwitcherooGpu current;
    bool have_current = false;
    auto commit = [&]() {
        if (!have_current) return;
        if (!current.pci_address.empty()) st.gpu_indices[current.pci_address] = current.index;
        st.gpu_names.push_back(current.name);
        st.devices.push_back(current);
        current = SwitcherooGpu{};
        have_current = false;
    };
    std::istringstream iss(output);
    std::string line;
    while (std::getline(iss, line)) {
        const std::string t = detail::trim(line);
        if (t.rfind("Device:", 0) == 0) {
            commit();
            try { current.index = static_cast<unsigned>(std::stoul(detail::trim(t.substr(7)))); have_current = true; }
            catch (...) { have_current = false; }
        } else if (!have_current) continue;
        else if (t.rfind("Name:", 0) == 0) current.name = detail::trim(t.substr(5));
        else if (t.rfind("Default:", 0) == 0) current.is_default = detail::to_lower(detail::trim(t.substr(8))) == "yes";
        else if (t.rfind("Discrete:", 0) == 0) {
            const std::string dv = detail::to_lower(detail::trim(t.substr(9)));
            if (dv == "yes" || dv == "true" || dv == "1") {
                current.is_discrete = true;
                current.is_discrete_reported = true;
            } else if (dv == "no" || dv == "false" || dv == "0") {
                current.is_discrete = false;
                current.is_discrete_reported = false;
            }
        }
        else if (t.rfind("Environment:", 0) == 0) {
            current.environment = detail::trim(t.substr(12));
            current.env_vars = parse_switcheroo_env_vars(current.environment);
            current.pci_address = pci_from_dri_prime_environment(current.environment);
        }
    }
    commit();
    std::vector<unsigned> unmapped_nvidia;
    for (const auto& device : st.devices)
        if (device.pci_address.empty() && device.environment.find("__NV_PRIME_RENDER_OFFLOAD=1") != std::string::npos)
            unmapped_nvidia.push_back(device.index);
    std::vector<std::string> nvidia_pci;
    for (const auto& gpu : gpus)
        if (gpu.vendor_id == "10de" && gpu.driver_family == DriverFamily::NvidiaProprietary)
            nvidia_pci.push_back(gpu.pci_address);
    if (unmapped_nvidia.size() == 1 && nvidia_pci.size() == 1)
        st.gpu_indices[nvidia_pci.front()] = unmapped_nvidia.front();
    st.service_available = !st.devices.empty();
    st.has_dual_gpu = st.devices.size() >= 2;
    st.state = st.devices.empty() ? CapabilityState::Unknown : CapabilityState::Available;
    if (st.devices.empty()) st.error_message = "switcherooctl returned no GPU entries.";
    return st;
}

inline void apply_switcheroo_roles(std::vector<GpuDevice>& gpus,
                                   const SwitcherooStatus& switcheroo) {
    for (auto& gpu : gpus) {
        auto idx_it = switcheroo.gpu_indices.find(detail::to_lower(gpu.pci_address));
        for (const auto& sw_dev : switcheroo.devices) {
            const bool matches =
                (!sw_dev.pci_address.empty() &&
                 detail::to_lower(sw_dev.pci_address) == detail::to_lower(gpu.pci_address)) ||
                (idx_it != switcheroo.gpu_indices.end() && sw_dev.index == idx_it->second);
            if (!matches) continue;
            if (sw_dev.is_discrete_reported.has_value()) {
                gpu.role = *sw_dev.is_discrete_reported ? GpuRole::Discrete : GpuRole::Integrated;
                gpu.role_source = "switcheroo_control";
            }
            break;
        }
    }
}

inline std::string find_default_gpu_pci(const std::vector<GpuDevice>& gpus,
                                        const SwitcherooStatus& switcheroo) {
    for (const auto& sw_dev : switcheroo.devices) {
        if (!sw_dev.is_default) continue;
        if (!sw_dev.pci_address.empty()) return detail::to_lower(sw_dev.pci_address);
        for (const auto& kv : switcheroo.gpu_indices) {
            if (kv.second == sw_dev.index) return detail::to_lower(kv.first);
        }
    }
    std::string boot_pci;
    int boot_count = 0;
    for (const auto& g : gpus) {
        if (!g.bound_driver.empty() && g.has_render_node && g.render_node_accessible && g.is_boot_vga) {
            boot_pci = detail::to_lower(g.pci_address);
            ++boot_count;
        }
    }
    return boot_count == 1 ? boot_pci : std::string();
}

inline const GpuDevice* find_unambiguous_gpu_by_role(const std::vector<GpuDevice>& gpus,
                                                     GpuRole wanted_role) {
    const GpuDevice* match = nullptr;
    for (const auto& g : gpus) {
        if (g.bound_driver.empty() || !g.has_render_node || !g.render_node_accessible) continue;
        if (g.role != wanted_role) continue;
        if (match) return nullptr;
        match = &g;
    }
    return match;
}

inline OffloadMethod preferred_offload_method_for_gpu(const GpuDevice& gpu,
                                                      const SwitcherooStatus& switcheroo) {
    if (switcheroo.service_available && !switcheroo.query_failed &&
        switcheroo.gpu_indices.count(detail::to_lower(gpu.pci_address))) {
        return OffloadMethod::SwitcherooControl;
    }
    if (gpu.driver_family == DriverFamily::IntelMesa ||
        gpu.driver_family == DriverFamily::AmdMesa ||
        gpu.driver_family == DriverFamily::NouveauMesa) {
        return OffloadMethod::MesaDriPrime;
    }
    if (gpu.driver_family == DriverFamily::NvidiaProprietary) {
        return OffloadMethod::NvidiaPrimeOffload;
    }
    return OffloadMethod::Unsupported;
}

inline ProbeRunResult make_shell_probe_result(const std::string& raw) {
    ProbeRunResult res;
    const std::string marker = "\n__XL_EXIT__:";
    const size_t pos = raw.rfind(marker);
    if (pos == std::string::npos) {
        res.status = ProbeStatus::Inconclusive; res.output = raw;
        res.error_message = "Probe did not emit an exit status marker."; return res;
    }
    res.output = raw.substr(0, pos);
    const std::string code_str = detail::trim(raw.substr(pos + marker.size()));
    char* endp = nullptr;
    const long code = std::strtol(code_str.c_str(), &endp, 10);
    if (code_str.empty() || endp == code_str.c_str() || *endp != '\0' || code < 0 || code > 255) {
        res.status = ProbeStatus::Inconclusive;
        res.error_message = "Probe emitted an invalid exit status marker."; return res;
    }
    res.exit_code = static_cast<int>(code);
    if (res.exit_code == 0) res.status = ProbeStatus::Succeeded;
    else if (res.exit_code == 127) { res.status = ProbeStatus::ToolMissing; res.error_message = "Optional diagnostic tool is not installed."; }
    else if (res.exit_code == 125) { res.status = ProbeStatus::Inconclusive; res.error_message = "Probe was skipped because the timeout utility is unavailable; no unbounded diagnostic was started."; }
    else if (res.exit_code == 124 || res.exit_code == 137) { res.status = ProbeStatus::TimedOut; res.error_message = "Probe timed out and was terminated."; }
    else { res.status = ProbeStatus::Failed; res.error_message = "Probe exited with code " + std::to_string(res.exit_code); }
    return res;
}

inline SwitcherooStatus parse_switcherooctl_probe_result(const ProbeRunResult& run,
                                                         const std::vector<GpuDevice>& gpus = {}) {
    if (run.status == ProbeStatus::ToolMissing) {
        SwitcherooStatus st; st.state = CapabilityState::NotApplicable;
        st.error_message = "switcherooctl is not installed (optional native integration)."; return st;
    }
    if (run.status != ProbeStatus::Succeeded) {
        SwitcherooStatus st;
        st.binary_present = run.status != ProbeStatus::Inconclusive || run.exit_code == 125;
        st.service_queried = run.status != ProbeStatus::Inconclusive;
        st.query_failed = true;
        st.state = run.status == ProbeStatus::Inconclusive ? CapabilityState::Unknown : CapabilityState::Failed;
        st.error_message = run.error_message.empty() ? "switcherooctl list failed." : run.error_message;
        return st;
    }
    return parse_switcherooctl_list_output(run.output, gpus);
}

inline SwitcherooStatus query_switcheroo_control(const std::vector<GpuDevice>& gpus = {}) {
    return parse_switcherooctl_probe_result(run_probe_bounded({"switcherooctl", "list"}, 2000, 32768), gpus);
}

namespace detail {
inline std::string strip_picom_inline_comment(const std::string& line) {
    bool in_double=false, in_single=false, escaped=false;
    for (size_t i=0;i<line.size();++i) {
        const char ch=line[i];
        if (escaped) { escaped=false; continue; }
        if (in_double) { if (ch=='\\') escaped=true; else if (ch=='"') in_double=false; continue; }
        if (in_single) { if (ch=='\\') escaped=true; else if (ch=='\'') in_single=false; continue; }
        if (ch=='"') in_double=true;
        else if (ch=='\'') in_single=true;
        else if (ch=='#' || (ch=='/' && i+1<line.size() && line[i+1]=='/')) return line.substr(0,i);
    }
    return line;
}
inline std::string unquote_picom_value(std::string val) {
    val=trim(val); if (!val.empty() && val.back()==';') val.pop_back(); val=trim(val);
    if (val.size()>=2 && ((val.front()=='"' && val.back()=='"') || (val.front()=='\'' && val.back()=='\''))) val=val.substr(1,val.size()-2);
    return trim(val);
}
struct PicomCliInfo { std::string backend, config_path, printable_args; };
inline PicomCliInfo parse_picom_cli_args(const std::string& raw_args) {
    PicomCliInfo info; std::vector<std::string> tokens;
    if (raw_args.find('\x1f')!=std::string::npos) {
        size_t start=0;
        while(start<=raw_args.size()) {
            const size_t sep=raw_args.find('\x1f',start);
            std::string tok=trim(raw_args.substr(start,sep==std::string::npos?sep:sep-start));
            if(!tok.empty()) tokens.push_back(std::move(tok));
            if (sep == std::string::npos) {
                break;
            }
            start = sep + 1;
        }
    } else { std::istringstream iss(raw_args); std::string tok; while(iss>>tok) tokens.push_back(std::move(tok)); }
    for(size_t i=0;i<tokens.size();++i) {
        if(!info.printable_args.empty()) info.printable_args.push_back(' ');
        info.printable_args+=tokens[i]; const std::string& t=tokens[i];
        if(t=="--backend" && i+1<tokens.size()) { info.backend=to_lower(trim(tokens[++i])); info.printable_args.push_back(' '); info.printable_args+=tokens[i]; }
        else if(t.rfind("--backend=",0)==0) info.backend=to_lower(trim(t.substr(10)));
        else if(t=="--config" && i+1<tokens.size()) { info.config_path=trim(tokens[++i]); info.printable_args.push_back(' '); info.printable_args+=tokens[i]; }
        else if(t.rfind("--config=",0)==0) info.config_path=trim(t.substr(9));
    }
    return info;
}
} // namespace detail

inline CompositorStatus evaluate_picom_config(const std::string& config_text,
                                              const std::string& config_path,
                                              bool is_running,
                                              bool glx_hardware_ok,
                                              const std::string& version = {},
                                              const std::string& process_args = {},
                                              bool glx_probe_known = true) {
    CompositorStatus cs; cs.running=is_running; cs.config_path=config_path;
    cs.config_exists=!detail::trim(config_text).empty(); cs.version=version;
    std::istringstream iss(config_text); std::string line;
    while(std::getline(iss,line)) {
        std::string t=detail::trim(line);
        if(t.empty() || t[0]=='#' || t[0]==';') continue;
        t=detail::trim(detail::strip_picom_inline_comment(t));
        const size_t eq=t.find('='); if(eq==std::string::npos) continue;
        const std::string key=detail::to_lower(detail::trim(t.substr(0,eq)));
        const std::string val=detail::unquote_picom_value(t.substr(eq+1));
        if(key=="backend") cs.configured_backend=detail::to_lower(val);
        else if(key=="vsync") { const std::string v=detail::to_lower(val); if(v=="true"||v=="1") cs.vsync_enabled=true; else if(v=="false"||v=="0") cs.vsync_enabled=false; }
    }
    const detail::PicomCliInfo cli=detail::parse_picom_cli_args(process_args);
    cs.process_args=cli.printable_args;
    if(!cli.backend.empty()) { cs.effective_backend=cli.backend; cs.backend_source="cli_flag"; cs.config_overridden_by_cli=!cs.configured_backend.empty() && cli.backend!=cs.configured_backend; }
    else if(!cs.configured_backend.empty()) { cs.effective_backend=cs.configured_backend; cs.backend_source="config_file"; }
    else cs.backend_source="unknown";
    const bool cli_config_mismatch=!cli.config_path.empty() && !config_path.empty() && cli.config_path!=config_path;
    cs.evidence.probe_command=is_running?"proc_cmdline+picom_config":"picom_config";
    cs.evidence.timestamp=detail::iso_timestamp_now();
    if(!is_running) {
        cs.backend_state=CapabilityState::NotTested; cs.evidence.status=ProbeStatus::NotRun;
        if(cs.configured_backend.empty()) cs.note="Picom is not running and no backend was found in "+config_path+".";
        else {
            cs.note="Picom is not running; configured backend '"+cs.configured_backend+"' is not active or runtime-validated.";
            if(cs.configured_backend=="glx" && glx_probe_known && !glx_hardware_ok) { cs.note+=" Active X display GLX validation also did not pass."; cs.fallback_guidance="Keep a safe fallback (e.g., xrender) tested explicitly; do not assume EGL is universally preferable."; }
        }
        return cs;
    }
    if(cs.effective_backend.empty()) { cs.backend_state=CapabilityState::Unknown; cs.evidence.status=ProbeStatus::Inconclusive; cs.note="Picom is running, but neither its CLI flags nor "+config_path+" identified a backend."; return cs; }
    if(cs.effective_backend=="glx") {
        if(!glx_probe_known) { cs.backend_state=CapabilityState::Unknown; cs.evidence.status=ProbeStatus::Inconclusive; cs.note="Picom is running with GLX selected ("+cs.backend_source+"), but active X display GLX validation has not run or completed."; }
        else if(!glx_hardware_ok) { cs.backend_state=CapabilityState::Failed; cs.evidence.status=ProbeStatus::Failed; cs.note="Picom requests GLX ("+cs.backend_source+"), but hardware GLX validation did not pass on the active display."; cs.fallback_guidance="Keep a safe fallback (e.g., xrender) tested explicitly; do not assume EGL is universally preferable."; }
        else { cs.backend_state=CapabilityState::Available; cs.evidence.status=ProbeStatus::Inconclusive; cs.note="Picom is running with GLX selected ("+cs.backend_source+") and active X display GLX passed hardware validation; compositor rendering path is not directly confirmed."; }
    } else { cs.backend_state=CapabilityState::Available; cs.evidence.status=ProbeStatus::Inconclusive; cs.note="Picom is running with backend '"+cs.effective_backend+"' ("+cs.backend_source+"); compositor initialization and active rendering path are not directly confirmed."; }
    if(cs.config_overridden_by_cli) cs.note+=" CLI --backend overrides config backend '"+cs.configured_backend+"'.";
    if(cli_config_mismatch) cs.note+=" Process --config '"+cli.config_path+"' differs from parsed config '"+config_path+"'.";
    return cs;
}

inline void append_unset_keys_except(std::vector<std::string>& out,
                                     const std::map<std::string, std::string>& keep) {
    for (const auto& k : managed_gpu_env_keys()) {
        if (keep.count(k) == 0 && std::find(out.begin(), out.end(), k) == out.end()) {
            out.push_back(k);
        }
    }
}

inline std::string strip_dri_prime_bang(std::string val) {
    if (!val.empty() && val.back() == '!') val.pop_back();
    return val;
}

inline std::map<std::string, std::string> build_direct_env_for_gpu(
    const GpuDevice& target,
    const std::vector<GpuDevice>& gpus,
    bool vulkan_restrict_device = false,
    std::string* out_error = nullptr) {
    std::map<std::string, std::string> env;
    const bool is_mesa = (target.driver_family == DriverFamily::IntelMesa ||
                          target.driver_family == DriverFamily::AmdMesa ||
                          target.driver_family == DriverFamily::NouveauMesa);
    if (is_mesa) {
        if (!detail::is_valid_pci_address(target.pci_address)) {
            if (out_error) *out_error = "Invalid PCI address for Mesa DRI_PRIME selection.";
            return {};
        }
        // Mesa 25.x silently falls back to the primary GPU on GLX/EGL X11 when
        // DRI_PRIME carries a trailing '!' selector. Keep DRI_PRIME clean for
        // GLX/EGL and express strict Vulkan device restriction via
        // MESA_VK_DEVICE_SELECT instead.
        env["DRI_PRIME"] = detail::pci_to_dri_prime_token(target.pci_address, false);
        if (vulkan_restrict_device &&
            target.vendor_id.size() == 4 && target.device_id.size() == 4) {
            env["MESA_VK_DEVICE_SELECT"] =
                detail::to_lower(target.vendor_id) + ":" + detail::to_lower(target.device_id) + "!";
        }
        return env;
    }
    if (target.driver_family == DriverFamily::NvidiaProprietary) {
        const size_t nvidia_device_count = static_cast<size_t>(std::count_if(gpus.begin(), gpus.end(),
            [](const GpuDevice& gpu) { return gpu.vendor_id == "10de"; }));
        if (nvidia_device_count != 1) {
            if (out_error) {
                *out_error = "Multiple NVIDIA devices are present; use switcherooctl when it can map the selected PCI device.";
            }
            return {};
        }
        env["__NV_PRIME_RENDER_OFFLOAD"] = "1";
        env["__GLX_VENDOR_LIBRARY_NAME"] = "nvidia";
        env["__VK_LAYER_NV_optimus"] = "NVIDIA_only";
        return env;
    }
    if (out_error) {
        *out_error = target.legacy_no_modern_nvidia_offload
            ? "Legacy NVIDIA driver or Nouveau detected; modern proprietary NVIDIA PRIME Render Offload is not supported."
            : ("No direct offload env mapping for driver '" + target.bound_driver + "'.");
    }
    return {};
}

inline LaunchPlan build_launch_plan(const AppGpuPreference& pref,
                                    const std::vector<GpuDevice>& gpus,
                                    const SwitcherooStatus& switcheroo) {
    LaunchPlan plan; plan.exec_path = pref.exec_path; plan.args = pref.args;
    if (pref.method == OffloadMethod::SystemDefault) {
        plan.allowed = true;
        plan.env_unset = managed_gpu_env_keys();
        plan.explanation = "Using system default GPU selection policy (clearing any inherited GCM GPU overrides).";
        return plan;
    }
    const size_t usable_gpu_count = static_cast<size_t>(std::count_if(gpus.begin(), gpus.end(),
        [](const GpuDevice& gpu) { return !gpu.bound_driver.empty() && gpu.has_render_node && gpu.render_node_accessible; }));
    if (usable_gpu_count < 2) {
        plan.allowed = false;
        plan.explanation = "Fewer than two GPUs have accessible DRM render nodes; offload preference is not applicable. Launch uses system default.";
        return plan;
    }
    const GpuDevice* target = nullptr;
    for (const auto& g : gpus) {
        if (!pref.target_pci_address.empty() && detail::to_lower(g.pci_address) == detail::to_lower(pref.target_pci_address)) { target = &g; break; }
    }
    if (!target) { plan.allowed = false; plan.effective_method = OffloadMethod::Unsupported; plan.explanation = "Requested target GPU (" + pref.target_pci_address + ") was not found in current inventory."; return plan; }
    if (!target->has_render_node || !target->render_node_accessible) { plan.allowed = false; plan.effective_method = OffloadMethod::Unsupported; plan.explanation = !target->has_render_node ? "Target GPU has no DRM render node." : "Target GPU render node is not accessible by the current session."; return plan; }
    if (pref.method == OffloadMethod::SwitcherooControl) {
        auto it = switcheroo.gpu_indices.find(detail::to_lower(target->pci_address));
        if (switcheroo.service_available && !switcheroo.query_failed && it != switcheroo.gpu_indices.end()) {
            plan.allowed = true; plan.effective_method = OffloadMethod::SwitcherooControl;
            plan.target_pci_address = target->pci_address;
            plan.exec_path = "switcherooctl";
            plan.args = {"launch", "--gpu", std::to_string(it->second), pref.exec_path};
            for (const auto& a : pref.args) plan.args.push_back(a);
            for (const auto& sw_dev : switcheroo.devices) {
                if (sw_dev.index == it->second) {
                    plan.preview_env = sw_dev.env_vars;
                    if (auto dp = plan.preview_env.find("DRI_PRIME"); dp != plan.preview_env.end()) {
                        dp->second = strip_dri_prime_bang(dp->second);
                    }
                    break;
                }
            }
            // Clear stale GCM session vars before delegating to switcherooctl so
            // conflicting keys from a different global policy do not leak through.
            plan.env_unset = managed_gpu_env_keys();
            plan.explanation = "Launching on GPU " + target->pci_address + " through switcherooctl."; return plan;
        }
        plan.allowed = false; plan.effective_method = OffloadMethod::Unsupported;
        plan.explanation = switcheroo.query_failed ? ("switcheroo-control query failed: " + switcheroo.error_message)
            : "switcheroo-control could not map the requested PCI GPU to a launch index.";
        return plan;
    }
    if (pref.method == OffloadMethod::MesaDriPrime) {
        bool is_mesa = (target->driver_family == DriverFamily::IntelMesa || target->driver_family == DriverFamily::AmdMesa || target->driver_family == DriverFamily::NouveauMesa);
        if (!is_mesa || !detail::is_valid_pci_address(target->pci_address)) {
            plan.allowed = false; plan.effective_method = OffloadMethod::Unsupported;
            plan.explanation = !is_mesa ? ("Mesa DRI_PRIME is not applicable to non-Mesa driver '" + target->bound_driver + "'.") : "Invalid PCI address for Mesa DRI_PRIME selection.";
            return plan;
        }
        plan.allowed = true; plan.effective_method = OffloadMethod::MesaDriPrime;
        plan.target_pci_address = target->pci_address;
        plan.env_overrides = build_direct_env_for_gpu(*target, gpus, pref.vulkan_restrict_device);
        append_unset_keys_except(plan.env_unset, plan.env_overrides);
        plan.preview_env = plan.env_overrides;
        plan.explanation = pref.vulkan_restrict_device
            ? ("Per-process Mesa DRI_PRIME (GLX/EGL) + MESA_VK_DEVICE_SELECT (Vulkan) for PCI " + target->pci_address + ".")
            : ("Per-process Mesa DRI_PRIME using stable PCI identity " + target->pci_address + ".");
        return plan;
    }
    if (pref.method == OffloadMethod::NvidiaPrimeOffload) {
        std::string err;
        auto env = build_direct_env_for_gpu(*target, gpus, false, &err);
        if (env.empty()) {
            plan.allowed = false; plan.effective_method = OffloadMethod::Unsupported;
            plan.explanation = err.empty()
                ? ("NVIDIA PRIME Render Offload requires a verified modern proprietary driver, got '" + target->bound_driver + "'.")
                : err;
            return plan;
        }
        plan.allowed = true; plan.effective_method = OffloadMethod::NvidiaPrimeOffload;
        plan.target_pci_address = target->pci_address;
        plan.env_overrides = std::move(env);
        append_unset_keys_except(plan.env_unset, plan.env_overrides);
        plan.preview_env = plan.env_overrides;
        plan.explanation = "Per-process NVIDIA PRIME Render Offload enabled; the X server must expose a compatible PRIME offload provider."; return plan;
    }
    plan.allowed = false; plan.effective_method = OffloadMethod::Unsupported; plan.explanation = "Requested offload method is unsupported."; return plan;
}

inline LaunchPlan build_effective_launch_plan(
    const std::optional<AppGpuPreference>& explicit_override,
    bool desktop_prefers_discrete,
    DefaultGpuPolicy default_policy,
    const std::string& default_policy_pci,
    const std::vector<GpuDevice>& gpus,
    const SwitcherooStatus& switcheroo,
    const std::string& exec_path,
    const std::vector<std::string>& args,
    bool allow_direct_fallback_when_sw_missing = true) {
    LaunchPlan base;
    base.exec_path = exec_path;
    base.args = args;

    const size_t usable_gpu_count = static_cast<size_t>(std::count_if(gpus.begin(), gpus.end(),
        [](const GpuDevice& g) { return !g.bound_driver.empty() && g.has_render_node && g.render_node_accessible; }));
    const std::string default_pci = find_default_gpu_pci(gpus, switcheroo);

    auto make_for_gpu = [&](const GpuDevice& gpu, bool restrict_vk, const char* source) -> LaunchPlan {
        if (!default_pci.empty() && detail::to_lower(gpu.pci_address) == default_pci) {
            LaunchPlan keep = base;
            keep.allowed = true;
            keep.effective_method = OffloadMethod::SystemDefault;
            keep.target_pci_address = gpu.pci_address;
            keep.decision_source = std::string(source) + "_already_default";
            keep.explanation = "Target GPU (" + gpu.pci_address + ") is already the system default; no offload variables injected.";
            return keep;
        }
        AppGpuPreference p;
        p.exec_path = exec_path;
        p.args = args;
        p.target_pci_address = gpu.pci_address;
        p.vulkan_restrict_device = restrict_vk;
        p.method = preferred_offload_method_for_gpu(gpu, switcheroo);
        LaunchPlan out = build_launch_plan(p, gpus, switcheroo);
        out.decision_source = source;
        return out;
    };

    // 1. Explicit per-app override (including pinned System default).
    if (explicit_override.has_value()) {
        AppGpuPreference p = *explicit_override;
        p.exec_path = exec_path;
        p.args = args;
        if (p.method == OffloadMethod::SystemDefault) {
            base.allowed = true;
            base.decision_source = "per_app_pinned_default";
            base.env_unset = managed_gpu_env_keys();
            base.explanation = "Application is explicitly pinned to System default (clearing any inherited GCM GPU overrides).";
            return base;
        }
        LaunchPlan out = build_launch_plan(p, gpus, switcheroo);
        out.decision_source = "per_app_override";
        if (!out.allowed && allow_direct_fallback_when_sw_missing &&
            p.method == OffloadMethod::SwitcherooControl && usable_gpu_count >= 2 &&
            (!switcheroo.service_available || switcheroo.query_failed)) {
            for (const auto& g : gpus) {
                if (detail::to_lower(g.pci_address) != detail::to_lower(p.target_pci_address)) continue;
                OffloadMethod fb_method = OffloadMethod::Unsupported;
                if (g.driver_family == DriverFamily::IntelMesa ||
                    g.driver_family == DriverFamily::AmdMesa ||
                    g.driver_family == DriverFamily::NouveauMesa) fb_method = OffloadMethod::MesaDriPrime;
                else if (g.driver_family == DriverFamily::NvidiaProprietary) fb_method = OffloadMethod::NvidiaPrimeOffload;
                if (fb_method != OffloadMethod::Unsupported) {
                    p.method = fb_method;
                    LaunchPlan fb = build_launch_plan(p, gpus, switcheroo);
                    if (fb.allowed) {
                        fb.decision_source = "per_app_override_direct_fallback";
                        fb.explanation += " (switcheroo-control unavailable; used direct offload fallback.)";
                        return fb;
                    }
                }
                break;
            }
        }
        return out;
    }

    if (usable_gpu_count < 2) {
        base.allowed = true;
        base.decision_source = "single_gpu";
        base.explanation = "Fewer than two usable GPUs detected; using system default.";
        return base;
    }

    // 2. .desktop discrete-GPU hint (only when a Discrete GPU is unambiguously identified).
    if (desktop_prefers_discrete) {
        if (const GpuDevice* dgpu = find_unambiguous_gpu_by_role(gpus, GpuRole::Discrete)) {
            return make_for_gpu(*dgpu, false, "desktop_hint");
        }
        base.allowed = true;
        base.decision_source = "desktop_hint_ambiguous";
        base.explanation = "Desktop entry requested a non-default/discrete GPU, but no single discrete GPU could be unambiguously identified; using system default.";
        return base;
    }

    // 3. Global default policy for launched applications (never exported into X/Picom/Xlight).
    if (default_policy == DefaultGpuPolicy::PowerSaving) {
        if (const GpuDevice* igpu = find_unambiguous_gpu_by_role(gpus, GpuRole::Integrated)) {
            return make_for_gpu(*igpu, false, "default_policy");
        }
        base.allowed = true;
        base.decision_source = "default_policy_ambiguous";
        base.explanation = "Power-saving policy requested, but no single integrated GPU could be unambiguously identified; using system default.";
        return base;
    }
    if (default_policy == DefaultGpuPolicy::HighPerformance) {
        if (const GpuDevice* dgpu = find_unambiguous_gpu_by_role(gpus, GpuRole::Discrete)) {
            return make_for_gpu(*dgpu, false, "default_policy");
        }
        base.allowed = true;
        base.decision_source = "default_policy_ambiguous";
        base.explanation = "High-performance policy requested, but no single discrete GPU could be unambiguously identified; using system default.";
        return base;
    }
    if (default_policy == DefaultGpuPolicy::SpecificGpu && !default_policy_pci.empty()) {
        for (const auto& g : gpus) {
            if (detail::to_lower(g.pci_address) == detail::to_lower(default_policy_pci) &&
                !g.bound_driver.empty() && g.has_render_node && g.render_node_accessible) {
                return make_for_gpu(g, false, "default_policy");
            }
        }
        base.allowed = true;
        base.decision_source = "default_policy_unavailable";
        base.explanation = "Configured default GPU (" + default_policy_pci + ") is missing or inaccessible; using system default.";
        return base;
    }

    base.allowed = true;
    base.decision_source = "system_default";
    base.explanation = "Using system default GPU selection policy (no environment overrides injected).";
    return base;
}

inline std::filesystem::path default_environment_d_path() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return std::filesystem::path(xdg) / "environment.d" / "90-xlight-gcm.conf";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / ".config" / "environment.d" / "90-xlight-gcm.conf";
    }
    return {};
}

// Compute a flat KEY=VALUE session environment plan suitable for environment.d,
// dbus-update-activation-environment, and `systemctl --user set-environment`.
// Xorg/Picom are kept isolated by applying this strictly to the activation/app
// environment rather than mutating Xorg config or the compositor process.
inline SessionEnvPlan build_session_env_plan(
    DefaultGpuPolicy default_policy,
    const std::string& default_policy_pci,
    const std::vector<GpuDevice>& gpus,
    const SwitcherooStatus& switcheroo) {
    SessionEnvPlan plan;
    plan.env_unset = managed_gpu_env_keys();

    if (default_policy == DefaultGpuPolicy::SystemDefault) {
        plan.reason = "Global session policy is system_default; clearing GCM-managed GPU env vars.";
        return plan;
    }

    const size_t usable_gpu_count = static_cast<size_t>(std::count_if(gpus.begin(), gpus.end(),
        [](const GpuDevice& g) { return !g.bound_driver.empty() && g.has_render_node && g.render_node_accessible; }));
    if (usable_gpu_count < 2) {
        plan.decision_source = "single_gpu";
        plan.reason = "Fewer than two usable GPUs detected; clearing GCM-managed GPU env vars.";
        return plan;
    }

    const GpuDevice* target = nullptr;
    if (default_policy == DefaultGpuPolicy::PowerSaving) {
        target = find_unambiguous_gpu_by_role(gpus, GpuRole::Integrated);
        if (!target) {
            plan.decision_source = "default_policy_ambiguous";
            plan.reason = "Power-saving policy requested, but no single integrated GPU could be unambiguously identified.";
            return plan;
        }
    } else if (default_policy == DefaultGpuPolicy::HighPerformance) {
        target = find_unambiguous_gpu_by_role(gpus, GpuRole::Discrete);
        if (!target) {
            plan.decision_source = "default_policy_ambiguous";
            plan.reason = "High-performance policy requested, but no single discrete GPU could be unambiguously identified.";
            return plan;
        }
    } else if (default_policy == DefaultGpuPolicy::SpecificGpu && !default_policy_pci.empty()) {
        for (const auto& g : gpus) {
            if (detail::to_lower(g.pci_address) == detail::to_lower(default_policy_pci) &&
                !g.bound_driver.empty() && g.has_render_node && g.render_node_accessible) {
                target = &g;
                break;
            }
        }
        if (!target) {
            plan.decision_source = "default_policy_unavailable";
            plan.reason = "Configured default GPU (" + default_policy_pci + ") is missing or inaccessible.";
            return plan;
        }
    }

    if (!target) return plan;

    const std::string default_pci = find_default_gpu_pci(gpus, switcheroo);
    if (!default_pci.empty() && detail::to_lower(target->pci_address) == default_pci) {
        plan.target_pci_address = target->pci_address;
        plan.decision_source = "default_policy_already_default";
        plan.reason = "Target GPU (" + target->pci_address + ") is already the system default; clearing GCM offload env vars.";
        return plan;
    }

    std::map<std::string, std::string> env;
    // Prefer switcheroo-control's allowlisted env vars when available and safe,
    // normalizing out trailing '!' on DRI_PRIME (which breaks Mesa GLX/EGL).
    if (switcheroo.service_available && !switcheroo.query_failed) {
        if (auto it = switcheroo.gpu_indices.find(detail::to_lower(target->pci_address));
            it != switcheroo.gpu_indices.end()) {
            for (const auto& sw_dev : switcheroo.devices) {
                if (sw_dev.index == it->second) {
                    env = sw_dev.env_vars;
                    if (auto dp = env.find("DRI_PRIME"); dp != env.end()) {
                        dp->second = strip_dri_prime_bang(dp->second);
                    }
                    break;
                }
            }
        }
    }

    std::string direct_err;
    if (env.empty()) {
        env = build_direct_env_for_gpu(*target, gpus, false, &direct_err);
    }
    if (env.empty()) {
        plan.decision_source = "default_policy_unsupported";
        plan.reason = direct_err.empty()
            ? ("No session-exportable GPU env mapping available for " + target->pci_address + ".")
            : direct_err;
        return plan;
    }

    plan.active = true;
    plan.decision_source = "default_policy";
    plan.target_pci_address = target->pci_address;
    plan.env_set = std::move(env);
    plan.env_unset.clear();
    append_unset_keys_except(plan.env_unset, plan.env_set);
    plan.reason = "Exporting session-wide GPU defaults for " + target->pci_address +
                  " (Xorg/Picom remain isolated; VA-API LIBVA_DRIVER_NAME left untouched to preserve codec support).";
    return plan;
}

inline std::string format_environment_d_contents(const SessionEnvPlan& plan) {
    std::ostringstream out;
    out << "# Managed by Xlight GCM (Settings -> Graphics & GPU). Do not edit by hand.\n"
        << "# Target PCI: " << plan.target_pci_address << "\n";
    for (const auto& kv : plan.env_set) {
        out << kv.first << "=" << kv.second << "\n";
    }
    return out.str();
}

inline bool sync_environment_d_file(
    const SessionEnvPlan& plan,
    const std::filesystem::path& file_path = default_environment_d_path()) {
    if (file_path.empty()) return false;
    if (!plan.active) {
        struct stat lst{};
        if (::lstat(file_path.c_str(), &lst) != 0) return errno == ENOENT;
        if (!S_ISREG(lst.st_mode) || lst.st_uid != ::geteuid()) return false;
        return ::unlink(file_path.c_str()) == 0 || errno == ENOENT;
    }

    std::error_code ec;
    if (file_path.has_parent_path()) std::filesystem::create_directories(file_path.parent_path(), ec);
    if (ec) return false;

    std::string temp_pattern = file_path.string() + ".tmp.XXXXXX";
    std::vector<char> temp_name(temp_pattern.begin(), temp_pattern.end());
    temp_name.push_back('\0');
    const int fd = ::mkstemp(temp_name.data());
    if (fd < 0) return false;
    const std::string tmp(temp_name.data());
    auto discard_temp = [&]() { ::close(fd); ::unlink(tmp.c_str()); };
    if (::fchmod(fd, 0600) != 0) { discard_temp(); return false; }

    const std::string contents = format_environment_d_contents(plan);
    size_t offset = 0;
    while (offset < contents.size()) {
        const ssize_t n = ::write(fd, contents.data() + offset, contents.size() - offset);
        if (n < 0) {
            if (errno == EINTR) continue;
            discard_temp(); return false;
        }
        if (n == 0) { discard_temp(); return false; }
        offset += static_cast<size_t>(n);
    }
    if (::fsync(fd) != 0) { discard_temp(); return false; }
    if (::close(fd) != 0) { ::unlink(tmp.c_str()); return false; }
    if (::rename(tmp.c_str(), file_path.c_str()) != 0) { ::unlink(tmp.c_str()); return false; }
    if (file_path.has_parent_path()) {
        const int dirfd = ::open(file_path.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dirfd >= 0) { (void)::fsync(dirfd); ::close(dirfd); }
    }
    return true;
}

inline std::string quote_posix_token(const std::string& s) {
    std::string r = "'";
    for (char c : s) r += (c == '\'') ? "'\\''" : std::string(1, c);
    r += "'";
    return r;
}

inline std::string build_dbus_systemd_sync_command(const SessionEnvPlan& plan) {
    std::ostringstream cmd;
    cmd << "if [ -n \"${DBUS_SESSION_BUS_ADDRESS:-}\" ]; then ";
    if (!plan.env_unset.empty()) {
        std::string unset_args;
        for (const auto& k : plan.env_unset) {
            if (!is_allowed_switcheroo_env_key(k)) continue;
            unset_args += " " + quote_posix_token(k);
        }
        if (!unset_args.empty()) {
            cmd << "if command -v systemctl >/dev/null 2>&1; then systemctl --user unset-environment"
                << unset_args << " >/dev/null 2>&1 || true; fi; ";
        }
    }
    if (!plan.env_set.empty()) {
        std::string set_args;
        for (const auto& kv : plan.env_set) {
            if (!is_allowed_switcheroo_env_key(kv.first)) continue;
            set_args += " " + quote_posix_token(kv.first + "=" + kv.second);
        }
        if (!set_args.empty()) {
            cmd << "if command -v systemctl >/dev/null 2>&1; then systemctl --user set-environment"
                << set_args << " >/dev/null 2>&1 || true; fi; "
                << "if command -v dbus-update-activation-environment >/dev/null 2>&1; then "
                << "dbus-update-activation-environment --systemd" << set_args
                << " >/dev/null 2>&1 || true; fi; ";
        }
    }
    cmd << "fi";
    return cmd.str();
}

class AppPreferenceStore {
public:
    explicit AppPreferenceStore(std::filesystem::path file_path = default_store_path()) : path_(std::move(file_path)) {}
    static std::filesystem::path default_store_path() {
        if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) return std::filesystem::path(xdg) / "xlight" / "gpu-preferences.conf";
        if (const char* home = std::getenv("HOME"); home && *home) return std::filesystem::path(home) / ".config" / "xlight" / "gpu-preferences.conf";
        return {};
    }
    bool load() {
        entries_.clear();
        default_policy_ = DefaultGpuPolicy::SystemDefault;
        default_policy_pci_.clear();
        default_policy_explicit_ = false;
        if (path_.empty()) return false;
        const int fd = ::open(path_.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) return false;
        struct stat st{};
        if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid()) {
            ::close(fd); return false;
        }
        if ((st.st_mode & 0077) != 0 && ::fchmod(fd, 0600) != 0) {
            ::close(fd); return false;
        }
        std::string contents;
        std::array<char, 4096> buffer{};
        bool read_ok = true;
        while (true) {
            const ssize_t n = ::read(fd, buffer.data(), buffer.size());
            if (n == 0) break;
            if (n < 0) {
                if (errno == EINTR) continue;
                read_ok = false; break;
            }
            if (contents.size() + static_cast<size_t>(n) > 1024 * 1024) {
                read_ok = false; break;
            }
            contents.append(buffer.data(), static_cast<size_t>(n));
        }
        if (::close(fd) != 0) read_ok = false;
        if (!read_ok) return false;

        std::istringstream ifs(contents);
        std::string line;
        while (std::getline(ifs, line)) {
            std::string t = detail::trim(line);
            if (t.empty() || t[0] == '#') continue;
            if (t.rfind("default_policy=", 0) == 0) {
                default_policy_ = parse_default_gpu_policy(detail::to_lower(detail::trim(t.substr(15))));
                default_policy_explicit_ = true;
                continue;
            }
            if (t.rfind("default_policy_pci=", 0) == 0) {
                const std::string pci = detail::to_lower(detail::trim(t.substr(19)));
                if (detail::is_valid_pci_address(pci)) default_policy_pci_ = pci;
                continue;
            }
            std::vector<std::string> parts; std::istringstream ss(t); std::string tok;
            while (std::getline(ss, tok, '|')) parts.push_back(tok);
            if (parts.size() != 4 || parts[0].empty() || parts[0].find_first_of("\r\n|") != std::string::npos) continue;
            AppGpuPreference p; p.app_id = parts[0]; p.method = parse_method(parts[1]);
            p.target_pci_address = detail::to_lower(parts[2]);
            p.vulkan_restrict_device = (parts[3] == "1");
            if (p.method == OffloadMethod::Unsupported) continue;
            if (p.method == OffloadMethod::SystemDefault) {
                if (!p.target_pci_address.empty()) continue;
                entries_[p.app_id] = std::move(p);
                continue;
            }
            if (!detail::is_valid_pci_address(p.target_pci_address)) continue;
            entries_[p.app_id] = std::move(p);
        }
        if (default_policy_ == DefaultGpuPolicy::SpecificGpu &&
            !detail::is_valid_pci_address(default_policy_pci_)) {
            default_policy_ = DefaultGpuPolicy::SystemDefault;
            default_policy_pci_.clear();
        }
        return true;
    }
    bool save() const {
        if (path_.empty()) return false;
        std::error_code ec;
        if (path_.has_parent_path()) std::filesystem::create_directories(path_.parent_path(), ec);
        if (ec) return false;

        std::string temp_pattern = path_.string() + ".tmp.XXXXXX";
        std::vector<char> temp_name(temp_pattern.begin(), temp_pattern.end());
        temp_name.push_back('\0');
        const int fd = ::mkstemp(temp_name.data());
        if (fd < 0) return false;
        const std::string tmp(temp_name.data());
        auto discard_temp = [&]() { ::close(fd); ::unlink(tmp.c_str()); };
        if (::fchmod(fd, 0600) != 0) { discard_temp(); return false; }

        std::ostringstream serialized;
        serialized << "# Xlight GPU preferences (global session policy + per-app overrides)\n";
        if (default_policy_explicit_ || default_policy_ != DefaultGpuPolicy::SystemDefault) {
            serialized << "default_policy=" << to_string(default_policy_) << "\n";
            if (default_policy_ == DefaultGpuPolicy::SpecificGpu &&
                detail::is_valid_pci_address(default_policy_pci_)) {
                serialized << "default_policy_pci=" << default_policy_pci_ << "\n";
            }
        }
        for (const auto& kv : entries_) {
            serialized << kv.second.app_id << "|" << to_string(kv.second.method) << "|"
                       << kv.second.target_pci_address << "|" << (kv.second.vulkan_restrict_device ? "1" : "0") << "\n";
        }
        const std::string contents = serialized.str();
        size_t offset = 0;
        while (offset < contents.size()) {
            const ssize_t n = ::write(fd, contents.data() + offset, contents.size() - offset);
            if (n < 0) {
                if (errno == EINTR) continue;
                discard_temp(); return false;
            }
            if (n == 0) { discard_temp(); return false; }
            offset += static_cast<size_t>(n);
        }
        if (::fsync(fd) != 0) { discard_temp(); return false; }
        if (::close(fd) != 0) { ::unlink(tmp.c_str()); return false; }
        if (::rename(tmp.c_str(), path_.c_str()) != 0) { ::unlink(tmp.c_str()); return false; }

        if (path_.has_parent_path()) {
            const int dirfd = ::open(path_.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dirfd >= 0) { (void)::fsync(dirfd); ::close(dirfd); }
        }
        return true;
    }
    void set(const AppGpuPreference& pref) {
        if (pref.app_id.empty() || pref.app_id.find_first_of("\r\n|") != std::string::npos) return;
        if (pref.method == OffloadMethod::SystemDefault) { entries_.erase(pref.app_id); return; }
        if (pref.method == OffloadMethod::Unsupported) return;
        if (!detail::is_valid_pci_address(pref.target_pci_address)) return;
        entries_[pref.app_id] = pref;
    }
    void set_pinned_default(const std::string& app_id) {
        if (app_id.empty() || app_id.find_first_of("\r\n|") != std::string::npos) return;
        AppGpuPreference p;
        p.app_id = app_id;
        p.method = OffloadMethod::SystemDefault;
        entries_[app_id] = std::move(p);
    }
    void reset(const std::string& app_id) { entries_.erase(app_id); }
    bool has_override(const std::string& app_id) const { return entries_.count(app_id) != 0; }
    std::optional<AppGpuPreference> find(const std::string& app_id) const {
        if (auto it = entries_.find(app_id); it != entries_.end()) return it->second;
        return std::nullopt;
    }
    AppGpuPreference get(const std::string& app_id) const {
        if (auto it = entries_.find(app_id); it != entries_.end()) return it->second;
        AppGpuPreference def; def.app_id = app_id; return def;
    }
    const std::map<std::string, AppGpuPreference>& entries() const { return entries_; }
    DefaultGpuPolicy default_policy() const { return default_policy_; }
    const std::string& default_policy_pci() const { return default_policy_pci_; }
    bool has_explicit_default_policy() const { return default_policy_explicit_; }
    void set_effective_default_policy(DefaultGpuPolicy policy, const std::string& pci_addr = {}) {
        if (policy == DefaultGpuPolicy::SpecificGpu) {
            const std::string clean = detail::to_lower(detail::trim(pci_addr));
            if (!detail::is_valid_pci_address(clean)) {
                default_policy_ = DefaultGpuPolicy::SystemDefault;
                default_policy_pci_.clear();
                return;
            }
            default_policy_ = policy;
            default_policy_pci_ = clean;
            return;
        }
        default_policy_ = policy;
        default_policy_pci_.clear();
    }
    void set_default_policy(DefaultGpuPolicy policy, const std::string& pci_addr = {}) {
        if (policy == DefaultGpuPolicy::SpecificGpu) {
            const std::string clean = detail::to_lower(detail::trim(pci_addr));
            if (!detail::is_valid_pci_address(clean)) {
                default_policy_ = DefaultGpuPolicy::SystemDefault;
                default_policy_pci_.clear();
                return;
            }
            default_policy_ = policy;
            default_policy_pci_ = clean;
            default_policy_explicit_ = true;
            return;
        }
        default_policy_ = policy;
        default_policy_pci_.clear();
        default_policy_explicit_ = true;
    }
    size_t size() const { return entries_.size(); }
private:
    static OffloadMethod parse_method(const std::string& s) {
        if (s == "switcheroo_control")   return OffloadMethod::SwitcherooControl;
        if (s == "mesa_dri_prime")       return OffloadMethod::MesaDriPrime;
        if (s == "nvidia_prime_offload") return OffloadMethod::NvidiaPrimeOffload;
        if (s == "unsupported")          return OffloadMethod::Unsupported;
        return OffloadMethod::SystemDefault;
    }
    std::filesystem::path path_;
    std::map<std::string, AppGpuPreference> entries_;
    DefaultGpuPolicy default_policy_ = DefaultGpuPolicy::SystemDefault;
    std::string default_policy_pci_;
    bool default_policy_explicit_ = false;
};

// Device-agnostic default policy selection for first-run/unconfigured sessions.
// Picks HighPerformance only when there are >=2 usable GPUs with a single
// unambiguous, offload-capable Discrete GPU (on desktop towers where the dGPU is
// already the display default, session/launch planning injects no redundant env).
inline DefaultGpuPolicy recommend_default_gpu_policy(
    const std::vector<GpuDevice>& gpus,
    const SwitcherooStatus& switcheroo) {
    const size_t usable_gpu_count = static_cast<size_t>(std::count_if(gpus.begin(), gpus.end(),
        [](const GpuDevice& g) { return !g.bound_driver.empty() && g.has_render_node && g.render_node_accessible; }));
    if (usable_gpu_count < 2) return DefaultGpuPolicy::SystemDefault;
    const GpuDevice* dgpu = find_unambiguous_gpu_by_role(gpus, GpuRole::Discrete);
    if (!dgpu) return DefaultGpuPolicy::SystemDefault;
    if (preferred_offload_method_for_gpu(*dgpu, switcheroo) == OffloadMethod::Unsupported) {
        return DefaultGpuPolicy::SystemDefault;
    }
    return DefaultGpuPolicy::HighPerformance;
}

// Auto-seed an unconfigured AppPreferenceStore from detected hardware without
// ever overriding an explicit user choice (including explicit system_default).
// When persist=true and a non-default policy is recommended, it is written to
// gpu-preferences.conf atomically (0600, symlink-safe) so every app inherits it.
// Single-GPU/ambiguous systems stay un-persisted so adding a GPU later re-detects.
inline bool ensure_auto_gpu_preferences(
    AppPreferenceStore& store,
    const std::vector<GpuDevice>& gpus,
    const SwitcherooStatus& switcheroo,
    bool persist = true) {
    if (store.has_explicit_default_policy()) return false;
    const DefaultGpuPolicy rec = recommend_default_gpu_policy(gpus, switcheroo);
    if (persist && rec != DefaultGpuPolicy::SystemDefault) {
        store.set_default_policy(rec);
        if (!store.save()) {
            // Fall back to in-memory effective default if config path is read-only.
            store.load();
            store.set_effective_default_policy(rec);
            return false;
        }
        return true;
    }
    store.set_effective_default_policy(rec);
    return rec != DefaultGpuPolicy::SystemDefault;
}

inline std::string build_ui_summary(const GraphicsReport& report) {
    std::ostringstream out;
    out << "Graphics Management Summary\nDetected GPUs: " << report.gpus.size() << "\n";
    for (const auto& g : report.gpus) {
        out << "- " << g.pci_address << " | " << g.model_name
            << " | role: " << to_string(g.role) << " (" << g.role_source << ")"
            << " | boot_vga: " << (g.is_boot_vga ? "yes" : "no")
            << " | driver: " << (g.bound_driver.empty() ? "unbound" : g.bound_driver)
            << " (" << to_string(g.driver_family) << ")"
            << " | connected display: " << (g.drives_display ? "yes" : "no")
            << " | render-node: " << (!g.has_render_node ? "none" : (g.render_node_accessible ? "accessible" : "permission_denied")) << "\n"
            << "  Offload: " << g.offload_reason << "\n";
    }
    out << "Active X11 GLX: " << to_string(report.active_glx.state)
        << (report.active_glx.is_software ? " [software]" : "")
        << (report.active_glx.detail.empty() ? "" : (" — " + report.active_glx.detail)) << "\n"
        << "Vulkan (session): " << to_string(report.vulkan.state)
        << (report.vulkan.detail.empty() ? "" : (" — " + report.vulkan.detail)) << "\n"
        << "VA-API (session): " << to_string(report.media_vaapi.state)
        << (report.media_vaapi.detail.empty() ? "" : (" — " + report.media_vaapi.detail)) << "\n"
        << "switcheroo-control: " << to_string(report.switcheroo.state)
        << (report.switcheroo.query_failed ? " (query failed)" : "") << "\n"
        << "Compositor (" << report.compositor.name << "): running="
        << (report.compositor.running ? "yes" : "no")
        << " backend=" << (report.compositor.effective_backend.empty() ? "unknown" : report.compositor.effective_backend)
        << " source=" << (report.compositor.backend_source.empty() ? "unknown" : report.compositor.backend_source)
        << " state=" << to_string(report.compositor.backend_state) << "\n"
        << "Note: " << report.cpu_boundary_note << "\n";
    return out.str();
}

} // namespace xlight::graphics
