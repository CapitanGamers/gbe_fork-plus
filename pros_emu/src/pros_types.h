#pragma once

#include <cstddef>
#include <cstdint>

// Binary-exact ABI definitions reverse-engineered from SnowRunner.exe + pros.sdk.x64.dll v5.17.507.0
// Every struct size, field offset, and release rule matches the x64 MSVC ABI expected by SnowRunner.

extern "C" {

struct ProsdkAuthHandle;

// prosdk_authorization_user_create options (0x28 bytes)
struct ProsdkTitleSecretEntry {
    const char* key;
    const char* value;
};

using ProsdkUserStateCallback = void(*)(ProsdkAuthHandle* auth, int32_t new_state, int32_t err, void* user_ctx);

struct ProsdkAuthCreateOpts {
    const char* title_name;                  // +0x00
    ProsdkUserStateCallback state_cb;        // +0x08
    const ProsdkTitleSecretEntry* entries;   // +0x10
    size_t entry_count;                      // +0x18
    void* user_ctx;                          // +0x20
};

// Generic Hydra5 async callback descriptor (0x10 bytes)
// Note: user_ctx is at +0x00, fn is at +0x08!
using Hydra5StatusCallbackFn = void(*)(ProsdkAuthHandle* auth, void* user_ctx, int32_t err);

struct Hydra5CallbackDesc {
    void* user_ctx;                          // +0x00
    Hydra5StatusCallbackFn fn;               // +0x08
};

// Matchmaking create / start callback descriptor (0x10 bytes)
using Hydra5MatchmakeCreateCallbackFn = void(*)(ProsdkAuthHandle* auth, void* user_ctx,
                                                const char** rejected_users, size_t rejected_count, int32_t err);
struct Hydra5MatchmakeCreateCallbackDesc {
    void* user_ctx;                          // +0x00
    Hydra5MatchmakeCreateCallbackFn fn;      // +0x08
};

// Presence users callback descriptor (0x10 bytes)
struct Hydra5UserPresenceDataArray;
using Hydra5UsersPresenceCallbackFn = void(*)(int32_t err, void* user_ctx, Hydra5UserPresenceDataArray* result);
struct Hydra5UsersPresenceCallbackDesc {
    void* user_ctx;                          // +0x00
    Hydra5UsersPresenceCallbackFn fn;        // +0x08
};

// prosdk_user_get_maintenance_info -> 0x18 bytes
struct ProsdkMaintenanceInfo {
    int32_t error_code;                      // +0x00
    int32_t pad_04;                          // +0x04
    void* items;                             // +0x08
    size_t count;                            // +0x10
};

// prosdk_account_get_qr_code temporary stack struct (0x28 bytes)
struct ProsdkQrCodeResult {
    uint8_t has_data;                        // +0x00
    uint8_t pad_01[7];
    const char* qr_url;                      // +0x08
    const uint8_t* png_bytes;                // +0x10
    size_t png_size;                         // +0x18
    uint8_t has_ttl;                         // +0x20
    uint8_t pad_21[3];
    int32_t ttl_sec;                         // +0x24
};
static_assert(sizeof(ProsdkQrCodeResult) == 0x28, "ProsdkQrCodeResult size mismatch");

// prosdk_account_get_status -> 0x50 bytes
struct ProsdkAccountStatus {
    int32_t state;                           // +0x00 (2 = connected)
    int32_t link_state;                      // +0x04 (2 = linked)
    uint8_t has_qr_data;                     // +0x08 (0 when already linked)
    uint8_t pad_09[7];
    char* qr_url;                            // +0x10
    char* qr_png_bytes;                      // +0x18
    uint64_t qr_png_size;                    // +0x20
    uint8_t has_qr_ttl;                      // +0x28
    uint8_t pad_29[3];
    int32_t qr_ttl_sec;                      // +0x2C
    uint8_t has_account_info;                // +0x30 (1)
    uint8_t pad_31[7];
    char* username;                          // +0x38
    char* email;                             // +0x40
    char* tag;                               // +0x48
};
static_assert(sizeof(ProsdkAccountStatus) == 0x50, "ProsdkAccountStatus size mismatch");

using ProsdkAccountConnectCb = void(*)(ProsdkAuthHandle* auth, int32_t err);
using ProsdkAccountQrCb = void(*)(ProsdkAuthHandle* auth, void* user_ctx, const ProsdkQrCodeResult* qr, int32_t err);

// prosdk_banner_get_banners_from_cache / prosdk_banner_get_banners -> 0x30 bytes
struct ProsdkBannerResult {
    int32_t error_code;                      // +0x00
    int32_t pad_04;                          // +0x04
    int32_t severity_or_type;                // +0x08
    int32_t sub_code;                        // +0x0C
    void* banners;                           // +0x10
    size_t banners_count;                    // +0x18
    void* campaigns;                         // +0x20
    uint64_t flags_or_count;                 // +0x28
};
static_assert(sizeof(ProsdkBannerResult) == 0x30, "ProsdkBannerResult size mismatch");

using ProsdkBannerGetCallbackFn = void(*)(ProsdkAuthHandle* auth, void* user_ctx, ProsdkBannerResult* result);

// prosdk_entitlements_get -> temporary stack struct (0x18 bytes)
struct ProsdkEntitlementsResult {
    void* items;                             // +0x00
    size_t count;                            // +0x08
    uint64_t reserved;                       // +0x10
};
using ProsdkEntitlementsGetCb = void(*)(ProsdkAuthHandle* auth, void* user_ctx, const ProsdkEntitlementsResult* res);

// prosdk_crosssave_get_transfer_info -> temporary stack struct (0x30 bytes)
struct ProsdkCrossSaveTransferInfo {
    const char* str_00;                      // +0x00 (must be non-null "")
    const char* str_08;                      // +0x08 (must be non-null "")
    const char* str_10;                      // +0x10 (must be non-null "")
    uint32_t field_18;                       // +0x18
    uint32_t field_1c;                       // +0x1C
    uint64_t field_20;                       // +0x20
    uint64_t field_28;                       // +0x28
};
static_assert(sizeof(ProsdkCrossSaveTransferInfo) == 0x30, "ProsdkCrossSaveTransferInfo size mismatch");
using ProsdkCrossSaveTransferInfoCb = void(*)(ProsdkAuthHandle* auth, void* user_ctx, int32_t err,
                                              const ProsdkCrossSaveTransferInfo* info);

// hydra5_get_game_configuration -> Hydra5LayerData (0x20 bytes each)
struct Hydra5LayerData {
    char* layer_id;                          // +0x00
    char* variant_id;                        // +0x08
    char* version_str;                       // +0x10
    char* data_json;                         // +0x18
};
static_assert(sizeof(Hydra5LayerData) == 0x20, "Hydra5LayerData size mismatch");

using Hydra5GameConfigCb = void(*)(ProsdkAuthHandle* auth, void* user_ctx,
                                   Hydra5LayerData* layers, size_t layers_count, int32_t err);

// hydra5_privacy_get_block_list -> 0x18 bytes
struct Hydra5PrivacyBlockList {
    char** blocked_user_ids;                 // +0x00
    size_t count;                            // +0x08
    uint64_t total_count;                    // +0x10
};
static_assert(sizeof(Hydra5PrivacyBlockList) == 0x18, "Hydra5PrivacyBlockList size mismatch");

using Hydra5PrivacyBlockListCb = void(*)(ProsdkAuthHandle* auth, void* user_ctx,
                                         Hydra5PrivacyBlockList* list, int32_t err);

// hydra5_session_control_get_all_data_centers -> Hydra5DataCenter (0x18 bytes)
struct Hydra5DataCenterEndpoint {
    char* ip_address;                        // +0x00
    uint32_t port;                           // +0x08
    uint32_t pad_0c;                         // +0x0C
};
static_assert(sizeof(Hydra5DataCenterEndpoint) == 0x10, "Hydra5DataCenterEndpoint size mismatch");

struct Hydra5DataCenter {
    char* datacenter_id;                     // +0x00
    Hydra5DataCenterEndpoint* endpoints;     // +0x08
    size_t endpoints_count;                  // +0x10
};
static_assert(sizeof(Hydra5DataCenter) == 0x18, "Hydra5DataCenter size mismatch");

using Hydra5DataCentersCb = void(*)(ProsdkAuthHandle* auth, Hydra5DataCenter* items,
                                    size_t count, void* user_ctx, int32_t err);

// hydra5_udp_echo_async (heap-allocated result freed via hydra5_release_udp_echo_async_result)
struct Hydra5UdpEchoSample {
    int32_t error_code;                      // +0x00
    uint32_t rtt_ms;                         // +0x04
};
struct Hydra5UdpEchoResult {
    char* target;                            // +0x00
    Hydra5UdpEchoSample* samples;            // +0x08
    size_t sample_count;                     // +0x10
};
using Hydra5UdpEchoCb = void(*)(int32_t err, uint64_t request_id, void* user_ctx, Hydra5UdpEchoResult* result);

// hydra5_get_pros_identity_by_provider_identity / hydra5_get_provider_identity_by_pros_identity -> Hydra5IdentityResolveItem (0x20 bytes)
// Field order verified @ SnowRunner.exe 0x140F990DB..0x140F991E6 & 0x140F9CAB1..0x140F9CC03
struct Hydra5IdentityResolveItem {
    char* provider_user_id;                  // +0x00 (external platform/EOS EpicAccountId)
    char* pros_user_id;                      // +0x08 (PROS user identity, e.g. "pros_...")
    int32_t* linked_providers;               // +0x10
    size_t linked_providers_count;           // +0x18
};
static_assert(sizeof(Hydra5IdentityResolveItem) == 0x20, "Hydra5IdentityResolveItem size mismatch");

using Hydra5ResolveIdentityByProviderCb = void(*)(int32_t err, void* user_ctx,
                                                  Hydra5IdentityResolveItem* items, size_t count);

// hydra5_release_string_array -> 0x10 bytes
struct Hydra5StringArray {
    char** items;                            // +0x00
    size_t count;                            // +0x08
};
static_assert(sizeof(Hydra5StringArray) == 0x10, "Hydra5StringArray size mismatch");

// Party structs (verified against pros.sdk.x64.dll 0x18008FEC0, 0x1800937D0, 0x18008F090)
struct Hydra5PartySettingsInput {
    int32_t max_members;                     // +0x00
    int32_t join_policy;                     // +0x04
    int32_t invite_policy;                   // +0x08
    int32_t disband_or_reason;               // +0x0C
    uint8_t is_joinable;                     // +0x10
    uint8_t pad_11[7];                       // +0x11..+0x17
    const char** tags;                       // +0x18
    size_t tags_count;                       // +0x20
};
static_assert(sizeof(Hydra5PartySettingsInput) == 0x28, "Hydra5PartySettingsInput size mismatch");

struct Hydra5PartyCreateParams {
    Hydra5PartySettingsInput settings;       // +0x00..+0x27
    const char* party_data;                  // +0x28
    const char* member_data;                 // +0x30
};
static_assert(sizeof(Hydra5PartyCreateParams) == 0x38, "Hydra5PartyCreateParams size mismatch");

// Verified against pros.sdk.x64.dll 0x18008F18B..0x18008F2A0 & SnowRunner.exe 0x140F75940..0x140F75C30
struct Hydra5PartyMember {
    char* user_id;                           // +0x00 ("pros_...")
    char* member_data;                       // +0x08 (member dynamic JSON: public_data / internal_data.PartyState)
    char* static_data;                       // +0x10 (presence JSON: {"userId":"<epic32>","provider":2,"platform":1,"nickname":"..."})
    uint8_t is_owner;                        // +0x18 (1 iff this member is the PARTY LEADER!)
    uint8_t pad_19[3];
    int32_t sort_index;                      // +0x1C (0, 1, ...)
    uint8_t its_me;                          // +0x20 (1 iff this member is the LOCAL PLAYER!)
    uint8_t pad_21[3];
    int32_t member_state;                    // +0x24
};
static_assert(sizeof(Hydra5PartyMember) == 0x28, "Hydra5PartyMember size mismatch");

struct Hydra5PartyStatus {
    char* party_id;                          // +0x00
    char* party_data;                        // +0x08 (verified @ SnowRunner.exe 0x140F8BD83 & pros.sdk 0x18008F0A8)
    char* join_code;                         // +0x10 (verified @ SnowRunner.exe 0x140F8BD9A & pros.sdk 0x18008F0B5)
    int32_t max_members;                     // +0x18
    int32_t join_policy;                     // +0x1C
    int32_t invite_policy;                   // +0x20
    int32_t state_flags;                     // +0x24
    uint8_t is_joinable;                     // +0x28
    uint8_t pad_29[7];
    char** tags;                             // +0x30
    size_t tags_count;                       // +0x38
    Hydra5PartyMember* members;              // +0x40
    size_t members_count;                    // +0x48
};
static_assert(sizeof(Hydra5PartyStatus) == 0x50, "Hydra5PartyStatus size mismatch");

using Hydra5OnPartyUpdateFn = void(*)(ProsdkAuthHandle* auth, Hydra5PartyStatus* status, uint32_t event_type);
using Hydra5OnPartyInviteEventFn = void(*)(ProsdkAuthHandle* auth, const char* sender_user_id, uint32_t invite_event_type);

// Presence structs -> Hydra5UserPresenceData (0x70 bytes)
using Hydra5PresenceStateCb = void(*)(ProsdkAuthHandle* auth, int32_t state, int32_t err, const char* msg);

struct Hydra5UserPresenceData {
    char* user_id;                           // +0x00
    uint8_t is_online;                       // +0x08
    uint8_t is_active;                       // +0x09
    uint8_t pad_0a[6];
    char* presence_data;                     // +0x10
    uint8_t has_session;                     // +0x18
    uint8_t pad_19[7];
    uint8_t embedded_session_base[0x50];     // +0x20..+0x6F (zeroed when has_session == 0)
};
static_assert(sizeof(Hydra5UserPresenceData) == 0x70, "Hydra5UserPresenceData size mismatch");

struct Hydra5UserPresenceDataArray {
    Hydra5UserPresenceData* items;           // +0x00
    size_t count;                            // +0x08
};

// Matchmaking Session structs
struct Hydra5KeyValue {
    char* key;                               // +0x00
    char* value;                             // +0x08
};
static_assert(sizeof(Hydra5KeyValue) == 0x10, "Hydra5KeyValue size mismatch");

struct Hydra5Variant {
    char* name;                              // +0x00
    char** values;                           // +0x08
    size_t values_count;                     // +0x10
};
static_assert(sizeof(Hydra5Variant) == 0x18, "Hydra5Variant size mismatch");

struct Hydra5SessionSettingsInput {
    int32_t max_members;                     // +0x00
    int32_t join_policy;                     // +0x04
    int32_t visibility_or_flags;             // +0x08
    int32_t pad_0c;                          // +0x0C
    const char** tags;                       // +0x10
    size_t tags_count;                       // +0x18
};
static_assert(sizeof(Hydra5SessionSettingsInput) == 0x20, "Hydra5SessionSettingsInput size mismatch");

struct Hydra5DatacenterPing {
    const char* datacenter_id;               // +0x00
    int32_t ping_ms;                         // +0x08
    int32_t pad_0c;                          // +0x0C
};
static_assert(sizeof(Hydra5DatacenterPing) == 0x10, "Hydra5DatacenterPing size mismatch");

struct Hydra5MatchmakeCreateParams {
    const char* playlist_or_name;            // +0x00
    const Hydra5DatacenterPing* datacenters; // +0x08
    size_t datacenters_count;                // +0x10
    Hydra5SessionSettingsInput settings;     // +0x18..+0x37
    const Hydra5KeyValue* properties;        // +0x38
    size_t properties_count;                 // +0x40
};
static_assert(sizeof(Hydra5MatchmakeCreateParams) == 0x48, "Hydra5MatchmakeCreateParams size mismatch");

struct Hydra5MatchmakeStartParams {
    const char* playlist_or_name;            // +0x00
    const Hydra5DatacenterPing* datacenters; // +0x08
    size_t datacenters_count;                // +0x10
    const Hydra5Variant* variants;           // +0x18
    size_t variants_count;                   // +0x20
    float timeout_sec;                       // +0x28
    int32_t pad_2c;                          // +0x2C
};
static_assert(sizeof(Hydra5MatchmakeStartParams) == 0x30, "Hydra5MatchmakeStartParams size mismatch");

// Verified against pros.sdk.x64.dll 0x18008F6E1..0x18008FA50 & SnowRunner.exe 0x140F699C1..0x140F69D0C
struct Hydra5SessionMember {
    char* user_id;                           // +0x00 ("pros_...")
    char* member_data;                       // +0x08 (member JSON: {"ready":true,"addresses":"ipv4://...",...})
    char* static_data;                       // +0x10 (presence JSON: {"userId":"<epic32>","provider":2,"platform":1,"nickname":"..."})
    uint8_t is_owner;                        // +0x18 (1 iff this member is the SESSION LEADER!)
    uint8_t its_me;                          // +0x19 (1 iff this member is the LOCAL PLAYER!)
    uint8_t pad_1a[2];
    int32_t sorting_index;                   // +0x1C (0, 1, ...)
    char* group_id;                          // +0x20 (party_id, e.g. "party-...")
    int32_t member_state;                    // +0x28 (2 = Active)
    int32_t pad_2c;                          // +0x2C
    uint8_t has_network_key;                 // +0x30 (1 when key/hash_key/iv/nonce are populated)
    uint8_t pad_31[7];
    uint8_t* key;                            // +0x38
    size_t key_len;                          // +0x40
    uint8_t* hash_key;                       // +0x48
    size_t hash_key_len;                     // +0x50
    uint8_t* iv;                             // +0x58
    size_t iv_len;                           // +0x60
    uint8_t* nonce;                          // +0x68
    size_t nonce_len;                        // +0x70
    int32_t team_id;                         // +0x78
    uint32_t pad_7c;                         // +0x7C
};
static_assert(sizeof(Hydra5SessionMember) == 0x80, "Hydra5SessionMember size mismatch");

// First 0x50 bytes of Hydra5MatchmakeSessionStatus, also embedded in Hydra5UserPresenceData (+0x20..+0x6F)
// Verified against pros.sdk.x64.dll 0x18008F880 & 0x180096309
struct Hydra5SessionStatusBase {
    char* session_id;                        // +0x00
    char* session_data;                      // +0x08
    int32_t max_members;                     // +0x10
    int32_t join_policy;                     // +0x14
    int32_t visibility_or_flags;             // +0x18
    int32_t pad_1c;                          // +0x1C
    char** tags;                             // +0x20
    size_t tags_count;                       // +0x28
    Hydra5KeyValue* properties;              // +0x30
    size_t properties_count;                 // +0x38
    Hydra5SessionMember* members;            // +0x40
    size_t members_count;                    // +0x48
};
static_assert(sizeof(Hydra5SessionStatusBase) == 0x50, "Hydra5SessionStatusBase size mismatch");

struct Hydra5MatchmakeSessionStatus {
    char* session_id;                        // +0x00
    char* session_data;                      // +0x08
    int32_t max_members;                     // +0x10
    int32_t join_policy;                     // +0x14
    int32_t visibility_or_flags;             // +0x18
    int32_t pad_1c;                          // +0x1C
    char** tags;                             // +0x20
    size_t tags_count;                       // +0x28
    Hydra5KeyValue* properties;              // +0x30
    size_t properties_count;                 // +0x38
    Hydra5SessionMember* members;            // +0x40
    size_t members_count;                    // +0x48
    char* playlist_or_datacenter;            // +0x50
    int32_t server_type;                     // +0x58
    int32_t pad_5c;                          // +0x5C
    char* server_address;                    // +0x60
    Hydra5Variant* variants;                 // +0x68
    size_t variants_count;                   // +0x70
    int32_t session_state;                   // +0x78 (2 = Active / InMatch)
    int32_t pad_7c;                          // +0x7C
    uint64_t created_ts;                     // +0x80
    char* external_session_uid;              // +0x88
    uint64_t updated_ts;                     // +0x90
    uint32_t extra_flags;                    // +0x98
    uint32_t pad_9c;                         // +0x9C
};
static_assert(sizeof(Hydra5MatchmakeSessionStatus) == 0xA0, "Hydra5MatchmakeSessionStatus size mismatch");

using Hydra5OnSessionUpdateFn = void(*)(ProsdkAuthHandle* auth, Hydra5MatchmakeSessionStatus* status, uint32_t event_type);

// TURN server connection info (0x20 bytes for callback, 0x28 bytes for get_turn_server_connection_info)
struct Hydra5TurnServerData {
    char* ip_address;                        // +0x00
    uint32_t port;                           // +0x08
    uint32_t pad_0c;                         // +0x0C
    char* login;                             // +0x10
    char* password;                          // +0x18
};
static_assert(sizeof(Hydra5TurnServerData) == 0x20, "Hydra5TurnServerData size mismatch");

struct Hydra5TurnServerResult {
    int32_t error_code;                      // +0x00
    int32_t pad_04;                          // +0x04
    Hydra5TurnServerData data;               // +0x08..+0x27
};
static_assert(sizeof(Hydra5TurnServerResult) == 0x28, "Hydra5TurnServerResult size mismatch");

using Hydra5TurnServerRequestCb = void(*)(ProsdkAuthHandle* auth, const Hydra5TurnServerData* data,
                                          void* user_ctx, int32_t err);

} // extern "C"
