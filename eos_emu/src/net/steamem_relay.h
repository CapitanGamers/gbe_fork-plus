#ifndef STEAMEM_RELAY_H
#define STEAMEM_RELAY_H
#include <chrono>
#include <deque>
#include <map>
#include <set>
#include "platform/socket.h"
#include "net/peer_channel.h"

namespace eosr {
namespace steamem {
enum relay_type { challenge=1, registration=2, welcome=3, joined=4, left=5,
                  handshake=6, stream=7, datagram=8, ping=9 };
struct relay_message { u8 type; std::string peer; std::vector<u8> data; };
struct relay_config {
    platform::endpoint address;
    std::string key;
    bool only;
    bool udp;
    relay_config() : only(false),udp(true) {}
};
bool parse_endpoint(const std::string&, platform::endpoint&, u16 default_port=55789);
std::vector<u8> relay_pack(u8, const std::string&, const std::vector<u8>&);
bool relay_unpack(const std::vector<u8>&, relay_message&);
bool relay_flush(platform::socket&, std::vector<u8>&);
bool relay_read(platform::socket&, std::vector<u8>&);
int relay_take(std::vector<u8>&, std::vector<u8>&);
bool relay_queue(std::vector<u8>&, const std::vector<u8>&);
bool relay_equal(const std::vector<u8>&, const std::vector<u8>&);
std::vector<u8> relay_mac(const std::string&, const std::string&, const std::vector<u8>&);
std::vector<u8> relay_auth(const std::string&, const std::vector<u8>&, const std::string&, const std::string&);
std::vector<u8> relay_udp(const std::vector<u8>& cookie, const std::vector<u8>& key, u64 sequence,
                          const std::vector<u8>& body);
bool relay_udp_open(const std::vector<u8>&, const std::vector<u8>& key, u64&, std::vector<u8>&);

class relay_client {
public:
    relay_client();
    void configure(const relay_config&, const std::string& room, const std::string& id);
    void stop();
    void tick();
    bool send(u8 type, const std::string& peer, const std::vector<u8>&);
    bool send_udp(const std::string& peer, const std::vector<u8>&);
    std::vector<relay_message> events();
    const std::set<std::string>& members() const { return members_; }
    bool ready() const { return ready_; }
    bool enabled() const { return config_.address.port != 0 && config_.key.size() >= 32; }
    std::size_t pending() const { return output_.size(); }
private:
    void disconnect();
    relay_config config_;
    std::string room_, id_;
    platform::socket tcp_, udp_;
    std::vector<u8> input_, output_, cookie_, udp_key_;
    std::vector<relay_message> events_;
    std::set<std::string> members_;
    replay_window udp_seen_;
    u64 udp_sequence_;
    bool connecting_, ready_;
    std::chrono::steady_clock::time_point retry_, started_, last_rx_, last_ping_;
};
int run_relay_server(const platform::endpoint&, const std::string& key);
} // namespace steamem
} // namespace eosr
#endif
