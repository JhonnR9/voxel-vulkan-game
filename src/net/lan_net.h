#pragma once

#include "../core/types.h"
#include "../world/voxel.h"
#include "../world/world_save.h"
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace vox {

constexpr uint16_t kLanDiscoveryPort = 44777;
constexpr uint16_t kLanDefaultGamePort = 25565;
constexpr uint16_t kLanProtocolVersion = 3;

std::string default_player_name();
std::string get_local_lan_ip();
Vec4 player_tint_for_id(uint32_t player_id);

struct LanServerEntry {
    uint64_t session_id = 0;
    std::string ip;
    uint16_t port = kLanDefaultGamePort;
    std::string world_name;
    std::string host_name;
    int32_t seed = 0;
    uint8_t player_count = 1;
    uint8_t max_players = 8;
    bool creative_mode = false;
    double last_seen_sec = 0.0;
};

struct NetPlayerState {
    uint32_t id = 0;
    std::string name;
    Vec3 position{0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float body_yaw = 0.0f;
    float walk_phase = 0.0f;
    float move_speed_norm = 0.0f;
    float arm_swing = 0.0f;
    bool sneaking = false;
    bool hurt = false;
    int16_t hp = 20;
    Vec4 tint{1.0f};
};

struct NetMobState {
    uint32_t id = 0;
    uint8_t type = 0;
    Vec3 position{0.0f};
    float yaw = 0.0f;
    float head_yaw = 0.0f;
    float walk_phase = 0.0f;
    float move_speed_norm = 0.0f;
    float hp = 10.0f;
    float max_hp = 10.0f;
    float hurt_timer = 0.0f;
    Vec4 tint{1.0f};
};

struct NetProjectileState {
    Vec3 position{0.0f};
    Vec3 velocity{0.0f};
};

struct NetBlockEdit {
    int32_t wx = 0;
    int32_t wy = 0;
    int32_t wz = 0;
    voxel::Block block = 0;
    uint32_t actor_id = 0;
};

struct NetAttackMobReq {
    uint32_t client_id = 0;
    uint32_t mob_id = 0;
    float damage = 1.0f;
    Vec3 ray_dir{0.0f, 0.0f, -1.0f};
};

struct NetMobDrop {
    uint16_t item_id = 0;
    uint16_t count = 0;
};

struct NetAttackMobResult {
    bool killed = false;
    uint8_t mob_type = 0;
    uint16_t experience = 0;
    std::string msg;
    std::vector<NetMobDrop> drops;
};

struct NetPlayerDamage {
    int16_t damage = 0;
    Vec3 knockback{0.0f};
};

struct NetChatMessage {
    uint32_t sender_id = 0;
    std::string sender_name;
    std::string text;
};

struct NetWelcomeData {
    uint32_t assigned_player_id = 0;
    int32_t seed = 0;
    bool creative_mode = false;
    float time_hour = 8.5f;
    float time_scale = 1.0f;
    Vec3 spawn_pos{0.0f, 60.0f, 0.0f};
    std::string world_name;
};

class LanDiscoveryListener {
public:
    LanDiscoveryListener();
    ~LanDiscoveryListener();
    LanDiscoveryListener(const LanDiscoveryListener&) = delete;
    LanDiscoveryListener& operator=(const LanDiscoveryListener&) = delete;

    bool start(uint16_t discovery_port = kLanDiscoveryPort);
    void stop();
    bool is_running() const { return running_; }
    void poll(double now_sec);
    void clear() { servers_.clear(); }
    const std::vector<LanServerEntry>& servers() const { return servers_; }

private:
    intptr_t sock_ = -1;
    bool running_ = false;
    std::vector<LanServerEntry> servers_;
};

class LanHost {
public:
    LanHost();
    ~LanHost();
    LanHost(const LanHost&) = delete;
    LanHost& operator=(const LanHost&) = delete;

    bool start(const std::string& world_name,
               const std::string& host_name,
               int32_t seed,
               bool creative_mode,
               uint16_t preferred_port = kLanDefaultGamePort,
               uint16_t discovery_port = kLanDiscoveryPort,
               uint8_t max_players = 8);
    void stop(const std::string& reason = "Host closed the world.");

    bool is_running() const { return running_; }
    uint16_t port() const { return game_port_; }
    uint64_t session_id() const { return session_id_; }
    size_t client_count() const;
    size_t total_player_count() const { return 1 + client_count(); }

    void set_world_meta(const std::string& world_name, bool creative_mode, float time_hour, float time_scale);
    void update_host_player(const NetPlayerState& host_state);

    void poll(double now_sec,
              const Vec3& spawn_pos,
              const std::function<std::vector<BlockEditEntry>()>& get_world_edits,
              const std::vector<NetMobState>& mobs,
              const std::vector<NetProjectileState>& projectiles);

    void broadcast_block_edit(int32_t wx, int32_t wy, int32_t wz, voxel::Block block, uint32_t actor_id = 1);
    void broadcast_chat(uint32_t sender_id, const std::string& sender_name, const std::string& text);
    void send_attack_result(uint32_t client_id, const NetAttackMobResult& res);
    void send_player_damage(uint32_t client_id, const NetPlayerDamage& dmg);

    std::vector<NetBlockEdit> take_block_edits();
    std::vector<NetAttackMobReq> take_attack_requests();
    std::vector<NetChatMessage> take_chat_messages();
    std::vector<std::string> take_status_events();
    std::vector<NetPlayerState> remote_players() const;

private:
    struct ClientPeer {
        intptr_t sock = -1;
        uint32_t id = 0;
        std::string ip;
        bool welcomed = false;
        NetPlayerState state{};
        std::vector<uint8_t> recv_buf;
        std::vector<uint8_t> send_buf;
        double last_rx_sec = 0.0;
    };

    intptr_t listen_sock_ = -1;
    intptr_t udp_sock_ = -1;
    bool running_ = false;
    uint16_t game_port_ = kLanDefaultGamePort;
    uint16_t discovery_port_ = kLanDiscoveryPort;
    uint8_t max_players_ = 8;
    uint64_t session_id_ = 0;
    uint32_t next_player_id_ = 2;

    std::string world_name_;
    std::string host_name_;
    int32_t seed_ = 1337;
    bool creative_mode_ = false;
    float time_hour_ = 8.5f;
    float time_scale_ = 1.0f;
    NetPlayerState host_state_{};

    double last_broadcast_sec_ = -10.0;
    double last_player_snap_sec_ = -10.0;
    double last_mob_snap_sec_ = -10.0;

    std::vector<ClientPeer> clients_;
    std::vector<NetBlockEdit> pending_block_edits_;
    std::vector<NetAttackMobReq> pending_attacks_;
    std::vector<NetChatMessage> pending_chats_;
    std::vector<std::string> pending_status_;

    void send_discovery_broadcast();
    void accept_new_clients(double now_sec);
    void handle_client_packet(ClientPeer& peer,
                              uint8_t type,
                              const uint8_t* data,
                              size_t len,
                              const Vec3& spawn_pos,
                              const std::function<std::vector<BlockEditEntry>()>& get_world_edits);
    void queue_packet(ClientPeer& peer, uint8_t type, const std::vector<uint8_t>& payload);
    void broadcast_packet(uint8_t type, const std::vector<uint8_t>& payload, uint32_t exclude_id = 0);
    bool flush_send(ClientPeer& peer);
};

class LanClient {
public:
    LanClient();
    ~LanClient();
    LanClient(const LanClient&) = delete;
    LanClient& operator=(const LanClient&) = delete;

    bool connect(const std::string& ip, uint16_t port, const std::string& player_name, std::string& out_error);
    void disconnect();

    bool is_connected() const { return connected_; }
    bool is_welcomed() const { return welcomed_; }
    uint32_t player_id() const { return player_id_; }
    const std::string& server_ip() const { return server_ip_; }
    uint16_t server_port() const { return server_port_; }
    const std::string& disconnect_reason() const { return disconnect_reason_; }

    void poll(double now_sec);

    void send_player_state(const NetPlayerState& state, double now_sec);
    void send_set_block(int32_t wx, int32_t wy, int32_t wz, voxel::Block block);
    void send_attack_mob(uint32_t mob_id, float damage, const Vec3& ray_dir);
    void send_chat(const std::string& text);

    bool take_welcome(NetWelcomeData& out);
    std::vector<NetBlockEdit> take_block_edits();
    std::vector<NetAttackMobResult> take_attack_results();
    std::vector<NetPlayerDamage> take_player_damages();
    std::vector<NetChatMessage> take_chat_messages();
    bool take_mob_snapshot(std::vector<NetMobState>& out_mobs, std::vector<NetProjectileState>& out_projs);
    bool take_server_world_sync(float& out_hour, bool& out_creative);

    const std::vector<NetPlayerState>& remote_players() const { return remote_players_; }
    size_t total_player_count() const { return total_players_; }

private:
    intptr_t sock_ = -1;
    bool connected_ = false;
    bool connecting_ = false;
    bool hello_sent_ = false;
    bool welcomed_ = false;
    uint32_t player_id_ = 0;
    std::string player_name_;
    std::string server_ip_;
    uint16_t server_port_ = kLanDefaultGamePort;
    std::string disconnect_reason_;

    std::vector<uint8_t> recv_buf_;
    std::vector<uint8_t> send_buf_;
    double connect_start_sec_ = 0.0;
    double last_rx_sec_ = 0.0;
    double last_state_send_sec_ = -10.0;

    bool has_pending_welcome_ = false;
    NetWelcomeData pending_welcome_{};
    std::vector<NetBlockEdit> pending_block_edits_;
    std::vector<NetAttackMobResult> pending_attack_results_;
    std::vector<NetPlayerDamage> pending_damages_;
    std::vector<NetChatMessage> pending_chats_;

    bool has_mob_snapshot_ = false;
    std::vector<NetMobState> latest_mobs_;
    std::vector<NetProjectileState> latest_projs_;

    std::vector<NetPlayerState> remote_players_;
    size_t total_players_ = 1;
    bool has_world_sync_ = false;
    float server_time_hour_ = 8.5f;
    bool server_creative_mode_ = false;

    void queue_packet(uint8_t type, const std::vector<uint8_t>& payload);
    void handle_packet(uint8_t type, const uint8_t* data, size_t len);
    bool flush_send();
    void close_socket(const std::string& reason);
};

} // namespace vox
