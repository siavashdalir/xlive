// language.hpp - SQLite-backed UI language service for Xlight.
// The database is copied to ~/.config/xlight on first launch so each user can
// add/edit language rows without modifying the installed system database.
#pragma once

#include <sqlite3.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <unistd.h>

namespace lang {

struct LanguageInfo {
    std::string code;
    std::string name;
    std::string native_name;
    bool rtl = false;
};

class Service {
public:
    ~Service() { close(); }

    bool initialize(const std::string& executable_path = std::string()) {
        if (db_) return true;

        const std::string config_path = user_database_path();
        seed_path_ = locate_seed_database(executable_path);
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(config_path).parent_path(), ec);

        if (!std::filesystem::exists(config_path, ec) && !seed_path_.empty()) {
            std::filesystem::copy_file(seed_path_, config_path,
                                       std::filesystem::copy_options::overwrite_existing, ec);
        }

        int rc = sqlite3_open_v2(config_path.c_str(), &db_,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                                 nullptr);
        if (rc != SQLITE_OK) {
            last_error_ = db_ ? sqlite3_errmsg(db_) : "Could not open the language database";
            close();
            return false;
        }
        database_path_ = config_path;
        sqlite3_busy_timeout(db_, 2500);

        if (!create_schema()) return false;
        if (!seed_path_.empty() && seed_path_ != config_path) merge_seed_database(seed_path_);

        refresh_languages();
        std::string requested = read_setting("active_language");
        if (requested.empty() || !language_exists(requested)) requested = "en_US";
        if (!language_exists(requested) && !languages_.empty()) requested = languages_.front().code;
        if (requested.empty()) requested = "en_US";
        if (!load_language(requested)) {
            last_error_ = "The default language is missing from the SQLite database";
            return false;
        }
        return true;
    }

    void close() {
        if (db_) sqlite3_close(db_);
        db_ = nullptr;
        active_texts_.clear();
        english_texts_.clear();
        prefixes_.clear();
        suffixes_.clear();
        languages_.clear();
    }

    bool initialized() const { return db_ != nullptr; }
    const std::string& active_language() const { return active_language_; }
    const std::string& database_path() const { return database_path_; }
    const std::string& last_error() const { return last_error_; }

    const std::vector<LanguageInfo>& refresh_languages() {
        languages_.clear();
        if (!db_) return languages_;
        sqlite3_stmt* stmt = nullptr;
        const char* sql = "SELECT code, name, native_name, rtl FROM languages "
                          "WHERE enabled = 1 ORDER BY sort_order, name, code";
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return languages_;
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            LanguageInfo item;
            const unsigned char* code = sqlite3_column_text(stmt, 0);
            const unsigned char* name = sqlite3_column_text(stmt, 1);
            const unsigned char* native = sqlite3_column_text(stmt, 2);
            item.code = code ? reinterpret_cast<const char*>(code) : "";
            item.name = name ? reinterpret_cast<const char*>(name) : item.code;
            item.native_name = native ? reinterpret_cast<const char*>(native) : item.name;
            item.rtl = sqlite3_column_int(stmt, 3) != 0;
            languages_.push_back(std::move(item));
        }
        sqlite3_finalize(stmt);
        return languages_;
    }

    bool set_language(const std::string& code) {
        if (!db_ || code.empty() || !language_exists(code)) return false;
        if (!load_language(code)) return false;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_,
                "INSERT INTO app_settings(setting_key, setting_value) VALUES('active_language', ?) "
                "ON CONFLICT(setting_key) DO UPDATE SET setting_value=excluded.setting_value",
                -1, &stmt, nullptr) != SQLITE_OK) {
            last_error_ = sqlite3_errmsg(db_);
            return false;
        }
        sqlite3_bind_text(stmt, 1, code.c_str(), -1, SQLITE_TRANSIENT);
        const int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc != SQLITE_DONE) {
            last_error_ = sqlite3_errmsg(db_);
            return false;
        }
        return true;
    }

    std::string translate(const std::string& source) const {
        if (source.empty() || !db_) return source;

        auto exact = active_texts_.find(source);
        if (exact != active_texts_.end() && !exact->second.empty()) return exact->second;

        if (active_language_ != "en_US") {
            auto fallback = english_texts_.find(source);
            if (fallback != english_texts_.end() && !fallback->second.empty()) return fallback->second;
        }

        for (const auto& item : prefixes_) {
            if (source.size() >= item.first.size() &&
                source.compare(0, item.first.size(), item.first) == 0) {
                return item.second + source.substr(item.first.size());
            }
        }
        for (const auto& item : suffixes_) {
            if (source.size() >= item.first.size() &&
                source.compare(source.size() - item.first.size(), item.first.size(), item.first) == 0) {
                return source.substr(0, source.size() - item.first.size()) + item.second;
            }
        }
        return source;
    }

