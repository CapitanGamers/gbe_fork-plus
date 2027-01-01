#include "game_launch.h"

#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <shlobj.h>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <sstream>
#include <system_error>

namespace steamem_launcher {

namespace {

namespace fs = std::filesystem;

WORD executable_machine(const fs::path &exe)
{
    std::ifstream input(exe, std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    if (!input.read(reinterpret_cast<char *>(&dos), sizeof(dos)) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < static_cast<LONG>(sizeof(dos))) {
        return IMAGE_FILE_MACHINE_UNKNOWN;
    }

    input.seekg(dos.e_lfanew);
    DWORD signature = 0;
    IMAGE_FILE_HEADER header{};
    if (!input.read(reinterpret_cast<char *>(&signature), sizeof(signature)) || signature != IMAGE_NT_SIGNATURE ||
        !input.read(reinterpret_cast<char *>(&header), sizeof(header)) ||
        (header.Characteristics & IMAGE_FILE_DLL) != 0 ||
        (header.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE) == 0) {
        return IMAGE_FILE_MACHINE_UNKNOWN;
    }

    return header.Machine;
}

bool is_executable_name(const fs::path &path)
{
    return CompareStringOrdinal(path.extension().c_str(), -1, L".exe", -1, TRUE) == CSTR_EQUAL;
}

bool file_contains_ascii_marker(const fs::path &file, std::string_view marker)
{
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || marker.empty()) return false;
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return content.find(marker) != std::string::npos;
}

fs::path launcher_directory()
{
    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    return fs::path(buf).parent_path();
}

fs::path find_bundled_emulator_dll(const wchar_t *dll_name, bool is_x64)
{
    const fs::path base = launcher_directory();
    if (base.empty()) return {};

    const wchar_t *arch_dir = is_x64 ? L"x64" : L"Win32";
    const wchar_t *alt_arch_dir = is_x64 ? L"x64" : L"x86";
    const std::vector<fs::path> candidates = {
        base / arch_dir / dll_name,
        base / alt_arch_dir / dll_name,
        base / dll_name,
        base.parent_path() / L"epic" / arch_dir / dll_name,
        base.parent_path() / L"epic" / alt_arch_dir / dll_name,
        base.parent_path().parent_path() / L"epic" / arch_dir / dll_name,
        base.parent_path().parent_path() / L"epic" / alt_arch_dir / dll_name,
    };

    std::error_code ec;
    for (const auto &cand : candidates) {
        if (fs::is_regular_file(cand, ec)) return cand;
    }
    return {};
}

void deploy_emulator_dll_if_available(const fs::path &target_dll,
                                      const fs::path &source_dll,
                                      std::string_view marker)
{
    std::error_code ec;
    if (source_dll.empty() || !fs::is_regular_file(source_dll, ec)) return;
    if (!fs::is_regular_file(target_dll, ec)) return;

    // Back up the game's untouched original DLL once before replacing
    if (!file_contains_ascii_marker(target_dll, marker)) {
        fs::path backup = target_dll;
        backup.replace_extension(L".original.dll");
        if (!fs::exists(backup, ec)) {
            fs::copy_file(target_dll, backup, fs::copy_options::none, ec);
        }
    }

    // Copy updated emulator runtime if different size or not yet deployed
    const auto src_sz = fs::file_size(source_dll, ec);
    const auto dst_sz = fs::file_size(target_dll, ec);
    if (!file_contains_ascii_marker(target_dll, marker) || src_sz != dst_sz) {
        fs::copy_file(source_dll, target_dll, fs::copy_options::overwrite_existing, ec);
    }
}

std::string trim_ascii(std::string s)
{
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

std::string json_escape_ascii(std::string_view s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c >= 0x20) out.push_back(static_cast<char>(c));
            break;
        }
    }
    return out;
}

