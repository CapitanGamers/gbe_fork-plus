#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "pros_types.h"
#include "pros_p2p.h"
#include "stun_local.h"
#include "modio_config.h"

#include <shlobj.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

using namespace pros_emu;

extern "C" struct ProsdkAuthHandle {
    uint32_t magic = 0x50524F53u;
    std::string title_name;
    ProsdkUserStateCallback state_cb = nullptr;
    void* user_ctx = nullptr;
    int32_t connection_state = 0; // 0=Disconnected, 1=Connecting, 2=Connected
    std::string pros_identity;
    std::string provider_identity;
    std::string kernel_session_id;
    std::string visual_alias = "LAN01";

    int32_t presence_state = 0;
    Hydra5PresenceStateCb presence_state_cb = nullptr;

    Hydra5OnPartyUpdateFn on_party_update = nullptr;
    Hydra5OnPartyInviteEventFn on_party_invite = nullptr;
    Hydra5OnSessionUpdateFn on_session_update = nullptr;
};

namespace {

std::mutex g_rt_mtx;
bool g_initialized = false;
std::string g_local_username = "Player";
std::string g_local_pros_id;
std::string g_local_provider_id;
std::vector<ProsdkAuthHandle*> g_auth_handles;
std::vector<std::function<void()>> g_callbacks;

char* dup_cstr(const char* s) {
    const char* src = s ? s : "";
    size_t len = std::strlen(src);
    auto* dst = static_cast<char*>(std::malloc(len + 1));
    if (dst) std::memcpy(dst, src, len + 1);
    return dst;
}

char* dup_str(const std::string& s) {
    return dup_cstr(s.c_str());
}

uint8_t* dup_bytes(const void* src, size_t len) {
    auto* dst = static_cast<uint8_t*>(std::malloc(len > 0 ? len : 1));
    if (dst && src && len > 0) std::memcpy(dst, src, len);
    return dst;
}

uint64_t fnv1a_str(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return "";
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return "";
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &out[0], needed, nullptr, nullptr);
    return out;
}

std::string extract_cmdline_arg(const char* key_prefix) {
    const char* cmd = GetCommandLineA();
    if (!cmd || !key_prefix) return "";
    const char* pos = nullptr;
    // Case-insensitive search
    size_t klen = std::strlen(key_prefix);
    for (const char* p = cmd; *p; ++p) {
        if (_strnicmp(p, key_prefix, klen) == 0) {
            pos = p + klen;
            break;
        }
    }
    if (!pos) return "";
    std::string val;
    if (*pos == '"') {
        ++pos;
        while (*pos && *pos != '"') val.push_back(*pos++);
    } else {
        while (*pos && *pos != ' ' && *pos != '\t') val.push_back(*pos++);
    }
    return val;
}

void init_local_identity_locked() {
    if (!g_local_pros_id.empty()) return;

    // 1. Check command line (-epicusername=, -epicuserid=) or PROS_INSTANCE_ID env var
    char inst_buf[128] = {};
    DWORD inst_len = GetEnvironmentVariableA("PROS_INSTANCE_ID", inst_buf, sizeof(inst_buf) - 1);
    std::string inst_tag = (inst_len > 0) ? std::string(inst_buf, inst_len) : "";

    std::string cli_user = extract_cmdline_arg("-epicusername=");
    std::string cli_uid = extract_cmdline_arg("-epicuserid=");

    // 2. Check %APPDATA%\SteamEM\account_name.txt
    if (cli_user.empty()) {
        wchar_t appdata[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) {
            std::wstring p = std::wstring(appdata) + L"\\SteamEM\\account_name.txt";
            FILE* f = _wfopen(p.c_str(), L"rb");
            if (f) {
                char buf[128] = {};
                if (std::fgets(buf, sizeof(buf) - 1, f)) {
                    std::string s(buf);
                    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
                    if (!s.empty()) cli_user = s;
                }
                std::fclose(f);
            }
        }
    }

    if (cli_user.empty()) {
        wchar_t ubuf[128] = {};
        DWORD ulen = 127;
        if (GetUserNameW(ubuf, &ulen) && ulen > 1) {
            cli_user = wide_to_utf8(ubuf);
        }
    }
    if (cli_user.empty()) cli_user = "Player";
    if (!inst_tag.empty()) cli_user += "_" + inst_tag;
    g_local_username = cli_user;

    wchar_t comp[128] = {};
    DWORD clen = 127;
    GetComputerNameW(comp, &clen);
    std::string seed = wide_to_utf8(comp) + "|" + g_local_username + "|" + cli_uid + "|" + inst_tag;

    if (!cli_uid.empty() && inst_tag.empty()) {
        g_local_provider_id = cli_uid;
    } else {
        uint64_t ph = fnv1a_str("EOS_PUID|" + seed);
        uint64_t ph2 = fnv1a_str("EOS_PUID2|" + seed);
        char pbuf[40];
        std::snprintf(pbuf, sizeof(pbuf), "%016llx%016llx",
                      static_cast<unsigned long long>(ph),
                      static_cast<unsigned long long>(ph2));
        g_local_provider_id = pbuf;
    }

    uint64_t h = fnv1a_str(g_local_provider_id);
    char ibuf[40];
    std::snprintf(ibuf, sizeof(ibuf), "pros_%016llx", static_cast<unsigned long long>(h));
    g_local_pros_id = ibuf;
}

void enqueue_cb(std::function<void()> fn) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    g_callbacks.push_back(std::move(fn));
}

bool is_valid_auth_locked(ProsdkAuthHandle* auth) {
    if (!auth || auth->magic != 0x50524F53u) return false;
    return std::find(g_auth_handles.begin(), g_auth_handles.end(), auth) != g_auth_handles.end();
}

Hydra5PartyStatus* build_heap_party_status(const SharedPartyInfo& info, const std::string& self_pros_id) {
    auto* st = static_cast<Hydra5PartyStatus*>(std::calloc(1, sizeof(Hydra5PartyStatus)));
    if (!st) return nullptr;
    st->party_id = dup_str(info.party_id);
    st->join_code = dup_str(info.join_code);
    st->party_data = dup_str(info.party_data);
    st->max_members = info.max_members > 0 ? info.max_members : 4;
    st->join_policy = info.join_policy;
    st->invite_policy = info.invite_policy;
    st->state_flags = info.disband_or_reason;
    st->is_joinable = info.is_joinable ? 1 : 0;
    st->tags = nullptr;
    st->tags_count = 0;

    if (!info.members.empty()) {
        st->members_count = info.members.size();
        st->members = static_cast<Hydra5PartyMember*>(
            std::calloc(st->members_count, sizeof(Hydra5PartyMember)));
        for (size_t i = 0; i < st->members_count; ++i) {
            const PeerMemberState& src = info.members[i];
            std::string sdata = !src.static_data.empty()
                ? src.static_data
                : ProsP2PMesh::instance().get_presence_data(src.user_id);
            st->members[i].user_id = dup_str(src.user_id);                  // +0x00
            st->members[i].member_data = dup_str(src.member_data);          // +0x08
            st->members[i].static_data = dup_str(sdata);                    // +0x10
            st->members[i].is_owner = src.is_leader ? 1 : 0;                // +0x18 (party leader!)
            st->members[i].sort_index = static_cast<int32_t>(i);            // +0x1C
            st->members[i].its_me = (!self_pros_id.empty() && src.user_id == self_pros_id) ? 1 : 0; // +0x20
            st->members[i].member_state = 0;                                // +0x24
        }
    }
    return st;
}

