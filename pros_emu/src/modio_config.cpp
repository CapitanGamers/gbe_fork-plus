#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "modio_config.h"
#include "stun_local.h"

#include <windows.h>
#include <shlobj.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace pros_emu {

namespace {

std::string trim_value(std::string s) {
    auto is_ws = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && is_ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    if (s.size() >= 2 &&
        ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        s = s.substr(1, s.size() - 2);
        while (!s.empty() && is_ws(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && is_ws(static_cast<unsigned char>(s.back()))) s.pop_back();
    }
    return s;
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return "";
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return "";
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &out[0], needed, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return L"";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], needed);
    return out;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

std::wstring get_self_directory() {
    HMODULE self_mod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&get_self_directory), &self_mod);
    wchar_t buf[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(self_mod, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L"";
    std::wstring p(buf, len);
    size_t slash = p.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? p.substr(0, slash) : L"";
}

bool read_file_bytes(const std::wstring& path, std::string& out) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    if (sz < 0 || sz > 1024 * 1024) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) {
        size_t got = std::fread(&out[0], 1, static_cast<size_t>(sz), f);
        out.resize(got);
    }
    std::fclose(f);
    return true;
}

void parse_modio_ini_file(const std::wstring& path, ModioConfig& cfg) {
    std::string content;
    if (!read_file_bytes(path, content)) return;

    // Strip UTF-8 BOM if present
    if (content.size() >= 3 &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
        content.erase(0, 3);
    }

    std::string section;
    size_t pos = 0;
    bool loaded_any = false;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        std::string line = (nl == std::string::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
        pos = (nl == std::string::npos) ? content.size() : nl + 1;

        line = trim_value(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = to_lower_ascii(trim_value(line.substr(1, line.size() - 2)));
            continue;
        }
        if (!section.empty() && section != "modio" && section != "mods") continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = to_lower_ascii(trim_value(line.substr(0, eq)));
        std::string v = trim_value(line.substr(eq + 1));
        if (v.empty()) continue;

        if ((k == "api_key" || k == "apikey" || k == "modio_api_key") && cfg.api_key.empty()) {
            cfg.api_key = v;
            loaded_any = true;
        } else if ((k == "access_token" || k == "oauth_token" || k == "token" || k == "modio_access_token") &&
                   cfg.access_token.empty()) {
            cfg.access_token = v;
            loaded_any = true;
        } else if ((k == "api_path" || k == "base_url" || k == "modio_api_path") && cfg.api_path.empty()) {
            cfg.api_path = v;
            loaded_any = true;
        }
    }
    if (loaded_any && cfg.source_path.empty()) {
        cfg.source_path = wide_to_utf8(path);
    }
}

std::string get_env_str(const char* name) {
    char buf[4096] = {};
    DWORD n = GetEnvironmentVariableA(name, buf, static_cast<DWORD>(sizeof(buf) - 1));
    if (n == 0 || n >= sizeof(buf)) return "";
    return trim_value(std::string(buf, n));
}

// Lightweight JSON extractors for mod.io /v1/me response and existing authentication.json
bool json_find_key_value_pos(const std::string& json, const std::string& key, size_t start_pos, size_t& out_val_pos) {
    std::string needle = "\"" + key + "\"";
    size_t p = start_pos;
    while (true) {
        size_t k = json.find(needle, p);
        if (k == std::string::npos) return false;
        size_t c = k + needle.size();
        while (c < json.size() && (json[c] == ' ' || json[c] == '\t' || json[c] == '\r' || json[c] == '\n')) ++c;
        if (c < json.size() && json[c] == ':') {
            ++c;
            while (c < json.size() && (json[c] == ' ' || json[c] == '\t' || json[c] == '\r' || json[c] == '\n')) ++c;
            out_val_pos = c;
            return true;
        }
        p = k + 1;
    }
}

bool json_extract_string(const std::string& json, const std::string& key, std::string& out, size_t start_pos = 0) {
    size_t vp = 0;
    if (!json_find_key_value_pos(json, key, start_pos, vp)) return false;
    if (vp >= json.size() || json[vp] != '"') return false;
    ++vp;
    std::string val;
    while (vp < json.size()) {
        char ch = json[vp++];
        if (ch == '"') {
            out = val;
            return true;
        }
        if (ch == '\\' && vp < json.size()) {
            char esc = json[vp++];
            switch (esc) {
            case '"':  val.push_back('"'); break;
            case '\\': val.push_back('\\'); break;
            case '/':  val.push_back('/'); break;
            case 'b':  val.push_back('\b'); break;
            case 'f':  val.push_back('\f'); break;
            case 'n':  val.push_back('\n'); break;
            case 'r':  val.push_back('\r'); break;
            case 't':  val.push_back('\t'); break;
            default:   val.push_back(esc); break;
            }
        } else {
            val.push_back(ch);
        }
    }
    return false;
}

