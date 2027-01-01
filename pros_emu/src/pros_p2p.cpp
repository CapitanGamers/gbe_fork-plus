#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "pros_p2p.h"
#include "stun_local.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <shlobj.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace pros_emu {

namespace {

constexpr uint16_t kProsMeshBasePort = 55790;
constexpr int kProsMeshPortCount = 4; // 55790..55793 for multi-instance on same PC + LAN/VPN

uint64_t now_ms() {
    return static_cast<uint64_t>(GetTickCount64());
}

std::string to_upper_ascii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trim_str(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string hex_encode(const std::string& s) {
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        out.push_back(kHex[(c >> 4) & 0xF]);
        out.push_back(kHex[c & 0xF]);
    }
    return out;
}

std::string hex_decode(const std::string& h) {
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    std::string out;
    out.reserve(h.size() / 2);
    for (size_t i = 0; i + 1 < h.size(); i += 2) {
        int hi = nib(h[i]);
        int lo = nib(h[i + 1]);
        if (hi < 0 || lo < 0) break;
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return out;
}

std::vector<std::string> split_char(const std::string& s, char sep) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find(sep, start);
        if (pos == std::string::npos) {
            parts.push_back(s.substr(start));
            break;
        }
        parts.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

uint64_t fnv1a_64(const void* data, size_t len, uint64_t seed = 14695981039346656037ULL) {
    const auto* p = static_cast<const uint8_t*>(data);
    uint64_t h = seed;
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

std::string make_random_uuid_like(const char* prefix) {
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    uint64_t a = fnv1a_64(&qpc, sizeof(qpc), GetCurrentProcessId() ^ static_cast<uint64_t>(GetTickCount64()));
    uint64_t b = fnv1a_64(&a, sizeof(a), 0x9E3779B97F4A7C15ULL);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s%08x-%04x-%04x-%04x-%012llx",
                  prefix ? prefix : "",
                  static_cast<unsigned>(a & 0xFFFFFFFFu),
                  static_cast<unsigned>((a >> 32) & 0xFFFFu),
                  static_cast<unsigned>(0x4000u | ((a >> 48) & 0x0FFFu)),
                  static_cast<unsigned>(0x8000u | (b & 0x3FFFu)),
                  static_cast<unsigned long long>((b >> 16) & 0xFFFFFFFFFFFFULL));
    return buf;
}

std::string make_short_join_code(const std::string& seed_str) {
    // SnowRunner cross-play join codes are 5 lowercase/alphanumeric characters (e.g. "ks7p2")
    static const char kAlphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    uint64_t h = fnv1a_64(seed_str.data(), seed_str.size(), static_cast<uint64_t>(qpc.QuadPart));
    std::string code;
    for (int i = 0; i < 5; ++i) {
        code.push_back(kAlphabet[h % (sizeof(kAlphabet) - 1)]);
        h /= (sizeof(kAlphabet) - 1);
        h ^= (h >> 11) + 0x9E37u;
    }
    return code;
}

void parse_peer_file(const std::wstring& path, std::vector<uint32_t>& out_ips_be) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return;
    char line_buf[512];
    while (std::fgets(line_buf, sizeof(line_buf), f)) {
        std::string line = trim_str(line_buf);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.size() >= 2 && line[0] == '/' && line[1] == '/') continue;

        // Strip optional port "ip:port"
        size_t colon = line.find(':');
        std::string host = (colon != std::string::npos) ? trim_str(line.substr(0, colon)) : line;
        if (host.empty()) continue;

        IN_ADDR addr{};
        if (inet_pton(AF_INET, host.c_str(), &addr) == 1) {
            uint32_t ip_host = ntohl(addr.s_addr);
            if (ip_host != 0 && ip_host != 0xFFFFFFFFu && ((ip_host >> 24) & 0xFFu) != 127) {
                if (std::find(out_ips_be.begin(), out_ips_be.end(), addr.s_addr) == out_ips_be.end()) {
                    out_ips_be.push_back(addr.s_addr);
                }
            }
        }
    }
    std::fclose(f);
}

std::vector<uint32_t> get_subnet_broadcast_ips_be() {
    std::vector<uint32_t> bcasts;
    bcasts.push_back(htonl(INADDR_BROADCAST));

    ULONG sz = 16384;
    std::vector<uint8_t> buf(sz);
    auto* table = reinterpret_cast<PMIB_IPADDRTABLE>(buf.data());
    if (GetIpAddrTable(table, &sz, FALSE) == ERROR_INSUFFICIENT_BUFFER) {
        buf.resize(sz);
        table = reinterpret_cast<PMIB_IPADDRTABLE>(buf.data());
    }
    if (GetIpAddrTable(table, &sz, FALSE) == NO_ERROR) {
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            uint32_t ip = table->table[i].dwAddr;
            uint32_t mask = table->table[i].dwMask;
            if (ip == 0 || mask == 0) continue;
            if ((ntohl(ip) >> 24) == 127) continue;
            uint32_t bcast = ip | (~mask);
            if (std::find(bcasts.begin(), bcasts.end(), bcast) == bcasts.end()) {
                bcasts.push_back(bcast);
            }
        }
    }
    return bcasts;
}

// Rewrites any "ipv4://<own_non_preferred_ip>:<port>" inside locally authored session_data / member_data
// JSON to our best active Gaming VPN / LAN peer IPv4 (e.g. rewriting 192.168.100.30 -> 10.88.209.24).
// Never modifies remote peer IPs because is_own_local_ipv4() only matches this PC's own adapter IPs.
std::string rewrite_local_swarm_ipv4_to_best(const std::string& json) {
    if (json.empty()) return json;
    uint32_t best_ip = LocalStunServer::detect_best_lan_ipv4_host_order();
    if (best_ip == 0 || ((best_ip >> 24) & 0xFFu) == 127) return json;
    std::string best_str = LocalStunServer::detect_best_lan_ipv4_string();

    const std::string tag = "ipv4://";
    std::string out;
    out.reserve(json.size() + 16);
    size_t pos = 0;
    bool changed = false;
    while (pos < json.size()) {
        size_t hit = json.find(tag, pos);
        if (hit == std::string::npos) {
            out.append(json, pos, std::string::npos);
            break;
        }
        size_t ip_start = hit + tag.size();
        out.append(json, pos, ip_start - pos);
        size_t colon = json.find(':', ip_start);
        if (colon == std::string::npos || colon - ip_start > 15) {
            pos = ip_start;
            continue;
        }
        std::string cand_ip = json.substr(ip_start, colon - ip_start);
        IN_ADDR a4{};
        if (inet_pton(AF_INET, cand_ip.c_str(), &a4) == 1) {
            uint32_t ip_host = ntohl(a4.s_addr);
            if (ip_host != best_ip && LocalStunServer::is_own_local_ipv4(ip_host)) {
                out.append(best_str);
                pos = colon;
                changed = true;
                continue;
            }
        }
        out.append(cand_ip);
        pos = colon;
    }
    if (changed) {
        static int s_rw_logs = 0;
        if (++s_rw_logs <= 10) {
            pros_log("[P2P] Rewrote local Swarm endpoint to best LAN/VPN IP %s: %.200s",
                     best_str.c_str(), out.c_str());
        }
    }
    return out;
}

} // namespace

ProsP2PMesh& ProsP2PMesh::instance() {
    static ProsP2PMesh inst;
    return inst;
}

ProsP2PMesh::~ProsP2PMesh() {
    stop();
}

void ProsP2PMesh::derive_session_network_keys(const std::string& session_id,
                                              uint8_t out_key[16],
                                              uint8_t out_hash_key[16],
                                              uint8_t out_nonce[16],
                                              uint8_t out_iv[16]) {
    auto fill16 = [&](uint8_t dst[16], uint64_t salt1, uint64_t salt2) {
        uint64_t h1 = fnv1a_64(session_id.data(), session_id.size(), salt1);
        uint64_t h2 = fnv1a_64(session_id.data(), session_id.size(), salt2 ^ h1);
        std::memcpy(dst, &h1, 8);
        std::memcpy(dst + 8, &h2, 8);
    };
    fill16(out_key,      0x53525F4B45595F31ULL, 0xA5A5F0F012345678ULL);
    fill16(out_hash_key, 0x53525F4841534832ULL, 0x5A5A0F0F87654321ULL);
    fill16(out_nonce,    0x53525F4E4F4E4333ULL, 0xC3C39696CAFEBABEULL);
    fill16(out_iv,       0x53525F49565F5F34ULL, 0x3C3C6969DEADBEEFULL);
}

