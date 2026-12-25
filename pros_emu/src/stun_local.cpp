#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "stun_local.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace pros_emu {

namespace {

std::mutex g_log_mtx;
bool g_log_init = false;
std::wstring g_log_path;

std::mutex g_peer_hint_mtx;
std::vector<uint32_t> g_peer_ip_hints_host;
std::vector<uint32_t> g_live_peer_ips_host;

bool is_private_or_vpn_ipv4(uint32_t ip) {
    uint8_t b0 = static_cast<uint8_t>((ip >> 24) & 0xFFu);
    uint8_t b1 = static_cast<uint8_t>((ip >> 16) & 0xFFu);
    if (b0 == 10) return true;
    if (b0 == 192 && b1 == 168) return true;
    if (b0 == 172 && b1 >= 16 && b1 <= 31) return true;
    if (b0 == 100 && b1 >= 64 && b1 <= 127) return true; // Tailscale / CGNAT
    if (b0 == 25 || b0 == 26) return true;               // Hamachi / RadminVPN
    return false;
}

std::string wide_to_lower_ascii(const wchar_t* ws) {
    std::string out;
    if (!ws) return out;
    for (const wchar_t* p = ws; *p; ++p) {
        unsigned int ch = static_cast<unsigned int>(*p);
        if (ch < 128) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool contains_any_token(const std::string& hay, std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
        if (n && *n && hay.find(n) != std::string::npos) return true;
    }
    return false;
}

void init_log_path_locked() {
    if (g_log_init) return;
    g_log_init = true;

    wchar_t env_buf[16] = {};
    DWORD env_len = GetEnvironmentVariableW(L"PROS_EMU_LOG", env_buf, 16);
    bool force_Disable = (env_len > 0 && wcscmp(env_buf, L"0") == 0);
    if (force_Disable) return;

    wchar_t mod_path[MAX_PATH] = {};
    HMODULE self_mod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&init_log_path_locked), &self_mod);
    if (GetModuleFileNameW(self_mod, mod_path, MAX_PATH) > 0) {
        std::wstring p(mod_path);
        size_t slash = p.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            g_log_path = p.substr(0, slash + 1) + L"pros_emu.log";
        }
    }
}

// IEEE 802.3 CRC-32 helper
[[maybe_unused]] uint32_t crc32_ieee(const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int j = 0; j < 8; ++j) {
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
        init = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

// Compact SHA-1 + HMAC-SHA1 for RFC 5389 MESSAGE-INTEGRITY (0x0008)
struct Sha1Ctx {
    uint32_t state[5];
    uint64_t count;
    uint8_t buffer[64];
};

inline uint32_t rol32(uint32_t v, int bits) {
    return (v << bits) | (v >> (32 - bits));
}

void sha1_transform(uint32_t state[5], const uint8_t block[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
        w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
               (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
               (static_cast<uint32_t>(block[i * 4 + 3]));
    }
    for (int i = 16; i < 80; ++i) {
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        uint32_t temp = rol32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol32(b, 30);
        b = a;
        a = temp;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

void sha1_init(Sha1Ctx* ctx) {
    ctx->state[0] = 0x67452301u;
    ctx->state[1] = 0xEFCDAB89u;
    ctx->state[2] = 0x98BADCFEu;
    ctx->state[3] = 0x10325476u;
    ctx->state[4] = 0xC3D2E1F0u;
    ctx->count = 0;
}

void sha1_update(Sha1Ctx* ctx, const uint8_t* data, size_t len) {
    size_t idx = static_cast<size_t>((ctx->count >> 3) & 63u);
    ctx->count += static_cast<uint64_t>(len) << 3;
    size_t i = 0;
    if (idx > 0) {
        size_t take = std::min<size_t>(64 - idx, len);
        std::memcpy(ctx->buffer + idx, data, take);
        idx += take;
        i += take;
        if (idx == 64) {
            sha1_transform(ctx->state, ctx->buffer);
        }
    }
    for (; i + 64 <= len; i += 64) {
        sha1_transform(ctx->state, data + i);
    }
    if (i < len) {
        std::memcpy(ctx->buffer, data + i, len - i);
    }
}

void sha1_final(Sha1Ctx* ctx, uint8_t digest[20]) {
    uint8_t bits[8];
    for (int i = 0; i < 8; ++i) {
        bits[i] = static_cast<uint8_t>((ctx->count >> ((7 - i) * 8)) & 0xFFu);
    }
    uint8_t pad0 = 0x80;
    sha1_update(ctx, &pad0, 1);
    uint8_t zero = 0x00;
    while (((ctx->count >> 3) & 63u) != 56u) {
        sha1_update(ctx, &zero, 1);
    }
    sha1_update(ctx, bits, 8);
    for (int i = 0; i < 5; ++i) {
        digest[i * 4] = static_cast<uint8_t>((ctx->state[i] >> 24) & 0xFFu);
        digest[i * 4 + 1] = static_cast<uint8_t>((ctx->state[i] >> 16) & 0xFFu);
        digest[i * 4 + 2] = static_cast<uint8_t>((ctx->state[i] >> 8) & 0xFFu);
        digest[i * 4 + 3] = static_cast<uint8_t>(ctx->state[i] & 0xFFu);
    }
}

void hmac_sha1(const uint8_t* key, size_t key_len, const uint8_t* data, size_t data_len, uint8_t out[20]) {
    uint8_t k_block[64] = {};
    if (key_len > 64) {
        Sha1Ctx kctx;
        sha1_init(&kctx);
        sha1_update(&kctx, key, key_len);
        sha1_final(&kctx, k_block);
    } else {
        std::memcpy(k_block, key, key_len);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = k_block[i] ^ 0x36u;
        opad[i] = k_block[i] ^ 0x5Cu;
    }
    uint8_t inner[20];
    Sha1Ctx ictx;
    sha1_init(&ictx);
    sha1_update(&ictx, ipad, 64);
    sha1_update(&ictx, data, data_len);
    sha1_final(&ictx, inner);

    Sha1Ctx octx;
    sha1_init(&octx);
    sha1_update(&octx, opad, 64);
    sha1_update(&octx, inner, 20);
    sha1_final(&octx, out);
}

// Compact RFC-1321 MD5 for RFC-5389 long-term credential key = MD5(username ":" realm ":" password)
void md5_digest(const uint8_t* data, size_t len, uint8_t out[16]) {
    static const uint32_t kS[64] = {
        7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
        5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
        4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
        6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
    };
    static const uint32_t kK[64] = {
        0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
        0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
        0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
        0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
        0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
        0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
        0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
        0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u
    };
    std::vector<uint8_t> msg(data, data + len);
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) msg.push_back(0x00u);
    uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
    for (int i = 0; i < 8; ++i) {
        msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu));
    }

    uint32_t a0 = 0x67452301u, b0 = 0xefcdab89u, c0 = 0x98badcfeu, d0 = 0x10325476u;
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t m[16];
        for (int i = 0; i < 16; ++i) {
            m[i] = static_cast<uint32_t>(msg[off + i * 4]) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 1]) << 8) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 2]) << 16) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 3]) << 24);
        }
        uint32_t a = a0, b = b0, c = c0, d = d0;
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t f, g;
            if (i < 16) { f = (b & c) | ((~b) & d); g = i; }
            else if (i < 32) { f = (d & b) | ((~d) & c); g = (5 * i + 1) & 15u; }
            else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15u; }
            else { f = c ^ (b | (~d)); g = (7 * i) & 15u; }
            uint32_t tmp = d;
            d = c;
            c = b;
            b = b + rol32(a + f + kK[i] + m[g], static_cast<int>(kS[i]));
            a = tmp;
        }
        a0 += a; b0 += b; c0 += c; d0 += d;
    }
    uint32_t st[4] = {a0, b0, c0, d0};
    for (int i = 0; i < 4; ++i) {
        out[i * 4]     = static_cast<uint8_t>(st[i] & 0xFFu);
        out[i * 4 + 1] = static_cast<uint8_t>((st[i] >> 8) & 0xFFu);
        out[i * 4 + 2] = static_cast<uint8_t>((st[i] >> 16) & 0xFFu);
        out[i * 4 + 3] = static_cast<uint8_t>((st[i] >> 24) & 0xFFu);
    }
}

