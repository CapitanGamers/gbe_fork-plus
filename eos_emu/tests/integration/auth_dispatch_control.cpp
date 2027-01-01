// Independent caller of the public EOS C ABI. The control uses synthetic local data.
#include "eos_auth.h"
#include "eos_init.h"
#include "eos_sdk.h"
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#include <string>
#else
#include <dlfcn.h>
#endif

namespace {
struct capture {
    int completions = 0;
    int notifications = 0;
    int code = -1;
    bool got_account = false;
    bool logged_in = false;
};

void EOS_CALL on_login(const EOS_Auth_LoginCallbackInfo* info) {
    auto& state = *static_cast<capture*>(info->ClientData);
    ++state.completions;
    state.code = static_cast<int>(info->ResultCode);
    state.got_account = info->LocalUserId != nullptr;
}
void EOS_CALL on_status(const EOS_Auth_LoginStatusChangedCallbackInfo* info) {
    auto& state = *static_cast<capture*>(info->ClientData);
    ++state.notifications;
    state.logged_in = info->CurrentStatus == EOS_ELoginStatus::EOS_LS_LoggedIn;
}
int failure(const char* stage) {
    std::printf("{\"status\":\"failed\",\"stage\":\"%s\"}\n", stage);
    return 1;
}

#if defined(_WIN32)
// Always load the exact sibling DLL, including when the extracted folder has a Unicode name.
HMODULE open_library(const char*) {
    std::wstring path(32768, L'\0');
    const DWORD count = GetModuleFileNameW(nullptr, &path[0], static_cast<DWORD>(path.size()));
    if (count == 0 || count >= path.size()) return nullptr;
    path.resize(count);
    const size_t slash = path.find_last_of(L"/\\");
    if (slash == std::wstring::npos) return nullptr;
    path.resize(slash + 1);
    path += L"EOSSDK-Win64-Shipping.dll";
    return LoadLibraryW(path.c_str());
}
FARPROC symbol(HMODULE dll, const char* name) { return GetProcAddress(dll, name); }
#else
void* open_library(const char* path) { return path ? dlopen(path, RTLD_NOW | RTLD_LOCAL) : nullptr; }
void* symbol(void* dll, const char* name) { return dlsym(dll, name); }
#endif
} // namespace

int main(int argc, char** argv) {
    const char* library_path = nullptr;
    bool check_rejections = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--exercise-trace") == 0) check_rejections = true;
        else library_path = argv[i];
    }
    auto dll = open_library(library_path);
    if (!dll) return failure("open_bundled_library");
#define LOAD(name) auto fn_##name = reinterpret_cast<decltype(&name)>(symbol(dll, #name)); if (!fn_##name) return failure(#name)
    LOAD(EOS_Initialize);
    LOAD(EOS_Platform_Create);
    LOAD(EOS_Platform_GetAuthInterface);
    LOAD(EOS_Auth_AddNotifyLoginStatusChanged);
    LOAD(EOS_Auth_GetLoggedInAccountsCount);
    LOAD(EOS_EpicAccountId_FromString);
    LOAD(EOS_EpicAccountId_IsValid);
    LOAD(EOS_Auth_Login);
    LOAD(EOS_Platform_Tick);
    LOAD(EOS_Auth_RemoveNotifyLoginStatusChanged);
    LOAD(EOS_Platform_Release);
    LOAD(EOS_Shutdown);