void populate_session_status_base(Hydra5SessionStatusBase* base,
                                  const SharedSessionInfo& info,
                                  const std::string& self_pros_id) {
    if (!base) return;
    std::memset(base, 0, sizeof(Hydra5SessionStatusBase));
    base->session_id = dup_str(info.session_id);
    base->session_data = dup_str(info.session_data);
    base->max_members = info.max_members > 0 ? info.max_members : 4;
    base->join_policy = info.join_policy;
    base->visibility_or_flags = info.visibility_or_flags;
    base->tags = nullptr;
    base->tags_count = 0;

    if (!info.properties.empty()) {
        base->properties_count = info.properties.size();
        base->properties = static_cast<Hydra5KeyValue*>(
            std::calloc(base->properties_count, sizeof(Hydra5KeyValue)));
        for (size_t i = 0; i < base->properties_count; ++i) {
            base->properties[i].key = dup_str(info.properties[i].first);
            base->properties[i].value = dup_str(info.properties[i].second);
        }
    }

    uint8_t k_key[16], k_hash[16], k_nonce[16], k_iv[16];
    ProsP2PMesh::derive_session_network_keys(info.session_id, k_key, k_hash, k_nonce, k_iv);

    if (!info.members.empty()) {
        base->members_count = info.members.size();
        base->members = static_cast<Hydra5SessionMember*>(
            std::calloc(base->members_count, sizeof(Hydra5SessionMember)));
        for (size_t i = 0; i < base->members_count; ++i) {
            const PeerMemberState& src = info.members[i];
            std::string sdata = !src.static_data.empty()
                ? src.static_data
                : ProsP2PMesh::instance().get_presence_data(src.user_id);
            Hydra5SessionMember& dst = base->members[i];
            dst.user_id = dup_str(src.user_id);                             // +0x00
            dst.member_data = dup_str(src.member_data);                     // +0x08
            dst.static_data = dup_str(sdata);                               // +0x10
            dst.is_owner = src.is_leader ? 1 : 0;                           // +0x18 (session leader!)
            dst.its_me = (!self_pros_id.empty() && src.user_id == self_pros_id) ? 1 : 0; // +0x19
            dst.sorting_index = static_cast<int32_t>(i);                    // +0x1C
            dst.group_id = dup_str(info.party_id);                          // +0x20
            dst.member_state = 2;                                           // +0x28
            dst.has_network_key = 1;                                        // +0x30
            dst.key = dup_bytes(k_key, 16);                                 // +0x38
            dst.key_len = 16;                                               // +0x40
            dst.hash_key = dup_bytes(k_hash, 16);                           // +0x48
            dst.hash_key_len = 16;                                          // +0x50
            dst.iv = dup_bytes(k_iv, 16);                                   // +0x58
            dst.iv_len = 16;                                                // +0x60
            dst.nonce = dup_bytes(k_nonce, 16);                             // +0x68
            dst.nonce_len = 16;                                             // +0x70
            dst.team_id = 0;                                                // +0x78
        }
    }
}

void release_session_status_base_fields(Hydra5SessionStatusBase* base) {
    if (!base) return;
    std::free(base->session_id);
    std::free(base->session_data);
    if (base->tags) {
        for (size_t i = 0; i < base->tags_count; ++i) std::free(base->tags[i]);
        std::free(base->tags);
    }
    if (base->properties) {
        for (size_t i = 0; i < base->properties_count; ++i) {
            std::free(base->properties[i].key);
            std::free(base->properties[i].value);
        }
        std::free(base->properties);
    }
    if (base->members) {
        for (size_t i = 0; i < base->members_count; ++i) {
            Hydra5SessionMember& m = base->members[i];
            std::free(m.user_id);
            std::free(m.member_data);
            std::free(m.static_data);
            std::free(m.group_id);
            std::free(m.key);
            std::free(m.hash_key);
            std::free(m.iv);
            std::free(m.nonce);
        }
        std::free(base->members);
    }
}

Hydra5MatchmakeSessionStatus* build_heap_session_status(const SharedSessionInfo& info, const std::string& self_pros_id) {
    auto* st = static_cast<Hydra5MatchmakeSessionStatus*>(
        std::calloc(1, sizeof(Hydra5MatchmakeSessionStatus)));
    if (!st) return nullptr;

    populate_session_status_base(reinterpret_cast<Hydra5SessionStatusBase*>(st), info, self_pros_id);

    st->playlist_or_datacenter = dup_str(info.playlist_name.empty() ? "playlist0" : info.playlist_name);
    st->server_type = 0; // P2P / Listen host
    st->server_address = dup_str(info.server_address);
    st->variants = nullptr;
    st->variants_count = 0;
    st->session_state = 2; // 2 = Active / InMatch
    st->created_ts = static_cast<uint64_t>(std::time(nullptr));
    st->external_session_uid = dup_str(info.session_id);
    st->updated_ts = st->created_ts;
    st->extra_flags = 0;
    return st;
}

Hydra5StringArray* build_heap_string_array(const std::vector<std::string>& vec) {
    auto* arr = static_cast<Hydra5StringArray*>(std::calloc(1, sizeof(Hydra5StringArray)));
    if (!arr) return nullptr;
    if (!vec.empty()) {
        arr->count = vec.size();
        arr->items = static_cast<char**>(std::calloc(vec.size(), sizeof(char*)));
        for (size_t i = 0; i < vec.size(); ++i) {
            arr->items[i] = dup_str(vec[i]);
        }
    }
    return arr;
}

void fill_presence_item(Hydra5UserPresenceData* dst, const char* uid) {
    std::memset(dst, 0, sizeof(Hydra5UserPresenceData));
    std::string id = uid ? uid : "";
    dst->user_id = dup_str(id);
    dst->is_online = 1;
    dst->is_active = 1;
    dst->presence_data = dup_str(ProsP2PMesh::instance().get_presence_data(id));
    SharedSessionInfo sinfo;
    if (!id.empty() && ProsP2PMesh::instance().find_user_session(id, sinfo)) {
        dst->has_session = 1;
        std::string self_id = ProsP2PMesh::instance().get_local_pros_id();
        populate_session_status_base(
            reinterpret_cast<Hydra5SessionStatusBase*>(dst->embedded_session_base),
            sinfo, self_id);
    } else {
        dst->has_session = 0;
    }
}

std::string extract_jwt_sub(const char* jwt) {
    if (!jwt) return "";
    const char* dot1 = std::strchr(jwt, '.');
    if (!dot1) return "";
    const char* p_start = dot1 + 1;
    const char* dot2 = std::strchr(p_start, '.');
    size_t plen = dot2 ? static_cast<size_t>(dot2 - p_start) : std::strlen(p_start);
    if (plen == 0 || plen > 4096) return "";

    auto b64val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    std::string decoded;
    decoded.reserve((plen * 3) / 4 + 4);
    int val = 0, valb = -8;
    for (size_t i = 0; i < plen; ++i) {
        int d = b64val(static_cast<unsigned char>(p_start[i]));
        if (d < 0) continue;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            decoded.push_back(static_cast<char>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    const char* key = "\"sub\":\"";
    size_t kpos = decoded.find(key);
    if (kpos == std::string::npos) return "";
    size_t vstart = kpos + std::strlen(key);
    size_t vend = decoded.find('"', vstart);
    if (vend == std::string::npos || vend <= vstart) return "";
    return decoded.substr(vstart, vend - vstart);
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    (void)lpvReserved;
    if (fdwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinstDLL);
    } else if (fdwReason == DLL_PROCESS_DETACH && lpvReserved == nullptr) {
        ProsP2PMesh::instance().stop();
        LocalStunServer::instance().stop();
    }
    return TRUE;
}

extern "C" {

// ============================================================================
// Core PROS Lifecycle & Time
// ============================================================================

int32_t prosdk_init(const void* opts, const void* allocator, uint32_t sdk_version) {
    (void)opts;
    (void)allocator;
    LocalStunServer::instance().start();
    LocalStunServer::instance().install_winsock_iat_hooks();

    std::string pros_id, prov_id, uname;
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        init_local_identity_locked();
        g_initialized = true;
        pros_id = g_local_pros_id;
        prov_id = g_local_provider_id;
        uname = g_local_username;
    }
    ProsP2PMesh::instance().start(pros_id, prov_id, uname);
    pros_emu::sync_modio_authentication_json(uname);
    pros_log("[PROS] prosdk_init(sdk_version=0x%X) -> OK (user=%s, pros_id=%s)",
             sdk_version, uname.c_str(), pros_id.c_str());
    return 0;
}

bool prosdk_is_initialized() {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    return g_initialized;
}

int32_t prosdk_term() {
    ProsP2PMesh::instance().stop();
    LocalStunServer::instance().stop();
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    g_initialized = false;
    g_callbacks.clear();
    for (auto* h : g_auth_handles) {
        delete h;
    }
    g_auth_handles.clear();
    pros_log("[PROS] prosdk_term()");
    return 0;
}

void prosdk_disconnect_everything() {
    ProsP2PMesh::instance().leave_session();
    ProsP2PMesh::instance().leave_party();
}

int32_t prosdk_update() {
    std::vector<std::function<void()>> cbs;
    std::vector<ProsdkAuthHandle*> handles_snapshot;
    uint64_t tick_no = 0;
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        static uint64_t s_update_ticks = 0;
        tick_no = ++s_update_ticks;
        cbs.swap(g_callbacks);
        handles_snapshot = g_auth_handles;
    }
    if (tick_no <= 5 || !cbs.empty() || (tick_no % 900) == 0) {
        pros_log("[PROS] prosdk_update(tick=%llu, cbs=%zu)",
                 static_cast<unsigned long long>(tick_no), cbs.size());
    }

    for (auto& fn : cbs) {
        if (fn) fn();
    }

    std::vector<P2PEvent> evs = ProsP2PMesh::instance().drain_events();
    std::string self_id = ProsP2PMesh::instance().get_local_pros_id();
    for (const auto& ev : evs) {
        for (ProsdkAuthHandle* h : handles_snapshot) {
            if (!h) continue;
            const std::string& use_self_id = !h->pros_identity.empty() ? h->pros_identity : self_id;
            if (ev.type == P2PEvent::PartyUpdated && h->on_party_update) {
                SharedPartyInfo pinfo;
                Hydra5PartyStatus* st = nullptr;
                if (ProsP2PMesh::instance().get_active_party(pinfo)) {
                    st = build_heap_party_status(pinfo, use_self_id);
                } else {
                    SharedPartyInfo empty_p;
                    st = build_heap_party_status(empty_p, use_self_id);
                }
                pros_log("[PROS] invoking on_party_update(sub_ev=%u, members=%zu, code='%s', joinable=%d, reason=%d)",
                         ev.sub_event, st ? st->members_count : 0u,
                         (st && st->join_code) ? st->join_code : "",
                         st ? static_cast<int>(st->is_joinable) : 0, st ? st->state_flags : 0);
                h->on_party_update(h, st, ev.sub_event);
                pros_log("[PROS] on_party_update returned");
            } else if (ev.type == P2PEvent::PartyInviteReceived && h->on_party_invite) {
                pros_log("[PROS] invoking on_party_invite(sender='%s', sub_ev=%u)", ev.str_arg.c_str(), ev.sub_event);
                h->on_party_invite(h, ev.str_arg.c_str(), ev.sub_event);
            } else if (ev.type == P2PEvent::SessionUpdated && h->on_session_update) {
                SharedSessionInfo sinfo;
                Hydra5MatchmakeSessionStatus* st = nullptr;
                if (ProsP2PMesh::instance().get_active_session(sinfo)) {
                    st = build_heap_session_status(sinfo, use_self_id);
                } else {
                    SharedSessionInfo empty_s;
                    st = build_heap_session_status(empty_s, use_self_id);
                    if (st) st->session_state = 0;
                }
                pros_log("[PROS] invoking on_session_update(sub_ev=%u, state=%d, members=%zu, props=%zu, data_len=%zu)",
                         ev.sub_event, st ? st->session_state : -1,
                         st ? st->members_count : 0u, st ? st->properties_count : 0u,
                         (st && st->session_data) ? std::strlen(st->session_data) : 0u);
                h->on_session_update(h, st, ev.sub_event);
                pros_log("[PROS] on_session_update returned");
            }
        }
    }
    return 0;
}

