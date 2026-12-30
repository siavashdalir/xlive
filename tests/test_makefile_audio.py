import getpass
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")
SESSION = (ROOT / "xlight-session-common.sh").read_text(encoding="utf-8")
SCRIPT = ROOT / "scripts" / "ensure-audio.sh"


class AudioBootstrapTests(unittest.TestCase):
    def test_bootstrap_is_wired_into_default_and_direct_builds(self):
        all_build = next(line for line in MAKEFILE.splitlines() if line.startswith("all-build:"))
        xlight = next(line for line in MAKEFILE.splitlines() if line.startswith("xlight:"))
        phony = "\n".join(line for line in MAKEFILE.splitlines() if line.startswith(".PHONY:"))
        self.assertIn("ensure-audio", all_build)
        self.assertIn("ensure-audio", xlight)
        self.assertIn("ensure-audio", phony)

    def test_detects_active_pipewire_pulseaudio_and_jack(self):
        source = SCRIPT.read_text(encoding="utf-8")
        for marker in ("wpctl status", "pactl info", "pulseaudio --check", "jack_lsp"):
            with self.subTest(marker=marker):
                self.assertIn(marker, source)

    def test_prefers_pipewire_and_has_cross_distro_fallbacks(self):
        source = SCRIPT.read_text(encoding="utf-8")
        for marker in (
            "pipewire-audio", "pipewire-pulse", "pipewire-pulseaudio",
            "wireplumber", "pipewire-alsa", "apt-get install", "pacman -S",
            "dnf install", "zypper install", "apk add", "pulseaudio-utils",
            "XLIVE_SKIP_AUDIO_BOOTSTRAP",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, source)

    def test_session_launcher_supports_systemd_and_non_systemd_startup(self):
        for marker in (
            "XLIGHT_DISABLE_AUDIO_AUTOSTART",
            "systemctl --user start pipewire.socket pipewire-pulse.socket wireplumber.service",
            "nohup pipewire", "nohup wireplumber", "nohup pipewire-pulse",
            "pulseaudio --start",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, SESSION)

    def test_active_pipewire_is_preserved_without_install_attempt(self):
        with tempfile.TemporaryDirectory() as temp:
            tool = Path(temp) / "wpctl"
            tool.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            tool.chmod(0o755)
            env = os.environ.copy()
            env["PATH"] = f"{temp}:/usr/bin:/bin"
            env["XLIVE_TARGET_USER"] = getpass.getuser()
            env["XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS"] = "1"
            result = subprocess.run(
                ["sh", str(SCRIPT)], env=env, text=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
            )
            self.assertEqual(result.returncode, 0, result.stdout)
            self.assertIn("detected active PipeWire", result.stdout)
            self.assertNotIn("installing PipeWire", result.stdout)

    def test_active_pulseaudio_is_preserved_without_install_attempt(self):
        with tempfile.TemporaryDirectory() as temp:
            wpctl = Path(temp) / "wpctl"
            wpctl.write_text("#!/bin/sh\nexit 1\n", encoding="utf-8")
            wpctl.chmod(0o755)
            pactl = Path(temp) / "pactl"
            pactl.write_text("#!/bin/sh\necho 'Server Name: PulseAudio'\n", encoding="utf-8")
            pactl.chmod(0o755)
            env = os.environ.copy()
            env["PATH"] = f"{temp}:/usr/bin:/bin"
            env["XLIVE_TARGET_USER"] = getpass.getuser()
            env["XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS"] = "1"
            result = subprocess.run(
                ["sh", str(SCRIPT)], env=env, text=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
            )
            self.assertEqual(result.returncode, 0, result.stdout)
            self.assertIn("detected active PulseAudio", result.stdout)
            self.assertNotIn("installing PipeWire", result.stdout)

    def test_audio_output_selection_and_persistence(self):
        popup = (ROOT / "popup_volume.hpp").read_text(encoding="utf-8")
        for marker in ("wpctl status 2>/dev/null", "wpctl inspect", "node.description",
                       "wpctl set-default", "pw-cli enum-params", "pw-cli set-param",
                       "pwprofile|", "Audio/Sink", "pactl list cards", "pactl set-card-profile",
                       "profile|", "available: no", "sinks: 0", "pactl list sinks", "pactl list short sinks",
                       "pactl set-default-sink", "pactl move-sink-input",
                       "XDG_CONFIG_HOME", "xlight/audio-output", "select_sink"):
            with self.subTest(marker=marker):
                self.assertIn(marker, popup)
        for marker in ("_xlight_restore_audio_output", "audio-output",
                       "pwprofile|", "pw-cli set-param", "wpctl set-default", "profile|", "pactl set-card-profile",
                       "wpctl status -n", "wpctl set-default",
                       "pactl list short sinks", "pactl set-default-sink"):
            with self.subTest(marker=marker):
                self.assertIn(marker, SESSION)
        session_start = SESSION.index("_xlight_start_audio_session", SESSION.index("xlight_session_run()"))
        restore_start = SESSION.index("_xlight_restore_audio_output", session_start)
        self.assertGreater(restore_start, session_start)

    def test_pipewire_native_and_pulse_compatibility_output_paths_exist(self):
        popup = (ROOT / "popup_volume.hpp").read_text(encoding="utf-8")
        self.assertIn('key.rfind("wpctl:", 0)', popup)
        self.assertIn('key.rfind("pwprofile|", 0)', popup)
        self.assertIn('pw-cli enum-params', popup)
        self.assertIn('spa_property(profile_block, "index", "Int ")', popup)
        self.assertIn('const std::string marker = "Param:Profile:" + property;', popup)
        self.assertIn('awaiting_value = true;', popup)
        self.assertIn('line.find("Prop: key")', popup)
        self.assertIn('device.id = "\\(.*\\)"', SESSION)
        self.assertIn('pw-cli enum-params " + id + " Profile', popup)
        self.assertIn('wpctl set-default \\"$sink_id\\"', popup)
        self.assertIn('device.id = \\"\\\\(.*\\\\)\\"', popup)
        self.assertIn('trim_line_value(profile_line).rfind("Object:", 0)', popup)
        self.assertIn('^[[:space:]\\\\*]*device.id', popup)
        self.assertIn('^[[:space:]\\*]*device.name', SESSION)
        self.assertIn('^[[:space:]\\*]*device.id', SESSION)
        self.assertIn('profile_block.find("ParamAvailability:no")', popup)
        self.assertIn('sink.key == key', popup)
        self.assertIn('Sink sink{display, id, "wpctl:" + node_name}', popup)
        self.assertIn('property_value(inspect, "node.description")', popup)
        self.assertNotIn('wpctl status -n 2>/dev/null', popup)
        self.assertIn('sinks_.push_back({label, {}, sink_name})', popup)
        self.assertIn('trimmed.rfind("Description:", 0)', popup)
        self.assertIn('sinks_.push_back({name, index, name})', popup)
        self.assertIn("ALSA/JACK-only sessions", popup)
        self.assertIn("fallback_output_label", popup)
        self.assertIn('return "Built-in speakers"', popup)
        self.assertIn('return "HDMI audio output"', popup)
        self.assertIn("Bluetooth — ", popup)
        self.assertIn('card_name.rfind("bluez_card", 0)', popup)

    def test_pipewire_profile_selection_waits_for_the_real_sink(self):
        popup = (ROOT / "popup_volume.hpp").read_text(encoding="utf-8")
        for marker in (
            "command = \"( pw-cli set-param", "exit 11 )", "attempt=0; while",
            "__XLIVE_AUDIO_RC=", "persist_selection(persisted)",
            "wpctl set-default", "refresh_async();",
            "XMoveResizeWindow", "Detecting audio outputs...",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, popup)
        self.assertIn(r"saved << key << '\n';", popup)
        self.assertNotIn(r"saved << key << '\\n';", popup)

        self.assertIn("_xlight_sink_try=0", SESSION)
        self.assertIn("_xlight_sink_found=1", SESSION)
        self.assertIn("sleep 0.25", SESSION)
        self.assertNotIn("sleep 0.8\n                            wpctl status", SESSION)

    def test_pactl_client_is_provisioned_without_replacing_audio_server(self):
        source = SCRIPT.read_text(encoding="utf-8")
        self.assertIn("ensure_pactl_client", source)
        for marker in ("pulseaudio-utils", "libpulse"):
            self.assertIn(marker, source)
        self.assertLess(source.index("ensure_pipewire_tools ||"), source.index("ensure_pactl_client ||"))
        self.assertLess(source.index("ensure_pactl_client ||"), source.index("if detected=$(active_audio_stack)"))
        for marker in ("ensure_alsa_utils", "alsa-utils", "ensure_pipewire_tools",
                       "pipewire-bin", "pipewire-utils", "pipewire-tools",
                       "ensure_pipewire_pulse_bridge",
                       "native PipeWire controls are available", "pw-cli",
                       "pipewire-pulse", "libspa-0.2-bluetooth",
                       "pipewire-spa-bluez", "pipewire-spa-plugins-0_2",
                       "pulseaudio-module-bluetooth", "XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS"):
            with self.subTest(marker=marker):
                self.assertIn(marker, source)

    def test_makefile_and_shell_syntax(self):
        dry_run = subprocess.run(
            ["make", "-n", "ensure-audio"], cwd=ROOT, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False,
        )
        self.assertEqual(dry_run.returncode, 0, dry_run.stdout)
        self.assertIn("scripts/ensure-audio.sh", dry_run.stdout)
        checked = subprocess.run(["sh", "-n"], input=dry_run.stdout, text=True, check=False)
        self.assertEqual(checked.returncode, 0, dry_run.stdout)
        for path in (SCRIPT, ROOT / "xlight-session-common.sh"):
            checked = subprocess.run(["sh", "-n", str(path)], check=False)
            self.assertEqual(checked.returncode, 0, str(path))


if __name__ == "__main__":
    unittest.main()
