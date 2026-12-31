import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
APP = (ROOT / "settings_app.hpp").read_text(encoding="utf-8")
SETTINGS = (ROOT / "settings_ui.hpp").read_text(encoding="utf-8")
HANDOUT = (ROOT / "handout.md").read_text(encoding="utf-8")


class TimeRegionSettingsTests(unittest.TestCase):
    def test_sidebar_keeps_time_region_language_identity(self):
        self.assertIn('{"Time, Region & Language",', APP)
        self.assertNotIn('{"System", "overview date time region language', APP)

    def test_timezone_reader_prefers_effective_localtime_link(self):
        reader = SETTINGS.split("static std::string read_cur_timezone()", 1)[1].split(
            "static std::string read_cur_locale()", 1
        )[0]
        self.assertLess(reader.index('readlink("/etc/localtime",'), reader.index('std::ifstream f("/etc/timezone")'))

    def test_settings_page_entry_initializes_time_region_providers(self):
        opener = SETTINGS.split("void open_page(Page next)", 1)[1].split(
            "bool has_wallpaper_picker()", 1
        )[0]
        self.assertIn("if (next == Page::TimeRegion)", opener)
        self.assertIn("open_time_region();", opener)
        initializer = SETTINGS.split("void open_time_region()", 1)[1].split(
            "void switch_tr_tab", 1
        )[0]
        self.assertIn("load_zoneinfo_list();", initializer)
        self.assertIn("load_locales_async();", initializer)
        self.assertIn("rebuild_region_filter();", initializer)

    def test_timezone_apply_has_validated_non_timedatectl_fallback(self):
        self.assertIn('timedatectl set-timezone \\"$zone\\"', SETTINGS)
        self.assertIn('test -f \\"/usr/share/zoneinfo/$zone\\"', SETTINGS)
        self.assertIn('ln -sfn \\"/usr/share/zoneinfo/$zone\\" /etc/localtime', SETTINGS)
        self.assertIn('> /etc/timezone', SETTINGS)

    def test_debian_ubuntu_locale_path_is_supported(self):
        reader = SETTINGS.split("static std::string read_cur_locale()", 1)[1].split(
            "static std::string read_cur_ntp_server()", 1
        )[0]
        self.assertIn('"/etc/default/locale"', reader)
        self.assertIn('"/etc/locale.conf"', reader)
        self.assertIn('st.st_mtime', reader)
        self.assertIn('locale-gen', SETTINGS)
        self.assertIn('/etc/locale.gen', SETTINGS)
        self.assertIn('locale-gen || exit $?', SETTINGS)
        self.assertIn("printf '%s UTF-8\\\\n'", SETTINGS)
        self.assertNotIn('locale-gen "$locale"', SETTINGS)
        self.assertIn('update-locale LANG=', SETTINGS)
        self.assertIn('localectl set-locale', SETTINGS)

    def test_timezone_apply_verifies_localtime_and_installs_tzdata_when_missing(self):
        body = SETTINGS.split("void apply_region_item(", 1)[1].split("int hit_tr(", 1)[0]
        self.assertIn('apt-get install -y tzdata', body)
        self.assertIn('timedatectl set-timezone', body)
        self.assertIn('cmp -s /etc/localtime', body)
        self.assertIn('Timezone verification failed', body)

    def test_locale_apply_installs_locales_package_and_verifies_persistence(self):
        body = SETTINGS.split("void apply_region_item(", 1)[1].split("int hit_tr(", 1)[0]
        self.assertIn('apt-get install -y locales', body)
        self.assertIn('/etc/locale.gen', body)
        self.assertIn('locale-gen || exit $?', body)
        self.assertIn('update-locale LANG=', body)
        self.assertIn('Locale verification failed', body)
        self.assertIn('sign out and back in to apply session-wide', body)

    def test_minimal_timezone_list_has_fallback_choices(self):
        body = SETTINGS.split("void load_zoneinfo_list()", 1)[1].split("void load_locales_async()", 1)[0]
        self.assertIn("timedatectl list-timezones", body)
        self.assertIn("America/Sao_Paulo", body)

    def test_locale_alias_is_canonicalized_and_generation_is_verified(self):
        body = SETTINGS.split("void apply_region_item(", 1)[1].split("int hit_tr(", 1)[0]
        self.assertIn('locale_value.substr(locale_dot + 1)', body)
        self.assertIn('".UTF-8"', body)
        self.assertIn('locale -a | grep -Eiq', body)
        self.assertIn('Locale generation did not produce', body)

    def test_documentation_records_cross_distribution_behavior(self):
        self.assertIn("Time, Region & Language Settings", HANDOUT)
        self.assertIn("/etc/default/locale", HANDOUT)
        self.assertIn("timedatectl set-timezone", HANDOUT)


if __name__ == "__main__":
    unittest.main()