inline void write_u16_be(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
}

inline void write_u32_be(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
}

inline uint16_t read_u16_be(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint32_t read_u32_be(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

void append_mapped_addr_attr(std::vector<uint8_t>& pkt, uint16_t attr_type, uint32_t ip_host, uint16_t port_host) {
    write_u16_be(pkt, attr_type);
    write_u16_be(pkt, 8);
    pkt.push_back(0x00);
    pkt.push_back(0x01); // IPv4
    write_u16_be(pkt, port_host);
    write_u32_be(pkt, ip_host);
}

void append_xor_mapped_addr_attr(std::vector<uint8_t>& pkt, uint16_t attr_type, uint32_t ip_host, uint16_t port_host) {
    write_u16_be(pkt, attr_type);
    write_u16_be(pkt, 8);
    pkt.push_back(0x00);
    pkt.push_back(0x01); // IPv4
    write_u16_be(pkt, static_cast<uint16_t>(port_host ^ 0x2112u));
    write_u32_be(pkt, ip_host ^ 0x2112A442u);
}

// Winsock & IPHLPAPI IAT hook state
using FnGetAddrInfo = INT(WSAAPI*)(PCSTR, PCSTR, const ADDRINFOA*, PADDRINFOA*);
using FnGetAddrInfoW = INT(WSAAPI*)(PCWSTR, PCWSTR, const ADDRINFOW*, PADDRINFOW*);
using FnBind = int(WSAAPI*)(SOCKET, const sockaddr*, int);
using FnGetAdaptersInfo = ULONG(WINAPI*)(PIP_ADAPTER_INFO, PULONG);

FnGetAddrInfo g_real_getaddrinfo = nullptr;
FnGetAddrInfoW g_real_GetAddrInfoW = nullptr;
FnBind g_real_bind = nullptr;
FnGetAdaptersInfo g_real_GetAdaptersInfo = nullptr;

bool is_numeric_ip_literal(const char* s) {
    if (!s || !*s) return false;
    IN_ADDR a4{};
    if (inet_pton(AF_INET, s, &a4) == 1) return true;
    IN6_ADDR a6{};
    if (inet_pton(AF_INET6, s, &a6) == 1) return true;
    return false;
}

bool is_route_probe_host(const char* node, const ADDRINFOA* hints) {
    if (!node || !*node) return false;
    if (hints && hints->ai_socktype != 0 && hints->ai_socktype != SOCK_DGRAM) return false;
    if (_stricmp(node, "google.com") == 0 || _stricmp(node, "www.google.com") == 0) {
        return true;
    }
    return false;
}

bool should_redirect_stun_host(const char* node, const char* service) {
    if (!node || !*node) return false;
    if (is_numeric_ip_literal(node)) return false;

    std::string lower;
    lower.reserve(std::strlen(node));
    for (const char* p = node; *p; ++p) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
    }

    if (lower == "localhost") return false;

    if (lower.find("stun") != std::string::npos ||
        lower.find("turn") != std::string::npos ||
        lower.find("hydrapi") != std::string::npos ||
        lower.find("pros.saber") != std::string::npos ||
        lower.find("hydra.saber") != std::string::npos ||
        lower.find("focus-home") != std::string::npos ||
        lower.find("sabergames") != std::string::npos) {
        return true;
    }

    if (service && *service) {
        if (std::strcmp(service, "3478") == 0 ||
            std::strcmp(service, "5349") == 0 ||
            std::strcmp(service, "19302") == 0) {
            return true;
        }
    }
    return false;
}

INT WSAAPI hooked_getaddrinfo(PCSTR pNodeName, PCSTR pServiceName,
                              const ADDRINFOA* pHints, PADDRINFOA* ppResult) {
    FnGetAddrInfo real_fn = g_real_getaddrinfo ? g_real_getaddrinfo : &::getaddrinfo;
    uint16_t local_port = LocalStunServer::instance().primary_port();

    // SnowRunner netREDSTONE local-IP discovery probes UDP route to "ipv4://google.com:80" via getsockname().
    // Redirecting UDP route probes to a target IP inside our active Gaming VPN / peer subnet makes
    // getsockname() natively pick the Gaming VPN / LAN peer interface instead of the home internet router!
    if (is_route_probe_host(pNodeName, pHints)) {
        std::string probe_ip = LocalStunServer::detect_best_route_probe_target_ipv4_string();
        if (!probe_ip.empty() && probe_ip != "127.0.0.1") {
            const char* svc = (pServiceName && *pServiceName) ? pServiceName : nullptr;
            ADDRINFOA patched_hints{};
            const ADDRINFOA* use_hints = pHints;
            if (pHints) {
                patched_hints = *pHints;
                patched_hints.ai_family = AF_INET;
                patched_hints.ai_flags &= ~AI_NUMERICHOST;
                use_hints = &patched_hints;
            }
            pros_log("[STUN] Redirecting UDP route probe getaddrinfo('%s') -> %s",
                     pNodeName, probe_ip.c_str());
            return real_fn(probe_ip.c_str(), svc, use_hints, ppResult);
        }
    }

    if (local_port != 0 && should_redirect_stun_host(pNodeName, pServiceName)) {
        char port_buf[16];
        std::snprintf(port_buf, sizeof(port_buf), "%u", static_cast<unsigned>(local_port));
        const char* use_svc = (pServiceName && *pServiceName) ? port_buf : port_buf;
        ADDRINFOA patched_hints{};
        const ADDRINFOA* use_hints = pHints;
        if (pHints) {
            patched_hints = *pHints;
            if (patched_hints.ai_family == AF_INET6) {
                patched_hints.ai_family = AF_INET;
            }
            patched_hints.ai_flags &= ~AI_NUMERICHOST;
            use_hints = &patched_hints;
        }
        // Always target 127.0.0.1 locally so STUN/TURN packets never fail Wintun self-hairpin or hit proxy TUNs;
        // LocalStunServer responds with XOR-MAPPED-ADDRESS = detect_best_lan_ipv4_host_order() (e.g. 10.88.x.x).
        pros_log("[STUN] Redirecting getaddrinfo('%s', '%s') -> 127.0.0.1:%s (mapped=%s)",
                 pNodeName ? pNodeName : "", pServiceName ? pServiceName : "",
                 use_svc, LocalStunServer::detect_best_lan_ipv4_string().c_str());
        return real_fn("127.0.0.1", use_svc, use_hints, ppResult);
    }

    INT rc = real_fn(pNodeName, pServiceName, pHints, ppResult);
    if (rc != 0 && local_port != 0 && pNodeName && !is_numeric_ip_literal(pNodeName) &&
        pHints && pHints->ai_socktype == SOCK_DGRAM) {
        char port_buf[16];
        std::snprintf(port_buf, sizeof(port_buf), "%u", static_cast<unsigned>(local_port));
        pros_log("[STUN] Offline UDP DNS fallback getaddrinfo('%s', '%s') -> 127.0.0.1:%s",
                 pNodeName, pServiceName ? pServiceName : "", port_buf);
        return real_fn("127.0.0.1", port_buf, pHints, ppResult);
    }
    return rc;
}

INT WSAAPI hooked_GetAddrInfoW(PCWSTR pNodeName, PCWSTR pServiceName,
                               const ADDRINFOW* pHints, PADDRINFOW* ppResult) {
    FnGetAddrInfoW real_fn = g_real_GetAddrInfoW ? g_real_GetAddrInfoW : &::GetAddrInfoW;
    uint16_t local_port = LocalStunServer::instance().primary_port();

    if (local_port != 0 && pNodeName && *pNodeName) {
        char node_u8[256] = {};
        char svc_u8[64] = {};
        WideCharToMultiByte(CP_UTF8, 0, pNodeName, -1, node_u8, sizeof(node_u8) - 1, nullptr, nullptr);
        if (pServiceName) {
            WideCharToMultiByte(CP_UTF8, 0, pServiceName, -1, svc_u8, sizeof(svc_u8) - 1, nullptr, nullptr);
        }
        if (should_redirect_stun_host(node_u8, pServiceName ? svc_u8 : nullptr)) {
            wchar_t port_w[16] = {};
            _snwprintf_s(port_w, _TRUNCATE, L"%u", static_cast<unsigned>(local_port));
            ADDRINFOW patched_hints{};
            const ADDRINFOW* use_hints = pHints;
            if (pHints) {
                patched_hints = *pHints;
                if (patched_hints.ai_family == AF_INET6) {
                    patched_hints.ai_family = AF_INET;
                }
                patched_hints.ai_flags &= ~AI_NUMERICHOST;
                use_hints = &patched_hints;
            }
            pros_log("[STUN] Redirecting GetAddrInfoW('%s') -> 127.0.0.1:%u",
                     node_u8, static_cast<unsigned>(local_port));
            return real_fn(L"127.0.0.1", port_w, use_hints, ppResult);
        }
    }
    return real_fn(pNodeName, pServiceName, pHints, ppResult);
}

int WSAAPI hooked_bind(SOCKET s, const sockaddr* name, int namelen) {
    FnBind real_fn = g_real_bind ? g_real_bind : &::bind;
    if (name && namelen >= static_cast<int>(sizeof(sockaddr_in)) && name->sa_family == AF_INET) {
        int sock_type = 0;
        int optlen = sizeof(sock_type);
        if (::getsockopt(s, SOL_SOCKET, SO_TYPE, reinterpret_cast<char*>(&sock_type), &optlen) == 0 &&
            sock_type == SOCK_DGRAM) {
            const auto* sin = reinterpret_cast<const sockaddr_in*>(name);
            uint32_t ip_host = ntohl(sin->sin_addr.s_addr);
            if (ip_host != 0 && ((ip_host >> 24) & 0xFFu) != 127) {
                sockaddr_in any_addr = *sin;
                any_addr.sin_addr.s_addr = htonl(INADDR_ANY);
                int rc = real_fn(s, reinterpret_cast<const sockaddr*>(&any_addr), sizeof(any_addr));
                static int s_bind_logs = 0;
                if (++s_bind_logs <= 8) {
                    uint16_t bound_p = ntohs(any_addr.sin_port);
                    sockaddr_in actual{};
                    int alen = sizeof(actual);
                    if (::getsockname(s, reinterpret_cast<sockaddr*>(&actual), &alen) == 0) {
                        bound_p = ntohs(actual.sin_port);
                    }
                    pros_log("[STUN] Widened UDP socket bind(%u.%u.%u.%u:%u) -> 0.0.0.0:%u (rc=%d)",
                             (ip_host >> 24) & 0xFFu, (ip_host >> 16) & 0xFFu,
                             (ip_host >> 8) & 0xFFu, ip_host & 0xFFu,
                             static_cast<unsigned>(ntohs(sin->sin_port)),
                             static_cast<unsigned>(bound_p), rc);
                }
                return rc;
            }
        }
    }
    return real_fn(s, name, namelen);
}

ULONG WINAPI hooked_GetAdaptersInfo(PIP_ADAPTER_INFO pAdapterInfo, PULONG pOutBufLen) {
    FnGetAdaptersInfo real_fn = g_real_GetAdaptersInfo ? g_real_GetAdaptersInfo : &::GetAdaptersInfo;
    if (!pOutBufLen) return ERROR_INVALID_PARAMETER;

    uint32_t best_ip = LocalStunServer::detect_best_lan_ipv4_host_order();
    if (best_ip == 0 || ((best_ip >> 24) & 0xFFu) == 127) {
        return real_fn(pAdapterInfo, pOutBufLen);
    }

    ULONG real_needed = 0;
    ULONG qrc = real_fn(nullptr, &real_needed);
    if (qrc == ERROR_NO_DATA) {
        real_needed = 0;
    }

    const ULONG extra = static_cast<ULONG>(sizeof(IP_ADAPTER_INFO));
    const ULONG total_needed = real_needed + extra;
    if (!pAdapterInfo || *pOutBufLen < total_needed) {
        *pOutBufLen = total_needed;
        return ERROR_BUFFER_OVERFLOW;
    }

    std::string best_ip_str = LocalStunServer::detect_best_lan_ipv4_string();
    uint32_t gw_ip = (best_ip & 0xFFFFFF00u) | (((best_ip & 0xFFu) == 1u) ? 254u : 1u);
    char gw_str[32];
    std::snprintf(gw_str, sizeof(gw_str), "%u.%u.%u.%u",
                  (gw_ip >> 24) & 0xFFu, (gw_ip >> 16) & 0xFFu, (gw_ip >> 8) & 0xFFu, gw_ip & 0xFFu);

    // Prepend synthetic Ethernet entry for our best Gaming VPN / peer-matched IP with a non-zero gateway
    // so SnowRunner's 0x140EF88C0 (which skips adapters whose Gateway is "" or "0.0.0.0") ALWAYS accepts it!
    std::memset(&pAdapterInfo[0], 0, sizeof(IP_ADAPTER_INFO));
    strcpy_s(pAdapterInfo[0].AdapterName, "{PROS-VPN-LAN-PREFERRED-ADAPTER}");
    strcpy_s(pAdapterInfo[0].Description, "PROS Gaming LAN/VPN Preferred Interface");
    pAdapterInfo[0].AddressLength = 6;
    pAdapterInfo[0].Address[0] = 0x02;
    pAdapterInfo[0].Address[1] = 0x50;
    pAdapterInfo[0].Address[2] = static_cast<BYTE>((best_ip >> 24) & 0xFFu);
    pAdapterInfo[0].Address[3] = static_cast<BYTE>((best_ip >> 16) & 0xFFu);
    pAdapterInfo[0].Address[4] = static_cast<BYTE>((best_ip >> 8) & 0xFFu);
    pAdapterInfo[0].Address[5] = static_cast<BYTE>(best_ip & 0xFFu);
    pAdapterInfo[0].Index = 1;
    pAdapterInfo[0].Type = MIB_IF_TYPE_ETHERNET;
    strcpy_s(pAdapterInfo[0].IpAddressList.IpAddress.String, best_ip_str.c_str());
    strcpy_s(pAdapterInfo[0].IpAddressList.IpMask.String,
             (((best_ip >> 24) & 0xFFu) == 10) ? "255.255.0.0" : "255.255.255.0");
    strcpy_s(pAdapterInfo[0].GatewayList.IpAddress.String, gw_str);
    strcpy_s(pAdapterInfo[0].GatewayList.IpMask.String, "255.255.255.255");

    if (real_needed > 0) {
        ULONG rem = *pOutBufLen - extra;
        if (real_fn(&pAdapterInfo[1], &rem) == NO_ERROR) {
            pAdapterInfo[0].Next = &pAdapterInfo[1];
            for (PIP_ADAPTER_INFO cur = &pAdapterInfo[1]; cur != nullptr; cur = cur->Next) {
                // Suppress non-preferred adapters (e.g. home router 192.168.x.x or happ-xray TUN)
                // so SnowRunner's single customServerAddress & member addresses advertise best_ip_str!
                strcpy_s(cur->GatewayList.IpAddress.String, "0.0.0.0");
            }
        }
    }

    static int s_adap_logs = 0;
    if (++s_adap_logs <= 5) {
        pros_log("[STUN] GetAdaptersInfo injected preferred LAN/VPN IP %s (gw=%s)",
                 best_ip_str.c_str(), gw_str);
    }
    return NO_ERROR;
}

bool patch_module_iat(HMODULE mod, const char* dll_name, const char* func_name, uint16_t ordinal_fallback,
                      void* new_fn, void** out_old_fn) {
    if (!mod) return false;
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) return false;

    auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; imp->Name != 0; ++imp) {
        const char* mod_name = reinterpret_cast<const char*>(base + imp->Name);
        if (_stricmp(mod_name, dll_name) != 0) continue;

        auto* orig_thunk = imp->OriginalFirstThunk
            ? reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk)
            : nullptr;
        auto* iat_thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        if (!orig_thunk) continue;

        for (; orig_thunk->u1.AddressOfData != 0; ++orig_thunk, ++iat_thunk) {
            bool match = false;
            if (IMAGE_SNAP_BY_ORDINAL(orig_thunk->u1.Ordinal)) {
                if (ordinal_fallback != 0 && IMAGE_ORDINAL(orig_thunk->u1.Ordinal) == ordinal_fallback) {
                    match = true;
                }
            } else if (func_name) {
                auto* by_name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + orig_thunk->u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<const char*>(by_name->Name), func_name) == 0) {
                    match = true;
                }
            }
            if (match) {
                DWORD old_prot = 0;
                if (VirtualProtect(&iat_thunk->u1.Function, sizeof(ULONG_PTR), PAGE_READWRITE, &old_prot)) {
                    void* prev = reinterpret_cast<void*>(iat_thunk->u1.Function);
                    if (prev != new_fn && out_old_fn && *out_old_fn == nullptr) {
                        *out_old_fn = prev;
                    }
                    iat_thunk->u1.Function = reinterpret_cast<ULONG_PTR>(new_fn);
                    VirtualProtect(&iat_thunk->u1.Function, sizeof(ULONG_PTR), old_prot, &old_prot);
                    return true;
                }
            }
        }
    }
    return false;
}

} // namespace

