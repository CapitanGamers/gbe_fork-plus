#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace pros_emu {

class LocalStunServer {
public:
    static LocalStunServer& instance();

    bool start();
    void stop();

    uint16_t primary_port() const { return port1_; }
    uint16_t secondary_port() const { return port2_; }

    // Best active LAN / VPN IPv4 address in host byte order (e.g. 0x0A583F9A = 10.88.63.154)
    static void add_peer_ipv4_hint(uint32_t peer_ip_host_order, bool is_live_traffic = false);
    static bool is_own_local_ipv4(uint32_t ip_host_order);
    static uint32_t detect_best_lan_ipv4_host_order();
    static std::string detect_best_lan_ipv4_string();
    static std::string detect_best_route_probe_target_ipv4_string();

    // Installs PE IAT hooks on the main executable for WS2_32 (getaddrinfo, GetAddrInfoW, bind)
    // and IPHLPAPI (GetAdaptersInfo) so offline STUN/TURN hostname checks resolve to 127.0.0.1
    // and Swarm UDP sockets advertise and accept Gaming VPN / LAN peer traffic.
    void install_winsock_iat_hooks();

private:
    LocalStunServer() = default;
    ~LocalStunServer();

    void worker_loop();
    void handle_packet(uintptr_t recv_sock, bool is_primary, const uint8_t* buf, int len,
                       uint32_t from_ip_be, uint16_t from_port_be);

    uintptr_t sock1_ = ~static_cast<uintptr_t>(0);
    uintptr_t sock2_ = ~static_cast<uintptr_t>(0);
    uintptr_t sock3_ = ~static_cast<uintptr_t>(0);
    uintptr_t relay_sock_ = ~static_cast<uintptr_t>(0);
    uint16_t port1_ = 0;
    uint16_t port2_ = 0;
    uint16_t port3_ = 0;
    uint32_t turn_client_ip_be_ = 0;
    uint16_t turn_client_port_be_ = 0;
    std::mutex turn_mtx_;
    std::map<uint16_t, std::pair<uint32_t, uint16_t>> channel_to_peer_; // channel (0x4000..0x7FFF) -> (ip_be, port_be)
    std::map<std::pair<uint32_t, uint16_t>, uint16_t> peer_to_channel_; // (ip_be, port_be) -> channel
    std::vector<uint32_t> permitted_peer_ips_be_;
    volatile bool running_ = false;
    void* thread_handle_ = nullptr;
    bool hooks_installed_ = false;
};

void pros_log(const char* fmt, ...);

} // namespace pros_emu