bool json_extract_int64(const std::string& json, const std::string& key, int64_t& out, size_t start_pos = 0) {
    size_t vp = 0;
    if (!json_find_key_value_pos(json, key, start_pos, vp)) return false;
    if (vp >= json.size()) return false;
    if (json[vp] != '-' && !std::isdigit(static_cast<unsigned char>(json[vp]))) return false;
    char* endp = nullptr;
    long long v = std::strtoll(json.c_str() + vp, &endp, 10);
    if (endp == json.c_str() + vp) return false;
    out = static_cast<int64_t>(v);
    return true;
}

struct ModioUserProfile {
    int64_t id = 1;
    int64_t date_online = 0;
    std::string name_id = "user";
    std::string username = "user";
    std::string timezone = "UTC";
    std::string language = "en";
    std::string profile_url;
    std::string avatar_filename;
    std::string avatar_original;
    std::string avatar_thumb_100;
    std::string avatar_thumb_50;
};

bool fetch_modio_me_profile(const std::string& api_path,
                            const std::string& access_token,
                            ModioUserProfile& out_user,
                            DWORD& out_http_status) {
    out_http_status = 0;
    std::wstring host = L"g-306.modapi.io";
    if (!api_path.empty()) {
        std::string h = api_path;
        size_t scheme = h.find("://");
        if (scheme != std::string::npos) h = h.substr(scheme + 3);
        size_t slash = h.find('/');
        if (slash != std::string::npos) h = h.substr(0, slash);
        h = trim_value(h);
        if (!h.empty()) host = utf8_to_wide(h);
    }

    HINTERNET hSession = WinHttpOpen(L"SnowRunner-Modio/1.0",
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    WinHttpSetTimeouts(hSession, 2500, 2500, 2500, 3000);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", L"/v1/me", nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    std::wstring headers = L"Accept: application/json\r\n"
                           L"X-Modio-Platform: Windows\r\n"
                           L"X-Modio-Portal: EGS\r\n"
                           L"Authorization: Bearer " + utf8_to_wide(access_token) + L"\r\n";

    BOOL ok = WinHttpSendRequest(hRequest, headers.c_str(), static_cast<DWORD>(headers.size()),
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok) ok = WinHttpReceiveResponse(hRequest, nullptr);

    std::string body;
    if (ok) {
        DWORD status_sz = sizeof(out_http_status);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &out_http_status, &status_sz, WINHTTP_NO_HEADER_INDEX);
        if (out_http_status == 200) {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0 && body.size() < 262144) {
                std::vector<char> chunk(avail);
                DWORD read = 0;
                if (!WinHttpReadData(hRequest, chunk.data(), avail, &read) || read == 0) break;
                body.append(chunk.data(), read);
            }
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (out_http_status != 200 || body.empty()) return false;

    json_extract_int64(body, "id", out_user.id);
    json_extract_int64(body, "date_online", out_user.date_online);
    json_extract_string(body, "name_id", out_user.name_id);
    json_extract_string(body, "username", out_user.username);
    json_extract_string(body, "timezone", out_user.timezone);
    json_extract_string(body, "language", out_user.language);
    json_extract_string(body, "profile_url", out_user.profile_url);

    size_t avatar_pos = 0;
    if (json_find_key_value_pos(body, "avatar", 0, avatar_pos) && avatar_pos < body.size() && body[avatar_pos] == '{') {
        json_extract_string(body, "filename", out_user.avatar_filename, avatar_pos);
        json_extract_string(body, "original", out_user.avatar_original, avatar_pos);
        json_extract_string(body, "thumb_100x100", out_user.avatar_thumb_100, avatar_pos);
        json_extract_string(body, "thumb_50x50", out_user.avatar_thumb_50, avatar_pos);
    }
    return true;
}

std::wstring get_snowrunner_modio_dir() {
    // Allow override for automated tests so tests never touch user's real Documents folder
    std::string test_override = get_env_str("PROS_MODIO_DIR_OVERRIDE");
    if (!test_override.empty()) {
        return utf8_to_wide(test_override);
    }
    wchar_t docs[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docs))) {
        return L"";
    }
    return std::wstring(docs) + L"\\My Games\\SnowRunner\\base\\Mods\\.modio";
}

} // namespace

