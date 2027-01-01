import importlib.util
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("xlight_vpn_helper", ROOT / "scripts/xlight-vpn-helper.py")
HELPER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(HELPER)


class StandaloneVpnHelperTests(unittest.TestCase):
    def payload(self):
        return {
            "operation": "start",
            "gateway": "vpn.example.net",
            "username": "alice",
            "password": "user secret",
            "psk": 'ike "secret"\\value',
        }

    def test_validation_accepts_credentials_without_command_line_arguments(self):
        result = HELPER.validate(self.payload())
        self.assertEqual(result["gateway"], "vpn.example.net")

    def test_rejects_control_characters_and_invalid_gateway(self):
        for key in ("username", "password", "psk"):
            payload = self.payload()
            payload[key] = "secret\nInjected = yes"
            with self.subTest(key=key), self.assertRaises(ValueError):
                HELPER.validate(payload)
        payload = self.payload()
        payload["gateway"] = "vpn.example.net;touch /tmp/pwned"
        with self.assertRaises(ValueError):
            HELPER.validate(payload)

    def test_generated_configs_use_transport_mode_and_session_credentials(self):
        connection, ppp, xl2tp = HELPER.config_text(self.payload())
        profile = connection["xlight-l2tp"]
        self.assertEqual(profile["version"], "1")
        self.assertEqual(profile["remote_addrs"], "vpn.example.net")
        self.assertEqual(profile["children"]["l2tp"]["mode"], "transport")
        self.assertEqual(profile["children"]["l2tp"]["local_ts"], "dynamic[udp/l2tp]")
        self.assertNotIn("secret", repr(connection))
        self.assertIn('user "alice"', ppp)
        self.assertIn('password "user secret"', ppp)
        self.assertIn("replacedefaultroute", ppp)
        self.assertIn("lns = vpn.example.net", xl2tp)
        self.assertNotIn("password", xl2tp)

    def test_vici_shared_key_is_scoped_to_gateway_identities(self):
        payload = self.payload()
        payload["gateway_name"] = "vpn.example.net"
        payload["gateway"] = "198.51.100.8"
        shared = HELPER.shared_key_message(payload, "xlight-session-123")
        self.assertEqual(shared["id"], "xlight-session-123")
        self.assertEqual(shared["type"], "IKE")
        self.assertEqual(shared["data"], payload["psk"].encode("utf-8"))
        self.assertEqual(shared["owners"], ["@vpn.example.net", "198.51.100.8"])

    def test_vici_message_encoder_round_trips_sections_and_lists(self):
        message = {
            "xlight-l2tp": {
                "version": "1",
                "local": {"auth": "psk"},
                "owners": ["@vpn.example.net", "198.51.100.8"],
            }
        }
        encoded = HELPER.vici_encode_message(message)
        self.assertEqual(HELPER.vici_decode_message(encoded), message)

    def test_secrets_are_never_passed_to_process_arguments(self):
        source = (ROOT / "scripts/xlight-vpn-helper.py").read_text(encoding="utf-8")
        self.assertIn("json.loads(raw)", source)
        self.assertIn("stdin=subprocess.DEVNULL", source)
        self.assertIn("os.fchmod(fd, 0o600)", source)
        self.assertNotIn("payload[\"password\"]", source[source.index("def run("):source.index("def quote(")])
        self.assertIn('vici_request("unload-shared"', source)
        self.assertNotIn('swanctl", "--load-creds', source)

    def test_non_start_operations_need_no_credentials(self):
        self.assertEqual(HELPER.validate({"operation": "stop"})["operation"], "stop")
        self.assertEqual(HELPER.validate({"operation": "status"})["operation"], "status")


if __name__ == "__main__":
    unittest.main()