const char* prosdk_get_sdk_version() {
    return "5.17.507.0";
}

const char* prosdk_get_error_message(int32_t err) {
    if (err == 0) return "Success";
    return "PROS Offline Emulator Error";
}

bool prosdk_is_backend_time_synced() {
    return true;
}

int64_t prosdk_get_backend_time_offset() {
    return 0;
}

int64_t prosdk_get_backend_time() {
    return static_cast<int64_t>(std::time(nullptr));
}

// ============================================================================
// Authorization & User Connection
// ============================================================================

ProsdkAuthHandle* prosdk_authorization_user_create(const ProsdkAuthCreateOpts* opts) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    init_local_identity_locked();

    auto* h = new ProsdkAuthHandle();
    if (opts) {
        if (opts->title_name) h->title_name = opts->title_name;
        h->state_cb = opts->state_cb;
        h->user_ctx = opts->user_ctx;
    }
    h->pros_identity = g_local_pros_id;
    h->provider_identity = g_local_provider_id;
    h->kernel_session_id = "00000000-1111-4222-8333-444444444444";
    g_auth_handles.push_back(h);

    pros_log("[PROS] prosdk_authorization_user_create(title='%s', state_cb=%p, uctx=%p) -> handle=%p",
             h->title_name.c_str(), reinterpret_cast<void*>(h->state_cb), h->user_ctx, static_cast<void*>(h));
    return h;
}

size_t prosdk_authorization_user_get_count() {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    return g_auth_handles.size();
}

ProsdkAuthHandle* prosdk_authorization_user_get_by_index(size_t idx) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    if (idx >= g_auth_handles.size()) return nullptr;
    return g_auth_handles[idx];
}

int32_t prosdk_authorization_user_get_index(ProsdkAuthHandle* auth) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    for (size_t i = 0; i < g_auth_handles.size(); ++i) {
        if (g_auth_handles[i] == auth) return static_cast<int32_t>(i);
    }
    return -1;
}

int32_t prosdk_authorization_user_override_connection_state_callback(ProsdkAuthHandle* auth,
                                                                     ProsdkUserStateCallback cb,
                                                                     void* user_ctx) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    if (!is_valid_auth_locked(auth)) return 100;
    auth->state_cb = cb;
    auth->user_ctx = user_ctx;
    pros_log("[PROS] prosdk_authorization_user_override_connection_state_callback(auth=%p, cb=%p, uctx=%p)",
             static_cast<void*>(auth), reinterpret_cast<void*>(cb), user_ctx);
    return 0;
}

static int32_t connect_user_common(ProsdkAuthHandle* auth, const char* provider_tag, const char* token_or_id) {
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        if (!is_valid_auth_locked(auth)) return 100;
        auth->connection_state = 1; // Connecting until prosdk_update() fires transition
    }
    pros_log("[PROS] prosdk_user_connect_%s(auth=%p, token_len=%zu) -> queued Connecting->Connected",
             provider_tag, static_cast<void*>(auth), token_or_id ? std::strlen(token_or_id) : 0u);
    enqueue_cb([auth]() {
        ProsdkUserStateCallback cur_cb = nullptr;
        void* cur_uctx = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_rt_mtx);
            if (!is_valid_auth_locked(auth)) return;
            cur_cb = auth->state_cb;
            cur_uctx = auth->user_ctx;
        }
        if (cur_cb) {
            pros_log("[PROS] invoking state_cb(auth=%p, state=1 Connecting)", static_cast<void*>(auth));
            cur_cb(auth, 1 /* Connecting */, 0 /* OK */, cur_uctx);
        }
        {
            std::lock_guard<std::mutex> lk(g_rt_mtx);
            if (!is_valid_auth_locked(auth)) return;
            auth->connection_state = 2; // Connected
            cur_cb = auth->state_cb;
            cur_uctx = auth->user_ctx;
        }
        if (cur_cb) {
            pros_log("[PROS] invoking state_cb(auth=%p, state=2 Connected)", static_cast<void*>(auth));
            cur_cb(auth, 2 /* Connected */, 0 /* OK */, cur_uctx);
            pros_log("[PROS] state_cb(auth=%p, state=2 Connected) returned", static_cast<void*>(auth));
        }
    });
    return 0;
}

int32_t prosdk_user_connect_epic_online_services(ProsdkAuthHandle* auth, const char* eos_access_token) {
    char inst_buf[16] = {};
    bool has_override_inst = (GetEnvironmentVariableA("PROS_INSTANCE_ID", inst_buf, sizeof(inst_buf)) > 0);
    std::string sub = extract_jwt_sub(eos_access_token);
    if (!has_override_inst && sub.size() == 32) {
        std::string low16;
        bool ok_hex = true;
        for (size_t i = 0; i < 32; ++i) {
            unsigned char c = static_cast<unsigned char>(sub[i]);
            if (!std::isxdigit(c)) { ok_hex = false; break; }
            if (i < 16) low16.push_back(static_cast<char>(std::tolower(c)));
        }
        if (ok_hex) {
            std::string derived_pros = "pros_" + low16;
            {
                std::lock_guard<std::mutex> lk(g_rt_mtx);
                g_local_provider_id = sub;
                g_local_pros_id = derived_pros;
                if (is_valid_auth_locked(auth)) {
                    auth->provider_identity = sub;
                    auth->pros_identity = derived_pros;
                }
            }
            ProsP2PMesh::instance().update_local_identity(derived_pros, sub);
            pros_log("[PROS] Bound PROS identity to EOS EpicAccountId sub=%s -> pros_id=%s",
                     sub.c_str(), derived_pros.c_str());
        }
    }
    return connect_user_common(auth, "eos", eos_access_token);
}

int32_t prosdk_user_connect_developer(ProsdkAuthHandle* auth, const char* dev_token, int32_t provider) {
    (void)provider;
    if (dev_token && *dev_token) {
        ProsP2PMesh::instance().set_provider_id(dev_token);
    }
    return connect_user_common(auth, "developer", dev_token);
}

int32_t prosdk_user_connect_steam(ProsdkAuthHandle* auth, const char* steam_ticket) {
    return connect_user_common(auth, "steam", steam_ticket);
}

int32_t prosdk_user_connect_apple_game_center(ProsdkAuthHandle* auth, const void* params) {
    (void)params;
    return connect_user_common(auth, "apple", "");
}

int32_t prosdk_user_disconnect(ProsdkAuthHandle* auth) {
    ProsdkUserStateCallback cb = nullptr;
    void* uctx = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        if (!is_valid_auth_locked(auth)) return 100;
        auth->connection_state = 0;
        cb = auth->state_cb;
        uctx = auth->user_ctx;
    }
    pros_log("[PROS] prosdk_user_disconnect(auth=%p)", static_cast<void*>(auth));
    if (cb) {
        enqueue_cb([auth, cb, uctx]() {
            cb(auth, 0 /* Disconnected */, 0, uctx);
        });
    }
    return 0;
}