void pros_log(const char* fmt, ...) {
    std::lock_guard<std::mutex> lk(g_log_mtx);
    init_log_path_locked();
    if (g_log_path.empty()) return;

    FILE* f = _wfopen(g_log_path.c_str(), L"ab");
    if (!f) return;

    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::fprintf(f, "[%02u:%02u:%02u.%03u] ",
                 static_cast<unsigned>(st.wHour),
                 static_cast<unsigned>(st.wMinute),
                 static_cast<unsigned>(st.wSecond),
                 static_cast<unsigned>(st.wMilliseconds));

    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(f, fmt, ap);
    va_end(ap);
    std::fprintf(f, "\r\n");
    std::fclose(f);
}

LocalStunServer& LocalStunServer::instance() {
    static LocalStunServer inst;
    return inst;
}

LocalStunServer::~LocalStunServer() {
    stop();
}

void LocalStunServer::add_peer_ipv4_hint(uint32_t peer_ip_host_order, bool is_live_traffic) {
    uint8_t b0 = static_cast<uint8_t>((peer_ip_host_order >> 24) & 0xFFu);
    if (peer_ip_host_order == 0 || peer_ip_host_order == 0xFFFFFFFFu || b0 == 127) return;
    if (is_own_local_ipv4(peer_ip_host_order)) return;
    std::lock_guard<std::mutex> lk(g_peer_hint_mtx);
    if (std::find(g_peer_ip_hints_host.begin(), g_peer_ip_hints_host.end(), peer_ip_host_order) == g_peer_ip_hints_host.end()) {
        g_peer_ip_hints_host.push_back(peer_ip_host_order);
    }
    if (is_live_traffic &&
        std::find(g_live_peer_ips_host.begin(), g_live_peer_ips_host.end(), peer_ip_host_order) == g_live_peer_ips_host.end()) {
        g_live_peer_ips_host.push_back(peer_ip_host_order);
    }
}

