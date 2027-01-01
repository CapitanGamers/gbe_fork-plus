#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace pros_emu {

struct PeerMemberState {
    std::string user_id;
    std::string member_data;
    std::string static_data;
    bool is_leader = false;
};

struct SharedPartyInfo {
    std::string party_id;
    std::string join_code;
    std::string party_data;
    std::string leader_id;
    int32_t max_members = 4;
    int32_t join_policy = 0;
    int32_t invite_policy = 0;
    int32_t disband_or_reason = 0;
    bool is_joinable = true;
    std::vector<PeerMemberState> members;
    uint64_t revision = 1;
    uint64_t last_seen_ms = 0;
};

struct SharedSessionInfo {
    std::string session_id;
    std::string party_id;
    std::string playlist_name = "playlist0";
    std::string session_data;
    std::string leader_id;
    std::string server_address;
    int32_t max_members = 4;
    int32_t join_policy = 0;
    int32_t visibility_or_flags = 1;
    bool is_joinable = true;
    std::vector<std::pair<std::string, std::string>> properties;
    std::vector<PeerMemberState> members;
    uint64_t revision = 1;
    uint64_t last_seen_ms = 0;
};

struct RemotePeerRecord {
    std::string pros_id;
    std::string provider_id;
    std::string username;
    std::string presence_data;
    std::string lan_ip;
    uint32_t last_ip_be = 0;
    uint16_t last_port_be = 0;
    uint64_t last_seen_ms = 0;
};

struct P2PEvent {
    enum Type {
        PartyUpdated,
        PartyInviteReceived,
        SessionUpdated,
    };
    Type type;
    uint32_t sub_event = 0;
    std::string str_arg;
};

class ProsP2PMesh {
public:
    static ProsP2PMesh& instance();

    void start(const std::string& local_pros_id,
               const std::string& local_provider_id,
               const std::string& local_username);
    void stop();

    // Optional re-bind of local identity when EOS JWT 'sub' is discovered at connect time
    void update_local_identity(const std::string& new_pros_id, const std::string& new_provider_id);
    void set_provider_id(const std::string& provider_id);
    void set_presence_data(const std::string& presence);
    std::string get_presence_data(const std::string& user_id) const;

    // Resolve EOS EpicAccountId / ProductUserId <-> PROS UserId
    std::string resolve_pros_by_provider(const std::string& provider_id) const;
    std::string resolve_provider_by_pros(const std::string& pros_id) const;

    // Party operations
    void create_party(int32_t max_members, int32_t join_policy, int32_t invite_policy,
                      int32_t disband_or_reason, bool is_joinable,
                      const std::string& party_data, const std::string& member_data);
    void set_party_settings(int32_t max_members, int32_t join_policy, int32_t invite_policy,
                            int32_t disband_or_reason, bool is_joinable);
    void set_party_data(const std::string& data);
    void set_party_member_data(const std::string& member_data);
    std::string generate_party_join_code();
    void reset_party_join_code();
    bool use_party_join_code(const std::string& code);
    bool join_party_by_id(const std::string& party_id);
    void leave_party();
    bool get_active_party(SharedPartyInfo& out) const;

    // Invites
    void send_party_invite(const std::string& target_pros_id);
    bool accept_party_invite(const std::string& sender_pros_id);
    void reject_party_invite(const std::string& sender_pros_id);
    void revoke_party_invite(const std::string& target_pros_id);
    std::vector<std::string> get_received_invites() const;
    std::vector<std::string> get_invited_users() const;

    // Matchmaking Session operations
    void create_session(const std::string& playlist_name,
                        int32_t max_members,
                        int32_t join_policy,
                        int32_t visibility_or_flags,
                        const std::vector<std::pair<std::string, std::string>>& properties,
                        const std::string& session_data,
                        const std::string& member_data);
    bool join_session_by_id(const std::string& session_id, const std::string& member_data);
    bool start_matchmaking(const std::string& playlist_name,
                           const std::string& session_data,
                           const std::string& member_data);
    void stop_matchmaking();
    void set_session_settings(int32_t max_members, int32_t join_policy, int32_t visibility_or_flags);
    void set_session_variants(const std::vector<std::pair<std::string, std::string>>& kvs);
    void set_session_data(const std::string& data);
    void set_session_member_data(const std::string& member_data);
    void leave_session();
    bool get_active_session(SharedSessionInfo& out) const;
    bool find_user_session(const std::string& user_id, SharedSessionInfo& out) const;
    std::string get_local_pros_id() const;

    // Deterministic 16-byte encryption material shared by all members of session_id
    static void derive_session_network_keys(const std::string& session_id,
                                            uint8_t out_key[16],
                                            uint8_t out_hash_key[16],
                                            uint8_t out_nonce[16],
                                            uint8_t out_iv[16]);

    // Drain events on prosdk_update() thread
    std::vector<P2PEvent> drain_events();

private:
    ProsP2PMesh() = default;
    ~ProsP2PMesh();

    void load_configured_peer_ips(bool log_changes = true);
    void persist_live_peer_ip_locked(uint32_t ip_be);
    std::string build_default_local_presence_locked() const;
    void worker_loop();
    void broadcast_state_locked();
    void send_packet_to_all_locked(const std::string& payload);
    void handle_packet(const char* data, int len, uint32_t from_ip_be, uint16_t from_port_be);

    mutable std::mutex mtx_;
    uintptr_t sock_ = ~static_cast<uintptr_t>(0);
    uint16_t bound_port_ = 0;
    volatile bool running_ = false;
    void* thread_handle_ = nullptr;

    std::string local_pros_id_;
    std::string local_provider_id_;
    std::string local_username_;
    std::string local_presence_;

    std::vector<uint32_t> configured_peer_ips_be_; // Network byte order IPv4s from launcher/configs
    std::vector<uint32_t> persisted_live_ips_be_;  // Live remote peer IPs cross-seeded to pros_live_peers.txt
    std::map<std::string, RemotePeerRecord> peers_; // pros_id -> peer
    std::map<std::string, std::string> provider_to_pros_; // provider_id -> pros_id

    bool in_party_ = false;
    std::string local_party_member_data_;
    SharedPartyInfo current_party_;
    std::map<std::string, SharedPartyInfo> discovered_parties_; // party_id -> party
    std::map<std::string, std::string> code_to_party_id_; // UPPER(join_code) -> party_id
    std::map<std::string, std::string> received_invites_; // sender_pros_id -> party_id
    std::map<std::string, uint64_t> last_invite_rx_ms_;   // sender_pros_id -> last timestamp (dedup multi-bcast copies)
    std::vector<std::string> sent_invites_;

    bool in_session_ = false;
    std::string local_session_member_data_;
    SharedSessionInfo current_session_;
    std::map<std::string, SharedSessionInfo> discovered_sessions_; // session_id -> session

    std::vector<P2PEvent> pending_events_;
};

} // namespace pros_emu