int32_t prosdk_user_get_connection_state(ProsdkAuthHandle* auth) {
    int32_t st = 0;
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        if (is_valid_auth_locked(auth)) st = auth->connection_state;
    }
    static int32_t s_last_logged_st = -999;
    if (st != s_last_logged_st) {
        s_last_logged_st = st;
        pros_log("[PROS] prosdk_user_get_connection_state(auth=%p) -> %d", static_cast<void*>(auth), st);
    }
    return st;
}

const char* prosdk_user_get_identity(ProsdkAuthHandle* auth) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    if (!is_valid_auth_locked(auth)) return "";
    pros_log("[PROS] prosdk_user_get_identity(auth=%p) -> '%s'", static_cast<void*>(auth), auth->pros_identity.c_str());
    return auth->pros_identity.c_str();
}

const char* prosdk_user_get_kernel_session_id_string(ProsdkAuthHandle* auth) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    if (!is_valid_auth_locked(auth)) return "";
    return auth->kernel_session_id.c_str();
}

const char* prosdk_user_get_kernel_session_id_visual_alias(ProsdkAuthHandle* auth) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    if (!is_valid_auth_locked(auth)) return "LAN01";
    return auth->visual_alias.c_str();
}

ProsdkMaintenanceInfo* prosdk_user_get_maintenance_info(ProsdkAuthHandle* auth) {
    (void)auth;
    return static_cast<ProsdkMaintenanceInfo*>(std::calloc(1, sizeof(ProsdkMaintenanceInfo)));
}

void prosdk_release_maintenance_info(ProsdkMaintenanceInfo* info) {
    std::free(info);
}

// ============================================================================
// Account Linking, Banners, Entitlements, CrossSave, GameConfig, Telemetry
// ============================================================================

ProsdkAccountStatus* prosdk_account_get_status(ProsdkAuthHandle* auth) {
    (void)auth;
    std::string uname;
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        init_local_identity_locked();
        uname = g_local_username;
    }
    static int s_acc_status_logs = 0;
    if (++s_acc_status_logs <= 5) {
        pros_log("[PROS] prosdk_account_get_status(auth=%p) -> state=2 is_linked=1 user='%s'",
                 static_cast<void*>(auth), uname.c_str());
    }
    auto* st = static_cast<ProsdkAccountStatus*>(std::calloc(1, sizeof(ProsdkAccountStatus)));
    if (!st) return nullptr;
    st->state = 2;      // Connected
    st->link_state = 2; // Linked
    st->has_qr_data = 0;
    st->qr_url = nullptr;
    st->qr_png_bytes = nullptr;
    st->qr_png_size = 0;
    st->has_qr_ttl = 0;
    st->qr_ttl_sec = 0;
    st->has_account_info = 1;
    st->username = dup_str(uname);
    st->email = dup_cstr("lan@pros.local");
    st->tag = dup_cstr("0001");
    return st;
}

void prosdk_account_service_status_release(ProsdkAccountStatus* st) {
    if (!st) return;
    std::free(st->qr_url);
    std::free(st->qr_png_bytes);
    std::free(st->username);
    std::free(st->email);
    std::free(st->tag);
    std::free(st);
}

int32_t prosdk_account_connect(ProsdkAuthHandle* auth, ProsdkAccountConnectCb cb) {
    pros_log("[PROS] prosdk_account_connect(auth=%p, cb=%p)", static_cast<void*>(auth), reinterpret_cast<void*>(cb));
    if (cb) {
        enqueue_cb([auth, cb]() { cb(auth, 0); });
    }
    return 0;
}

int32_t prosdk_account_try_to_fetch_status(ProsdkAuthHandle* auth) {
    pros_log("[PROS] prosdk_account_try_to_fetch_status(auth=%p) -> OK", static_cast<void*>(auth));
    return 0;
}

int32_t prosdk_account_get_qr_code(ProsdkAuthHandle* auth, const char* lang, void* user_ctx, ProsdkAccountQrCb cb) {
    pros_log("[PROS] prosdk_account_get_qr_code(auth=%p, lang='%s', cb=%p)",
             static_cast<void*>(auth), lang ? lang : "", reinterpret_cast<void*>(cb));
    if (cb) {
        enqueue_cb([auth, user_ctx, cb]() {
            ProsdkQrCodeResult qr{};
            qr.has_data = 0;
            qr.qr_url = "";
            cb(auth, user_ctx, &qr, 0);
        });
    }
    return 0;
}

ProsdkBannerResult* prosdk_banner_get_banners_from_cache(ProsdkAuthHandle* auth) {
    pros_log("[PROS] prosdk_banner_get_banners_from_cache(auth=%p)", static_cast<void*>(auth));
    return static_cast<ProsdkBannerResult*>(std::calloc(1, sizeof(ProsdkBannerResult)));
}

int32_t prosdk_banner_get_banners(ProsdkAuthHandle* auth, const char** ids, int32_t count,
                                  void* user_ctx, ProsdkBannerGetCallbackFn cb) {
    (void)ids;
    pros_log("[PROS] prosdk_banner_get_banners(auth=%p, count=%d)", static_cast<void*>(auth), count);
    if (cb) {
        enqueue_cb([auth, user_ctx, cb]() {
            auto* res = static_cast<ProsdkBannerResult*>(std::calloc(1, sizeof(ProsdkBannerResult)));
            cb(auth, user_ctx, res);
        });
    }
    return 0;
}

void prosdk_banner_get_banners_result_release(ProsdkBannerResult* res) {
    if (!res) return;
    std::free(res->banners);
    std::free(res->campaigns);
    std::free(res);
}

int32_t prosdk_entitlements_get(ProsdkAuthHandle* auth, void* user_ctx, ProsdkEntitlementsGetCb cb) {
    pros_log("[PROS] prosdk_entitlements_get(auth=%p)", static_cast<void*>(auth));
    if (cb) {
        enqueue_cb([auth, user_ctx, cb]() {
            ProsdkEntitlementsResult empty{};
            cb(auth, user_ctx, &empty);
        });
    }
    return 0;
}

int32_t prosdk_entitlements_consume(ProsdkAuthHandle* auth, const char* id, void* user_ctx, void* cb) {
    (void)auth; (void)id; (void)user_ctx; (void)cb;
    return 0;
}

int32_t prosdk_crosssave_get_cooldown_ms(ProsdkAuthHandle* auth) {
    (void)auth;
    return 0;
}

int32_t prosdk_crosssave_get_transfer_info(ProsdkAuthHandle* auth, void* user_ctx, ProsdkCrossSaveTransferInfoCb cb) {
    pros_log("[PROS] prosdk_crosssave_get_transfer_info(auth=%p)", static_cast<void*>(auth));
    if (cb) {
        enqueue_cb([auth, user_ctx, cb]() {
            ProsdkCrossSaveTransferInfo empty{};
            empty.str_00 = "";
            empty.str_08 = "";
            empty.str_10 = "";
            cb(auth, user_ctx, 0, &empty);
        });
    }
    return 0;
}

int32_t prosdk_crosssave_submit_container(ProsdkAuthHandle* auth, const void* a, void* b, void* c) {
    (void)auth; (void)a; (void)b; (void)c; return 0;
}
int32_t prosdk_crosssave_complete_transfer_container(ProsdkAuthHandle* auth, const void* a, void* b, void* c) {
    (void)auth; (void)a; (void)b; (void)c; return 0;
}
int32_t prosdk_crosssave_skip_transfer(ProsdkAuthHandle* auth, const void* a, void* b, void* c) {
    (void)auth; (void)a; (void)b; (void)c; return 0;
}
void prosdk_container_transfer_add_file(void* a, const char* b, const void* c, size_t d) {
    (void)a; (void)b; (void)c; (void)d;
}
void* prosdk_container_transfer_create() { return reinterpret_cast<void*>(static_cast<uintptr_t>(1)); }
void prosdk_container_transfer_destroy(void* a) { (void)a; }
size_t prosdk_container_transfer_get_files_count(const void* a) { (void)a; return 0; }
const void* prosdk_container_transfer_get_files(const void* a) { (void)a; return nullptr; }
const char* prosdk_container_transfer_get_metadata(const void* a) { (void)a; return ""; }
void prosdk_container_transfer_set_metadata(void* a, const char* b) { (void)a; (void)b; }

int32_t hydra5_get_game_configuration(ProsdkAuthHandle* auth, const char** layer_names, size_t layer_count,
                                      void* user_ctx, Hydra5GameConfigCb cb) {
    std::string first_layer = (layer_names && layer_count > 0 && layer_names[0])
        ? layer_names[0]
        : "SnowRunner.Parameters";
    pros_log("[PROS] hydra5_get_game_configuration(layer='%s', count=%zu)", first_layer.c_str(), layer_count);
    if (cb) {
        std::string payload_json = pros_emu::build_snowrunner_parameters_json();
        enqueue_cb([auth, user_ctx, cb, first_layer, payload_json]() {
            auto* layer = static_cast<Hydra5LayerData*>(std::calloc(1, sizeof(Hydra5LayerData)));
            layer->layer_id = dup_str(first_layer);
            layer->variant_id = dup_cstr("default");
            layer->version_str = dup_cstr("1");
            layer->data_json = dup_str(payload_json);
            cb(auth, user_ctx, layer, 1, 0);
        });
    }
    return 0;
}