ModioConfig load_modio_config() {
    ModioConfig cfg;

    // 1. Environment variables take highest precedence
    cfg.api_key = get_env_str("MODIO_API_KEY");
    cfg.access_token = get_env_str("MODIO_ACCESS_TOKEN");
    cfg.api_path = get_env_str("MODIO_API_PATH");
    if (!cfg.api_key.empty() || !cfg.access_token.empty()) {
        cfg.source_path = "env";
    }

    // 2. Next to pros.sdk.x64.dll (game directory) and steam_settings subfolder
    std::wstring self_dir = get_self_directory();
    if (!self_dir.empty()) {
        parse_modio_ini_file(self_dir + L"\\modio.ini", cfg);
        parse_modio_ini_file(self_dir + L"\\steam_settings\\modio.ini", cfg);
    }

    // 3. Global %APPDATA%\SteamEM\modio.ini (written by Setup_Modio.bat)
    wchar_t appdata[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appdata))) {
        parse_modio_ini_file(std::wstring(appdata) + L"\\SteamEM\\modio.ini", cfg);
    }

    return cfg;
}

std::string build_snowrunner_parameters_json() {
    ModioConfig cfg = load_modio_config();
    if (!cfg.api_key.empty()) {
        pros_log("[MODIO] SnowRunner.Parameters -> providing configured api_key (len=%zu, prefix=%.4s..., source='%s')",
                 cfg.api_key.size(), cfg.api_key.c_str(), cfg.source_path.c_str());
    } else {
        pros_log("[MODIO] SnowRunner.Parameters -> no api_key configured (run Setup_Modio.bat or create %%APPDATA%%\\SteamEM\\modio.ini to enable Mod Browser)");
    }
    return std::string("{\"ProjectCustomParameters\":\"") + json_escape(cfg.api_key) + "\"}";
}

