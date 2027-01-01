import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONNECTIVITY = (ROOT / "settings_connectivity.hpp").read_text(encoding="utf-8")
SETTINGS = (ROOT / "settings_ui.hpp").read_text(encoding="utf-8")
APP = (ROOT / "settings_app.hpp").read_text(encoding="utf-8")
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")
HANDOUT = (ROOT / "handout.md").read_text(encoding="utf-8")
NETWORK_MANAGER = (ROOT / "network_manager.hpp").read_text(encoding="utf-8")
POPUP_NETWORK = (ROOT / "popup_network.hpp").read_text(encoding="utf-8")
SESSION_STARTUP = (ROOT / "xlight-session-common.sh").read_text(encoding="utf-8")
VPN_POLICY = (ROOT / "polkit/org.xlight.vpn.policy").read_text(encoding="utf-8")


class ConnectivitySettingsTests(unittest.TestCase):
    def test_settings_main_page_exposes_both_features(self):
        self.assertIn("r_network_item", SETTINGS)
        self.assertIn("r_remote_item", SETTINGS)
        self.assertIn('"Network & Internet"', APP)
        self.assertIn('"Remote Desktop"', APP)
        self.assertIn("Page::Network", SETTINGS)
        self.assertIn("Page::RemoteDesktop", SETTINGS)

    def test_protocol_selector_is_a_real_selectable_dropdown(self):
        self.assertIn("protocol_menu_open_", CONNECTIVITY)
        self.assertIn("protocol_option_rects_", CONNECTIVITY)
        self.assertIn("draw_protocol_menu", CONNECTIVITY)
        self.assertIn("protocol_option_rects_[i].contains(x, y)", CONNECTIVITY)
        self.assertIn("vpn_protocol_ = (int)i", CONNECTIVITY)
        self.assertIn("remote_protocol_ = (int)i", CONNECTIVITY)
        self.assertIn("c.text(option.x + 14, option.y + 27, label, 13.0", CONNECTIVITY)

    def test_connectivity_forms_use_non_overlapping_responsive_geometry(self):
        # Captions have their own baseline and 16px clearance from the prior
        # 36px input row; the first row is well below the protocol selector.
        self.assertIn("c.text(r.x, r.y - 12, label, 11.0", CONNECTIVITY)
        self.assertEqual(CONNECTIVITY.count("const bool compact = w < 440;"), 2)
        for y in (148, 212, 276):
            self.assertIn(f"{{16, {y}, w - 32, 36}}", CONNECTIVITY)
        for previous, current in ((148, 212), (212, 276)):
            caption_baseline = current - 12
            previous_bottom = previous + 36
            self.assertGreaterEqual(caption_baseline - previous_bottom, 16)
        self.assertIn("remember_vpn_.set_rect({16, 260,", CONNECTIVITY)
        self.assertIn("remember_remote_.set_rect({16, 260,", CONNECTIVITY)
        self.assertIn("draw_status(c, 350, w)", CONNECTIVITY)
        self.assertIn("draw_status(c, 410, w)", CONNECTIVITY)
        self.assertIn("list_y_ = 384", CONNECTIVITY)
        self.assertIn("list_y_ = 444", CONNECTIVITY)

    def test_private_form_file_helpers_call_posix_open(self):
        self.assertIn("::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600)", CONNECTIVITY)
        self.assertIn("::open(path.c_str(), O_RDONLY | O_NOFOLLOW)", CONNECTIVITY)
        self.assertNotIn("int fd = open(tmp.c_str()", CONNECTIVITY)
        self.assertNotIn("int fd = open(path.c_str()", CONNECTIVITY)

    def test_remembered_form_settings_are_explicit_opt_in_and_private(self):
        self.assertIn('ui::controls::Checkbox remember_vpn_{"Remember these settings"}', CONNECTIVITY)
        self.assertIn('ui::controls::Checkbox remember_remote_{"Remember these settings"}', CONNECTIVITY)
        self.assertIn("remember_vpn_.on_change", CONNECTIVITY)
        self.assertIn("remember_remote_.on_change", CONNECTIVITY)
        self.assertIn("restore_remembered_form()", CONNECTIVITY)
        self.assertIn("O_NOFOLLOW", CONNECTIVITY)
        self.assertIn("fchmod(fd, 0600)", CONNECTIVITY)
        self.assertIn('"/vpn-form-settings"', CONNECTIVITY)
        self.assertIn('"/remote-desktop-form-settings"', CONNECTIVITY)
        self.assertIn("vpn_user_.text()", CONNECTIVITY)
        self.assertIn("remote_user_.text()", CONNECTIVITY)
        self.assertIn("vpn_password_", CONNECTIVITY)
        self.assertIn("vpn_psk_", CONNECTIVITY)
        self.assertNotIn("vpn_password_.text()", CONNECTIVITY[
            CONNECTIVITY.index("bool save_remembered_form()"):
            CONNECTIVITY.index("bool remove_remembered_form()")
        ])
        self.assertNotIn("remote_password_", CONNECTIVITY)

    def test_standalone_l2tp_direct_action_uses_policykit_and_pipe_stdin(self):
        self.assertIn("Connect direct", CONNECTIVITY)
        self.assertIn("Disconnect direct", CONNECTIVITY)
        self.assertIn('"/run/xlight-vpn-active"', CONNECTIVITY)
        self.assertIn('"/usr/bin/pkexec /usr/local/libexec/xlight-vpn-helper"', CONNECTIVITY)
        self.assertIn("wm().async.run", CONNECTIVITY)
        self.assertIn("vpn_password_.clear(false)", CONNECTIVITY)
        self.assertIn("vpn_psk_.clear(false)", CONNECTIVITY)
        self.assertIn("run(const std::string& cmd, const std::string& stdin_data", (ROOT / "wm_types.hpp").read_text(encoding="utf-8"))
        helper = (ROOT / "scripts/xlight-vpn-helper.py").read_text(encoding="utf-8")
        self.assertIn("vici_request", helper)
        self.assertIn("load-shared", helper)
        self.assertIn("unload-shared", helper)
        self.assertIn("xl2tpd-control", helper)
        self.assertIn("replacedefaultroute", helper)
        self.assertIn("restore_gateway", helper)

    def test_vpn_activation_preflights_base_connection_and_falls_back_for_l2tp(self):
        self.assertIn("nm_connection_type_is_base", CONNECTIVITY)
        self.assertIn('"connection", "show", "--active"', CONNECTIVITY)
        self.assertIn('"DEVICE,TYPE,STATE"', CONNECTIVITY)
        self.assertIn('"vpn.service-type"', CONNECTIVITY)
        self.assertIn('"vpn.data"', CONNECTIVITY)
        self.assertIn("nm_vpn_data_value(data, \"gateway\")", CONNECTIVITY)
        self.assertIn("saved profile is L2TP/IPsec", CONNECTIVITY)
        self.assertIn("vpn_standalone_toggle()", CONNECTIVITY)
        self.assertIn("NetworkManager has no active base connection", CONNECTIVITY)

    def test_vpn_log_retains_full_diagnostics_and_advertises_copy(self):
        self.assertIn("vpn_log_.size() > 256", CONNECTIVITY)
        self.assertIn("right-click to copy full log", CONNECTIVITY)
        self.assertIn("copy_text_on_right_click", CONNECTIVITY)
        self.assertIn("for (const auto& entry : vpn_log_)", CONNECTIVITY)
        self.assertIn("pending_log_line", CONNECTIVITY)
        self.assertIn("AsyncRunner delivers stdout/stderr while the helper is running", CONNECTIVITY)
        self.assertIn("redraw();", CONNECTIVITY[CONNECTIVITY.index("AsyncRunner delivers stdout/stderr"):CONNECTIVITY.index("void delete_vpn")])

    def test_vpn_helper_emits_secret_safe_stage_diagnostics(self):
        helper = (ROOT / "scripts/xlight-vpn-helper.py").read_text(encoding="utf-8")
        for stage in ("resolving the VPN gateway", "starting the supported strongSwan service",
                      "loading the Xlight-only IPsec connection", "negotiating IKE/IPsec",
                      "waiting for PPP authentication", "full-tunnel default route are active"):
            self.assertIn(stage, helper)
        self.assertIn("progress_lines", CONNECTIVITY)

    def test_standalone_vpn_has_scoped_policykit_and_session_agent(self):
        self.assertIn("org.xlight.vpn.manage", VPN_POLICY)
        self.assertIn("org.freedesktop.policykit.exec.path", VPN_POLICY)
        self.assertIn("/usr/local/libexec/xlight-vpn-helper", VPN_POLICY)
        self.assertIn("auth_admin_keep", VPN_POLICY)
        self.assertIn("lxqt-policykit", MAKEFILE)
        self.assertIn("pkexec", MAKEFILE)
        self.assertIn("_xlight_start_polkit_agent", SESSION_STARTUP)
        self.assertIn("_xlight_run_private_session", SESSION_STARTUP)
        self.assertIn("XLIGHT_POLKIT_AGENT_AUTOSTART", SESSION_STARTUP)

    def test_vpn_protocols_and_networkmanager_operations_are_wired(self):
        for protocol in ("l2tp", "openvpn", "wireguard", "strongswan", "openconnect"):
            with self.subTest(protocol=protocol):
                self.assertIn(f'"{protocol}"', CONNECTIVITY)
        for operation in ('"connection", "show"', '"connection", "add"',
                          '"connection", "up"', '"connection", "down"',
                          '"connection", "delete"', '"connection", "import"'):
            with self.subTest(operation=operation):
                self.assertIn(operation, CONNECTIVITY)

    def test_vpn_activation_uses_networkmanager_default_route_and_interactive_secrets(self):
        # Do not pin a VPN to a device inferred from device status: an
        # externally configured interface may have no active NM base profile.
        self.assertIn('"--wait", "45", "connection", "up", "uuid", uuid', CONNECTIVITY)
        self.assertNotIn('"--ask"', CONNECTIVITY)
        self.assertNotIn('"connection", "up", "uuid", uuid, "ifname", device', CONNECTIVITY)
        self.assertNotIn('"UUID,TYPE,DEVICE", "connection", "show", "--active"', CONNECTIVITY)
        self.assertIn("default route", CONNECTIVITY)
        self.assertIn("SecretAgent", CONNECTIVITY)
        self.assertIn("default route", CONNECTIVITY)

    def test_vpn_secret_agent_supports_l2tp_password_and_ipsec_psk_prompts(self):
        self.assertIn("dbus_uint32_t capabilities = 1u", NETWORK_MANAGER)
        self.assertIn("NM_SECRET_AGENT_CAPABILITY_VPN_HINTS", NETWORK_MANAGER)
        self.assertIn("flags & (AllowInteraction | RequestNew)", NETWORK_MANAGER)
        self.assertIn("pending->missing_secrets", NETWORK_MANAGER)
        self.assertIn("prompt_pending_secret(pending)", NETWORK_MANAGER)
        self.assertIn("send_secret_reply(pending->call, pending->setting_name, pending->collected_secrets)", NETWORK_MANAGER)
        self.assertIn('"VPN IPsec pre-shared key"', POPUP_NETWORK)
        self.assertIn('"VPN password"', POPUP_NETWORK)
        self.assertIn('setting == "vpn"', NETWORK_MANAGER)

    def test_import_and_profile_activation_do_not_put_secrets_in_argv(self):
        self.assertIn("password-flags=2", CONNECTIVITY)
        self.assertIn("ipsec-psk-flags=2", CONNECTIVITY)
        self.assertIn("machine-auth-type=psk", CONNECTIVITY)
        self.assertIn("user-auth-type=password", CONNECTIVITY)
        self.assertNotIn('"vpn.secrets"', CONNECTIVITY)
        self.assertNotIn('"--password"', CONNECTIVITY)
        self.assertIn("sysutil::shell_quote", CONNECTIVITY)
        self.assertIn("wm().async.run", CONNECTIVITY)

    def test_remote_desktop_profiles_are_private_and_secret_free(self):
        self.assertIn('O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600', CONNECTIVITY)
        self.assertIn("fchmod(fd, 0600)", CONNECTIVITY)
        profile_writer = CONNECTIVITY[
            CONNECTIVITY.index('std::string contents = "[remmina]'):
            CONNECTIVITY.index("int fd = ::open(p.path.c_str()")
        ]
        self.assertIn("protocol=", profile_writer)
        self.assertNotIn("password=", profile_writer)
        self.assertIn(' + " -c " + sysutil::shell_quote(p.path)', CONNECTIVITY)
        self.assertIn('host + "::" + p.port', CONNECTIVITY)
        self.assertIn("vncviewer_path()", CONNECTIVITY)

    def test_profile_storage_and_launch_are_user_scoped(self):
        self.assertIn('sysutil::config_dir() + "/remote-desktop"', CONNECTIVITY)
        self.assertIn("st.st_uid != geteuid()", CONNECTIVITY)
        self.assertIn("lstat(path.c_str()", CONNECTIVITY)
        self.assertIn("remmina_path()", CONNECTIVITY)

    def test_new_headers_are_build_dependencies(self):
        self.assertIn("settings_connectivity.hpp", MAKEFILE)
        self.assertIn("widgets_controls.hpp", MAKEFILE)

    def test_documentation_distinguishes_provider_requirements(self):
        self.assertIn("NetworkManager", HANDOUT)
        self.assertIn("systemd-networkd", HANDOUT)
        self.assertIn("credentials", HANDOUT.lower())


if __name__ == "__main__":
    unittest.main()