void hydra5_release_layers_data_array(Hydra5LayerData* layers, size_t count) {
    if (!layers) return;
    for (size_t i = 0; i < count; ++i) {
        std::free(layers[i].layer_id);
        std::free(layers[i].variant_id);
        std::free(layers[i].version_str);
        std::free(layers[i].data_json);
    }
    std::free(layers);
}

int32_t prosdk_fact(const char* a, const char* b) { (void)a; (void)b; return 0; }
int32_t prosdk_fact_v(const char* a, void* b) { (void)a; (void)b; return 0; }
int32_t prosdk_fact_flush() { return 0; }
int32_t prosdk_telemetry_user_event(ProsdkAuthHandle* a, const char* b, int32_t c, const char* d) {
    (void)a; (void)b; (void)c; (void)d; return 0;
}
int32_t prosdk_plugin_add(const void* a) { (void)a; return 0; }
int32_t prosdk_http_file_cache_get(ProsdkAuthHandle* a, const char* b, void* c, void* d) {
    (void)a; (void)b; (void)c; (void)d; return 0;
}
int32_t prosdk_http_file_cache_get_progress(ProsdkAuthHandle* a, const char* b, void* c) {
    (void)a; (void)b; (void)c; return 0;
}
void prosdk_http_file_cache_set_root_directory(const char* a) { (void)a; }
int32_t prosdk_string_storage_request(ProsdkAuthHandle* a, const char* b, void* c, void* d) {
    (void)a; (void)b; (void)c; (void)d; return 0;
}
int32_t hydra5_diagnostics_crash_dump_send_async(const void* a, void* b, void* c) {
    (void)a; (void)b; (void)c; return 0;
}
int32_t hydra5_diagnostics_get_Crash_token(ProsdkAuthHandle* a, void* b, void* c) {
    (void)a; (void)b; (void)c; return 0;
}
int32_t hydra5_diagnostics_get_crash_token(ProsdkAuthHandle* a, void* b, void* c) {
    (void)a; (void)b; (void)c; return 0;
}
int32_t hydra5_diagnostics_get_crash_reporter_token(char** out_token) {
    if (!out_token || *out_token != nullptr) return 100;
    *out_token = dup_cstr("offline_lan_crash_token");
    pros_log("[PROS] hydra5_diagnostics_get_crash_reporter_token() -> OK");
    return 0;
}
void hydra5_diagnostics_release_crash_reporter_token(char* token) {
    std::free(token);
}
int32_t hydra5_send_user_report(ProsdkAuthHandle* a, const void* b, void* c, void* d) {
    (void)a; (void)b; (void)c; (void)d; return 0;
}
void hydra5_user_report_release_send_result(void* p) { std::free(p); }

// ============================================================================
// Privacy, Data Centers, UDP Echo, & Identity Resolution
// ============================================================================

int32_t hydra5_privacy_get_block_list(ProsdkAuthHandle* auth, void* user_ctx,
                                      int32_t offset, int32_t limit, Hydra5PrivacyBlockListCb cb) {
    pros_log("[PROS] hydra5_privacy_get_block_list(auth=%p, offset=%d, limit=%d)", static_cast<void*>(auth), offset, limit);
    if (cb) {
        enqueue_cb([auth, user_ctx, cb]() {
            auto* bl = static_cast<Hydra5PrivacyBlockList*>(std::calloc(1, sizeof(Hydra5PrivacyBlockList)));
            cb(auth, user_ctx, bl, 0);
        });
    }
    return 0;
}

void hydra5_privacy_block_list_release(Hydra5PrivacyBlockList* bl) {
    if (!bl) return;
    for (size_t i = 0; i < bl->count; ++i) {
        std::free(bl->blocked_user_ids[i]);
    }
    std::free(bl->blocked_user_ids);
    std::free(bl);
}

int32_t hydra5_privacy_block(ProsdkAuthHandle* auth, const char* uid, const Hydra5CallbackDesc* cb) {
    (void)uid;
    if (cb && cb->fn) {
        auto fn = cb->fn;
        void* uctx = cb->user_ctx;
        enqueue_cb([auth, uctx, fn]() { fn(auth, uctx, 0); });
    }
    return 0;
}

int32_t hydra5_privacy_unblock(ProsdkAuthHandle* auth, const char* uid, const Hydra5CallbackDesc* cb) {
    (void)uid;
    if (cb && cb->fn) {
        auto fn = cb->fn;
        void* uctx = cb->user_ctx;
        enqueue_cb([auth, uctx, fn]() { fn(auth, uctx, 0); });
    }
    return 0;
}

int32_t hydra5_session_control_get_all_data_centers(ProsdkAuthHandle* auth, void* user_ctx, Hydra5DataCentersCb cb) {
    uint16_t port = LocalStunServer::instance().primary_port();
    if (port == 0) port = 3478;
    // Target 127.0.0.1 locally so UDP echo / ping checks complete in <1ms without Wintun self-hairpin loss
    std::string ip = "127.0.0.1";
    pros_log("[PROS] hydra5_session_control_get_all_data_centers() -> %s:%u (best_lan=%s)",
             ip.c_str(), static_cast<unsigned>(port),
             LocalStunServer::detect_best_lan_ipv4_string().c_str());
    if (cb) {
        enqueue_cb([auth, user_ctx, cb, ip, port]() {
            auto* dc = static_cast<Hydra5DataCenter*>(std::calloc(1, sizeof(Hydra5DataCenter)));
            dc->datacenter_id = dup_cstr("lan");
            dc->endpoints_count = 1;
            dc->endpoints = static_cast<Hydra5DataCenterEndpoint*>(
                std::calloc(1, sizeof(Hydra5DataCenterEndpoint)));
            dc->endpoints[0].ip_address = dup_str(ip);
            dc->endpoints[0].port = port;
            cb(auth, dc, 1, user_ctx, 0);
        });
    }
    return 0;
}

void hydra5_release_session_control_data_centers_array(Hydra5DataCenter* items, size_t count) {
    if (!items) return;
    for (size_t i = 0; i < count; ++i) {
        std::free(items[i].datacenter_id);
        for (size_t j = 0; j < items[i].endpoints_count; ++j) {
            std::free(items[i].endpoints[j].ip_address);
        }
        std::free(items[i].endpoints);
    }
    std::free(items);
}

int32_t hydra5_udp_echo_async(const char* target, uint32_t timeout_ms, uint32_t count, uint32_t pkt_size,
                              void* user_ctx, Hydra5UdpEchoCb cb) {
    (void)timeout_ms;
    (void)count;
    (void)pkt_size;
    std::string tgt = target ? target : "127.0.0.1";
    pros_log("[PROS] hydra5_udp_echo_async(target='%s')", tgt.c_str());
    if (cb) {
        enqueue_cb([tgt, user_ctx, cb]() {
            auto* res = static_cast<Hydra5UdpEchoResult*>(std::calloc(1, sizeof(Hydra5UdpEchoResult)));
            if (res) {
                res->target = dup_str(tgt);
                res->samples = static_cast<Hydra5UdpEchoSample*>(std::calloc(1, sizeof(Hydra5UdpEchoSample)));
                if (res->samples) {
                    res->samples[0].error_code = 0;
                    res->samples[0].rtt_ms = 1;
                    res->sample_count = 1;
                }
            }
            cb(0, 1ULL, user_ctx, res);
        });
    }
    return 0;
}

void hydra5_release_udp_echo_async_result(Hydra5UdpEchoResult* res) {
    if (!res) return;
    std::free(res->target);
    std::free(res->samples);
    std::free(res);
}