void ProsP2PMesh::load_configured_peer_ips(bool log_changes) {
    std::vector<uint32_t> ips;

    auto scan_dir = [&](const std::wstring& dir) {
        if (dir.empty()) return;
        parse_peer_file(dir + L"\\custom_broadcasts.txt", ips);
        parse_peer_file(dir + L"\\eos_peers.txt", ips);
        parse_peer_file(dir + L"\\epic_lan_endpoints.txt", ips);
        parse_peer_file(dir + L"\\pros_peers.txt", ips);
        parse_peer_file(dir + L"\\pros_live_peers.txt", ips);
    };

    wchar_t appdata[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) {
        std::wstring base(appdata);
        scan_dir(base + L"\\SteamEM");
        scan_dir(base + L"\\Goldberg SteamEmu Saves\\settings");
        scan_dir(base + L"\\GSE Saves\\settings");
    }

    wchar_t exe_path[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
        std::wstring p(exe_path);
        size_t slash = p.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            std::wstring exe_dir = p.substr(0, slash);
            scan_dir(exe_dir);
            scan_dir(exe_dir + L"\\epic_settings");
            scan_dir(exe_dir + L"\\steam_settings");
            scan_dir(exe_dir + L"\\nepice_settings");
        }
    }

    bool changed = (ips != configured_peer_ips_be_);
    configured_peer_ips_be_ = std::move(ips);
    for (uint32_t ip_be : configured_peer_ips_be_) {
        LocalStunServer::add_peer_ipv4_hint(ntohl(ip_be), false);
    }
    if (log_changes || changed) {
        pros_log("[P2P] Loaded %zu configured VPN/LAN peer IP(s), best local IP=%s",
                 configured_peer_ips_be_.size(),
                 LocalStunServer::detect_best_lan_ipv4_string().c_str());
    }
}

std::string ProsP2PMesh::build_default_local_presence_locked() const {
    std::string prov = local_provider_id_;
    if (prov.empty() && !local_pros_id_.empty()) {
        uint64_t h1 = fnv1a_64(local_pros_id_.data(), local_pros_id_.size(), 0x505245535F554944ULL);
        uint64_t h2 = fnv1a_64(local_pros_id_.data(), local_pros_id_.size(), 0x505245535F554932ULL);
        char pbuf[40];
        std::snprintf(pbuf, sizeof(pbuf), "%016llx%016llx",
                      static_cast<unsigned long long>(h1),
                      static_cast<unsigned long long>(h2));
        prov = pbuf;
    }
    std::string nick = local_username_.empty() ? "Player" : local_username_;
    return std::string("{\"userId\":\"") + prov + "\",\"provider\":2,\"platform\":1,\"nickname\":\"" + nick + "\"}";
}

void ProsP2PMesh::persist_live_peer_ip_locked(uint32_t ip_be) {
    uint32_t ip_host = ntohl(ip_be);
    if (ip_host == 0 || ip_host == 0xFFFFFFFFu || ((ip_host >> 24) & 0xFFu) == 127) return;
    if (LocalStunServer::is_own_local_ipv4(ip_host)) return;
    if (std::find(persisted_live_ips_be_.begin(), persisted_live_ips_be_.end(), ip_be) != persisted_live_ips_be_.end()) {
        return;
    }
    persisted_live_ips_be_.push_back(ip_be);
    if (std::find(configured_peer_ips_be_.begin(), configured_peer_ips_be_.end(), ip_be) == configured_peer_ips_be_.end()) {
        configured_peer_ips_be_.push_back(ip_be);
    }

    wchar_t appdata[MAX_PATH] = {};
    if (!SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) return;
    std::wstring dir = std::wstring(appdata) + L"\\SteamEM";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring path = dir + L"\\pros_live_peers.txt";

    // Merge with any existing non-own peer IPs in pros_live_peers.txt
    std::vector<uint32_t> all_ips;
    parse_peer_file(path, all_ips);
    for (uint32_t p : persisted_live_ips_be_) {
        if (std::find(all_ips.begin(), all_ips.end(), p) == all_ips.end()) {
            all_ips.push_back(p);
        }
    }
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return;
    for (uint32_t p_be : all_ips) {
        uint32_t p_h = ntohl(p_be);
        if (LocalStunServer::is_own_local_ipv4(p_h)) continue;
        std::fprintf(f, "%u.%u.%u.%u:55789\n",
                     (p_h >> 24) & 0xFFu, (p_h >> 16) & 0xFFu,
                     (p_h >> 8) & 0xFFu, p_h & 0xFFu);
    }
    std::fclose(f);
    pros_log("[P2P] Cross-seeded live remote peer %u.%u.%u.%u:55789 to SteamEM\\pros_live_peers.txt",
             (ip_host >> 24) & 0xFFu, (ip_host >> 16) & 0xFFu,
             (ip_host >> 8) & 0xFFu, ip_host & 0xFFu);
}

void ProsP2PMesh::start(const std::string& local_pros_id,
                        const std::string& local_provider_id,
                        const std::string& local_username) {
    std::lock_guard<std::mutex> lk(mtx_);
    local_pros_id_ = local_pros_id;
    if (!local_provider_id.empty()) {
        local_provider_id_ = local_provider_id;
        provider_to_pros_[local_provider_id] = local_pros_id;
    }
    local_username_ = local_username;
    if (local_presence_.empty()) {
        local_presence_ = build_default_local_presence_locked();
    }
    if (running_) return;

    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    load_configured_peer_ips();

    SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return;

    BOOL bcast = TRUE;
    ::setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));

    bound_port_ = 0;
    for (int i = 0; i < kProsMeshPortCount; ++i) {
        uint16_t candidate = static_cast<uint16_t>(kProsMeshBasePort + i);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(candidate);
        if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
            bound_port_ = candidate;
            break;
        }
    }
    if (bound_port_ == 0) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = 0;
        if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
            int len = sizeof(addr);
            if (::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
                bound_port_ = ntohs(addr.sin_port);
            }
        }
    }

    sock_ = static_cast<uintptr_t>(s);
    running_ = true;
    thread_handle_ = CreateThread(
        nullptr, 0,
        [](LPVOID p) -> DWORD {
            static_cast<ProsP2PMesh*>(p)->worker_loop();
            return 0;
        },
        this, 0, nullptr);

    pros_log("[P2P] Mesh started on UDP port %u (pros_id=%s, provider_id=%s, user=%s)",
             static_cast<unsigned>(bound_port_),
             local_pros_id_.c_str(), local_provider_id_.c_str(), local_username_.c_str());
    broadcast_state_locked();
    send_packet_to_all_locked("PROS1|WHOIS|" + hex_encode(local_pros_id_));
}

void ProsP2PMesh::stop() {
    running_ = false;
    SOCKET s = INVALID_SOCKET;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (sock_ != ~static_cast<uintptr_t>(0)) {
            s = static_cast<SOCKET>(sock_);
            sock_ = ~static_cast<uintptr_t>(0);
        }
    }
    if (s != INVALID_SOCKET) {
        ::closesocket(s);
    }
    if (thread_handle_) {
        WaitForSingleObject(static_cast<HANDLE>(thread_handle_), 500);
        CloseHandle(static_cast<HANDLE>(thread_handle_));
        thread_handle_ = nullptr;
    }
}