bool LocalStunServer::is_own_local_ipv4(uint32_t ip_host_order) {
    if (((ip_host_order >> 24) & 0xFFu) == 127) return true;
    ULONG sz = 16384;
    std::vector<uint8_t> buf(sz);
    auto* table = reinterpret_cast<PMIB_IPADDRTABLE>(buf.data());
    if (GetIpAddrTable(table, &sz, FALSE) == ERROR_INSUFFICIENT_BUFFER) {
        buf.resize(sz);
        table = reinterpret_cast<PMIB_IPADDRTABLE>(buf.data());
    }
    if (GetIpAddrTable(table, &sz, FALSE) == NO_ERROR) {
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            if (ntohl(table->table[i].dwAddr) == ip_host_order) return true;
        }
    }
    return false;
}

uint32_t LocalStunServer::detect_best_lan_ipv4_host_order() {
    std::vector<uint32_t> peer_hints;
    std::vector<uint32_t> live_peers;
    {
        std::lock_guard<std::mutex> lk(g_peer_hint_mtx);
        peer_hints = g_peer_ip_hints_host;
        live_peers = g_live_peer_ips_host;
    }

    ULONG buf_len = 32768;
    std::vector<uint8_t> buf(buf_len);
    auto* addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG rc = GetAdaptersAddresses(AF_INET, flags, nullptr, addrs, &buf_len);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(buf_len);
        addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
        rc = GetAdaptersAddresses(AF_INET, flags, nullptr, addrs, &buf_len);
    }
    if (rc != NO_ERROR) {
        return 0x7F000001u;
    }

    uint32_t best_ip = 0;
    int best_score = -9999;

    for (auto* a = addrs; a != nullptr; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;

        std::string friendly = wide_to_lower_ascii(a->FriendlyName);
        std::string desc = wide_to_lower_ascii(a->Description);
        std::string combined = friendly + " " + desc;

        bool is_gaming_vpn = contains_any_token(combined, {
            "packetraft", "lanroom", "radmin", "zerotier", "tailscale",
            "hamachi", "logmein", "wireguard", "gameranger", "evolvehq", "parsec"
        });
        bool is_proxy_or_vm = !is_gaming_vpn && contains_any_token(combined, {
            "xray", "happ", "v2ray", "clash", "sing-box", "singbox", "nekoray",
            "hiddify", "outline", "wsl", "hyper-v", "vethernet", "docker",
            "vmware", "virtualbox", "npcap", "loopback"
        });

        for (auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
            if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
            auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
            uint32_t ip = ntohl(sin->sin_addr.s_addr);
            uint8_t b0 = static_cast<uint8_t>((ip >> 24) & 0xFFu);
            uint8_t b1 = static_cast<uint8_t>((ip >> 16) & 0xFFu);

            if (b0 == 127 || b0 == 0) continue;
            if (b0 == 169 && b1 == 254) continue; // skip APIPA link-local

            uint8_t prefix = u->OnLinkPrefixLength;
            uint32_t mask = (prefix == 0) ? 0u : (prefix >= 32 ? 0xFFFFFFFFu : (~0u << (32 - prefix)));

            int score = 10;
            // Common Gaming VPN & LAN ranges
            if (b0 == 26 || b0 == 25) score = 90; // RadminVPN / Hamachi
            else if (b0 == 100 && b1 >= 64 && b1 <= 127) score = 85; // Tailscale CGNAT
            else if (b0 == 192 && b1 == 168) score = 50;
            else if (b0 == 10) score = 48;
            else if (b0 == 172 && b1 >= 16 && b1 <= 31) score = 44;

            if (is_gaming_vpn) {
                score += 180;
            }
            if (is_proxy_or_vm) {
                score -= 150;
            }
            if (a->FirstGatewayAddress != nullptr && !is_gaming_vpn) {
                score += 5;
            }

            // Highest priority: interface sits on the exact same IPv4 subnet (or /32 VPN route) as a live or configured peer!
            if (!is_proxy_or_vm) {
                auto matches_peer = [&](uint32_t hint_ip) -> bool {
                    if (hint_ip == ip) return false;
                    if (mask != 0 && mask != 0xFFFFFFFFu && (ip & mask) == (hint_ip & mask)) {
                        return true;
                    }
                    if (is_private_or_vpn_ipv4(hint_ip) && a->FirstGatewayAddress == nullptr) {
                        DWORD best_if = 0;
                        if (GetBestInterface(htonl(hint_ip), &best_if) == NO_ERROR && best_if == a->IfIndex) {
                            return true;
                        }
                    }
                    return false;
                };

                for (uint32_t live_ip : live_peers) {
                    if (matches_peer(live_ip)) {
                        score += 2500;
                        break;
                    }
                }
                for (uint32_t hint_ip : peer_hints) {
                    if (matches_peer(hint_ip)) {
                        score += 1000;
                        break;
                    }
                }
            }

            if (score > best_score) {
                best_score = score;
                best_ip = ip;
            }
        }
    }

    return best_ip != 0 ? best_ip : 0x7F000001u;
}