int32_t hydra5_get_pros_identity_by_provider_identity(ProsdkAuthHandle* auth, int32_t provider,
                                                      const char** provider_ids, size_t count,
                                                      void* user_ctx, Hydra5ResolveIdentityByProviderCb cb) {
    (void)auth;
    std::vector<std::string> req_ids;
    if (provider_ids && count > 0) {
        req_ids.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            req_ids.push_back(provider_ids[i] ? provider_ids[i] : "");
        }
    }
    pros_log("[PROS] hydra5_get_pros_identity_by_provider_identity(provider=%d, count=%zu, first='%s')",
             provider, req_ids.size(), req_ids.empty() ? "" : req_ids[0].c_str());

    if (cb) {
        enqueue_cb([req_ids, provider, user_ctx, cb]() {
            size_t n = req_ids.size();
            Hydra5IdentityResolveItem* items = nullptr;
            if (n > 0) {
                items = static_cast<Hydra5IdentityResolveItem*>(
                    std::calloc(n, sizeof(Hydra5IdentityResolveItem)));
                for (size_t i = 0; i < n; ++i) {
                    std::string pros_id = ProsP2PMesh::instance().resolve_pros_by_provider(req_ids[i]);
                    items[i].provider_user_id = dup_str(req_ids[i]); // +0x00
                    items[i].pros_user_id = dup_str(pros_id);        // +0x08
                    // pros.sdk.x64.dll 0x1800A108E allocates 8 bytes (2x int32_t) per linked_providers element
                    items[i].linked_providers = static_cast<int32_t*>(std::calloc(2, sizeof(int32_t)));
                    if (items[i].linked_providers) {
                        items[i].linked_providers[0] = provider;
                        items[i].linked_providers_count = 1;
                    }
                    pros_log("[PROS]   resolved provider_id='%s' -> pros_id='%s'",
                             req_ids[i].c_str(), pros_id.c_str());
                }
            }
            cb(0, user_ctx, items, n);
        });
    }
    return 0;
}

int32_t hydra5_get_provider_identity_by_pros_identity(ProsdkAuthHandle* auth,
                                                      const char** pros_ids, size_t count,
                                                      void* user_ctx, Hydra5ResolveIdentityByProviderCb cb) {
    (void)auth;
    std::vector<std::string> req_ids;
    if (pros_ids && count > 0) {
        req_ids.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            req_ids.push_back(pros_ids[i] ? pros_ids[i] : "");
        }
    }
    pros_log("[PROS] hydra5_get_provider_identity_by_pros_identity(count=%zu, first='%s')",
             req_ids.size(), req_ids.empty() ? "" : req_ids[0].c_str());

    if (cb) {
        enqueue_cb([req_ids, user_ctx, cb]() {
            size_t n = req_ids.size();
            Hydra5IdentityResolveItem* items = nullptr;
            if (n > 0) {
                items = static_cast<Hydra5IdentityResolveItem*>(
                    std::calloc(n, sizeof(Hydra5IdentityResolveItem)));
                for (size_t i = 0; i < n; ++i) {
                    std::string prov_id = ProsP2PMesh::instance().resolve_provider_by_pros(req_ids[i]);
                    items[i].provider_user_id = dup_str(prov_id);    // +0x00
                    items[i].pros_user_id = dup_str(req_ids[i]);     // +0x08
                    items[i].linked_providers = static_cast<int32_t*>(std::calloc(2, sizeof(int32_t)));
                    if (items[i].linked_providers) {
                        items[i].linked_providers[0] = 1; // 1 = EOS in PROS provider enum
                        items[i].linked_providers_count = 1;
                    }
                    pros_log("[PROS]   reverse-resolved pros_id='%s' -> provider_id='%s'",
                             req_ids[i].c_str(), prov_id.c_str());
                }
            }
            cb(0, user_ctx, items, n);
        });
    }
    return 0;
}

void hydra5_release_user_identity_resolve_result(Hydra5IdentityResolveItem* items, size_t count) {
    if (!items) return;
    for (size_t i = 0; i < count; ++i) {
        std::free(items[i].provider_user_id);
        std::free(items[i].pros_user_id);
        std::free(items[i].linked_providers);
    }
    std::free(items);
}

void hydra5_release_string_array(Hydra5StringArray* arr) {
    if (!arr) return;
    for (size_t i = 0; i < arr->count; ++i) {
        std::free(arr->items[i]);
    }
    std::free(arr->items);
    std::free(arr);
}

// ============================================================================
// Presence Service
// ============================================================================

int32_t hydra5_presence_connect(ProsdkAuthHandle* auth, Hydra5PresenceStateCb state_cb, const char* initial_data) {
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        if (!is_valid_auth_locked(auth)) return 100;
        auth->presence_state = 2; // Connected
        auth->presence_state_cb = state_cb;
    }
    if (initial_data) {
        ProsP2PMesh::instance().set_presence_data(initial_data);
    }
    pros_log("[PROS] hydra5_presence_connect(auth=%p, data='%s')",
             static_cast<void*>(auth), initial_data ? initial_data : "");
    if (state_cb) {
        enqueue_cb([auth, state_cb]() { state_cb(auth, 2, 0, ""); });
    }
    return 0;
}

int32_t hydra5_presence_disconnect(ProsdkAuthHandle* auth) {
    Hydra5PresenceStateCb state_cb = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        if (!is_valid_auth_locked(auth)) return 100;
        auth->presence_state = 0;
        state_cb = auth->presence_state_cb;
    }
    if (state_cb) {
        enqueue_cb([auth, state_cb]() { state_cb(auth, 0, 0, ""); });
    }
    return 0;
}

int32_t hydra5_presence_get_service_state(ProsdkAuthHandle* auth) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    if (!is_valid_auth_locked(auth)) return 0;
    return auth->presence_state;
}

int32_t hydra5_presence_set_user_presence_data(ProsdkAuthHandle* auth, const char* data, const Hydra5CallbackDesc* cb) {
    if (data) ProsP2PMesh::instance().set_presence_data(data);
    if (cb && cb->fn) {
        auto fn = cb->fn;
        void* uctx = cb->user_ctx;
        enqueue_cb([auth, uctx, fn]() { fn(auth, uctx, 0); });
    }
    return 0;
}

Hydra5UserPresenceData* hydra5_presence_retrieve_cached_user_presence_data(ProsdkAuthHandle* auth, const char* user_id) {
    (void)auth;
    auto* item = static_cast<Hydra5UserPresenceData*>(std::calloc(1, sizeof(Hydra5UserPresenceData)));
    if (item) fill_presence_item(item, user_id);
    return item;
}

int32_t hydra5_presence_get_users_presence_data(ProsdkAuthHandle* auth, const char** user_ids, size_t count,
                                                const Hydra5UsersPresenceCallbackDesc* cb) {
    (void)auth;
    std::vector<std::string> ids;
    if (user_ids && count > 0) {
        ids.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            ids.push_back(user_ids[i] ? user_ids[i] : "");
        }
    }
    if (cb && cb->fn) {
        auto fn = cb->fn;
        void* uctx = cb->user_ctx;
        enqueue_cb([ids, uctx, fn]() {
            auto* arr = static_cast<Hydra5UserPresenceDataArray*>(
                std::calloc(1, sizeof(Hydra5UserPresenceDataArray)));
            if (!ids.empty()) {
                arr->count = ids.size();
                arr->items = static_cast<Hydra5UserPresenceData*>(
                    std::calloc(ids.size(), sizeof(Hydra5UserPresenceData)));
                for (size_t i = 0; i < ids.size(); ++i) {
                    fill_presence_item(&arr->items[i], ids[i].c_str());
                }
            }
            fn(0, uctx, arr);
        });
    }
    return 0;
}

static void release_single_presence_item_fields(Hydra5UserPresenceData* item) {
    if (!item) return;
    std::free(item->user_id);
    std::free(item->presence_data);
    if (item->has_session) {
        release_session_status_base_fields(
            reinterpret_cast<Hydra5SessionStatusBase*>(item->embedded_session_base));
    }
}

void hydra5_release_presence_user_presence_data(Hydra5UserPresenceData* item) {
    if (!item) return;
    release_single_presence_item_fields(item);
    std::free(item);
}

void hydra5_release_presence_users_presence(Hydra5UserPresenceDataArray* arr) {
    if (!arr) return;
    if (arr->items) {
        for (size_t i = 0; i < arr->count; ++i) {
            release_single_presence_item_fields(&arr->items[i]);
        }
        std::free(arr->items);
    }
    std::free(arr);
}

void hydra5_release_presence_user_presence_data_array(Hydra5UserPresenceDataArray* arr) {
    hydra5_release_presence_users_presence(arr);
}

// ============================================================================
// Party, Invites, & Cross-Platform Join Codes
// ============================================================================

int32_t hydra5_party_subscribe_on_party_update(ProsdkAuthHandle* auth, Hydra5OnPartyUpdateFn fn) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    if (!is_valid_auth_locked(auth)) return 100;
    auth->on_party_update = fn;
    pros_log("[PROS] hydra5_party_subscribe_on_party_update(auth=%p, fn=%p)", static_cast<void*>(auth), reinterpret_cast<void*>(fn));
    return 0;
}

int32_t hydra5_party_subscribe_on_get_invite_event(ProsdkAuthHandle* auth, Hydra5OnPartyInviteEventFn fn) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    if (!is_valid_auth_locked(auth)) return 100;
    auth->on_party_invite = fn;
    pros_log("[PROS] hydra5_party_subscribe_on_get_invite_event(auth=%p, fn=%p)", static_cast<void*>(auth), reinterpret_cast<void*>(fn));
    return 0;
}

static void queue_status_cb(ProsdkAuthHandle* auth, const Hydra5CallbackDesc* cb, int32_t err = 0) {
    if (cb && cb->fn) {
        auto fn = cb->fn;
        void* uctx = cb->user_ctx;
        enqueue_cb([auth, uctx, fn, err]() { fn(auth, uctx, err); });
    }
}