void ProsP2PMesh::update_local_identity(const std::string& new_pros_id, const std::string& new_provider_id) {
    std::lock_guard<std::mutex> lk(mtx_);
    std::string old_pros = local_pros_id_;
    if (!new_pros_id.empty()) local_pros_id_ = new_pros_id;
    if (!new_provider_id.empty()) {
        local_provider_id_ = new_provider_id;
        provider_to_pros_[new_provider_id] = local_pros_id_;
    }
    // Refresh synthesized presence JSON if game hasn't set explicit presence yet
    if (local_presence_.empty() || local_presence_.find("\"userId\":") != std::string::npos) {
        if (local_presence_.empty()) {
            local_presence_ = build_default_local_presence_locked();
        }
    }
    if (!old_pros.empty() && old_pros != local_pros_id_) {
        if (in_party_) {
            if (current_party_.leader_id == old_pros) current_party_.leader_id = local_pros_id_;
            for (auto& m : current_party_.members) {
                if (m.user_id == old_pros) m.user_id = local_pros_id_;
            }
        }
        if (in_session_) {
            if (current_session_.leader_id == old_pros) current_session_.leader_id = local_pros_id_;
            for (auto& m : current_session_.members) {
                if (m.user_id == old_pros) m.user_id = local_pros_id_;
            }
        }
    }
    if (running_) broadcast_state_locked();
}

void ProsP2PMesh::set_provider_id(const std::string& provider_id) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (provider_id.empty()) return;
    local_provider_id_ = provider_id;
    provider_to_pros_[provider_id] = local_pros_id_;
    if (running_) broadcast_state_locked();
}

void ProsP2PMesh::set_presence_data(const std::string& presence) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!presence.empty()) {
        local_presence_ = presence;
    } else if (local_presence_.empty()) {
        local_presence_ = build_default_local_presence_locked();
    }
    if (in_party_) {
        for (auto& m : current_party_.members) {
            if (m.user_id == local_pros_id_) m.static_data = local_presence_;
        }
    }
    if (in_session_) {
        for (auto& m : current_session_.members) {
            if (m.user_id == local_pros_id_) m.static_data = local_presence_;
        }
    }
    if (running_) broadcast_state_locked();
}

std::string ProsP2PMesh::get_presence_data(const std::string& user_id) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (user_id == local_pros_id_) {
        return !local_presence_.empty() ? local_presence_ : build_default_local_presence_locked();
    }
    auto it = peers_.find(user_id);
    if (it != peers_.end() && !it->second.presence_data.empty()) {
        return it->second.presence_data;
    }
    // Synthesize valid SnowRunner presence JSON fallback so remote identity lookup never fails on packet reorder
    std::string prov_id;
    std::string nick = "Player";
    if (it != peers_.end()) {
        prov_id = it->second.provider_id;
        if (!it->second.username.empty()) nick = it->second.username;
    }
    if (prov_id.empty()) {
        uint64_t h1 = fnv1a_64(user_id.data(), user_id.size(), 0x505245535F554944ULL);
        uint64_t h2 = fnv1a_64(user_id.data(), user_id.size(), 0x505245535F554932ULL);
        char pbuf[40];
        std::snprintf(pbuf, sizeof(pbuf), "%016llx%016llx",
                      static_cast<unsigned long long>(h1),
                      static_cast<unsigned long long>(h2));
        prov_id = pbuf;
    }
    return std::string("{\"userId\":\"") + prov_id + "\",\"provider\":2,\"platform\":1,\"nickname\":\"" + nick + "\"}";
}

std::string ProsP2PMesh::resolve_pros_by_provider(const std::string& provider_id) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (provider_id.empty()) return "";
    if (provider_id == local_provider_id_ || provider_id == local_pros_id_) {
        return local_pros_id_;
    }
    auto it = provider_to_pros_.find(provider_id);
    if (it != provider_to_pros_.end()) {
        return it->second;
    }
    // Case-insensitive match against known peer provider IDs
    for (const auto& kv : provider_to_pros_) {
        if (_stricmp(kv.first.c_str(), provider_id.c_str()) == 0) {
            return kv.second;
        }
    }
    // If provider_id is a 32-char lowercase/uppercase hex EOS EpicAccountId / ProductUserId,
    // deterministically map to "pros_" + first 16 hex digits (matching JWT 'sub' derivation!).
    if (provider_id.size() == 32) {
        bool all_hex = true;
        std::string low;
        low.reserve(16);
        for (size_t i = 0; i < 32; ++i) {
            unsigned char c = static_cast<unsigned char>(provider_id[i]);
            if (!std::isxdigit(c)) { all_hex = false; break; }
            if (i < 16) low.push_back(static_cast<char>(std::tolower(c)));
        }
        if (all_hex) return "pros_" + low;
    }
    uint64_t h = fnv1a_64(provider_id.data(), provider_id.size(), 0x50524F535F494431ULL);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "pros_%016llx", static_cast<unsigned long long>(h));
    return buf;
}

std::string ProsP2PMesh::resolve_provider_by_pros(const std::string& pros_id) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (pros_id.empty()) return "";
    if (pros_id == local_pros_id_ && !local_provider_id_.empty()) {
        return local_provider_id_;
    }
    auto pit = peers_.find(pros_id);
    if (pit != peers_.end() && !pit->second.provider_id.empty()) {
        return pit->second.provider_id;
    }
    for (const auto& kv : provider_to_pros_) {
        if (kv.second == pros_id) {
            return kv.first;
        }
    }
    uint64_t h1 = fnv1a_64(pros_id.data(), pros_id.size(), 0x505245535F554944ULL);
    uint64_t h2 = fnv1a_64(pros_id.data(), pros_id.size(), 0x505245535F554932ULL);
    char pbuf[40];
    std::snprintf(pbuf, sizeof(pbuf), "%016llx%016llx",
                  static_cast<unsigned long long>(h1),
                  static_cast<unsigned long long>(h2));
    return pbuf;
}