private:
    sqlite3* db_ = nullptr;
    std::string database_path_;
    std::string seed_path_;
    std::string active_language_;
    std::string last_error_;
    std::unordered_map<std::string, std::string> active_texts_;
    std::unordered_map<std::string, std::string> english_texts_;
    std::vector<std::pair<std::string, std::string>> prefixes_;
    std::vector<std::pair<std::string, std::string>> suffixes_;
    std::vector<LanguageInfo> languages_;

    static std::string user_database_path() {
        const char* xdg = std::getenv("XDG_CONFIG_HOME");
        const char* home = std::getenv("HOME");
        std::filesystem::path base = (xdg && *xdg) ? std::filesystem::path(xdg)
            : std::filesystem::path((home && *home) ? home : ".") / ".config";
        return (base / "xlight" / "languages.sqlite3").string();
    }

    static std::string executable_directory(const std::string& hint) {
        std::string path = hint;
        if (path.empty()) {
            char buf[4096];
            ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
            if (n > 0) { buf[n] = '\0'; path.assign(buf); }
        }
        if (path.empty()) return std::string();
        return std::filesystem::path(path).parent_path().string();
    }

    static bool regular_file(const std::string& path) {
        std::error_code ec;
        return !path.empty() && std::filesystem::is_regular_file(path, ec);
    }

    static std::string locate_seed_database(const std::string& executable_path) {
        const char* env = std::getenv("XLIGHT_LANGUAGE_DB");
        if (env && *env && regular_file(env)) return env;

        const std::string exe_dir = executable_directory(executable_path);
        if (!exe_dir.empty()) {
            const std::string beside_exe = (std::filesystem::path(exe_dir) / "languages.sqlite3").string();
            if (regular_file(beside_exe)) return beside_exe;
        }
#ifdef XLIGHT_DEFAULT_LANGUAGE_DB
        if (regular_file(XLIGHT_DEFAULT_LANGUAGE_DB)) return XLIGHT_DEFAULT_LANGUAGE_DB;
#endif
        if (regular_file("languages.sqlite3")) return "languages.sqlite3";
#ifdef XLIGHT_SYSTEM_LANGUAGE_DB
        if (regular_file(XLIGHT_SYSTEM_LANGUAGE_DB)) return XLIGHT_SYSTEM_LANGUAGE_DB;
#endif
        if (regular_file("/usr/local/share/xlight/languages.sqlite3"))
            return "/usr/local/share/xlight/languages.sqlite3";
        return std::string();
    }

    bool exec_sql(const std::string& sql) {
        char* err = nullptr;
        const int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err);
        if (rc != SQLITE_OK) {
            last_error_ = err ? err : sqlite3_errmsg(db_);
            sqlite3_free(err);
            return false;
        }
        return true;
    }

    bool create_schema() {
        return exec_sql(
            "PRAGMA foreign_keys=ON;"
            "CREATE TABLE IF NOT EXISTS languages ("
            " code TEXT PRIMARY KEY, name TEXT NOT NULL, native_name TEXT NOT NULL,"
            " rtl INTEGER NOT NULL DEFAULT 0, enabled INTEGER NOT NULL DEFAULT 1,"
            " sort_order INTEGER NOT NULL DEFAULT 100);"
            "CREATE TABLE IF NOT EXISTS language_data ("
            " language_code TEXT NOT NULL, text_key TEXT NOT NULL, text_value TEXT NOT NULL,"
            " PRIMARY KEY(language_code, text_key),"
            " FOREIGN KEY(language_code) REFERENCES languages(code) ON DELETE CASCADE);"
            "CREATE TABLE IF NOT EXISTS app_settings ("
            " setting_key TEXT PRIMARY KEY, setting_value TEXT NOT NULL);"
            "CREATE INDEX IF NOT EXISTS idx_language_data_code ON language_data(language_code);");
    }

    void merge_seed_database(const std::string& path) {
        char* quoted = sqlite3_mprintf("%Q", path.c_str());
        if (!quoted) return;
        std::string attach = "ATTACH DATABASE " + std::string(quoted) + " AS xlight_seed;";
        sqlite3_free(quoted);
        if (!exec_sql(attach)) return;
        exec_sql("INSERT OR IGNORE INTO languages(code,name,native_name,rtl,enabled,sort_order) "
                 "SELECT code,name,native_name,rtl,enabled,sort_order FROM xlight_seed.languages;");
        exec_sql("INSERT OR IGNORE INTO language_data(language_code,text_key,text_value) "
                 "SELECT language_code,text_key,text_value FROM xlight_seed.language_data;");
        exec_sql("DETACH DATABASE xlight_seed;");
    }

    bool language_exists(const std::string& code) const {
        if (!db_) return false;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "SELECT 1 FROM languages WHERE code=? AND enabled=1 LIMIT 1",
                               -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 1, code.c_str(), -1, SQLITE_TRANSIENT);
        const bool found = sqlite3_step(stmt) == SQLITE_ROW;
        sqlite3_finalize(stmt);
        return found;
    }

    std::string read_setting(const std::string& key) const {
        if (!db_) return std::string();
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "SELECT setting_value FROM app_settings WHERE setting_key=?",
                               -1, &stmt, nullptr) != SQLITE_OK) return std::string();
        sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        std::string value;
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* v = sqlite3_column_text(stmt, 0);
            if (v) value = reinterpret_cast<const char*>(v);
        }
        sqlite3_finalize(stmt);
        return value;
    }

    bool load_text_map(const std::string& code, std::unordered_map<std::string, std::string>& out) {
        out.clear();
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_,
                "SELECT text_key,text_value FROM language_data WHERE language_code=?",
                -1, &stmt, nullptr) != SQLITE_OK) {
            last_error_ = sqlite3_errmsg(db_);
            return false;
        }
        sqlite3_bind_text(stmt, 1, code.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* key = sqlite3_column_text(stmt, 0);
            const unsigned char* value = sqlite3_column_text(stmt, 1);
            if (key && value) {
                out.emplace(reinterpret_cast<const char*>(key), reinterpret_cast<const char*>(value));
            }
        }
        sqlite3_finalize(stmt);
        return true;
    }

    bool load_language(const std::string& code) {
        if (!db_ || !language_exists(code)) return false;
        std::unordered_map<std::string, std::string> next_active;
        if (!load_text_map(code, next_active)) return false;
        if (code == "en_US") english_texts_ = next_active;
        else if (english_texts_.empty() && !load_text_map("en_US", english_texts_)) return false;

        active_texts_.swap(next_active);
        active_language_ = code;
        rebuild_prefixes();
        return true;
    }

    void rebuild_prefixes() {
        prefixes_.clear();
        suffixes_.clear();
        auto append = [this](const std::unordered_map<std::string, std::string>& source) {
            for (const auto& item : source) {
                const std::string& key = item.first;
                if (key.size() < 3 || item.second.empty()) continue;
                if (key.back() == ' ' || key.back() == ':' || key.back() == '(' || key.back() == '\"') {
                    prefixes_.push_back(item);
                }
                // Leading-space UI fragments are suffixes used in dynamic labels,
                // e.g. "SSID  (Connected)" or "12 files, 2 folders".
                if (key.front() == ' ' && key.size() > 2) suffixes_.push_back(item);
            }
        };
        append(active_texts_);
        if (active_language_ != "en_US") append(english_texts_);
        auto by_length = [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); };
        std::stable_sort(prefixes_.begin(), prefixes_.end(), by_length);
        std::stable_sort(suffixes_.begin(), suffixes_.end(), by_length);
    }
};

inline Service& service() {
    static Service instance;
    return instance;
}

inline bool initialize(const std::string& executable_path = std::string()) {
    return service().initialize(executable_path);
}
inline std::string translate(const std::string& source) {
    return service().translate(source);
}
inline bool set_language(const std::string& code) {
    return service().set_language(code);
}
inline const std::vector<LanguageInfo>& available_languages() {
    return service().refresh_languages();
}
inline const std::string& active_language() {
    return service().active_language();
}
inline const std::string& database_path() {
    return service().database_path();
}
inline const std::string& last_error() {
    return service().last_error();
}

} // namespace lang