int32_t hydra5_party_create(ProsdkAuthHandle* auth, const Hydra5PartyCreateParams* params,
                            const Hydra5CallbackDesc* cb) {
    int32_t max_m = (params && params->settings.max_members > 0) ? params->settings.max_members : 4;
    int32_t jpol = params ? params->settings.join_policy : 0;
    int32_t ipol = params ? params->settings.invite_policy : 0;
    int32_t reason = params ? params->settings.disband_or_reason : 0;
    bool joinable = params ? (params->settings.is_joinable != 0) : true;
    std::string pdata = (params && params->party_data) ? params->party_data : "";
    std::string mdata = (params && params->member_data) ? params->member_data : "";
    pros_log("[PROS] hydra5_party_create(max=%d, join_pol=%d, inv_pol=%d, reason=%d, joinable=%d)",
             max_m, jpol, ipol, reason, joinable ? 1 : 0);
    ProsP2PMesh::instance().create_party(max_m, jpol, ipol, reason, joinable, pdata, mdata);
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_party_set_settings(ProsdkAuthHandle* auth, const Hydra5PartySettingsInput* settings) {
    (void)auth;
    if (!settings) return 120;
    int32_t max_m = settings->max_members > 0 ? settings->max_members : 4;
    bool joinable = (settings->is_joinable != 0);
    pros_log("[PROS] hydra5_party_set_settings(max=%d, join_pol=%d, inv_pol=%d, reason=%d, joinable=%d)",
             max_m, settings->join_policy, settings->invite_policy, settings->disband_or_reason, joinable ? 1 : 0);
    ProsP2PMesh::instance().set_party_settings(
        max_m, settings->join_policy, settings->invite_policy, settings->disband_or_reason, joinable);
    return 0;
}

int32_t hydra5_party_set_data(ProsdkAuthHandle* auth, const char* data) {
    (void)auth;
    pros_log("[PROS] hydra5_party_set_data(len=%zu, data='%.200s')",
             data ? std::strlen(data) : 0u, data ? data : "");
    ProsP2PMesh::instance().set_party_data(data ? data : "");
    return 0;
}

int32_t hydra5_party_set_member_data(ProsdkAuthHandle* auth, const char* data) {
    (void)auth;
    pros_log("[PROS] hydra5_party_set_member_data(len=%zu, mdata='%.200s')",
             data ? std::strlen(data) : 0u, data ? data : "");
    ProsP2PMesh::instance().set_party_member_data(data ? data : "");
    return 0;
}

int32_t hydra5_party_join(ProsdkAuthHandle* auth, const char* party_id, const Hydra5CallbackDesc* cb) {
    pros_log("[PROS] hydra5_party_join(party_id='%s')", party_id ? party_id : "");
    bool ok = ProsP2PMesh::instance().join_party_by_id(party_id ? party_id : "");
    queue_status_cb(auth, cb, ok ? 0 : 120);
    return 0;
}

int32_t hydra5_party_join_2(ProsdkAuthHandle* auth, const char* party_id, uint8_t flags, const Hydra5CallbackDesc* cb) {
    (void)flags;
    return hydra5_party_join(auth, party_id, cb);
}

int32_t hydra5_party_leave(ProsdkAuthHandle* auth, const Hydra5CallbackDesc* cb) {
    pros_log("[PROS] hydra5_party_leave()");
    ProsP2PMesh::instance().leave_party();
    queue_status_cb(auth, cb, 0);
    return 0;
}

Hydra5PartyStatus* hydra5_party_get_status(ProsdkAuthHandle* auth) {
    std::string self_id = ProsP2PMesh::instance().get_local_pros_id();
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        if (is_valid_auth_locked(auth) && !auth->pros_identity.empty()) {
            self_id = auth->pros_identity;
        }
    }
    SharedPartyInfo info;
    if (!ProsP2PMesh::instance().get_active_party(info)) {
        return build_heap_party_status(SharedPartyInfo{}, self_id);
    }
    return build_heap_party_status(info, self_id);
}

bool hydra5_party_is_party_switch_operation_in_progress(ProsdkAuthHandle* auth) {
    (void)auth;
    return false;
}

Hydra5StringArray* hydra5_party_get_invited_users(ProsdkAuthHandle* auth) {
    (void)auth;
    return build_heap_string_array(ProsP2PMesh::instance().get_invited_users());
}

Hydra5StringArray* hydra5_party_get_received_invites(ProsdkAuthHandle* auth) {
    (void)auth;
    return build_heap_string_array(ProsP2PMesh::instance().get_received_invites());
}