void ProsP2PMesh::send_packet_to_all_locked(const std::string& payload) {
    if (sock_ == ~static_cast<uintptr_t>(0) || payload.empty()) return;
    SOCKET s = static_cast<SOCKET>(sock_);

    auto send_to = [&](uint32_t ip_be, uint16_t port_host) {
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_addr.s_addr = ip_be;
        dst.sin_port = htons(port_host);
        ::sendto(s, payload.data(), static_cast<int>(payload.size()), 0,
                 reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
    };

    std::vector<uint32_t> bcasts = get_subnet_broadcast_ips_be();
    for (int i = 0; i < kProsMeshPortCount; ++i) {
        uint16_t p = static_cast<uint16_t>(kProsMeshBasePort + i);
        // Same-PC loopback instances
        if (p != bound_port_) {
            send_to(htonl(INADDR_LOOPBACK), p);
        }
        // LAN subnet broadcasts
        for (uint32_t bc : bcasts) {
            send_to(bc, p);
        }
        // Configured VPN/LAN peers
        for (uint32_t peer_ip : configured_peer_ips_be_) {
            send_to(peer_ip, p);
        }
    }
    // Also unicast directly to any dynamically learned peer endpoint
    for (const auto& kv : peers_) {
        if (kv.second.last_ip_be != 0 && kv.second.last_port_be != 0) {
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_addr.s_addr = kv.second.last_ip_be;
            dst.sin_port = kv.second.last_port_be;
            ::sendto(s, payload.data(), static_cast<int>(payload.size()), 0,
                     reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
        }
    }
}

static std::string serialize_members(const std::vector<PeerMemberState>& members) {
    std::ostringstream oss;
    for (size_t i = 0; i < members.size(); ++i) {
        if (i > 0) oss << ';';
        oss << hex_encode(members[i].user_id) << ','
            << (members[i].is_leader ? '1' : '0') << ','
            << hex_encode(members[i].member_data) << ','
            << hex_encode(members[i].static_data);
    }
    return oss.str();
}

static std::vector<PeerMemberState> deserialize_members(const std::string& encoded) {
    std::vector<PeerMemberState> out;
    if (encoded.empty()) return out;
    for (const std::string& item : split_char(encoded, ';')) {
        if (item.empty()) continue;
        auto cols = split_char(item, ',');
        if (cols.size() < 3) continue;
        PeerMemberState m;
        m.user_id = hex_decode(cols[0]);
        m.is_leader = (cols[1] == "1");
        m.member_data = hex_decode(cols[2]);
        if (cols.size() >= 4) {
            m.static_data = hex_decode(cols[3]);
        }
        if (!m.user_id.empty()) out.push_back(std::move(m));
    }
    return out;
}

static std::string serialize_kv_pairs(const std::vector<std::pair<std::string, std::string>>& kvs) {
    std::ostringstream oss;
    for (size_t i = 0; i < kvs.size(); ++i) {
        if (i > 0) oss << ';';
        oss << hex_encode(kvs[i].first) << ',' << hex_encode(kvs[i].second);
    }
    return oss.str();
}

static std::vector<std::pair<std::string, std::string>> deserialize_kv_pairs(const std::string& encoded) {
    std::vector<std::pair<std::string, std::string>> out;
    if (encoded.empty()) return out;
    for (const std::string& item : split_char(encoded, ';')) {
        if (item.empty()) continue;
        auto cols = split_char(item, ',');
        if (cols.size() < 2) continue;
        std::string k = hex_decode(cols[0]);
        std::string v = hex_decode(cols[1]);
        if (!k.empty()) out.emplace_back(std::move(k), std::move(v));
    }
    return out;
}

void ProsP2PMesh::broadcast_state_locked() {
    if (local_pros_id_.empty()) return;

    const std::string my_static = !local_presence_.empty()
        ? local_presence_
        : build_default_local_presence_locked();

    // 1. Peer announce
    {
        std::ostringstream oss;
        oss << "PROS1|HELLO|"
            << hex_encode(local_pros_id_) << '|'
            << hex_encode(local_provider_id_) << '|'
            << hex_encode(local_username_) << '|'
            << hex_encode(my_static) << '|'
            << hex_encode(LocalStunServer::detect_best_lan_ipv4_string());
        send_packet_to_all_locked(oss.str());
    }

    // 2. Party state (if leader, broadcast full party; if guest, broadcast member update)
    if (in_party_ && !current_party_.party_id.empty()) {
        if (current_party_.leader_id == local_pros_id_) {
            for (auto& m : current_party_.members) {
                if (m.user_id == local_pros_id_ && m.static_data.empty()) {
                    m.static_data = my_static;
                } else if (m.static_data.empty()) {
                    auto pit = peers_.find(m.user_id);
                    if (pit != peers_.end() && !pit->second.presence_data.empty()) {
                        m.static_data = pit->second.presence_data;
                    }
                }
            }
            std::ostringstream oss;
            oss << "PROS1|PARTY|"
                << hex_encode(current_party_.party_id) << '|'
                << hex_encode(current_party_.join_code) << '|'
                << hex_encode(current_party_.leader_id) << '|'
                << current_party_.max_members << '|'
                << (current_party_.is_joinable ? 1 : 0) << '|'
                << current_party_.revision << '|'
                << hex_encode(current_party_.party_data) << '|'
                << serialize_members(current_party_.members);
            send_packet_to_all_locked(oss.str());
        } else {
            std::string my_mdata = local_party_member_data_;
            for (const auto& m : current_party_.members) {
                if (m.user_id == local_pros_id_ && !m.member_data.empty()) {
                    my_mdata = m.member_data;
                    break;
                }
            }
            std::ostringstream oss;
            oss << "PROS1|PARTY_JOIN_REQ|"
                << hex_encode(current_party_.party_id) << '|'
                << hex_encode(local_pros_id_) << '|'
                << hex_encode(my_mdata) << '|'
                << hex_encode(my_static);
            send_packet_to_all_locked(oss.str());
        }
    }

    // 3. Matchmaking Session state
    if (in_session_ && !current_session_.session_id.empty()) {
        if (current_session_.leader_id == local_pros_id_) {
            for (auto& m : current_session_.members) {
                if (m.user_id == local_pros_id_ && m.static_data.empty()) {
                    m.static_data = my_static;
                } else if (m.static_data.empty()) {
                    auto pit = peers_.find(m.user_id);
                    if (pit != peers_.end() && !pit->second.presence_data.empty()) {
                        m.static_data = pit->second.presence_data;
                    }
                }
            }
            std::ostringstream oss;
            oss << "PROS1|SESSION|"
                << hex_encode(current_session_.session_id) << '|'
                << hex_encode(current_session_.party_id) << '|'
                << hex_encode(current_session_.leader_id) << '|'
                << current_session_.max_members << '|'
                << (current_session_.is_joinable ? 1 : 0) << '|'
                << current_session_.revision << '|'
                << hex_encode(current_session_.server_address) << '|'
                << hex_encode(current_session_.session_data) << '|'
                << serialize_members(current_session_.members) << '|'
                << hex_encode(current_session_.playlist_name) << '|'
                << current_session_.join_policy << '|'
                << current_session_.visibility_or_flags << '|'
                << serialize_kv_pairs(current_session_.properties);
            send_packet_to_all_locked(oss.str());
        } else {
            std::ostringstream oss;
            oss << "PROS1|SESSION_MEMBER_UPD|"
                << hex_encode(current_session_.session_id) << '|'
                << hex_encode(local_pros_id_) << '|'
                << hex_encode(local_session_member_data_) << '|'
                << hex_encode(my_static);
            send_packet_to_all_locked(oss.str());
        }
    }
}

void ProsP2PMesh::create_party(int32_t max_members, int32_t join_policy, int32_t invite_policy,
                               int32_t disband_or_reason, bool is_joinable,
                               const std::string& party_data, const std::string& member_data) {
    std::lock_guard<std::mutex> lk(mtx_);
    current_party_ = SharedPartyInfo{};
    current_party_.party_id = make_random_uuid_like("party-");
    current_party_.join_code = make_short_join_code(current_party_.party_id + local_pros_id_);
    current_party_.party_data = party_data;
    current_party_.leader_id = local_pros_id_;
    current_party_.max_members = max_members > 0 ? max_members : 4;
    current_party_.join_policy = join_policy;
    current_party_.invite_policy = invite_policy;
    current_party_.disband_or_reason = disband_or_reason;
    current_party_.is_joinable = is_joinable;
    current_party_.revision = 1;
    current_party_.last_seen_ms = now_ms();

    local_party_member_data_ = member_data;
    PeerMemberState self_m;
    self_m.user_id = local_pros_id_;
    self_m.member_data = member_data;
    self_m.static_data = !local_presence_.empty() ? local_presence_ : build_default_local_presence_locked();
    self_m.is_leader = true;
    current_party_.members.push_back(self_m);

    in_party_ = true;
    discovered_parties_[current_party_.party_id] = current_party_;
    code_to_party_id_[to_upper_ascii(current_party_.join_code)] = current_party_.party_id;

    pending_events_.push_back({P2PEvent::PartyUpdated, 0, ""});
    pros_log("[P2P] Created party id=%s join_code=%s max=%d joinable=%d",
             current_party_.party_id.c_str(), current_party_.join_code.c_str(),
             current_party_.max_members, current_party_.is_joinable ? 1 : 0);
    broadcast_state_locked();
}

void ProsP2PMesh::set_party_settings(int32_t max_members, int32_t join_policy, int32_t invite_policy,
                                     int32_t disband_or_reason, bool is_joinable) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_party_) return;
    int32_t next_max = max_members > 0 ? max_members : current_party_.max_members;
    bool changed = (current_party_.max_members != next_max) ||
                   (current_party_.join_policy != join_policy) ||
                   (current_party_.invite_policy != invite_policy) ||
                   (current_party_.disband_or_reason != disband_or_reason) ||
                   (current_party_.is_joinable != is_joinable);
    current_party_.max_members = next_max;
    current_party_.join_policy = join_policy;
    current_party_.invite_policy = invite_policy;
    current_party_.disband_or_reason = disband_or_reason;
    current_party_.is_joinable = is_joinable;
    if (!changed) return;
    current_party_.revision++;
    discovered_parties_[current_party_.party_id] = current_party_;
    pending_events_.push_back({P2PEvent::PartyUpdated, 1, ""});
    broadcast_state_locked();
}

void ProsP2PMesh::set_party_data(const std::string& data) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_party_) return;
    current_party_.party_data = data;
    current_party_.revision++;
    discovered_parties_[current_party_.party_id] = current_party_;
    pending_events_.push_back({P2PEvent::PartyUpdated, 1, ""});
    broadcast_state_locked();
}

void ProsP2PMesh::set_party_member_data(const std::string& member_data) {
    std::lock_guard<std::mutex> lk(mtx_);
    local_party_member_data_ = member_data;
    if (!in_party_) return;
    bool changed = false;
    for (auto& m : current_party_.members) {
        if (m.user_id == local_pros_id_) {
            if (m.member_data != member_data) {
                m.member_data = member_data;
                changed = true;
            }
            if (m.static_data.empty()) {
                m.static_data = !local_presence_.empty() ? local_presence_ : build_default_local_presence_locked();
            }
            break;
        }
    }
    if (!changed) return;
    current_party_.revision++;
    discovered_parties_[current_party_.party_id] = current_party_;
    pending_events_.push_back({P2PEvent::PartyUpdated, 1, ""});
    broadcast_state_locked();
}