#undef LOAD
    EOS_InitializeOptions init = {};
    init.ApiVersion = 4;
    init.ProductName = "LocalAuthControl";
    init.ProductVersion = "1";
    if (fn_EOS_Initialize(&init) != EOS_EResult::EOS_Success) return failure("initialize_v4");
    EOS_Platform_Options platform_options = {};
    platform_options.ApiVersion = 12;
    platform_options.ProductId = "local-control";
    auto platform = fn_EOS_Platform_Create(&platform_options);
    if (!platform) return failure("platform_v12");
    auto auth = fn_EOS_Platform_GetAuthInterface(platform);
    if (!auth) return failure("get_auth_interface");

    EOS_Auth_AddNotifyLoginStatusChangedOptions notify = {};
    notify.ApiVersion = 1;
    capture state;
    auto subscription = fn_EOS_Auth_AddNotifyLoginStatusChanged(auth, &notify, &state, on_status);
    if (fn_EOS_Auth_GetLoggedInAccountsCount(auth) != 0) return failure("initial_count");
    if (fn_EOS_EpicAccountId_IsValid(nullptr) ||
        !fn_EOS_EpicAccountId_FromString("0123456789abcdef0123456789abcdef")) return failure("id_conversion");
    EOS_Auth_Credentials credentials = {};
    credentials.ApiVersion = 3;
    credentials.Id = "unused";
    credentials.Token = "synthetic-control-value";
    credentials.Type = EOS_ELoginCredentialType::EOS_LCT_ExchangeCode;
    EOS_Auth_LoginOptions options = {};
    options.ApiVersion = 2;
    options.Credentials = &credentials;

    if (check_rejections) {
        // A live handle of a different type exercises the SDK's own handle check.
        auto other = reinterpret_cast<EOS_HAuth>(platform);
        EOS_Auth_AddNotifyLoginStatusChangedOptions invalid = {};
        if (fn_EOS_Auth_AddNotifyLoginStatusChanged(nullptr, &notify, &state, on_status) ||
            fn_EOS_Auth_AddNotifyLoginStatusChanged(other, &notify, &state, on_status) ||
            fn_EOS_Auth_AddNotifyLoginStatusChanged(auth, &invalid, &state, on_status) ||
            fn_EOS_Auth_AddNotifyLoginStatusChanged(auth, &notify, &state, nullptr))
            return failure("invalid_subscription");
        capture rejected;
        fn_EOS_Auth_Login(nullptr, &options, &rejected, on_login);
        fn_EOS_Auth_Login(other, &options, &rejected, on_login);
        fn_EOS_Auth_Login(auth, &options, &rejected, nullptr);
        fn_EOS_Platform_Tick(nullptr);
        fn_EOS_Platform_Tick(platform);
        if (rejected.completions || fn_EOS_Auth_GetLoggedInAccountsCount(auth)) return failure("rejected_input_changed_state");
        EOS_Auth_LoginOptions no_credentials = {};
        no_credentials.ApiVersion = 2;
        fn_EOS_Auth_Login(auth, &no_credentials, &rejected, on_login);
        fn_EOS_Platform_Tick(platform);
        if (rejected.completions != 1 || rejected.code != static_cast<int>(EOS_EResult::EOS_InvalidParameters))
            return failure("invalid_options_callback");
    }

    fn_EOS_Auth_Login(auth, &options, &state, on_login);
    const int synchronous_completions = state.completions;
    for (int i = 0; i < 16 && !state.completions; ++i) fn_EOS_Platform_Tick(platform);
    const int accounts = fn_EOS_Auth_GetLoggedInAccountsCount(auth);
    if (check_rejections && accounts == 1) {
        capture duplicate;
        fn_EOS_Auth_Login(auth, &options, &duplicate, on_login);
        fn_EOS_Platform_Tick(platform);
        if (duplicate.completions != 1 || duplicate.code != static_cast<int>(EOS_EResult::EOS_LimitExceeded))
            return failure("duplicate_callback");
    }
    fn_EOS_Auth_RemoveNotifyLoginStatusChanged(auth, subscription);
    fn_EOS_Platform_Release(platform);
    const bool shutdown_ok = fn_EOS_Shutdown() == EOS_EResult::EOS_Success;
    const bool ok = subscription != 0 && synchronous_completions == 0 && state.completions == 1 &&
                    state.code == 0 && state.got_account && accounts == 1 && state.notifications == 1 &&
                    state.logged_in && shutdown_ok;
    std::printf("{\"status\":\"%s\",\"registered\":%d,\"callbacks_before_tick\":%d,"
                "\"callbacks\":%d,\"result_code\":%d,\"accounts\":%d,\"status_events\":%d,"
                "\"logged_in_notification\":%d,\"shutdown_ok\":%d}\n",
                ok ? "passed" : "failed", subscription != 0, synchronous_completions, state.completions,
                state.code, accounts, state.notifications, state.logged_in, shutdown_ok);
    return ok ? 0 : 1;
}
