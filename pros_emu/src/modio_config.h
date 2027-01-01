#pragma once

#include <string>

namespace pros_emu {

struct ModioConfig {
    std::string api_key;
    std::string access_token;
    std::string api_path; // Optional override, defaults to https://g-306.modapi.io
    std::string source_path;
};

// Loads Mod.io credentials from environment variables or modio.ini:
//   1. MODIO_API_KEY / MODIO_ACCESS_TOKEN / MODIO_API_PATH
//   2. <module_dir>\modio.ini
//   3. <module_dir>\steam_settings\modio.ini
//   4. %APPDATA%\SteamEM\modio.ini
ModioConfig load_modio_config();

// Builds {"ProjectCustomParameters":"<api_key>"} for SnowRunner's
// hydra5_get_game_configuration("SnowRunner.Parameters") callback.
std::string build_snowrunner_parameters_json();

// When access_token is configured in modio.ini / env, ensures
// <Documents>\My Games\SnowRunner\base\Mods\.modio\authentication.json
// exists with a schema-valid JSON payload and fresh GetTickCount64-based expiration_date.
// When access_token is empty, leaves any existing authentication.json untouched.
void sync_modio_authentication_json(const std::string& fallback_username);

} // namespace pros_emu