std::string ProsP2PMesh::generate_party_join_code() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_party_) {
        // Ensure a party exists if called directly
        current_party_.party_id = make_random_uuid_like("party-");
        current_party_.leader_id = local_pros_id_;
        current_party_.max_members = 4;
        current_party_.is_joinable = true;
        std::string my_static = !local_presence_.empty() ? local_presence_ : build_default_local_presence_locked();
        current_party_.members = {{local_pros_id_, local_party_member_data_, my_static, true}};
        in_party_ = true;
    }
    if (current_party_.join_code.empty()) {
        current_party_.join_code = make_short_join_code(current_party_.party_id + local_pros_id_);
    }
    current_party_.revision++;
    discovered_parties_[current_party_.party_id] = current_party_;
    code_to_party_id_[to_upper_ascii(current_party_.join_code)] = current_party_.party_id;
    pending_events_.push_back({P2PEvent::PartyUpdated, 1, ""});
    pros_log("[P2P] Active party join code: %s", current_party_.join_code.c_str());
    broadcast_state_locked();
    return current_party_.join_code;
}

void ProsP2PMesh::reset_party_join_code() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_party_) return;
    current_party_.join_code = make_short_join_code(make_random_uuid_like("code-"));
    current_party_.revision++;
    code_to_party_id_[to_upper_ascii(current_party_.join_code)] = current_party_.party_id;
    pending_events_.push_back({P2PEvent::PartyUpdated, 1, ""});
    broadcast_state_locked();
}

bool ProsP2PMesh::join_party_by_id(const std::string& party_id) {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = discovered_parties_.find(party_id);
    if (it == discovered_parties_.end()) return false;

    std::string my_static = !local_presence_.empty() ? local_presence_ : build_default_local_presence_locked();
    current_party_ = it->second;
    bool found = false;
    for (auto& m : current_party_.members) {
        if (m.user_id == local_pros_id_) {
            if (!local_party_member_data_.empty()) m.member_data = local_party_member_data_;
            if (m.static_data.empty()) m.static_data = my_static;
            found = true;
            break;
        }
    }
    if (!found) {
        current_party_.members.push_back({local_pros_id_, local_party_member_data_, my_static, false});
    }
    in_party_ = true;
    pending_events_.push_back({P2PEvent::PartyUpdated, 0, ""});
    pros_log("[P2P] Joined party id=%s leader=%s",
             current_party_.party_id.c_str(), current_party_.leader_id.c_str());
    broadcast_state_locked();
    return true;
}

bool ProsP2PMesh::use_party_join_code(const std::string& code) {
    std::string norm = to_upper_ascii(trim_str(code));
    std::string target_party_id;

    for (int attempt = 0; attempt < 6; ++attempt) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            auto it = code_to_party_id_.find(norm);
            if (it != code_to_party_id_.end()) {
                target_party_id = it->second;
                break;
            }
            if (attempt == 0) {
                send_packet_to_all_locked("PROS1|WHOIS|" + hex_encode(local_pros_id_));
            } else if (attempt == 5 && discovered_parties_.size() == 1) {
                const auto& only = discovered_parties_.begin()->second;
                if (only.leader_id != local_pros_id_) {
                    target_party_id = only.party_id;
                    break;
                }
            }
        }
        if (attempt < 5) {
            Sleep(50);
        }
    }

    if (target_party_id.empty()) {
        pros_log("[P2P] Join code '%s' not found on LAN/VPN mesh yet", code.c_str());
        return false;
    }
    return join_party_by_id(target_party_id);
}

void ProsP2PMesh::leave_party() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_party_) return;
    std::string old_id = current_party_.party_id;
    in_party_ = false;
    current_party_ = SharedPartyInfo{};

    std::ostringstream oss;
    oss << "PROS1|PARTY_LEAVE|" << hex_encode(old_id) << '|' << hex_encode(local_pros_id_);
    send_packet_to_all_locked(oss.str());
    pending_events_.push_back({P2PEvent::PartyUpdated, 2, ""});
}

bool ProsP2PMesh::get_active_party(SharedPartyInfo& out) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_party_) return false;
    out = current_party_;
    return true;
}

void ProsP2PMesh::send_party_invite(const std::string& target_pros_id) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_party_ || target_pros_id.empty()) return;
    if (std::find(sent_invites_.begin(), sent_invites_.end(), target_pros_id) == sent_invites_.end()) {
        sent_invites_.push_back(target_pros_id);
    }
    // Broadcast party state first so recipient already has party metadata cached
    broadcast_state_locked();

    std::ostringstream oss;
    oss << "PROS1|INVITE|"
        << hex_encode(local_pros_id_) << '|'
        << hex_encode(target_pros_id) << '|'
        << hex_encode(current_party_.party_id);
    send_packet_to_all_locked(oss.str());
    pros_log("[P2P] Sent party invite to %s for party %s",
             target_pros_id.c_str(), current_party_.party_id.c_str());
}

bool ProsP2PMesh::accept_party_invite(const std::string& sender_pros_id) {
    std::string pid;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = received_invites_.find(sender_pros_id);
        if (it != received_invites_.end()) {
            pid = it->second;
            received_invites_.erase(it);
        } else {
            for (const auto& kv : discovered_parties_) {
                if (kv.second.leader_id == sender_pros_id) {
                    pid = kv.first;
                    break;
                }
            }
        }
    }
    if (pid.empty()) return false;
    return join_party_by_id(pid);
}

void ProsP2PMesh::reject_party_invite(const std::string& sender_pros_id) {
    std::lock_guard<std::mutex> lk(mtx_);
    received_invites_.erase(sender_pros_id);
}

void ProsP2PMesh::revoke_party_invite(const std::string& target_pros_id) {
    std::lock_guard<std::mutex> lk(mtx_);
    sent_invites_.erase(std::remove(sent_invites_.begin(), sent_invites_.end(), target_pros_id),
                        sent_invites_.end());
}

std::vector<std::string> ProsP2PMesh::get_received_invites() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<std::string> out;
    for (const auto& kv : received_invites_) out.push_back(kv.first);
    return out;
}

std::vector<std::string> ProsP2PMesh::get_invited_users() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return sent_invites_;
}

void ProsP2PMesh::create_session(const std::string& playlist_name,
                                 int32_t max_members,
                                 int32_t join_policy,
                                 int32_t visibility_or_flags,
                                 const std::vector<std::pair<std::string, std::string>>& properties,
                                 const std::string& session_data,
                                 const std::string& member_data) {
    std::lock_guard<std::mutex> lk(mtx_);
    current_session_ = SharedSessionInfo{};
    current_session_.session_id = make_random_uuid_like("sess-");
    current_session_.party_id = in_party_ ? current_party_.party_id : "";
    current_session_.playlist_name = playlist_name.empty() ? "playlist0" : playlist_name;
    std::string norm_sdata = rewrite_local_swarm_ipv4_to_best(session_data);
    std::string norm_mdata = rewrite_local_swarm_ipv4_to_best(member_data);
    current_session_.session_data = norm_sdata;
    current_session_.leader_id = local_pros_id_;
    current_session_.server_address = LocalStunServer::detect_best_lan_ipv4_string();
    current_session_.max_members = max_members > 0 ? max_members : 4;
    current_session_.join_policy = join_policy;
    current_session_.visibility_or_flags = visibility_or_flags;
    current_session_.is_joinable = true;
    current_session_.properties = properties;
    current_session_.revision = 1;
    current_session_.last_seen_ms = now_ms();

    local_session_member_data_ = norm_mdata;
    std::string my_static = !local_presence_.empty() ? local_presence_ : build_default_local_presence_locked();
    current_session_.members.push_back({local_pros_id_, norm_mdata, my_static, true});
    // Also auto-include any party members if we are party leader
    if (in_party_ && current_party_.leader_id == local_pros_id_) {
        for (const auto& pm : current_party_.members) {
            if (pm.user_id != local_pros_id_) {
                current_session_.members.push_back({pm.user_id, "", pm.static_data, false});
            }
        }
    }

    in_session_ = true;
    discovered_sessions_[current_session_.session_id] = current_session_;
    pending_events_.push_back({P2PEvent::SessionUpdated, 1 /* JOIN */, ""});
    pros_log("[P2P] Created matchmaking session id=%s playlist=%s max=%d join_pol=%d props=%zu server_ip=%s",
             current_session_.session_id.c_str(), current_session_.playlist_name.c_str(),
             current_session_.max_members, current_session_.join_policy,
             current_session_.properties.size(), current_session_.server_address.c_str());
    broadcast_state_locked();
}