void sync_modio_authentication_json(const std::string& fallback_username) {
    ModioConfig cfg = load_modio_config();
    if (cfg.access_token.empty()) {
        return;
    }

    std::wstring modio_dir = get_snowrunner_modio_dir();
    if (modio_dir.empty()) return;

    SHCreateDirectoryExW(nullptr, modio_dir.c_str(), nullptr);
    std::wstring auth_path = modio_dir + L"\\authentication.json";

    // SnowRunner.exe (0x140F4B936 / 0x140F4A5A9) compares expiration_date against GetTickCount64()
    // and adds 0x757B12C00 (31,536,000,000 ms = 1 year).
    const uint64_t now_ms = GetTickCount64();
    const uint64_t exp_ms = now_ms + 31536000000ULL;

    ModioUserProfile user;
    if (!fallback_username.empty()) {
        user.username = fallback_username;
        user.name_id = to_lower_ascii(fallback_username);
    }
    int64_t last_event_id = 0;

    // Check existing authentication.json to preserve last_user_event_poll_id / user if same token
    std::string existing;
    bool same_token = false;
    if (read_file_bytes(auth_path, existing)) {
        std::string existing_tok;
        int64_t existing_exp = 0;
        if (json_extract_string(existing, "access_token", existing_tok) && existing_tok == cfg.access_token) {
            same_token = true;
            json_extract_int64(existing, "last_user_event_poll_id", last_event_id);
            size_t user_pos = 0;
            if (json_find_key_value_pos(existing, "user", 0, user_pos)) {
                json_extract_int64(existing, "id", user.id, user_pos);
                json_extract_int64(existing, "date_online", user.date_online, user_pos);
                json_extract_string(existing, "name_id", user.name_id, user_pos);
                json_extract_string(existing, "username", user.username, user_pos);
                json_extract_string(existing, "timezone", user.timezone, user_pos);
                json_extract_string(existing, "language", user.language, user_pos);
                json_extract_string(existing, "profile_url", user.profile_url, user_pos);
                size_t av_pos = 0;
                if (json_find_key_value_pos(existing, "avatar", user_pos, av_pos)) {
                    json_extract_string(existing, "filename", user.avatar_filename, av_pos);
                    json_extract_string(existing, "original", user.avatar_original, av_pos);
                    json_extract_string(existing, "thumb_100x100", user.avatar_thumb_100, av_pos);
                    json_extract_string(existing, "thumb_50x50", user.avatar_thumb_50, av_pos);
                }
            }
            if (json_extract_int64(existing, "expiration_date", existing_exp) &&
                existing_exp > static_cast<int64_t>(now_ms + 86400000ULL) &&
                user.id > 1) {
                pros_log("[MODIO] authentication.json already synced and valid (user='%s', id=%lld)",
                         user.username.c_str(), static_cast<long long>(user.id));
                return;
            }
        }
    }

    // Fetch real /v1/me profile when token is new or user metadata hasn't been populated yet
    if ((!same_token || user.id <= 1) && get_env_str("PROS_MODIO_SKIP_NETWORK").empty()) {
        DWORD http_status = 0;
        if (fetch_modio_me_profile(cfg.api_path, cfg.access_token, user, http_status)) {
            pros_log("[MODIO] Verified OAuth2 token via /v1/me -> user='%s' (id=%lld)",
                     user.username.c_str(), static_cast<long long>(user.id));
        } else {
            pros_log("[MODIO] /v1/me lookup did not return 200 (http=%lu); writing authentication.json with fallback user '%s'",
                     static_cast<unsigned long>(http_status), user.username.c_str());
        }
    }

    // Build schema-exact JSON matching SnowRunner.exe FillAuthInfoFromJson (0x140F44780) & ParseUserFromJson (0x140F437C0)
    char num_exp[32], num_evt[32], num_uid[32], num_online[32];
    std::snprintf(num_exp, sizeof(num_exp), "%llu", static_cast<unsigned long long>(exp_ms));
    std::snprintf(num_evt, sizeof(num_evt), "%lld", static_cast<long long>(last_event_id));
    std::snprintf(num_uid, sizeof(num_uid), "%lld", static_cast<long long>(user.id));
    std::snprintf(num_online, sizeof(num_online), "%lld", static_cast<long long>(user.date_online));

    std::string json;
    json.reserve(cfg.access_token.size() + 512);
    json += "{\n";
    json += "  \"access_token\": \"" + json_escape(cfg.access_token) + "\",\n";
    json += "  \"expiration_date\": " + std::string(num_exp) + ",\n";
    json += "  \"last_user_event_poll_id\": " + std::string(num_evt) + ",\n";
    json += "  \"user\": {\n";
    json += "    \"avatar\": {\n";
    json += "      \"filename\": \"" + json_escape(user.avatar_filename) + "\",\n";
    json += "      \"original\": \"" + json_escape(user.avatar_original) + "\",\n";
    json += "      \"thumb_100x100\": \"" + json_escape(user.avatar_thumb_100) + "\",\n";
    json += "      \"thumb_50x50\": \"" + json_escape(user.avatar_thumb_50) + "\"\n";
    json += "    },\n";
    json += "    \"date_online\": " + std::string(num_online) + ",\n";
    json += "    \"id\": " + std::string(num_uid) + ",\n";
    json += "    \"language\": \"" + json_escape(user.language) + "\",\n";
    json += "    \"name_id\": \"" + json_escape(user.name_id) + "\",\n";
    json += "    \"profile_url\": \"" + json_escape(user.profile_url) + "\",\n";
    json += "    \"timezone\": \"" + json_escape(user.timezone) + "\",\n";
    json += "    \"username\": \"" + json_escape(user.username) + "\"\n";
    json += "  }\n";
    json += "}\n";

    std::wstring tmp_path = auth_path + L".tmp";
    FILE* f = _wfopen(tmp_path.c_str(), L"wb");
    if (!f) {
        pros_log("[MODIO] Failed to write authentication.json.tmp");
        return;
    }
    size_t written = std::fwrite(json.data(), 1, json.size(), f);
    std::fclose(f);
    if (written == json.size()) {
        MoveFileExW(tmp_path.c_str(), auth_path.c_str(), MOVEFILE_REPLACE_EXISTING);
        pros_log("[MODIO] Synced authentication.json (token_len=%zu, exp_ms=%llu)",
                 cfg.access_token.size(), static_cast<unsigned long long>(exp_ms));
    } else {
        DeleteFileW(tmp_path.c_str());
    }
}

} // namespace pros_emu