std::string read_modio_access_token_from_ini(const fs::path &ini_path)
{
    std::error_code ec;
    if (!fs::is_regular_file(ini_path, ec)) return {};
    std::ifstream in(ini_path, std::ios::binary);
    if (!in) return {};
    std::string line;
    std::string section;
    while (std::getline(in, line)) {
        if (line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        line = trim_ascii(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trim_ascii(line.substr(1, line.size() - 2));
            std::transform(section.begin(), section.end(), section.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            continue;
        }
        if (!section.empty() && section != "modio" && section != "mods") continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim_ascii(line.substr(0, eq));
        std::transform(key.begin(), key.end(), key.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (key == "access_token" || key == "oauth_token" || key == "token" || key == "modio_access_token") {
            std::string val = trim_ascii(line.substr(eq + 1));
            if (!val.empty()) return val;
        }
    }
    return {};
}

void sync_modio_auth_prelaunch(const fs::path &game_dir, const std::string &player_name)
{
    std::string token;
    {
        char env_buf[4096] = {};
        DWORD n = GetEnvironmentVariableA("MODIO_ACCESS_TOKEN", env_buf, static_cast<DWORD>(sizeof(env_buf) - 1));
        if (n > 0 && n < sizeof(env_buf)) token = trim_ascii(std::string(env_buf, n));
    }
    if (token.empty()) token = read_modio_access_token_from_ini(game_dir / L"modio.ini");
    if (token.empty()) token = read_modio_access_token_from_ini(game_dir / L"steam_settings" / L"modio.ini");
    if (token.empty()) {
        wchar_t appdata[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) {
            token = read_modio_access_token_from_ini(fs::path(appdata) / L"SteamEM" / L"modio.ini");
        }
    }
    if (token.empty()) return;

    wchar_t docs[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docs))) return;

    const fs::path modio_dir = fs::path(docs) / L"My Games" / L"SnowRunner" / L"base" / L"Mods" / L".modio";
    std::error_code ec;
    fs::create_directories(modio_dir, ec);
    const fs::path auth_path = modio_dir / L"authentication.json";

    // Preserve existing authentication.json if it already contains this exact token (pros_emu will refresh expiration/profile)
    const std::string escaped_tok = json_escape_ascii(token);
    if (file_contains_ascii_marker(auth_path, "\"access_token\": \"" + escaped_tok + "\"") ||
        file_contains_ascii_marker(auth_path, "\"access_token\":\"" + escaped_tok + "\"")) {
        return;
    }

    const uint64_t exp_ms = GetTickCount64() + 31536000000ULL;
    const std::string uname = player_name.empty() ? "user" : player_name;
    std::string lower_name = uname;
    std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    std::ostringstream js;
    js << "{\n"
       << "  \"access_token\": \"" << escaped_tok << "\",\n"
       << "  \"expiration_date\": " << exp_ms << ",\n"
       << "  \"last_user_event_poll_id\": 0,\n"
       << "  \"user\": {\n"
       << "    \"avatar\": {\n"
       << "      \"filename\": \"\",\n"
       << "      \"original\": \"\",\n"
       << "      \"thumb_100x100\": \"\",\n"
       << "      \"thumb_50x50\": \"\"\n"
       << "    },\n"
       << "    \"date_online\": 0,\n"
       << "    \"id\": 1,\n"
       << "    \"language\": \"en\",\n"
       << "    \"name_id\": \"" << json_escape_ascii(lower_name) << "\",\n"
       << "    \"profile_url\": \"\",\n"
       << "    \"timezone\": \"UTC\",\n"
       << "    \"username\": \"" << json_escape_ascii(uname) << "\"\n"
       << "  }\n"
       << "}\n";

    const fs::path tmp_path = modio_dir / L"authentication.json.tmp";
    std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
    if (!out) return;
    const std::string payload = js.str();
    out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    out.close();
    if (out) {
        MoveFileExW(tmp_path.c_str(), auth_path.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}

void provision_epic_and_pros_runtime(const fs::path &exe)
{
    const fs::path dir = exe.parent_path();
    const WORD machine = executable_machine(exe);
    const bool is_x64 = (machine == IMAGE_FILE_MACHINE_AMD64 || machine == IMAGE_FILE_MACHINE_ARM64);
    std::error_code ec;

    const wchar_t *eos_name = is_x64 ? L"EOSSDK-Win64-Shipping.dll" : L"EOSSDK-Win32-Shipping.dll";
    const fs::path target_eos = dir / eos_name;
    const bool has_eos = fs::is_regular_file(target_eos, ec);
    if (has_eos) {
        const fs::path bundled_eos = find_bundled_emulator_dll(eos_name, is_x64);
        deploy_emulator_dll_if_available(target_eos, bundled_eos, "steamem-eos");
    }

    const fs::path target_pros = dir / L"pros.sdk.x64.dll";
    const bool has_pros = is_x64 && fs::is_regular_file(target_pros, ec);
    if (has_pros) {
        const fs::path bundled_pros = find_bundled_emulator_dll(L"pros.sdk.x64.dll", true);
        deploy_emulator_dll_if_available(target_pros, bundled_pros, "PROS Offline Emulator");
        sync_modio_auth_prelaunch(dir, "");
    }

    // Neutralize conflicting OnlineFix proxy winmm.dll when our offline EOS/PROS runtime is active
    if ((has_eos && file_contains_ascii_marker(target_eos, "steamem-eos")) ||
        (has_pros && file_contains_ascii_marker(target_pros, "PROS Offline Emulator"))) {
        const fs::path winmm = dir / L"winmm.dll";
        if (fs::is_regular_file(winmm, ec) &&
            (fs::is_regular_file(dir / L"OnlineFix64.dll", ec) ||
             fs::is_regular_file(dir / L"OnlineFix.dll", ec) ||
             fs::is_regular_file(dir / L"OnlineFix.ini", ec))) {
            const fs::path winmm_bak = dir / L"winmm.dll.onlinefix_bak";
            if (!fs::exists(winmm_bak, ec)) {
                fs::rename(winmm, winmm_bak, ec);
            } else {
                fs::remove(winmm, ec);
            }
        }
    }
}

std::wstring utf8_to_wide(std::string_view s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wide_to_utf8(std::wstring_view w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

uint64_t fnv1a_64(std::string_view s, uint64_t seed = 14695981039346656037ULL)
{
    uint64_t h = seed;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

std::wstring resolve_local_player_name()
{
    wchar_t appdata[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) {
        const fs::path acc = fs::path(appdata) / L"SteamEM" / L"account_name.txt";
        std::ifstream in(acc, std::ios::binary);
        std::string line;
        if (in && std::getline(in, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
                line.pop_back();
            }
            if (!line.empty()) return utf8_to_wide(line);
        }
    }
    wchar_t ubuf[128] = {};
    DWORD ulen = 127;
    if (GetUserNameW(ubuf, &ulen) && ulen > 1) return std::wstring(ubuf);
    return L"Player";
}

std::wstring resolve_local_epic_userid_hex(std::wstring_view player_name)
{
    wchar_t comp[128] = {};
    DWORD clen = 127;
    GetComputerNameW(comp, &clen);
    const std::string seed = wide_to_utf8(comp) + "|" + wide_to_utf8(player_name);
    const uint64_t h1 = fnv1a_64("EOS_PUID|" + seed);
    const uint64_t h2 = fnv1a_64("EOS_PUID2|" + seed);
    wchar_t hex[40] = {};
    swprintf(hex, std::size(hex), L"%016llx%016llx",
             static_cast<unsigned long long>(h1),
             static_cast<unsigned long long>(h2));
    return hex;
}

std::wstring build_epic_portal_arguments(const fs::path &exe, const std::wstring &user_args)
{
    std::error_code ec;
    const fs::path dir = exe.parent_path();
    const bool has_eos = fs::is_regular_file(dir / L"EOSSDK-Win64-Shipping.dll", ec) ||
                         fs::is_regular_file(dir / L"EOSSDK-Win32-Shipping.dll", ec);
    if (!has_eos) return user_args;

    // Respect user arguments if they already provided -EpicPortal
    std::wstring lower_args = user_args;
    std::transform(lower_args.begin(), lower_args.end(), lower_args.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    if (lower_args.find(L"-epicportal") != std::wstring::npos) return user_args;

    std::wstring epic_app = L"SteamEMApp";
    std::wstring sandbox_id = L"Prod";

    // Search exe folder and up to 3 parent folders for OnlineFixEOSAuthLauncher.ini
    fs::path cur = dir;
    for (int depth = 0; depth < 4 && !cur.empty(); ++depth) {
        const fs::path ini = cur / L"OnlineFixEOSAuthLauncher.ini";
        if (fs::is_regular_file(ini, ec)) {
            wchar_t sb[128] = {};
            wchar_t prod[128] = {};
            wchar_t exe_line[1024] = {};
            GetPrivateProfileStringW(L"OnlineFix", L"SandboxId", L"", sb, 128, ini.c_str());
            GetPrivateProfileStringW(L"OnlineFix", L"ProductId", L"", prod, 128, ini.c_str());
            GetPrivateProfileStringW(L"OnlineFix", L"Exe", L"", exe_line, 1024, ini.c_str());
            if (sb[0]) sandbox_id = sb;
            if (prod[0]) epic_app = prod;

            const std::wstring el(exe_line);
            const auto pos = el.find(L"-epicapp=");
            if (pos != std::wstring::npos) {
                size_t s = pos + 9;
                size_t e = el.find_first_of(L" \t\"", s);
                if (e == std::wstring::npos) e = el.size();
                if (e > s) epic_app = el.substr(s, e - s);
            }
            break;
        }
        if (cur == cur.root_path()) break;
        cur = cur.parent_path();
    }

    const std::wstring player = resolve_local_player_name();
    const std::wstring uid = resolve_local_epic_userid_hex(player);

    std::wstring portal_args =
        L"-AUTH_LOGIN=unused -AUTH_PASSWORD=13371337133713371337133713371337 -AUTH_TYPE=exchangecode "
        L"-epicapp=" + epic_app +
        L" -epicenv=Prod -EpicPortal -epicusername=\"" + player +
        L"\" -epicuserid=" + uid +
        L" -epiclocale=en -epicsandboxid=" + sandbox_id;

    if (user_args.empty()) return portal_args;
    return portal_args + L" " + user_args;
}

} // namespace

void HandleDeleter::operator()(HANDLE handle) const noexcept
{
    CloseHandle(handle);
}

std::vector<fs::path> find_executables(const fs::path &folder)
{
    std::vector<fs::path> executables;
    // Skip reparse points to avoid leaving the selected folder or walking a loop.
    std::error_code error;
    fs::recursive_directory_iterator end;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, error);
         !error && it != end; it.increment(error)) {
        auto attributes = GetFileAttributesW(it->path().c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) continue;
        if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 || it.depth() >= 5) {
                it.disable_recursion_pending();
            }
        } else if (is_executable_name(it->path())) {
            executables.push_back(it->path());
        }
    }
    if (error) throw fs::filesystem_error("Cannot scan the selected folder", folder, error);

    std::sort(executables.begin(), executables.end(), [&folder](const auto &a, const auto &b) {
        const auto left = a.lexically_relative(folder).native();
        const auto right = b.lexically_relative(folder).native();
        auto left_depth = std::count(left.begin(), left.end(), L'\\');
        auto right_depth = std::count(right.begin(), right.end(), L'\\');
        if (left_depth != right_depth) return left_depth < right_depth;
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    return executables;
}

GameInfo inspect_game(const fs::path &exe)
{
    GameInfo info{L"Unknown architecture", L"", L""};
    const WORD machine = executable_machine(exe);
    const bool is_x64 = (machine == IMAGE_FILE_MACHINE_AMD64 || machine == IMAGE_FILE_MACHINE_ARM64);
    switch (machine) {
    case IMAGE_FILE_MACHINE_I386: info.architecture = L"Windows x86"; break;
    case IMAGE_FILE_MACHINE_AMD64: info.architecture = L"Windows x64"; break;
    case IMAGE_FILE_MACHINE_ARM64: info.architecture = L"Windows ARM64"; break;
    }

    const auto directory = exe.parent_path();
    auto exists = [&directory](const wchar_t *name) {
        std::error_code error;
        return fs::is_regular_file(directory / name, error);
    };
    auto add_description = [&info](const wchar_t *name) {
        if (!info.detected_apis.empty()) info.detected_apis += L"  ·  ";
        info.detected_apis += name;
    };
    if (exists(L"steam_api64.dll") || exists(L"steam_api.dll")) {
        add_description(L"Steamworks");
        const auto overlay_config = directory / L"steam_settings" / L"configs.overlay.ini";
        const UINT overlay = GetPrivateProfileIntW(L"overlay::general", L"enable_experimental_overlay", 2,
                                                    overlay_config.c_str());
        if (overlay == 1) info.overlay_setting = L"Local Overlay setting: enabled (Experimental required)";
        else if (overlay == 0) info.overlay_setting = L"Local Overlay setting: disabled";
        else info.overlay_setting = L"Local Overlay setting: use the global configuration";
    }
    const bool has_eos = exists(L"EOSSDK-Win64-Shipping.dll") || exists(L"EOSSDK-Win32-Shipping.dll");
    const bool has_pros = exists(L"pros.sdk.x64.dll");
    if (has_eos) add_description(L"Epic Online Services");
    if (has_pros) add_description(L"PROS / Hydra5");
    if (exists(L"XGameRuntime.dll") || exists(L"MicrosoftGame.config")) add_description(L"Xbox GDK");
    if (info.detected_apis.empty()) info.detected_apis = L"No platform files detected beside the executable";

    if (info.overlay_setting.empty() && (has_eos || has_pros)) {
        const wchar_t *eos_name = is_x64 ? L"EOSSDK-Win64-Shipping.dll" : L"EOSSDK-Win32-Shipping.dll";
        const bool eos_ready = !has_eos || file_contains_ascii_marker(directory / eos_name, "steamem-eos") ||
                               !find_bundled_emulator_dll(eos_name, is_x64).empty();
        const bool pros_ready = !has_pros || file_contains_ascii_marker(directory / L"pros.sdk.x64.dll", "PROS Offline Emulator") ||
                                !find_bundled_emulator_dll(L"pros.sdk.x64.dll", true).empty();
        if (eos_ready && pros_ready) {
            info.runtime_ready = true;
            info.overlay_setting = has_pros
                ? L"Offline LAN/VPN mode: EOS + PROS + Local STUN ready"
                : L"Offline LAN/VPN mode: EOS P2P emulator ready";
        }
    } else if (!info.overlay_setting.empty()) {
        info.runtime_ready = true;
    }
    return info;
}

std::wstring with_server_endpoint(std::wstring options, std::wstring_view endpoint)
{
    for (auto pos = options.find(endpoint_argument); pos != std::wstring::npos;
         pos = options.find(endpoint_argument, pos + endpoint.size())) {
        options.replace(pos, endpoint_argument.size(), endpoint);
    }
    return options;
}

LaunchResult launch_game(const fs::path &exe, const std::wstring &arguments)
{
    LaunchResult result;
    if (!exe.is_absolute() || !is_executable_name(exe)) {
        result.error = ERROR_INVALID_NAME;
        return result;
    }
    if (executable_machine(exe) == IMAGE_FILE_MACHINE_UNKNOWN) {
        const auto attributes = GetFileAttributesW(exe.c_str());
        result.error = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_BAD_EXE_FORMAT;
        return result;
    }

    provision_epic_and_pros_runtime(exe);
    const std::wstring effective_args = build_epic_portal_arguments(exe, arguments);

    std::wstring command_line = L"\"" + exe.native() + L"\"";
    if (!effective_args.empty()) command_line += L" " + effective_args;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const auto directory = exe.parent_path();
    if (!CreateProcessW(exe.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        directory.c_str(), &startup, &process)) {
        result.error = GetLastError();
        return result;
    }
    CloseHandle(process.hThread);
    result.process.reset(process.hProcess);
    result.process_id = process.dwProcessId;
    return result;
}

std::wstring describe_error(DWORD error)
{
    wchar_t *message = nullptr;
    const auto count = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                      FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0,
                                      reinterpret_cast<wchar_t *>(&message), 0, nullptr);
    std::wstring description = count ? std::wstring(message, count) : L"Unknown Windows error";
    if (message) LocalFree(message);
    const auto last = description.find_last_not_of(L" \r\n\t");
    if (last != std::wstring::npos) description.resize(last + 1);
    return description + L" (" + std::to_wstring(error) + L")";
}

bool has_visible_window(DWORD process_id)
{
    struct Search {
        DWORD process_id;
        bool found;
    } search{process_id, false};

    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        auto &search = *reinterpret_cast<Search *>(parameter);
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner == search.process_id && IsWindowVisible(window) && GetWindow(window, GW_OWNER) == nullptr) {
            search.found = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

std::wstring get_local_player_name()
{
    return resolve_local_player_name();
}

bool save_local_player_name(std::wstring_view name)
{
    size_t start = 0;
    size_t end = name.size();
    while (start < end && std::iswspace(name[start])) ++start;
    while (end > start && std::iswspace(name[end - 1])) --end;
    if (start >= end) return false;

    const std::string utf8 = wide_to_utf8(name.substr(start, end - start));
    if (utf8.empty()) return false;

    wchar_t appdata[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) return false;

    std::error_code ec;
    const fs::path dir = fs::path(appdata) / L"SteamEM";
    fs::create_directories(dir, ec);
    if (ec) return false;

    std::ofstream out(dir / L"account_name.txt", std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    return out.good();
}

std::vector<std::wstring> query_local_lan_vpn_ipv4()
{
    std::vector<std::wstring> ips;
    ULONG buf_len = 32768;
    std::vector<uint8_t> buf(buf_len);
    auto *addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
    ULONG rc = GetAdaptersAddresses(AF_INET,
                                    GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                    nullptr, addrs, &buf_len);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(buf_len);
        addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
        rc = GetAdaptersAddresses(AF_INET,
                                  GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, addrs, &buf_len);
    }
    if (rc != NO_ERROR) return ips;

    for (auto *cur = addrs; cur != nullptr; cur = cur->Next) {
        if (cur->OperStatus != IfOperStatusUp || cur->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto *ua = cur->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
            if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
            const auto *sin = reinterpret_cast<const sockaddr_in *>(ua->Address.lpSockaddr);
            const uint32_t host_ip = ntohl(sin->sin_addr.s_addr);
            if ((host_ip >> 24) == 127) continue;
            if ((host_ip >> 16) == 0xA9FE) continue; // 169.254.x.x APIPA
            wchar_t ip_buf[INET_ADDRSTRLEN] = {};
            if (InetNtopW(AF_INET, &sin->sin_addr, ip_buf, INET_ADDRSTRLEN)) {
                std::wstring candidate(ip_buf);
                if (std::find(ips.begin(), ips.end(), candidate) == ips.end()) {
                    ips.push_back(std::move(candidate));
                }
            }
        }
    }
    return ips;
}

} // namespace steamem_launcher
