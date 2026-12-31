#include "gpu_launcher.hpp"
#include "graphics_manager.hpp"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>

using namespace xlight::graphics;
namespace fs = std::filesystem;

static void put(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p);
    assert(f.good());
    f << s;
}
static fs::path temp_dir() {
    std::string p = "/tmp/xlight-gcm-XXXXXX";
    std::vector<char> b(p.begin(), p.end()); b.push_back('\0');
    char* q = ::mkdtemp(b.data()); assert(q); return q;
}
static GpuDevice make_gpu(const std::string& pci, const std::string& vendor,
                          DriverFamily family, const std::string& device = "1234") {
    GpuDevice g; g.pci_address=pci; g.vendor_id=vendor; g.device_id=device; g.driver_family=family;
    if (family == DriverFamily::IntelMesa) g.bound_driver = "i915";
    else if (family == DriverFamily::AmdMesa) g.bound_driver = "amdgpu";
    else if (family == DriverFamily::NouveauMesa) g.bound_driver = "nouveau";
    else if (family == DriverFamily::NvidiaProprietary || family == DriverFamily::NvidiaLegacyProprietary) g.bound_driver = "nvidia";
    g.has_render_node=true; g.render_node_accessible=true; return g;
}

int main() {
    assert(detail::is_valid_pci_address("0000:01:00.0"));
    assert(detail::read_small_file("/sys/bus/pci/devices",0).empty());
    assert(!detail::is_valid_pci_address("01:00.0"));
    assert(detail::pci_to_dri_prime_token("0000:01:00.0")=="pci-0000_01_00_0");
    assert(detail::pci_to_dri_prime_token("0000:01:00.0",true)=="pci-0000_01_00_0!");

    assert(classify_driver_family("10de","0df4","nvidia","390.157")==DriverFamily::NvidiaLegacyProprietary);
    assert(classify_driver_family("10de","ffff","nvidia","550.90")==DriverFamily::NvidiaProprietary);
    assert(classify_driver_family("10de","0df4","nvidia","")==DriverFamily::NvidiaProprietaryUnknown);
    assert(classify_driver_family("10de","0df4","nouveau","")==DriverFamily::NouveauMesa);
    assert(classify_driver_family("8086","1234","vfio-pci","")==DriverFamily::Other);
    assert(classify_driver_family("1002","1234","unknown-driver","")==DriverFamily::Other);

    std::vector<GpuDevice> mesa = {
        make_gpu("0000:00:02.0","8086",DriverFamily::IntelMesa),
        make_gpu("0000:01:00.0","1002",DriverFamily::AmdMesa)
    };
    const std::string list =
        "Device: 0\n  Name: Intel Graphics\n  Default: yes\n  Environment: DRI_PRIME=pci-0000_00_02_0\n\n"
        "Device: 1\n  Name: AMD Radeon\n  Default: no\n  Discrete: yes\n  Environment: DRI_PRIME=pci-0000_01_00_0\n";
    SwitcherooStatus sw=parse_switcherooctl_list_output(list,mesa);
    assert(sw.service_available && sw.has_dual_gpu && sw.gpu_indices.at("0000:01:00.0")==1);

    AppGpuPreference pref;
    pref.app_id="sample.desktop"; pref.exec_path="/bin/sh";
    pref.args={"-c","printf ok"}; pref.target_pci_address="0000:01:00.0";
    pref.method=OffloadMethod::SwitcherooControl;
    LaunchPlan plan=build_launch_plan(pref,mesa,sw);
    assert(plan.allowed && plan.exec_path=="switcherooctl");
    assert(plan.args.size()==6 && plan.args[0]=="launch" && plan.args[1]=="--gpu" && plan.args[2]=="1");

    pref.method=OffloadMethod::MesaDriPrime; pref.vulkan_restrict_device=true;
    plan=build_launch_plan(pref,mesa,sw);
    assert(plan.allowed && plan.env_overrides.at("DRI_PRIME")=="pci-0000_01_00_0");
    assert(plan.env_overrides.at("MESA_VK_DEVICE_SELECT")=="1002:1234!");
    assert(std::find(plan.env_unset.begin(), plan.env_unset.end(), "DRI_PRIME") == plan.env_unset.end());
    assert(std::find(plan.env_unset.begin(), plan.env_unset.end(), "__NV_PRIME_RENDER_OFFLOAD") != plan.env_unset.end());
    std::vector<GpuDevice> one_usable=mesa;
    one_usable[1].has_render_node=false; one_usable[1].render_node_accessible=false;
    plan=build_launch_plan(pref,one_usable,{});
    assert(!plan.allowed && plan.explanation.find("Fewer than two GPUs")!=std::string::npos);

    std::vector<GpuDevice> nvidia={
        make_gpu("0000:00:02.0","8086",DriverFamily::IntelMesa),
        make_gpu("0000:01:00.0","10de",DriverFamily::NvidiaProprietary)
    };
    pref.method=OffloadMethod::NvidiaPrimeOffload; pref.vulkan_restrict_device=false;
    plan=build_launch_plan(pref,nvidia,{});
    assert(plan.allowed && plan.env_overrides.at("__NV_PRIME_RENDER_OFFLOAD")=="1");
    nvidia.push_back(make_gpu("0000:02:00.0","10de",DriverFamily::NvidiaLegacyProprietary));
    plan=build_launch_plan(pref,nvidia,{});
    assert(!plan.allowed && plan.explanation.find("Multiple NVIDIA devices")!=std::string::npos);

    const std::string nvidia_list =
        "Device: 0\n Name: Intel Graphics\n Default: yes\n Environment: DRI_PRIME=pci-0000_00_02_0\n\n"
        "Device: 1\n Name: NVIDIA Graphics\n Default: no\n Environment: __GLX_VENDOR_LIBRARY_NAME=nvidia __NV_PRIME_RENDER_OFFLOAD=1\n";
    std::vector<GpuDevice> one_nvidia={
        make_gpu("0000:00:02.0","8086",DriverFamily::IntelMesa),
        make_gpu("0000:01:00.0","10de",DriverFamily::NvidiaProprietary)
    };
    sw=parse_switcherooctl_list_output(nvidia_list,one_nvidia);
    assert(sw.gpu_indices.at("0000:01:00.0")==1);

    ProbeRunResult p; p.status=ProbeStatus::Succeeded;
    p.output="direct rendering: Yes\nOpenGL renderer string: llvmpipe (LLVM)\n";
    auto glx=parse_glxinfo_output(p);
    assert(glx.state==CapabilityState::Validated && glx.is_software);
    p.output="OpenGL renderer string: AMD Radeon RX 6800\n";
    auto glx_unknown=parse_glxinfo_output(p);
    assert(glx_unknown.state==CapabilityState::Unknown && glx_unknown.evidence.status==ProbeStatus::Inconclusive);
    p.output="direct rendering: No\nOpenGL renderer string: AMD Radeon RX 6800\n";
    auto glx_indirect=parse_glxinfo_output(p);
    assert(glx_indirect.state==CapabilityState::Failed);
    p.output="deviceName = AMD Radeon RX 6800\n";
    auto vk=parse_vulkaninfo_output(p);
    assert(vk.state==CapabilityState::Validated && vk.items.size()==1);
    p.output="VAProfileH264Main : VAEntrypointVLD\n";
    auto va=parse_vainfo_output(p);
    assert(va.state==CapabilityState::Validated && vaapi_supports_codec(va,"H264"));
    auto picom=evaluate_picom_config("backend = \"glx\";\nvsync = true;\n","/tmp/picom.conf",true,false);
    assert(picom.backend_state==CapabilityState::Failed && picom.vsync_enabled);
    auto picom_hw=evaluate_picom_config("backend = \"glx\";\nvsync = true;\n","/tmp/picom.conf",true,true);
    assert(picom_hw.backend_state==CapabilityState::Available && picom_hw.effective_backend=="glx");
    assert(picom_hw.backend_source=="config_file");
    auto picom_stopped=evaluate_picom_config("backend = \"glx\";\nvsync = true;\n","/tmp/picom.conf",false,true);
    assert(picom_stopped.backend_state==CapabilityState::NotTested);
    auto picom_unknown_glx=evaluate_picom_config("backend = \"glx\";\nvsync = true;\n","/tmp/picom.conf",true,false,{},{},false);
    assert(picom_unknown_glx.backend_state==CapabilityState::Unknown);
    auto picom_cli=evaluate_picom_config(
        "backend-extra = \"xrender\";\nbackend = \"glx\"; # comment\nvsync = false; # true\n",
        "/tmp/picom.conf",true,false,{},
        "picom\x1f--config\x1f/etc/xdg/picom.conf\x1f--backend\x1fxrender",true);
    assert(picom_cli.configured_backend=="glx" && !picom_cli.vsync_enabled);
    assert(picom_cli.effective_backend=="xrender" && picom_cli.backend_source=="cli_flag");
    assert(picom_cli.config_overridden_by_cli && picom_cli.backend_state==CapabilityState::Available);
    assert(picom_cli.note.find("/etc/xdg/picom.conf")!=std::string::npos);

    auto missing_sw=parse_switcherooctl_probe_result(make_shell_probe_result("\n__XL_EXIT__:127\n"),mesa);
    assert(!missing_sw.binary_present && missing_sw.state==CapabilityState::NotApplicable);
    auto no_timeout=make_shell_probe_result("\n__XL_EXIT__:125\n");
    assert(no_timeout.status==ProbeStatus::Inconclusive);
    assert(parse_glxinfo_output(no_timeout).state==CapabilityState::Unknown);
    assert(parse_vulkaninfo_output(no_timeout).state==CapabilityState::Unknown);
    assert(parse_vainfo_output(no_timeout).state==CapabilityState::Unknown);
    auto no_timeout_sw=parse_switcherooctl_probe_result(no_timeout,mesa);
    assert(no_timeout_sw.binary_present && !no_timeout_sw.service_queried);
    assert(no_timeout_sw.query_failed && no_timeout_sw.state==CapabilityState::Unknown);
    auto timeout_sw=parse_switcherooctl_probe_result(make_shell_probe_result("\n__XL_EXIT__:124\n"),mesa);
    assert(timeout_sw.query_failed && timeout_sw.state==CapabilityState::Failed);
    auto failed_sw=parse_switcherooctl_probe_result(make_shell_probe_result("dbus error\n__XL_EXIT__:1\n"),mesa);
    assert(failed_sw.query_failed && failed_sw.state==CapabilityState::Failed);
    auto bad_marker_sw=parse_switcherooctl_probe_result(make_shell_probe_result("truncated"),mesa);
    assert(!bad_marker_sw.binary_present && bad_marker_sw.state==CapabilityState::Unknown);
    auto ok_sw=parse_switcherooctl_probe_result(make_shell_probe_result(list+"\n__XL_EXIT__:0\n"),mesa);
    assert(ok_sw.service_available && ok_sw.gpu_indices.at("0000:01:00.0")==1);

    // PCI display ownership is reported separately from active renderer selection.
    const fs::path root=temp_dir(), sys=root/"sys", dev=root/"dev-dri";
    const fs::path fake_render=root/"fake-render-node";
    put(fake_render,"not a device node");
    const auto fake_access=default_access_checker(fake_render.string());
    assert(!fake_access[0] && !fake_access[1] && !fake_access[2]);
    const fs::path p0=sys/"bus/pci/devices/0000:00:02.0";
    const fs::path p1=sys/"bus/pci/devices/0000:01:00.0";
    put(p0/"class","0x030000\n"); put(p0/"vendor","0x8086\n"); put(p0/"device","0x0116\n");
    put(p1/"class","0x030000\n"); put(p1/"vendor","0x1002\n"); put(p1/"device","0x73bf\n");
    fs::create_directories(sys/"bus/pci/drivers/i915");
    fs::create_directories(sys/"bus/pci/drivers/amdgpu");
    fs::create_symlink("../../../bus/pci/drivers/i915",p0/"driver");
    fs::create_symlink("../../../bus/pci/drivers/amdgpu",p1/"driver");
    fs::create_directories(sys/"class/drm/card0/card0-eDP-1");
    fs::create_directories(sys/"class/drm/renderD128");
    fs::create_directories(sys/"class/drm/renderD129");
    fs::create_directories(dev);
    fs::create_symlink("../../../bus/pci/devices/0000:00:02.0",sys/"class/drm/card0/device");
    fs::create_symlink("../../../bus/pci/devices/0000:00:02.0",sys/"class/drm/renderD128/device");
    fs::create_symlink("../../../bus/pci/devices/0000:01:00.0",sys/"class/drm/renderD129/device");
    put(sys/"class/drm/card0/card0-eDP-1/status","connected\n");
    InventoryOptions opts; opts.sysfs_root=sys; opts.dev_dri_root=dev;
    opts.access_checker=[](const std::string&){return std::array<bool,3>{true,true,true};};
    auto inventory=discover_gpus(opts);
    assert(inventory.size()==2 && inventory[0].drives_display && !inventory[1].drives_display);
    assert(inventory[0].has_render_node && inventory[1].has_render_node);
    assert(inventory[0].supported_offload_methods[0]==OffloadMethod::MesaDriPrime);
    fs::remove_all(sys/"class/drm/renderD129");
    auto one_render_inventory=discover_gpus(opts);
    assert(one_render_inventory.size()==2 && one_render_inventory[0].has_render_node);
    assert(!one_render_inventory[1].has_render_node);
    assert(one_render_inventory[0].supported_offload_methods[0]==OffloadMethod::SystemDefault);

    const fs::path pref_path=root/"config/xlight/gpu-preferences.conf";
    AppPreferenceStore store(pref_path);
    AppGpuPreference saved; saved.app_id="org.example.App.desktop";
    saved.method=OffloadMethod::MesaDriPrime; saved.target_pci_address="0000:01:00.0";
    store.set(saved); assert(store.save());
    struct stat st{}; assert(::stat(pref_path.c_str(),&st)==0 && (st.st_mode&0777)==0600);
    AppPreferenceStore loaded(pref_path); assert(loaded.load() && loaded.size()==1);
    assert(loaded.get(saved.app_id).target_pci_address==saved.target_pci_address);
    assert(::chmod(pref_path.c_str(),0644)==0);
    AppPreferenceStore permission_repair(pref_path); assert(permission_repair.load());
    assert(::stat(pref_path.c_str(),&st)==0 && (st.st_mode&0777)==0600);
    loaded.reset(saved.app_id); assert(loaded.save());
    AppPreferenceStore reset(pref_path); assert(reset.load() && reset.size()==0);

    const fs::path victim=root/"preference-victim.txt";
    const fs::path link_path=root/"config/xlight/linked-preferences.conf";
    put(victim,"must remain untouched\n");
    fs::create_symlink(victim,link_path);
    AppPreferenceStore linked_store(link_path);
    assert(!linked_store.load());
    linked_store.set(saved); assert(linked_store.save());
    assert(!fs::is_symlink(link_path));
    std::ifstream victim_in(victim);
    std::string victim_line; std::getline(victim_in,victim_line);
    assert(victim_line=="must remain untouched");

    assert(run_probe_bounded({"/definitely/missing/xlight-probe"},500).status==ProbeStatus::ToolMissing);
    const auto before=std::chrono::steady_clock::now();
    auto timed=run_probe_bounded({"/bin/sh","-c","sleep 3"},150);
    assert(timed.status==ProbeStatus::TimedOut);
    auto closed_output=run_probe_bounded({"/bin/sh","-c","exec 1>&- 2>&-; sleep 0.1"},1000);
    assert(closed_output.status==ProbeStatus::Succeeded);
    assert(std::chrono::steady_clock::now()-before<std::chrono::seconds(2));
    // Allowlisted switcheroo-control Environment parsing rejects unsafe keys.
    const auto parsed_env = parse_switcheroo_env_vars(
        "DRI_PRIME=pci-0000_01_00_0 VK_LOADER_DRIVERS_SELECT=*radeon* LD_PRELOAD=/tmp/evil.so PATH=/tmp");
    assert(parsed_env.size()==2);
    assert(parsed_env.at("DRI_PRIME")=="pci-0000_01_00_0");
    assert(parsed_env.at("VK_LOADER_DRIVERS_SELECT")=="*radeon*");
    assert(parsed_env.count("LD_PRELOAD")==0 && parsed_env.count("PATH")==0);

    // switcherooctl without Discrete: keeps is_discrete_reported unset (Ubuntu 24.04 behavior).
    SwitcherooStatus no_disc_sw=parse_switcherooctl_list_output(list,mesa);
    assert(!no_disc_sw.devices[0].is_discrete_reported.has_value());
    assert(no_disc_sw.devices[1].is_discrete_reported.has_value() && *no_disc_sw.devices[1].is_discrete_reported);
    std::vector<GpuDevice> role_gpus=mesa;
    apply_switcheroo_roles(role_gpus,no_disc_sw);
    assert(role_gpus[0].role==GpuRole::Unknown);
    assert(role_gpus[1].role==GpuRole::Discrete && role_gpus[1].role_source=="switcheroo_control");

    // Unmapped NVIDIA device gets explicit Discrete: role via gpu_indices mapping.
    const std::string nv_roles =
        "Device: 0\n Name: Intel\n Default: yes\n Discrete: no\n Environment: DRI_PRIME=pci-0000_00_02_0\n\n"
        "Device: 1\n Name: NVIDIA\n Default: no\n Discrete: yes\n Environment: __NV_PRIME_RENDER_OFFLOAD=1\n";
    std::vector<GpuDevice> nv_pair=one_nvidia;
    SwitcherooStatus nv_sw=parse_switcherooctl_list_output(nv_roles,nv_pair);
    apply_switcheroo_roles(nv_pair,nv_sw);
    assert(nv_pair[0].role==GpuRole::Integrated && nv_pair[1].role==GpuRole::Discrete);

    // Precedence: pinned System default beats PrefersNonDefaultGPU and HighPerformance policy,
    // and clears inherited global session GPU env vars.
    AppGpuPreference pinned_def; pinned_def.app_id="chrome.desktop"; pinned_def.method=OffloadMethod::SystemDefault;
    LaunchPlan eff=build_effective_launch_plan(
        pinned_def, true, DefaultGpuPolicy::HighPerformance, {}, nv_pair, nv_sw, "/usr/bin/chrome", {});
    assert(eff.allowed && eff.effective_method==OffloadMethod::SystemDefault);
    assert(eff.decision_source=="per_app_pinned_default");
    assert(std::find(eff.env_unset.begin(), eff.env_unset.end(), "DRI_PRIME") != eff.env_unset.end());
    const std::string unset_cmd = launcher::build_shell_command(eff);
    assert(unset_cmd.find("-u 'DRI_PRIME'") != std::string::npos);

    // Laptop: PrefersNonDefaultGPU picks unambiguous Discrete GPU.
    eff=build_effective_launch_plan(
        std::nullopt, true, DefaultGpuPolicy::SystemDefault, {}, nv_pair, nv_sw, "/usr/bin/app", {});
    assert(eff.allowed && eff.effective_method==OffloadMethod::SwitcherooControl);
    assert(eff.target_pci_address=="0000:01:00.0" && eff.decision_source=="desktop_hint");

    // Desktop tower safety (KDE Bug 480797): monitor on dGPU stays on dGPU instead of inverting to iGPU.
    std::vector<GpuDevice> tower=nv_pair;
    tower[0].is_boot_vga=false; tower[1].is_boot_vga=true;
    SwitcherooStatus tower_sw=nv_sw;
    tower_sw.devices[0].is_default=false; tower_sw.devices[1].is_default=true;
    eff=build_effective_launch_plan(
        std::nullopt, true, DefaultGpuPolicy::SystemDefault, {}, tower, tower_sw, "/usr/bin/game", {});
    assert(eff.allowed && eff.effective_method==OffloadMethod::SystemDefault);
    assert(eff.decision_source=="desktop_hint_already_default");

    // PowerSaving on desktop tower offloads to Integrated GPU.
    eff=build_effective_launch_plan(
        std::nullopt, false, DefaultGpuPolicy::PowerSaving, {}, tower, tower_sw, "/usr/bin/browser", {});
    assert(eff.allowed && eff.effective_method==OffloadMethod::SwitcherooControl);
    assert(eff.target_pci_address=="0000:00:02.0" && eff.decision_source=="default_policy");

    // Direct fallback when switcheroo-control is unavailable on Mesa hybrid system.
    AppGpuPreference sw_pref; sw_pref.app_id="app.desktop";
    sw_pref.method=OffloadMethod::SwitcherooControl; sw_pref.target_pci_address="0000:01:00.0";
    eff=build_effective_launch_plan(
        sw_pref, false, DefaultGpuPolicy::SystemDefault, {}, mesa, SwitcherooStatus{}, "/usr/bin/app", {}, true);
    assert(eff.allowed && eff.effective_method==OffloadMethod::MesaDriPrime);
    assert(eff.env_overrides.at("DRI_PRIME")=="pci-0000_01_00_0");
    assert(eff.decision_source=="per_app_override_direct_fallback");

    // Single-GPU machine ignores HighPerformance default policy safely.
    eff=build_effective_launch_plan(
        std::nullopt, true, DefaultGpuPolicy::HighPerformance, {}, one_usable, {}, "/usr/bin/app", {});
    assert(eff.allowed && eff.effective_method==OffloadMethod::SystemDefault);
    assert(eff.decision_source=="single_gpu");

    // AppPreferenceStore persists default_policy + pinned default cleanly.
    const fs::path pol_path=root/"config/xlight/gpu-policy.conf";
    AppPreferenceStore pol_store(pol_path);
    pol_store.set_default_policy(DefaultGpuPolicy::SpecificGpu,"0000:01:00.0");
    pol_store.set_pinned_default("system:google-chrome.desktop");
    assert(pol_store.save());
    AppPreferenceStore pol_loaded(pol_path);
    assert(pol_loaded.load());
    assert(pol_loaded.default_policy()==DefaultGpuPolicy::SpecificGpu);
    assert(pol_loaded.default_policy_pci()=="0000:01:00.0");
    assert(pol_loaded.has_override("system:google-chrome.desktop"));
    assert(pol_loaded.get("system:google-chrome.desktop").method==OffloadMethod::SystemDefault);
    pol_loaded.reset("system:google-chrome.desktop");
    assert(!pol_loaded.has_override("system:google-chrome.desktop"));

    // Desktop Exec field-code expansion preserves quoted targets without shell.
    const auto argv=launcher::expand_desktop_exec_argv("/usr/bin/google-chrome --new-window %U",
                                                       {"https://example.com"});
    assert(argv.size()==3 && argv[0]=="/usr/bin/google-chrome" && argv[2]=="https://example.com");

    // Global session env plan + environment.d atomic sync (strips trailing '!' from DRI_PRIME).
    const std::string bang_sw_list =
        "Device: 0\n  Name: Intel Graphics\n  Default: yes\n  Discrete: no\n  Environment: DRI_PRIME=pci-0000_00_02_0\n\n"
        "Device: 1\n  Name: AMD Radeon\n  Default: no\n  Discrete: yes\n  Environment: DRI_PRIME=pci-0000_01_00_0!\n";
    SwitcherooStatus bang_sw=parse_switcherooctl_list_output(bang_sw_list,mesa);
    std::vector<GpuDevice> role_mesa=mesa;
    apply_switcheroo_roles(role_mesa,bang_sw);
    SessionEnvPlan sess=build_session_env_plan(
        DefaultGpuPolicy::HighPerformance,{},role_mesa,bang_sw);
    assert(sess.active && sess.target_pci_address=="0000:01:00.0");
    assert(sess.env_set.at("DRI_PRIME")=="pci-0000_01_00_0");
    assert(std::find(sess.env_unset.begin(),sess.env_unset.end(),"__NV_PRIME_RENDER_OFFLOAD")!=sess.env_unset.end());
    const fs::path env_d=root/"config/environment.d/90-xlight-gcm.conf";
    assert(sync_environment_d_file(sess,env_d));
    assert(fs::exists(env_d));
    struct stat env_st{}; assert(::stat(env_d.c_str(),&env_st)==0 && (env_st.st_mode&0777)==0600);
    std::ifstream env_in(env_d);
    std::string env_txt((std::istreambuf_iterator<char>(env_in)),std::istreambuf_iterator<char>());
    assert(env_txt.find("DRI_PRIME=pci-0000_01_00_0\n")!=std::string::npos);
    const std::string dbus_cmd=build_dbus_systemd_sync_command(sess);
    assert(dbus_cmd.find("dbus-update-activation-environment --systemd 'DRI_PRIME=pci-0000_01_00_0'")!=std::string::npos);
    assert(dbus_cmd.find("systemctl --user unset-environment")!=std::string::npos);
    SessionEnvPlan cleared=build_session_env_plan(
        DefaultGpuPolicy::SystemDefault,{},role_mesa,bang_sw);
    assert(!cleared.active && cleared.env_set.empty());
    assert(sync_environment_d_file(cleared,env_d));
    assert(!fs::exists(env_d));

    // Symlink safety: sync_environment_d_file refuses to remove or overwrite symlinks.
    const fs::path env_victim=root/"env-victim.conf";
    const fs::path env_link=root/"config/environment.d/link.conf";
    put(env_victim,"keep\n");
    fs::create_symlink(env_victim,env_link);
    assert(!sync_environment_d_file(cleared,env_link));
    assert(fs::exists(env_victim));

    // Generic shell wrapper script matching: /opt/mockapp/bin matches wrapper .desktop entry.
    const fs::path mock_app_dir=root/"opt/mockapp";
    const fs::path mock_bin=mock_app_dir/"appbin";
    const fs::path mock_wrapper=mock_app_dir/"app-wrapper";
    const fs::path mock_link=root/"bin/app-stable";
    put(mock_bin,"#!/bin/sh\nexit 0\n");
    put(mock_wrapper,"#!/bin/sh\nHERE=\"$(dirname \"$0\")\"\nexec -a \"$0\" \"$HERE/appbin\" \"$@\"\n");
    ::chmod(mock_bin.c_str(),0755);
    ::chmod(mock_wrapper.c_str(),0755);
    fs::create_directories(root/"bin");
    fs::create_symlink(mock_wrapper,mock_link);
    launcher::DesktopGpuEntry mock_entry;
    mock_entry.desktop_id="mockapp.desktop";
    mock_entry.app_id="system:mockapp.desktop";
    mock_entry.name="Mock App";
    mock_entry.exec_raw=mock_link.string()+" %U";
    auto matched=launcher::match_desktop_entry(mock_bin.string(),{},{mock_entry});
    assert(matched.has_value() && matched->app_id=="system:mockapp.desktop");

    // Auto-generated default policy:
    // 1. Dual-GPU with unambiguous offload-capable discrete GPU -> HighPerformance & persisted.
    const fs::path auto_path=root/"config/xlight/auto-gpu.conf";
    AppPreferenceStore auto_store(auto_path);
    assert(!auto_store.load() && !auto_store.has_explicit_default_policy());
    assert(ensure_auto_gpu_preferences(auto_store,role_mesa,bang_sw,true));
    assert(auto_store.default_policy()==DefaultGpuPolicy::HighPerformance);
    assert(auto_store.has_explicit_default_policy());
    assert(fs::exists(auto_path));
    struct stat auto_st{}; assert(::stat(auto_path.c_str(),&auto_st)==0 && (auto_st.st_mode&0777)==0600);
    AppPreferenceStore auto_reloaded(auto_path);
    assert(auto_reloaded.load() && auto_reloaded.has_explicit_default_policy());
    assert(auto_reloaded.default_policy()==DefaultGpuPolicy::HighPerformance);

    // 2. Explicit SystemDefault persists to disk and is NEVER overwritten by auto-detection.
    auto_reloaded.set_default_policy(DefaultGpuPolicy::SystemDefault);
    assert(auto_reloaded.save());
    AppPreferenceStore explicit_sys(auto_path);
    assert(explicit_sys.load() && explicit_sys.has_explicit_default_policy());
    assert(explicit_sys.default_policy()==DefaultGpuPolicy::SystemDefault);
    assert(!ensure_auto_gpu_preferences(explicit_sys,role_mesa,bang_sw,true));
    assert(explicit_sys.default_policy()==DefaultGpuPolicy::SystemDefault);

    // 3. Single-GPU and legacy unsupported NVIDIA stay un-persisted SystemDefault.
    const fs::path single_path=root/"config/xlight/single-gpu.conf";
    AppPreferenceStore single_store(single_path);
    assert(!ensure_auto_gpu_preferences(single_store,one_usable,{},true));
    assert(single_store.default_policy()==DefaultGpuPolicy::SystemDefault);
    assert(!fs::exists(single_path));
    std::vector<GpuDevice> legacy_pair={
        make_gpu("0000:00:02.0","8086",DriverFamily::IntelMesa),
        make_gpu("0000:01:00.0","10de",DriverFamily::NvidiaLegacyProprietary)
    };
    assert(recommend_default_gpu_policy(legacy_pair,{})==DefaultGpuPolicy::SystemDefault);

    // 4. Non-persisted preview updates effective policy without marking it explicit.
    AppPreferenceStore preview_store(root/"config/xlight/preview-gpu.conf");
    assert(ensure_auto_gpu_preferences(preview_store,role_mesa,bang_sw,false));
    assert(preview_store.default_policy()==DefaultGpuPolicy::HighPerformance);
    assert(!preview_store.has_explicit_default_policy());
    assert(!fs::exists(root/"config/xlight/preview-gpu.conf"));

    fs::remove_all(root);
    std::cout<<"ALL GRAPHICS MANAGEMENT TESTS PASSED\n";
}
