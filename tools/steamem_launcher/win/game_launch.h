#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace steamem_launcher {

struct HandleDeleter {
    void operator()(HANDLE handle) const noexcept;
};

using ProcessHandle = std::unique_ptr<void, HandleDeleter>;

struct LaunchResult {
    ProcessHandle process;
    DWORD process_id = 0;
    DWORD error = ERROR_SUCCESS;
};

struct GameInfo {
    std::wstring architecture;
    std::wstring detected_apis;
    std::wstring overlay_setting;
    bool runtime_ready = false;
};

std::vector<std::filesystem::path> find_executables(const std::filesystem::path &folder);
GameInfo inspect_game(const std::filesystem::path &exe);
inline constexpr std::wstring_view endpoint_argument = L"{endpoint}";
std::wstring with_server_endpoint(std::wstring options, std::wstring_view endpoint);
LaunchResult launch_game(const std::filesystem::path &exe, const std::wstring &arguments);
std::wstring describe_error(DWORD error);
bool has_visible_window(DWORD process_id);

std::wstring get_local_player_name();
bool save_local_player_name(std::wstring_view name);
std::vector<std::wstring> query_local_lan_vpn_ipv4();

} // namespace steamem_launcher