int32_t hydra5_party_invite_send(ProsdkAuthHandle* auth, const char* target_user_id, const Hydra5CallbackDesc* cb) {
    ProsP2PMesh::instance().send_party_invite(target_user_id ? target_user_id : "");
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_party_invite_accept(ProsdkAuthHandle* auth, const char* sender_user_id, const Hydra5CallbackDesc* cb) {
    bool ok = ProsP2PMesh::instance().accept_party_invite(sender_user_id ? sender_user_id : "");
    queue_status_cb(auth, cb, ok ? 0 : 120);
    return 0;
}

int32_t hydra5_party_invite_reject(ProsdkAuthHandle* auth, const char* sender_user_id, const Hydra5CallbackDesc* cb) {
    ProsP2PMesh::instance().reject_party_invite(sender_user_id ? sender_user_id : "");
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_party_invite_revoke(ProsdkAuthHandle* auth, const char* target_user_id, const Hydra5CallbackDesc* cb) {
    ProsP2PMesh::instance().revoke_party_invite(target_user_id ? target_user_id : "");
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_party_join_code_generate(ProsdkAuthHandle* auth, const Hydra5CallbackDesc* cb) {
    std::string code = ProsP2PMesh::instance().generate_party_join_code();
    pros_log("[PROS] hydra5_party_join_code_generate() -> '%s'", code.c_str());
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_party_join_code_reset(ProsdkAuthHandle* auth, const Hydra5CallbackDesc* cb) {
    pros_log("[PROS] hydra5_party_join_code_reset()");
    ProsP2PMesh::instance().reset_party_join_code();
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_party_join_code_use(ProsdkAuthHandle* auth, const char* join_code, const Hydra5CallbackDesc* cb) {
    bool ok = ProsP2PMesh::instance().use_party_join_code(join_code ? join_code : "");
    pros_log("[PROS] hydra5_party_join_code_use(code='%s') -> %s",
             join_code ? join_code : "", ok ? "OK" : "NOT_FOUND");
    queue_status_cb(auth, cb, ok ? 0 : 120);
    return 0;
}

void hydra5_release_party_status(Hydra5PartyStatus* st) {
    if (!st) return;
    std::free(st->party_id);
    std::free(st->join_code);
    std::free(st->party_data);
    if (st->tags) {
        for (size_t i = 0; i < st->tags_count; ++i) std::free(st->tags[i]);
        std::free(st->tags);
    }
    if (st->members) {
        for (size_t i = 0; i < st->members_count; ++i) {
            std::free(st->members[i].user_id);
            std::free(st->members[i].member_data);
            std::free(st->members[i].static_data);
        }
        std::free(st->members);
    }
    std::free(st);
}

// ============================================================================
// Matchmaking Sessions & TURN Relay Info
// ============================================================================

int32_t hydra5_matchmake_subscribe_on_session_update(ProsdkAuthHandle* auth, Hydra5OnSessionUpdateFn fn) {
    std::lock_guard<std::mutex> lk(g_rt_mtx);
    if (!is_valid_auth_locked(auth)) return 100;
    auth->on_session_update = fn;
    pros_log("[PROS] hydra5_matchmake_subscribe_on_session_update(auth=%p, fn=%p)", static_cast<void*>(auth), reinterpret_cast<void*>(fn));
    return 0;
}

int32_t hydra5_matchmake_session_create_2(ProsdkAuthHandle* auth,
                                          const Hydra5MatchmakeCreateParams* create_params,
                                          const Hydra5KeyValue* extra_kvs,
                                          size_t extra_kvs_count,
                                          const Hydra5CallbackDesc* cb) {
    if (!create_params) return 120;
    std::string playlist = create_params->playlist_or_name ? create_params->playlist_or_name : "playlist0";
    int32_t max_m = (create_params->settings.max_members >= 1 && create_params->settings.max_members <= 64)
        ? create_params->settings.max_members
        : 4;
    int32_t join_pol = create_params->settings.join_policy;
    int32_t vis = create_params->settings.visibility_or_flags;

    std::vector<std::pair<std::string, std::string>> props;
    if (create_params->properties && create_params->properties_count > 0 && create_params->properties_count <= 256) {
        props.reserve(create_params->properties_count);
        for (size_t i = 0; i < create_params->properties_count; ++i) {
            const char* k = create_params->properties[i].key;
            const char* v = create_params->properties[i].value;
            if (k && *k) {
                props.emplace_back(k, v ? v : "");
            }
        }
    }
    if (extra_kvs && extra_kvs_count > 0 && extra_kvs_count <= 256) {
        for (size_t i = 0; i < extra_kvs_count; ++i) {
            const char* k = extra_kvs[i].key;
            const char* v = extra_kvs[i].value;
            if (k && *k) {
                props.emplace_back(k, v ? v : "");
            }
        }
    }

    pros_log("[PROS] hydra5_matchmake_session_create(playlist='%s', max=%d, join_pol=%d, vis=%d, props=%zu)",
             playlist.c_str(), max_m, join_pol, vis, props.size());
    ProsP2PMesh::instance().create_session(playlist, max_m, join_pol, vis, props, "", "");
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_matchmake_session_create(ProsdkAuthHandle* auth, const Hydra5MatchmakeCreateParams* create_params,
                                        const Hydra5CallbackDesc* cb) {
    return hydra5_matchmake_session_create_2(auth, create_params, nullptr, 0, cb);
}

int32_t hydra5_matchmake_session_join_2(ProsdkAuthHandle* auth, const char* session_id,
                                        const char* password_or_ctx, const Hydra5CallbackDesc* cb) {
    (void)password_or_ctx;
    pros_log("[PROS] hydra5_matchmake_session_join(session_id='%s')", session_id ? session_id : "");
    bool ok = ProsP2PMesh::instance().join_session_by_id(session_id ? session_id : "", "");
    queue_status_cb(auth, cb, ok ? 0 : 120);
    return 0;
}

int32_t hydra5_matchmake_session_join(ProsdkAuthHandle* auth, const char* session_id,
                                      const Hydra5CallbackDesc* cb) {
    return hydra5_matchmake_session_join_2(auth, session_id, nullptr, cb);
}

int32_t hydra5_matchmake_session_leave(ProsdkAuthHandle* auth, const Hydra5CallbackDesc* cb) {
    pros_log("[PROS] hydra5_matchmake_session_leave()");
    ProsP2PMesh::instance().leave_session();
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_matchmake_start_2(ProsdkAuthHandle* auth, const Hydra5MatchmakeStartParams* start_params,
                                 const Hydra5KeyValue* extra_kvs, size_t extra_kvs_count,
                                 const Hydra5CallbackDesc* cb) {
    (void)extra_kvs;
    (void)extra_kvs_count;
    std::string playlist = (start_params && start_params->playlist_or_name)
        ? start_params->playlist_or_name
        : "playlist0";
    pros_log("[PROS] hydra5_matchmake_start(playlist='%s')", playlist.c_str());
    ProsP2PMesh::instance().start_matchmaking(playlist, "", "");
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_matchmake_start(ProsdkAuthHandle* auth, const Hydra5MatchmakeStartParams* start_params,
                               const Hydra5CallbackDesc* cb) {
    return hydra5_matchmake_start_2(auth, start_params, nullptr, 0, cb);
}

int32_t hydra5_matchmake_stop(ProsdkAuthHandle* auth, const Hydra5CallbackDesc* cb) {
    pros_log("[PROS] hydra5_matchmake_stop()");
    ProsP2PMesh::instance().stop_matchmaking();
    queue_status_cb(auth, cb, 0);
    return 0;
}

int32_t hydra5_matchmake_session_set_data(ProsdkAuthHandle* auth, const char* data) {
    (void)auth;
    pros_log("[PROS] hydra5_matchmake_session_set_data(len=%zu, data='%.220s')",
             data ? std::strlen(data) : 0u, data ? data : "");
    ProsP2PMesh::instance().set_session_data(data ? data : "");
    return 0;
}

int32_t hydra5_matchmake_session_set_member_data(ProsdkAuthHandle* auth, const char* member_data) {
    (void)auth;
    pros_log("[PROS] hydra5_matchmake_session_set_member_data(len=%zu, mdata='%.220s')",
             member_data ? std::strlen(member_data) : 0u, member_data ? member_data : "");
    ProsP2PMesh::instance().set_session_member_data(member_data ? member_data : "");
    return 0;
}

int32_t hydra5_matchmake_session_set_settings(ProsdkAuthHandle* auth, const Hydra5SessionSettingsInput* settings) {
    (void)auth;
    if (!settings) return 120;
    pros_log("[PROS] hydra5_matchmake_session_set_settings(max=%d, join_pol=%d, vis=%d)",
             settings->max_members, settings->join_policy, settings->visibility_or_flags);
    ProsP2PMesh::instance().set_session_settings(
        settings->max_members, settings->join_policy, settings->visibility_or_flags);
    return 0;
}

int32_t hydra5_matchmake_session_set_variants(ProsdkAuthHandle* auth, const Hydra5KeyValue* kvs, size_t count) {
    (void)auth;
    std::vector<std::pair<std::string, std::string>> pairs;
    if (kvs && count > 0 && count <= 256) {
        pairs.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const char* k = kvs[i].key;
            const char* v = kvs[i].value;
            if (k && *k) {
                pairs.emplace_back(k, v ? v : "");
            }
        }
    }
    pros_log("[PROS] hydra5_matchmake_session_set_variants(count=%zu, stored=%zu)", count, pairs.size());
    ProsP2PMesh::instance().set_session_variants(pairs);
    return 0;
}

Hydra5MatchmakeSessionStatus* hydra5_matchmake_session_get_status(ProsdkAuthHandle* auth) {
    std::string self_id = ProsP2PMesh::instance().get_local_pros_id();
    {
        std::lock_guard<std::mutex> lk(g_rt_mtx);
        if (is_valid_auth_locked(auth) && !auth->pros_identity.empty()) {
            self_id = auth->pros_identity;
        }
    }
    SharedSessionInfo info;
    if (!ProsP2PMesh::instance().get_active_session(info)) {
        auto* empty = build_heap_session_status(SharedSessionInfo{}, self_id);
        if (empty) empty->session_state = 0;
        return empty;
    }
    return build_heap_session_status(info, self_id);
}

void hydra5_release_matchmake_session_status(Hydra5MatchmakeSessionStatus* st) {
    if (!st) return;
    release_session_status_base_fields(reinterpret_cast<Hydra5SessionStatusBase*>(st));
    std::free(st->playlist_or_datacenter);
    std::free(st->server_address);
    if (st->variants) {
        for (size_t i = 0; i < st->variants_count; ++i) {
            std::free(st->variants[i].name);
            for (size_t j = 0; j < st->variants[i].values_count; ++j) {
                std::free(st->variants[i].values[j]);
            }
            std::free(st->variants[i].values);
        }
        std::free(st->variants);
    }
    std::free(st->external_session_uid);
    std::free(st);
}

int32_t hydra5_matchmake_session_request_turn_server(ProsdkAuthHandle* auth, void* user_ctx,
                                                     Hydra5TurnServerRequestCb cb) {
    uint16_t port = LocalStunServer::instance().primary_port();
    if (port == 0) port = 3478;
    // Always connect local TURN client to 127.0.0.1:<port> so TURN Allocate completes in <1ms;
    // LocalStunServer returns XOR-RELAYED-ADDRESS = detect_best_lan_ipv4_host_order():<port> (bound on 0.0.0.0)!
    std::string ip = "127.0.0.1";
    pros_log("[PROS] hydra5_matchmake_session_request_turn_server() -> %s:%u (relay_ip=%s)",
             ip.c_str(), static_cast<unsigned>(port),
             LocalStunServer::detect_best_lan_ipv4_string().c_str());
    if (cb) {
        enqueue_cb([auth, user_ctx, cb, ip, port]() {
            Hydra5TurnServerData d{};
            d.ip_address = dup_str(ip);
            d.port = port;
            d.login = dup_cstr("pros");
            d.password = dup_cstr("pros_turn_pass");
            cb(auth, &d, user_ctx, 0);
            std::free(d.ip_address);
            std::free(d.login);
            std::free(d.password);
        });
    }
    return 0;
}

Hydra5TurnServerResult* hydra5_matchmake_session_get_turn_server_connection_info(ProsdkAuthHandle* auth) {
    (void)auth;
    uint16_t port = LocalStunServer::instance().primary_port();
    if (port == 0) port = 3478;
    std::string ip = "127.0.0.1";
    auto* res = static_cast<Hydra5TurnServerResult*>(std::calloc(1, sizeof(Hydra5TurnServerResult)));
    if (!res) return nullptr;
    res->error_code = 0;
    res->data.ip_address = dup_str(ip);
    res->data.port = port;
    res->data.login = dup_cstr("pros");
    res->data.password = dup_cstr("pros_turn_pass");
    return res;
}

void hydra5_matchmake_session_release_turn_server_result(Hydra5TurnServerResult* res) {
    if (!res) return;
    std::free(res->data.ip_address);
    std::free(res->data.login);
    std::free(res->data.password);
    std::free(res);
}

} // extern "C"