bool ProsP2PMesh::join_session_by_id(const std::string& session_id, const std::string& member_data) {
    if (session_id.empty()) return false;

    // Wait briefly if session metadata packet is still in flight over LAN/VPN
    for (int attempt = 0; attempt < 6; ++attempt) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (discovered_sessions_.find(session_id) != discovered_sessions_.end()) {
                break;
            }
            if (attempt == 0) {
                send_packet_to_all_locked("PROS1|WHOIS|" + hex_encode(local_pros_id_));
            }
        }
        if (attempt < 5) {
            Sleep(50);
        }
    }

    std::lock_guard<std::mutex> lk(mtx_);
    std::string norm_mdata = rewrite_local_swarm_ipv4_to_best(member_data);
    std::string my_static = !local_presence_.empty() ? local_presence_ : build_default_local_presence_locked();
    auto it = discovered_sessions_.find(session_id);
    if (it == discovered_sessions_.end()) {
        // Synthesize remote-led placeholder session entry until host's SESSION packet arrives
        SharedSessionInfo synth;
        synth.session_id = session_id;
        std::string remote_leader = (in_party_ && !current_party_.leader_id.empty() && current_party_.leader_id != local_pros_id_)
            ? current_party_.leader_id
            : "pros_remote_leader";
        std::string leader_static;
        auto pit = peers_.find(remote_leader);
        if (pit != peers_.end()) leader_static = pit->second.presence_data;
        synth.party_id = in_party_ ? current_party_.party_id : "";
        synth.leader_id = remote_leader;
        synth.max_members = 4;
        synth.is_joinable = true;
        synth.members.push_back({remote_leader, "", leader_static, true});
        synth.members.push_back({local_pros_id_, norm_mdata, my_static, false});
        current_session_ = synth;
    } else {
        current_session_ = it->second;
        bool found = false;
        for (auto& m : current_session_.members) {
            if (m.user_id == local_pros_id_) {
                if (!norm_mdata.empty()) m.member_data = norm_mdata;
                if (m.static_data.empty()) m.static_data = my_static;
                found = true;
                break;
            }
        }
        if (!found) {
            current_session_.members.push_back({local_pros_id_, norm_mdata, my_static, false});
        }
    }
    if (!norm_mdata.empty()) local_session_member_data_ = norm_mdata;
    in_session_ = true;
    pending_events_.push_back({P2PEvent::SessionUpdated, 1 /* JOIN */, ""});
    pros_log("[P2P] Joined matchmaking session id=%s leader=%s members=%zu",
             session_id.c_str(), current_session_.leader_id.c_str(), current_session_.members.size());
    broadcast_state_locked();
    return true;
}

bool ProsP2PMesh::start_matchmaking(const std::string& playlist_name,
                                    const std::string& session_data,
                                    const std::string& member_data) {
    std::string target_session_id;
    for (int attempt = 0; attempt < 6; ++attempt) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            // 1. Prefer session belonging to our current party leader
            if (in_party_ && current_party_.leader_id != local_pros_id_) {
                for (const auto& kv : discovered_sessions_) {
                    if (kv.second.leader_id == current_party_.leader_id ||
                        (!current_party_.party_id.empty() && kv.second.party_id == current_party_.party_id)) {
                        target_session_id = kv.first;
                        break;
                    }
                }
            }
            // 2. Otherwise join any open public remote session on LAN/VPN (join_policy == 1 or open)
            if (target_session_id.empty()) {
                for (const auto& kv : discovered_sessions_) {
                    if (kv.second.leader_id != local_pros_id_ && kv.second.is_joinable &&
                        static_cast<int32_t>(kv.second.members.size()) < kv.second.max_members) {
                        target_session_id = kv.first;
                        break;
                    }
                }
            }
            if (!target_session_id.empty()) break;
            if (attempt == 0) {
                send_packet_to_all_locked("PROS1|WHOIS|" + hex_encode(local_pros_id_));
            }
        }
        if (attempt < 5) {
            Sleep(50);
        }
    }

    if (!target_session_id.empty()) {
        return join_session_by_id(target_session_id, member_data);
    }

    // No open remote session found -> host a new public session
    create_session(playlist_name.empty() ? "playlist0" : playlist_name,
                   4, 1 /* public */, 1, {}, session_data, member_data);
    return true;
}

void ProsP2PMesh::stop_matchmaking() {
    // No-op when already matched
}

void ProsP2PMesh::set_session_settings(int32_t max_members, int32_t join_policy, int32_t visibility_or_flags) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_session_) return;
    if (max_members > 0) current_session_.max_members = max_members;
    current_session_.join_policy = join_policy;
    current_session_.visibility_or_flags = visibility_or_flags;
    current_session_.is_joinable = true;
    current_session_.revision++;
    discovered_sessions_[current_session_.session_id] = current_session_;
    pending_events_.push_back({P2PEvent::SessionUpdated, 0, ""});
    broadcast_state_locked();
}

void ProsP2PMesh::set_session_variants(const std::vector<std::pair<std::string, std::string>>& kvs) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_session_) return;
    for (const auto& kv : kvs) {
        if (kv.first.empty()) continue;
        bool updated = false;
        for (auto& existing : current_session_.properties) {
            if (existing.first == kv.first) {
                existing.second = kv.second;
                updated = true;
                break;
            }
        }
        if (!updated) {
            current_session_.properties.push_back(kv);
        }
    }
    current_session_.revision++;
    discovered_sessions_[current_session_.session_id] = current_session_;
    pending_events_.push_back({P2PEvent::SessionUpdated, 0, ""});
    broadcast_state_locked();
}

void ProsP2PMesh::set_session_data(const std::string& data) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_session_) return;
    current_session_.session_data = rewrite_local_swarm_ipv4_to_best(data);
    current_session_.revision++;
    discovered_sessions_[current_session_.session_id] = current_session_;
    pending_events_.push_back({P2PEvent::SessionUpdated, 0, ""});
    broadcast_state_locked();
}

void ProsP2PMesh::set_session_member_data(const std::string& member_data) {
    std::lock_guard<std::mutex> lk(mtx_);
    std::string norm_mdata = rewrite_local_swarm_ipv4_to_best(member_data);
    local_session_member_data_ = norm_mdata;
    if (!in_session_) return;
    for (auto& m : current_session_.members) {
        if (m.user_id == local_pros_id_) {
            m.member_data = norm_mdata;
            break;
        }
    }
    current_session_.revision++;
    discovered_sessions_[current_session_.session_id] = current_session_;
    pending_events_.push_back({P2PEvent::SessionUpdated, 0, ""});
    broadcast_state_locked();
}

void ProsP2PMesh::leave_session() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_session_) return;
    std::string old_id = current_session_.session_id;
    in_session_ = false;
    current_session_ = SharedSessionInfo{};

    std::ostringstream oss;
    oss << "PROS1|SESSION_LEAVE|" << hex_encode(old_id) << '|' << hex_encode(local_pros_id_);
    send_packet_to_all_locked(oss.str());
    pending_events_.push_back({P2PEvent::SessionUpdated, 2, ""});
}

bool ProsP2PMesh::get_active_session(SharedSessionInfo& out) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!in_session_) return false;
    out = current_session_;
    return true;
}