std::string LocalStunServer::detect_best_lan_ipv4_string() {
    uint32_t ip = detect_best_lan_ipv4_host_order();
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                  (ip >> 24) & 0xFFu, (ip >> 16) & 0xFFu, (ip >> 8) & 0xFFu, ip & 0xFFu);
    return buf;
}

std::string LocalStunServer::detect_best_route_probe_target_ipv4_string() {
    uint32_t best_ip = detect_best_lan_ipv4_host_order();
    if (best_ip == 0 || ((best_ip >> 24) & 0xFFu) == 127) return "127.0.0.1";

    uint32_t target_ip = 0;
    {
        std::lock_guard<std::mutex> lk(g_peer_hint_mtx);
        for (uint32_t p : g_live_peer_ips_host) {
            if (((p >> 16) & 0xFFFFu) == ((best_ip >> 16) & 0xFFFFu) && p != best_ip) {
                target_ip = p;
                break;
            }
        }
        if (target_ip == 0) {
            for (uint32_t p : g_peer_ip_hints_host) {
                if (((p >> 16) & 0xFFFFu) == ((best_ip >> 16) & 0xFFFFu) && p != best_ip) {
                    target_ip = p;
                    break;
                }
            }
        }
    }
    if (target_ip == 0) {
        target_ip = (best_ip & 0xFFFFFF00u) | (((best_ip & 0xFFu) == 2u) ? 1u : 2u);
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                  (target_ip >> 24) & 0xFFu, (target_ip >> 16) & 0xFFu,
                  (target_ip >> 8) & 0xFFu, target_ip & 0xFFu);
    return buf;
}

static uintptr_t bind_local_udp(uint16_t* out_port, bool bind_any = false, uint16_t preferred_port = 0) {
    SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return ~static_cast<uintptr_t>(0);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = bind_any ? htonl(INADDR_ANY) : htonl(INADDR_LOOPBACK);
    if (preferred_port != 0) {
        addr.sin_port = htons(preferred_port);
        if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
            if (out_port) *out_port = preferred_port;
            return static_cast<uintptr_t>(s);
        }
    }
    addr.sin_port = 0;
    if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::closesocket(s);
        return ~static_cast<uintptr_t>(0);
    }
    int namelen = sizeof(addr);
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &namelen) == 0 && out_port) {
        *out_port = ntohs(addr.sin_port);
    }
    return static_cast<uintptr_t>(s);
}

bool LocalStunServer::start() {
    if (running_) return true;

    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    // Bind standard STUN/TURN UDP ports 3478, 3479, and 19302 so getaddrinfo("stun.hydrapi.net", NULL)
    // callers that set sin_port = 3478 or 19302 hit our local STUN server on 127.0.0.1 in <1ms!
    sock1_ = bind_local_udp(&port1_, true, 3478);
    sock2_ = bind_local_udp(&port2_, true, 3479);
    sock3_ = bind_local_udp(&port3_, true, 19302);
    uint16_t relay_port = 0;
    relay_sock_ = bind_local_udp(&relay_port, true, 0);

    if (sock1_ == ~static_cast<uintptr_t>(0) || sock2_ == ~static_cast<uintptr_t>(0)) {
        stop();
        return false;
    }

    running_ = true;
    thread_handle_ = CreateThread(
        nullptr, 0,
        [](LPVOID param) -> DWORD {
            static_cast<LocalStunServer*>(param)->worker_loop();
            return 0;
        },
        this, 0, nullptr);

    pros_log("[STUN] Local RFC-5389 STUN/TURN responder active on 127.0.0.1:%u (alt:%u, g:%u), best LAN/VPN IP=%s",
             static_cast<unsigned>(port1_), static_cast<unsigned>(port2_), static_cast<unsigned>(port3_),
             detect_best_lan_ipv4_string().c_str());
    return true;
}

void LocalStunServer::stop() {
    running_ = false;
    if (sock1_ != ~static_cast<uintptr_t>(0)) {
        ::closesocket(static_cast<SOCKET>(sock1_));
        sock1_ = ~static_cast<uintptr_t>(0);
    }
    if (sock2_ != ~static_cast<uintptr_t>(0)) {
        ::closesocket(static_cast<SOCKET>(sock2_));
        sock2_ = ~static_cast<uintptr_t>(0);
    }
    if (sock3_ != ~static_cast<uintptr_t>(0)) {
        ::closesocket(static_cast<SOCKET>(sock3_));
        sock3_ = ~static_cast<uintptr_t>(0);
    }
    if (relay_sock_ != ~static_cast<uintptr_t>(0)) {
        ::closesocket(static_cast<SOCKET>(relay_sock_));
        relay_sock_ = ~static_cast<uintptr_t>(0);
    }
    if (thread_handle_) {
        WaitForSingleObject(static_cast<HANDLE>(thread_handle_), 500);
        CloseHandle(static_cast<HANDLE>(thread_handle_));
        thread_handle_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lk(turn_mtx_);
        turn_client_ip_be_ = 0;
        turn_client_port_be_ = 0;
        channel_to_peer_.clear();
        peer_to_channel_.clear();
        permitted_peer_ips_be_.clear();
    }
}

