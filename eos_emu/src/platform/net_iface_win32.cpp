#include "platform/net_iface.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

namespace eosr {
namespace platform {

std::vector<u32> broadcast_addresses() {
    std::vector<u32> out;

    auto add_unique = [&](u32 addr) {
        if (addr == 0) {
            return;
        }
        for (std::size_t i = 0; i < out.size(); i++) {
            if (out[i] == addr) {
                return;
            }
        }
        out.push_back(addr);
    };

    // 1. GetIpAddrTable enumerates ALL active IPv4 interfaces on Windows 10/11, including Wintun /
    //    WireGuard / PacketRaft-LanRoom / RadminVPN / Tailscale virtual adapters that legacy
    //    GetAdaptersInfo omits.
    {
        ULONG ip_size = 16384;
        std::vector<u8> ip_buf(ip_size);
        MIB_IPADDRTABLE* table = reinterpret_cast<MIB_IPADDRTABLE*>(ip_buf.data());
        if (GetIpAddrTable(table, &ip_size, FALSE) == ERROR_INSUFFICIENT_BUFFER && ip_size > 0) {
            ip_buf.resize(ip_size);
            table = reinterpret_cast<MIB_IPADDRTABLE*>(ip_buf.data());
        }
        if (GetIpAddrTable(table, &ip_size, FALSE) == NO_ERROR) {
            for (DWORD i = 0; i < table->dwNumEntries; i++) {
                const u32 ip = ntohl(table->table[i].dwAddr);
                const u32 mask = ntohl(table->table[i].dwMask);
                if (ip == 0 || ip == INADDR_NONE || mask == 0) {
                    continue;
                }
                if ((ip >> 24) == 127) {
                    continue;
                }
                add_unique(ip | ~mask);
            }
        }
    }

    // 2. Also query GetAdaptersInfo for any secondary multi-homed adapter addresses.
    ULONG size = 0;
    if (GetAdaptersInfo(0, &size) == ERROR_BUFFER_OVERFLOW && size > 0) {
        std::vector<u8> storage(size);
        IP_ADAPTER_INFO* adapters = reinterpret_cast<IP_ADAPTER_INFO*>(storage.data());
        if (GetAdaptersInfo(adapters, &size) == NO_ERROR) {
            for (IP_ADAPTER_INFO* adapter = adapters; adapter != 0; adapter = adapter->Next) {
                for (IP_ADDR_STRING* address = &adapter->IpAddressList; address != 0;
                     address = address->Next) {
                    const u32 ip = ntohl(inet_addr(address->IpAddress.String));
                    const u32 mask = ntohl(inet_addr(address->IpMask.String));
                    if (ip == 0 || ip == INADDR_NONE || mask == 0 || (ip >> 24) == 127) {
                        continue;
                    }
                    add_unique(ip | ~mask);
                }
            }
        }
    }

    // 3. Limited broadcast (255.255.255.255) + loopback (127.0.0.1) for same-machine instances.
    add_unique(0xffffffffu);
    add_unique(0x7f000001u);
    return out;
}

} // namespace platform
} // namespace eosr