bool ProsP2PMesh::find_user_session(const std::string& user_id, SharedSessionInfo& out) const {
    if (user_id.empty()) return false;
    std::lock_guard<std::mutex> lk(mtx_);
    if (in_session_) {
        for (const auto& m : current_session_.members) {
            if (m.user_id == user_id) {
                out = current_session_;
                return true;
            }
        }
    }
    uint64_t best_seen = 0;
    bool found = false;
    for (const auto& kv : discovered_sessions_) {
        const SharedSessionInfo& s = kv.second;
        if (!s.is_joinable || s.session_id.empty()) continue;
        for (const auto& m : s.members) {
            if (m.user_id == user_id) {
                if (!found || s.last_seen_ms >= best_seen) {
                    out = s;
                    best_seen = s.last_seen_ms;
                    found = true;
                }
                break;
            }
        }
    }
    return found;
}

std::string ProsP2PMesh::get_local_pros_id() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return local_pros_id_;
}

std::vector<P2PEvent> ProsP2PMesh::drain_events() {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<P2PEvent> out;
    out.swap(pending_events_);
    return out;
}

void ProsP2PMesh::worker_loop() {
    char buf[16384];
    uint64_t last_bcast = 0;
    uint32_t bcast_cycles = 0;

    while (running_) {
        SOCKET s = INVALID_SOCKET;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (sock_ != ~static_cast<uintptr_t>(0)) s = static_cast<SOCKET>(sock_);
        }
        if (s == INVALID_SOCKET) break;

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 150000; // 150ms
        int n = ::select(0, &rfds, nullptr, nullptr, &tv);
        if (!running_) break;

        if (n > 0 && FD_ISSET(s, &rfds)) {
            sockaddr_in from{};
            int from_len = sizeof(from);
            int r = ::recvfrom(s, buf, sizeof(buf) - 1, 0,
                               reinterpret_cast<sockaddr*>(&from), &from_len);
            if (r > 0) {
                buf[r] = '\0';
                handle_packet(buf, r, from.sin_addr.s_addr, from.sin_port);
            }
        }

        uint64_t t = now_ms();
        if (t - last_bcast >= 1200) {
            last_bcast = t;
            ++bcast_cycles;
            std::lock_guard<std::mutex> lk(mtx_);
            if ((bcast_cycles % 3) == 0) {
                load_configured_peer_ips(false);
                if (in_session_ && current_session_.leader_id == local_pros_id_) {
                    current_session_.server_address = LocalStunServer::detect_best_lan_ipv4_string();
                }
            }
            broadcast_state_locked();
        }
    }
}