void LocalStunServer::install_winsock_iat_hooks() {
    if (hooks_installed_) return;
    HMODULE main_exe = GetModuleHandleW(nullptr);
    bool h1 = patch_module_iat(main_exe, "WS2_32.dll", "getaddrinfo", 0,
                               reinterpret_cast<void*>(&hooked_getaddrinfo),
                               reinterpret_cast<void**>(&g_real_getaddrinfo));
    bool h2 = patch_module_iat(main_exe, "WS2_32.dll", "GetAddrInfoW", 0,
                               reinterpret_cast<void*>(&hooked_GetAddrInfoW),
                               reinterpret_cast<void**>(&g_real_GetAddrInfoW));
    bool h3 = patch_module_iat(main_exe, "WS2_32.dll", "bind", 2,
                               reinterpret_cast<void*>(&hooked_bind),
                               reinterpret_cast<void**>(&g_real_bind));
    bool h4 = patch_module_iat(main_exe, "IPHLPAPI.DLL", "GetAdaptersInfo", 0,
                               reinterpret_cast<void*>(&hooked_GetAdaptersInfo),
                               reinterpret_cast<void**>(&g_real_GetAdaptersInfo));
    hooks_installed_ = (h1 || h2 || h3 || h4);
    pros_log("[STUN] IAT hooks: getaddrinfo=%d GetAddrInfoW=%d bind=%d GetAdaptersInfo=%d",
             h1 ? 1 : 0, h2 ? 1 : 0, h3 ? 1 : 0, h4 ? 1 : 0);
}

void LocalStunServer::worker_loop() {
    uint8_t buf[2048];
    while (running_) {
        fd_set rfds;
        FD_ZERO(&rfds);
        SOCKET s1 = static_cast<SOCKET>(sock1_);
        SOCKET s2 = static_cast<SOCKET>(sock2_);
        SOCKET s3 = (sock3_ != ~static_cast<uintptr_t>(0)) ? static_cast<SOCKET>(sock3_) : INVALID_SOCKET;
        if (s1 == INVALID_SOCKET || s2 == INVALID_SOCKET) break;
        FD_SET(s1, &rfds);
        FD_SET(s2, &rfds);
        if (s3 != INVALID_SOCKET) FD_SET(s3, &rfds);

        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 100000; // 100 ms
        int n = ::select(0, &rfds, nullptr, nullptr, &tv);
        if (!running_) break;
        if (n <= 0) continue;

        auto drain = [&](SOCKET s, bool primary) {
            if (s == INVALID_SOCKET || !FD_ISSET(s, &rfds)) return;
            sockaddr_in from{};
            int from_len = sizeof(from);
            int r = ::recvfrom(s, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                               reinterpret_cast<sockaddr*>(&from), &from_len);
            if (r > 0) {
                handle_packet(static_cast<uintptr_t>(s), primary, buf, r,
                              from.sin_addr.s_addr, from.sin_port);
            }
        };
        drain(s1, true);
        drain(s2, false);
        drain(s3, false);
    }
}