void ProsP2PMesh::handle_packet(const char* data, int len, uint32_t from_ip_be, uint16_t from_port_be) {
    std::string pkt(data, static_cast<size_t>(len));
    auto fields = split_char(pkt, '|');
    if (fields.size() < 3 || fields[0] != "PROS1") return;

    const std::string& cmd = fields[1];
    LocalStunServer::add_peer_ipv4_hint(ntohl(from_ip_be), true);
    std::lock_guard<std::mutex> lk(mtx_);
    persist_live_peer_ip_locked(from_ip_be);
    if (in_session_) {
        bool ip_refreshed = false;
        if (current_session_.leader_id == local_pros_id_) {
            current_session_.server_address = LocalStunServer::detect_best_lan_ipv4_string();
            std::string new_sdata = rewrite_local_swarm_ipv4_to_best(current_session_.session_data);
            if (new_sdata != current_session_.session_data) {
                current_session_.session_data = std::move(new_sdata);
                ip_refreshed = true;
            }
        }
        std::string new_local_mdata = rewrite_local_swarm_ipv4_to_best(local_session_member_data_);
        if (new_local_mdata != local_session_member_data_) {
            local_session_member_data_ = new_local_mdata;
            ip_refreshed = true;
        }
        for (auto& m : current_session_.members) {
            if (m.user_id == local_pros_id_) {
                std::string nm = rewrite_local_swarm_ipv4_to_best(m.member_data);
                if (nm != m.member_data) {
                    m.member_data = std::move(nm);
                    ip_refreshed = true;
                }
                break;
            }
        }
        if (ip_refreshed) {
            current_session_.revision++;
            discovered_sessions_[current_session_.session_id] = current_session_;
            pending_events_.push_back({P2PEvent::SessionUpdated, 0, ""});
        }
    }

    if (cmd == "WHOIS" && fields.size() >= 3) {
        std::string pid = hex_decode(fields[2]);
        if (pid.empty() || pid == local_pros_id_) return;
        RemotePeerRecord& rec = peers_[pid];
        rec.pros_id = pid;
        rec.last_ip_be = from_ip_be;
        rec.last_port_be = from_port_be;
        rec.last_seen_ms = now_ms();
        broadcast_state_locked();
        return;
    }

    if (cmd == "HELLO" && fields.size() >= 7) {
        std::string pid = hex_decode(fields[2]);
        if (pid.empty() || pid == local_pros_id_) return;
        bool is_new_peer = (peers_.find(pid) == peers_.end());
        RemotePeerRecord& rec = peers_[pid];
        rec.pros_id = pid;
        rec.provider_id = hex_decode(fields[3]);
        rec.username = hex_decode(fields[4]);
        rec.presence_data = hex_decode(fields[5]);
        rec.lan_ip = hex_decode(fields[6]);
        rec.last_ip_be = from_ip_be;
        rec.last_port_be = from_port_be;
        rec.last_seen_ms = now_ms();
        if (!rec.provider_id.empty()) {
            provider_to_pros_[rec.provider_id] = pid;
        }
        if (is_new_peer) {
            pros_log("[P2P] Discovered peer pros_id=%s provider_id=%s user='%s' lan_ip=%s",
                     rec.pros_id.c_str(), rec.provider_id.c_str(), rec.username.c_str(), rec.lan_ip.c_str());
            broadcast_state_locked();
        }
    } else if (cmd == "PARTY" && fields.size() >= 10) {
        SharedPartyInfo p;
        p.party_id = hex_decode(fields[2]);
        p.join_code = hex_decode(fields[3]);
        p.leader_id = hex_decode(fields[4]);
        if (p.party_id.empty() || p.leader_id == local_pros_id_) return;
        p.max_members = std::atoi(fields[5].c_str());
        p.is_joinable = (fields[6] == "1");
        p.revision = std::strtoull(fields[7].c_str(), nullptr, 10);
        p.party_data = hex_decode(fields[8]);
        p.members = deserialize_members(fields[9]);
        p.last_seen_ms = now_ms();
        for (const auto& pm : p.members) {
            if (!pm.static_data.empty() && pm.user_id != local_pros_id_) {
                RemotePeerRecord& prec = peers_[pm.user_id];
                if (prec.pros_id.empty()) prec.pros_id = pm.user_id;
                if (prec.presence_data.empty()) prec.presence_data = pm.static_data;
            }
        }

        bool changed = false;
        auto prev = discovered_parties_.find(p.party_id);
        if (prev == discovered_parties_.end() || prev->second.revision != p.revision ||
            prev->second.members.size() != p.members.size() || prev->second.party_data != p.party_data) {
            changed = true;
        }
        discovered_parties_[p.party_id] = p;
        if (!p.join_code.empty()) {
            code_to_party_id_[to_upper_ascii(p.join_code)] = p.party_id;
        }

        if (in_party_ && current_party_.party_id == p.party_id) {
            // Preserve self (and our local_party_member_data_) in member list until leader echoes us
            std::string my_static = !local_presence_.empty() ? local_presence_ : build_default_local_presence_locked();
            bool has_me = false;
            for (auto& m : p.members) {
                if (m.user_id == local_pros_id_) {
                    has_me = true;
                    if (m.member_data.empty() && !local_party_member_data_.empty()) {
                        m.member_data = local_party_member_data_;
                    }
                    if (m.static_data.empty()) m.static_data = my_static;
                    break;
                }
            }
            if (!has_me) {
                p.members.push_back({local_pros_id_, local_party_member_data_, my_static, false});
            }
            current_party_ = p;
            if (changed) {
                pending_events_.push_back({P2PEvent::PartyUpdated, 1, ""});
            }
        }
    } else if (cmd == "PARTY_JOIN_REQ" && fields.size() >= 5) {
        std::string pid = hex_decode(fields[2]);
        std::string uid = hex_decode(fields[3]);
        std::string mdata = hex_decode(fields[4]);
        std::string sdata = (fields.size() >= 6) ? hex_decode(fields[5]) : "";
        if (!in_party_ || current_party_.party_id != pid || current_party_.leader_id != local_pros_id_) return;
        if (uid.empty() || uid == local_pros_id_) return;
        if (!sdata.empty()) {
            RemotePeerRecord& prec = peers_[uid];
            if (prec.pros_id.empty()) prec.pros_id = uid;
            prec.presence_data = sdata;
        }

        bool changed = false;
        bool found = false;
        for (auto& m : current_party_.members) {
            if (m.user_id == uid) {
                found = true;
                if (m.member_data != mdata) {
                    m.member_data = mdata;
                    changed = true;
                }
                if (!sdata.empty() && m.static_data != sdata) {
                    m.static_data = sdata;
                    changed = true;
                }
                break;
            }
        }
        if (!found && static_cast<int32_t>(current_party_.members.size()) < current_party_.max_members) {
            current_party_.members.push_back({uid, mdata, sdata, false});
            changed = true;
            pros_log("[P2P] Peer %s joined our party %s (mdata_len=%zu)", uid.c_str(), pid.c_str(), mdata.size());
        }
        if (changed) {
            current_party_.revision++;
            discovered_parties_[pid] = current_party_;
            pending_events_.push_back({P2PEvent::PartyUpdated, 1, ""});
            broadcast_state_locked();
        }
    } else if (cmd == "PARTY_LEAVE" && fields.size() >= 4) {
        std::string pid = hex_decode(fields[2]);
        std::string uid = hex_decode(fields[3]);
        if (in_party_ && current_party_.party_id == pid && current_party_.leader_id == local_pros_id_) {
            auto old_sz = current_party_.members.size();
            current_party_.members.erase(
                std::remove_if(current_party_.members.begin(), current_party_.members.end(),
                               [&](const PeerMemberState& m) { return m.user_id == uid; }),
                current_party_.members.end());
            if (current_party_.members.size() != old_sz) {
                current_party_.revision++;
                pending_events_.push_back({P2PEvent::PartyUpdated, 1, ""});
                broadcast_state_locked();
            }
        }
    } else if (cmd == "INVITE" && fields.size() >= 5) {
        std::string sender = hex_decode(fields[2]);
        std::string target = hex_decode(fields[3]);
        std::string party_id = hex_decode(fields[4]);
        if (target == local_pros_id_ && !sender.empty() && !party_id.empty()) {
            uint64_t t_now = now_ms();
            bool is_dup_burst = (received_invites_[sender] == party_id) &&
                                (t_now - last_invite_rx_ms_[sender] < 2000ULL);
            received_invites_[sender] = party_id;
            if (!is_dup_burst) {
                last_invite_rx_ms_[sender] = t_now;
                pros_log("[P2P] Received party invite from %s (party=%s)", sender.c_str(), party_id.c_str());
                // sub_event = 3 = INVITE_EVENT_TYPE_INVITE_RECEIVED (verified @ pros.sdk.x64.dll 0x912D3C & SnowRunner.exe)
                pending_events_.push_back({P2PEvent::PartyInviteReceived, 3u, sender});
            }
        }
    } else if (cmd == "SESSION" && fields.size() >= 11) {
        SharedSessionInfo s;
        s.session_id = hex_decode(fields[2]);
        s.party_id = hex_decode(fields[3]);
        s.leader_id = hex_decode(fields[4]);
        if (s.session_id.empty() || s.leader_id == local_pros_id_) return;
        s.max_members = std::atoi(fields[5].c_str());
        s.is_joinable = (fields[6] == "1");
        s.revision = std::strtoull(fields[7].c_str(), nullptr, 10);
        s.server_address = hex_decode(fields[8]);
        s.session_data = hex_decode(fields[9]);
        s.members = deserialize_members(fields[10]);
        if (fields.size() >= 15) {
            std::string pl = hex_decode(fields[11]);
            s.playlist_name = pl.empty() ? "playlist0" : pl;
            s.join_policy = std::atoi(fields[12].c_str());
            s.visibility_or_flags = std::atoi(fields[13].c_str());
            s.properties = deserialize_kv_pairs(fields[14]);
        }
        s.last_seen_ms = now_ms();
        for (const auto& sm : s.members) {
            if (!sm.static_data.empty() && sm.user_id != local_pros_id_) {
                RemotePeerRecord& prec = peers_[sm.user_id];
                if (prec.pros_id.empty()) prec.pros_id = sm.user_id;
                if (prec.presence_data.empty()) prec.presence_data = sm.static_data;
            }
        }

        bool changed = false;
        auto prev = discovered_sessions_.find(s.session_id);
        if (prev == discovered_sessions_.end() || prev->second.revision != s.revision ||
            prev->second.members.size() != s.members.size() || prev->second.session_data != s.session_data ||
            prev->second.join_policy != s.join_policy || prev->second.properties != s.properties) {
            changed = true;
        }
        discovered_sessions_[s.session_id] = s;

        if (in_session_ && current_session_.session_id == s.session_id) {
            std::string my_static = !local_presence_.empty() ? local_presence_ : build_default_local_presence_locked();
            bool has_me = false;
            for (auto& m : s.members) {
                if (m.user_id == local_pros_id_) {
                    has_me = true;
                    if (m.member_data.empty() && !local_session_member_data_.empty()) {
                        m.member_data = local_session_member_data_;
                    }
                    if (m.static_data.empty()) m.static_data = my_static;
                    break;
                }
            }
            if (!has_me) {
                s.members.push_back({local_pros_id_, local_session_member_data_, my_static, false});
            }
            current_session_ = s;
            if (changed) {
                pending_events_.push_back({P2PEvent::SessionUpdated, 0, ""});
            }
        }
    } else if (cmd == "SESSION_MEMBER_UPD" && fields.size() >= 5) {
        std::string sid = hex_decode(fields[2]);
        std::string uid = hex_decode(fields[3]);
        std::string mdata = hex_decode(fields[4]);
        std::string sdata = (fields.size() >= 6) ? hex_decode(fields[5]) : "";
        if (!in_session_ || current_session_.session_id != sid || current_session_.leader_id != local_pros_id_) return;
        if (uid.empty() || uid == local_pros_id_) return;
        if (!sdata.empty()) {
            RemotePeerRecord& prec = peers_[uid];
            if (prec.pros_id.empty()) prec.pros_id = uid;
            prec.presence_data = sdata;
        }

        bool changed = false;
        bool is_new_member = false;
        bool found = false;
        for (auto& m : current_session_.members) {
            if (m.user_id == uid) {
                found = true;
                if (m.member_data != mdata) {
                    m.member_data = mdata;
                    changed = true;
                }
                if (!sdata.empty() && m.static_data != sdata) {
                    m.static_data = sdata;
                    changed = true;
                }
                break;
            }
        }
        if (!found && static_cast<int32_t>(current_session_.members.size()) < current_session_.max_members) {
            current_session_.members.push_back({uid, mdata, sdata, false});
            changed = true;
            is_new_member = true;
            pros_log("[P2P] Peer %s joined our matchmaking session %s (mdata_len=%zu)", uid.c_str(), sid.c_str(), mdata.size());
        }
        if (changed) {
            current_session_.revision++;
            discovered_sessions_[sid] = current_session_;
            pending_events_.push_back({P2PEvent::SessionUpdated, is_new_member ? 1u /* JOIN */ : 0u /* NONE */, ""});
            broadcast_state_locked();
        }
    } else if (cmd == "SESSION_LEAVE" && fields.size() >= 4) {
        std::string sid = hex_decode(fields[2]);
        std::string uid = hex_decode(fields[3]);
        if (in_session_ && current_session_.session_id == sid && current_session_.leader_id == local_pros_id_) {
            auto old_sz = current_session_.members.size();
            current_session_.members.erase(
                std::remove_if(current_session_.members.begin(), current_session_.members.end(),
                               [&](const PeerMemberState& m) { return m.user_id == uid; }),
                current_session_.members.end());
            if (current_session_.members.size() != old_sz) {
                current_session_.revision++;
                discovered_sessions_[sid] = current_session_;
                pros_log("[P2P] Peer %s left our matchmaking session %s", uid.c_str(), sid.c_str());
                pending_events_.push_back({P2PEvent::SessionUpdated, 2u /* LEAVE */, ""});
                broadcast_state_locked();
            }
        }
    }
}

} // namespace pros_emu