void LocalStunServer::handle_packet(uintptr_t recv_sock, bool is_primary, const uint8_t* buf, int len,
                                    uint32_t from_ip_be, uint16_t from_port_be) {
    if (len <= 0) return;

    uint32_t cur_client_ip_be = 0;
    uint16_t cur_client_port_be = 0;
    {
        std::lock_guard<std::mutex> lk(turn_mtx_);
        cur_client_ip_be = turn_client_ip_be_;
        cur_client_port_be = turn_client_port_be_;
    }

    auto deliver_peer_to_turn_client = [&]() -> bool {
        if (!is_primary || cur_client_port_be == 0 || len <= 0) return false;
        if (from_ip_be == cur_client_ip_be && from_port_be == cur_client_port_be) return false;

        // 1. If peer endpoint is bound via RFC-5766 ChannelBind (0x0009), deliver as 4-byte ChannelData frame!
        uint16_t bound_ch = 0;
        {
            std::lock_guard<std::mutex> lk(turn_mtx_);
            auto cit = peer_to_channel_.find({from_ip_be, from_port_be});
            if (cit != peer_to_channel_.end()) {
                bound_ch = cit->second;
            }
        }
        if (bound_ch >= 0x4000u && bound_ch <= 0x7FFFu) {
            std::vector<uint8_t> ch_pkt;
            ch_pkt.reserve(4 + static_cast<size_t>(len));
            write_u16_be(ch_pkt, bound_ch);
            write_u16_be(ch_pkt, static_cast<uint16_t>(len));
            ch_pkt.insert(ch_pkt.end(), buf, buf + len);

            sockaddr_in cli_dst{};
            cli_dst.sin_family = AF_INET;
            cli_dst.sin_addr.s_addr = cur_client_ip_be;
            cli_dst.sin_port = cur_client_port_be;
            ::sendto(static_cast<SOCKET>(sock1_), reinterpret_cast<const char*>(ch_pkt.data()),
                     static_cast<int>(ch_pkt.size()), 0,
                     reinterpret_cast<const sockaddr*>(&cli_dst), sizeof(cli_dst));
            return true;
        }

        // 2. Otherwise deliver as RFC-5766 TURN Data Indication (0x0017) WITHOUT 0x8028 FINGERPRINT
        //    (SnowRunner.exe 0x140EC3EFB compares 0x8028 against raw CRC32 without ^ 0x5354554E,
        //    and 0x140EC3D8F accepts 0x0017 Data Indication cleanly with zero FINGERPRINT!)
        uint32_t peer_ip_host = ntohl(from_ip_be);
        uint16_t peer_port_host = ntohs(from_port_be);

        std::vector<uint8_t> ind;
        ind.reserve(static_cast<size_t>(len) + 48);
        write_u16_be(ind, 0x0017); // TURN Data Indication
        write_u16_be(ind, 0);      // placeholder length
        write_u32_be(ind, 0x2112A442u);
        uint32_t t0 = GetTickCount();
        write_u32_be(ind, t0);
        write_u32_be(ind, peer_ip_host);
        write_u32_be(ind, static_cast<uint32_t>(peer_port_host) ^ 0x5455524Eu);

        // XOR-PEER-ADDRESS (0x0012)
        append_xor_mapped_addr_attr(ind, 0x0012, peer_ip_host, peer_port_host);

        // DATA (0x0013)
        write_u16_be(ind, 0x0013);
        write_u16_be(ind, static_cast<uint16_t>(len));
        ind.insert(ind.end(), buf, buf + len);
        while ((ind.size() & 3u) != 0) {
            ind.push_back(0x00);
        }

        uint16_t final_body_len = static_cast<uint16_t>(ind.size() - 20);
        ind[2] = static_cast<uint8_t>((final_body_len >> 8) & 0xFFu);
        ind[3] = static_cast<uint8_t>(final_body_len & 0xFFu);

        sockaddr_in cli_dst{};
        cli_dst.sin_family = AF_INET;
        cli_dst.sin_addr.s_addr = cur_client_ip_be;
        cli_dst.sin_port = cur_client_port_be;
        ::sendto(static_cast<SOCKET>(sock1_), reinterpret_cast<const char*>(ind.data()),
                 static_cast<int>(ind.size()), 0, reinterpret_cast<const sockaddr*>(&cli_dst), sizeof(cli_dst));
        return true;
    };

    // Outbound RFC-5766 ChannelData (0x4000..0x7FFF) from our local TURN client -> forward raw UDP payload to bound peer!
    // Must NEVER fall through to raw UDP echo!
    if (len >= 4) {
        uint16_t maybe_ch = read_u16_be(buf);
        if (maybe_ch >= 0x4000u && maybe_ch <= 0x7FFFu) {
            uint16_t ch_data_len = read_u16_be(buf + 2);
            if (4 + static_cast<int>(ch_data_len) <= len) {
                std::pair<uint32_t, uint16_t> peer_ep{0, 0};
                bool found_ch = false;
                {
                    std::lock_guard<std::mutex> lk(turn_mtx_);
                    if (turn_client_port_be_ == 0 ||
                        (from_ip_be == turn_client_ip_be_ && from_port_be == turn_client_port_be_)) {
                        auto it = channel_to_peer_.find(maybe_ch);
                        if (it != channel_to_peer_.end()) {
                            peer_ep = it->second;
                            found_ch = true;
                        }
                    }
                }
                if (found_ch && peer_ep.first != 0 && peer_ep.second != 0 &&
                    sock1_ != ~static_cast<uintptr_t>(0)) {
                    sockaddr_in peer_dst{};
                    peer_dst.sin_family = AF_INET;
                    peer_dst.sin_addr.s_addr = peer_ep.first;
                    peer_dst.sin_port = peer_ep.second;
                    ::sendto(static_cast<SOCKET>(sock1_), reinterpret_cast<const char*>(buf + 4),
                             static_cast<int>(ch_data_len), 0,
                             reinterpret_cast<const sockaddr*>(&peer_dst), sizeof(peer_dst));
                    return;
                }
                // Even if channel isn't bound yet, never echo a ChannelData frame back to the sender!
                if (cur_client_port_be != 0 &&
                    from_ip_be == cur_client_ip_be && from_port_be == cur_client_port_be) {
                    return;
                }
            }
        }
    }

    // If packet arrives from a remote LAN/VPN peer IP (or bound/permitted peer) on primary relay port,
    // deliver it to our local TURN client via ChannelData or TURN Data Indication (0x0017).
    bool is_remote_peer = !is_own_local_ipv4(ntohl(from_ip_be));
    if (!is_remote_peer && is_primary && cur_client_port_be != 0 &&
        !(from_ip_be == cur_client_ip_be && from_port_be == cur_client_port_be)) {
        std::lock_guard<std::mutex> lk(turn_mtx_);
        if (peer_to_channel_.find({from_ip_be, from_port_be}) != peer_to_channel_.end()) {
            is_remote_peer = true;
        }
    }
    if (is_remote_peer && cur_client_port_be != 0 && is_primary) {
        if (deliver_peer_to_turn_client()) return;
    }

    // Handle hydra5_udp_echo raw probe packets (or same-PC relay data) if non-STUN
    if (len < 20 || read_u32_be(buf + 4) != 0x2112A442u) {
        if (cur_client_port_be != 0 && is_primary && from_port_be != cur_client_port_be) {
            bool is_perm = false;
            {
                std::lock_guard<std::mutex> lk(turn_mtx_);
                is_perm = (std::find(permitted_peer_ips_be_.begin(), permitted_peer_ips_be_.end(), from_ip_be) !=
                           permitted_peer_ips_be_.end());
            }
            if (is_perm && deliver_peer_to_turn_client()) return;
        }
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_addr.s_addr = from_ip_be;
        dst.sin_port = from_port_be;
        ::sendto(static_cast<SOCKET>(recv_sock), reinterpret_cast<const char*>(buf), len, 0,
                 reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
        return;
    }

    uint16_t msg_type = read_u16_be(buf);
    uint16_t msg_len = read_u16_be(buf + 2);
    const uint8_t* tx_id = buf + 8;

    bool has_hmac_attr = false;
    int hmac_attr_pos = -1;
    uint8_t req_hmac[20] = {};
    std::string req_username;
    std::string req_realm;
    bool has_ice_attr = false;
    bool change_port = false;
    uint16_t req_channel_num = 0;
    std::vector<std::pair<uint32_t, uint16_t>> req_peer_addrs_host;
    const uint8_t* turn_data_ptr = nullptr;
    uint16_t turn_data_len = 0;

    int pos = 20;
    int limit = std::min<int>(len, 20 + static_cast<int>(msg_len));
    while (pos + 4 <= limit) {
        uint16_t atype = read_u16_be(buf + pos);
        uint16_t alen = read_u16_be(buf + pos + 2);
        const uint8_t* aval = buf + pos + 4;
        if (pos + 4 + alen > limit) break;

        if (atype == 0x0008 && alen == 20) { // MESSAGE-INTEGRITY
            has_hmac_attr = true;
            hmac_attr_pos = pos;
            std::memcpy(req_hmac, aval, 20);
        } else if (atype == 0x0006 && alen > 0) { // USERNAME
            req_username.assign(reinterpret_cast<const char*>(aval), alen);
        } else if (atype == 0x0014 && alen > 0) { // REALM
            req_realm.assign(reinterpret_cast<const char*>(aval), alen);
        } else if (atype == 0x000C && alen >= 2) { // CHANNEL-NUMBER
            req_channel_num = read_u16_be(aval);
        } else if (atype == 0x0024 || atype == 0x0025 || atype == 0x8029 || atype == 0x802A) {
            // PRIORITY / USE-CANDIDATE / ICE-CONTROLLED / ICE-CONTROLLING -> peer ICE check!
            has_ice_attr = true;
        } else if (atype == 0x0003 && alen >= 4) { // CHANGE-REQUEST
            uint32_t flags = read_u32_be(aval);
            if (flags & 0x02u) change_port = true;
        } else if (atype == 0x0012 && alen >= 8 && aval[1] == 0x01) { // XOR-PEER-ADDRESS
            uint16_t pport = static_cast<uint16_t>(read_u16_be(aval + 2) ^ 0x2112u);
            uint32_t pip = read_u32_be(aval + 4) ^ 0x2112A442u;
            req_peer_addrs_host.emplace_back(pip, pport);
        } else if (atype == 0x0013) { // DATA
            turn_data_ptr = aval;
            turn_data_len = alen;
        }
        int padded = (static_cast<int>(alen) + 3) & ~3;
        pos += 4 + padded;
    }

    // Same-PC multi-instance ICE check arriving on TURN relay port from another local process
    if (has_ice_attr && is_primary && cur_client_port_be != 0 && from_port_be != cur_client_port_be) {
        if (deliver_peer_to_turn_client()) return;
    }

    // TURN Send Indication (0x0016): forward raw UDP payload from primary relay socket (port1_) to peer over LAN/VPN
    if (msg_type == 0x0016) {
        {
            std::lock_guard<std::mutex> lk(turn_mtx_);
            turn_client_ip_be_ = from_ip_be;
            turn_client_port_be_ = from_port_be;
        }
        if (!req_peer_addrs_host.empty() && turn_data_ptr && sock1_ != ~static_cast<uintptr_t>(0)) {
            uint32_t pip = req_peer_addrs_host[0].first;
            uint16_t pport = req_peer_addrs_host[0].second;
            if (pip != 0 && pport != 0) {
                sockaddr_in peer_dst{};
                peer_dst.sin_family = AF_INET;
                peer_dst.sin_addr.s_addr = htonl(pip);
                peer_dst.sin_port = htons(pport);
                ::sendto(static_cast<SOCKET>(sock1_), reinterpret_cast<const char*>(turn_data_ptr),
                         turn_data_len, 0, reinterpret_cast<const sockaddr*>(&peer_dst), sizeof(peer_dst));
            }
        }
        return;
    }

    if (msg_type == 0x0003 || msg_type == 0x0004 || msg_type == 0x0008 || msg_type == 0x0009) {
        std::lock_guard<std::mutex> lk(turn_mtx_);
        turn_client_ip_be_ = from_ip_be;
        turn_client_port_be_ = from_port_be;
        if (msg_type == 0x0008 || msg_type == 0x0009) {
            for (const auto& ep : req_peer_addrs_host) {
                uint32_t pip_be = htonl(ep.first);
                if (pip_be != 0 &&
                    std::find(permitted_peer_ips_be_.begin(), permitted_peer_ips_be_.end(), pip_be) ==
                        permitted_peer_ips_be_.end()) {
                    permitted_peer_ips_be_.push_back(pip_be);
                }
            }
        }
        if (msg_type == 0x0009 && req_channel_num >= 0x4000u && req_channel_num <= 0x7FFFu &&
            !req_peer_addrs_host.empty()) {
            uint32_t pip_be = htonl(req_peer_addrs_host[0].first);
            uint16_t pport_be = htons(req_peer_addrs_host[0].second);
            if (pip_be != 0 && pport_be != 0) {
                channel_to_peer_[req_channel_num] = {pip_be, pport_be};
                peer_to_channel_[{pip_be, pport_be}] = req_channel_num;
                pros_log("[STUN] Bound TURN Channel 0x%04X <-> %u.%u.%u.%u:%u",
                         static_cast<unsigned>(req_channel_num),
                         (req_peer_addrs_host[0].first >> 24) & 0xFFu,
                         (req_peer_addrs_host[0].first >> 16) & 0xFFu,
                         (req_peer_addrs_host[0].first >> 8) & 0xFFu,
                         req_peer_addrs_host[0].first & 0xFFu,
                         static_cast<unsigned>(req_peer_addrs_host[0].second));
            }
        }
    }

    uint16_t resp_type = 0;
    if (msg_type == 0x0001) resp_type = 0x0101;      // Binding Request -> Success
    else if (msg_type == 0x0003) resp_type = 0x0103; // TURN Allocate -> Success
    else if (msg_type == 0x0004) resp_type = 0x0104; // TURN Refresh -> Success
    else if (msg_type == 0x0008) resp_type = 0x0108; // TURN CreatePermission -> Success
    else if (msg_type == 0x0009) resp_type = 0x0109; // TURN ChannelBind -> Success
    else return;

    uint32_t lan_ip_host = detect_best_lan_ipv4_host_order();
    uint16_t client_port_host = ntohs(from_port_be);
    uint16_t origin_port = is_primary ? port1_ : port2_;
    uint16_t other_port = is_primary ? port2_ : port1_;
    uintptr_t send_sock = recv_sock;
    if (change_port) {
        send_sock = is_primary ? sock2_ : sock1_;
        origin_port = is_primary ? port2_ : port1_;
    }

    std::vector<uint8_t> resp;
    resp.reserve(160);
    write_u16_be(resp, resp_type);
    write_u16_be(resp, 0); // placeholder length
    write_u32_be(resp, 0x2112A442u);
    resp.insert(resp.end(), tx_id, tx_id + 12);

    if (msg_type == 0x0001) {
        append_mapped_addr_attr(resp, 0x0001, lan_ip_host, client_port_host);       // MAPPED-ADDRESS
        append_xor_mapped_addr_attr(resp, 0x0020, lan_ip_host, client_port_host);   // XOR-MAPPED-ADDRESS
        append_mapped_addr_attr(resp, 0x802B, lan_ip_host, origin_port);            // RESPONSE-ORIGIN
        append_mapped_addr_attr(resp, 0x802C, lan_ip_host, other_port);             // OTHER-ADDRESS
        append_mapped_addr_attr(resp, 0x0005, lan_ip_host, other_port);             // CHANGED-ADDRESS
    } else if (msg_type == 0x0003) {
        append_xor_mapped_addr_attr(resp, 0x0016, lan_ip_host, port1_);             // XOR-RELAYED-ADDRESS
        append_xor_mapped_addr_attr(resp, 0x0020, lan_ip_host, client_port_host);   // XOR-MAPPED-ADDRESS
        write_u16_be(resp, 0x000D); // LIFETIME
        write_u16_be(resp, 4);
        write_u32_be(resp, 600);
    } else if (msg_type == 0x0004) {
        write_u16_be(resp, 0x000D); // LIFETIME
        write_u16_be(resp, 4);
        write_u32_be(resp, 600);
    }

    // Only sign responses when the client actually sent MESSAGE-INTEGRITY (0x0008), and auto-select
    // whichever key (long-term MD5(user:realm:pass) vs short-term raw pass) matches the client's request!
    if (has_hmac_attr && hmac_attr_pos >= 20) {
        const char* turn_pw = "pros_turn_pass";
        const std::string& use_user = req_username.empty() ? std::string("pros") : req_username;
        std::string lt_input = use_user + ":" + req_realm + ":" + turn_pw;
        uint8_t md5_key[16];
        md5_digest(reinterpret_cast<const uint8_t*>(lt_input.data()), lt_input.size(), md5_key);

        std::vector<uint8_t> req_prefix(buf, buf + hmac_attr_pos);
        uint16_t req_len_mi = static_cast<uint16_t>((hmac_attr_pos - 20) + 24);
        req_prefix[2] = static_cast<uint8_t>((req_len_mi >> 8) & 0xFFu);
        req_prefix[3] = static_cast<uint8_t>(req_len_mi & 0xFFu);

        uint8_t test_hmac[20];
        const uint8_t* chosen_key = md5_key;
        size_t chosen_key_len = 16;
        hmac_sha1(reinterpret_cast<const uint8_t*>(turn_pw), std::strlen(turn_pw),
                  req_prefix.data(), req_prefix.size(), test_hmac);
        if (std::memcmp(test_hmac, req_hmac, 20) == 0) {
            chosen_key = reinterpret_cast<const uint8_t*>(turn_pw);
            chosen_key_len = std::strlen(turn_pw);
        }

        uint16_t len_with_mi = static_cast<uint16_t>((resp.size() - 20) + 24);
        resp[2] = static_cast<uint8_t>((len_with_mi >> 8) & 0xFFu);
        resp[3] = static_cast<uint8_t>(len_with_mi & 0xFFu);

        uint8_t hmac[20];
        hmac_sha1(chosen_key, chosen_key_len, resp.data(), resp.size(), hmac);
        write_u16_be(resp, 0x0008);
        write_u16_be(resp, 20);
        resp.insert(resp.end(), hmac, hmac + 20);
    }

    // Omit optional 0x8028 FINGERPRINT so both SnowRunner's custom parser (which omits ^ 0x5354554E at 0x140EC3EFB)
    // and standard RFC-5389 clients accept the response on the first packet with zero retransmissions!
    uint16_t final_body_len = static_cast<uint16_t>(resp.size() - 20);
    resp[2] = static_cast<uint8_t>((final_body_len >> 8) & 0xFFu);
    resp[3] = static_cast<uint8_t>(final_body_len & 0xFFu);

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = from_ip_be;
    dst.sin_port = from_port_be;
    ::sendto(static_cast<SOCKET>(send_sock), reinterpret_cast<const char*>(resp.data()),
             static_cast<int>(resp.size()), 0, reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));

    static int s_stun_pkt_logs = 0;
    if (++s_stun_pkt_logs <= 24) {
        pros_log("[STUN] Answered msg=0x%04X -> resp=0x%04X mapped=%u.%u.%u.%u:%u (mi=%d)",
                 static_cast<unsigned>(msg_type), static_cast<unsigned>(resp_type),
                 (lan_ip_host >> 24) & 0xFFu, (lan_ip_host >> 16) & 0xFFu,
                 (lan_ip_host >> 8) & 0xFFu, lan_ip_host & 0xFFu,
                 static_cast<unsigned>(client_port_host), has_hmac_attr ? 1 : 0);
    }
}

} // namespace pros_emu
