#include "lan_net.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <random>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <winsock2.h>
    #include <ws2tcpip.h>
    using SockType = SOCKET;
    constexpr SockType kInvalidSock = INVALID_SOCKET;
    static int close_raw_socket(SockType s) { return closesocket(s); }
    static bool sock_would_block() {
        int e = WSAGetLastError();
        return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
    }
    static bool set_nonblocking(SockType s) {
        u_long mode = 1;
        return ioctlsocket(s, FIONBIO, &mode) == 0;
    }
    static int send_flags() { return 0; }
    struct WsaGuard {
        WsaGuard() {
            WSADATA d{};
            WSAStartup(MAKEWORD(2, 2), &d);
        }
        ~WsaGuard() { WSACleanup(); }
    };
    static void ensure_net_init() {
        static WsaGuard guard;
        (void)guard;
    }
#else
    #include <arpa/inet.h>
    #include <cerrno>
    #include <fcntl.h>
    #include <ifaddrs.h>
    #include <net/if.h>
    #include <netdb.h>
    #include <netinet/in.h>
    #include <netinet/tcp.h>
    #include <sys/select.h>
    #include <sys/socket.h>
    #include <unistd.h>
    using SockType = int;
    constexpr SockType kInvalidSock = -1;
    static int close_raw_socket(SockType s) { return ::close(s); }
    static bool sock_would_block() {
        return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS;
    }
    static bool set_nonblocking(SockType s) {
        int flags = fcntl(s, F_GETFL, 0);
        if (flags < 0) return false;
        return fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
    }
    static int send_flags() {
    #ifdef MSG_NOSIGNAL
        return MSG_NOSIGNAL;
    #else
        return 0;
    #endif
    }
    static void ensure_net_init() {}
#endif

namespace vox {
namespace {

constexpr uint32_t kMaxPacketPayload = 16u * 1024u * 1024u;
constexpr uint8_t kDiscoveryMagic[4] = {'V', 'X', 'L', 'N'};

enum NetMsgType : uint8_t {
    MSG_C2S_HELLO = 1,
    MSG_S2C_WELCOME = 2,
    MSG_S2C_WORLD_EDITS = 3,
    MSG_C2S_PLAYER_STATE = 4,
    MSG_S2C_PLAYERS_SNAPSHOT = 5,
    MSG_C2S_SET_BLOCK = 6,
    MSG_S2C_SET_BLOCK = 7,
    MSG_S2C_MOBS_SNAPSHOT = 8,
    MSG_C2S_ATTACK_MOB = 9,
    MSG_S2C_ATTACK_RESULT = 10,
    MSG_S2C_PLAYER_DAMAGE = 11,
    MSG_C2S_CHAT = 12,
    MSG_S2C_CHAT = 13,
    MSG_S2C_HOST_CLOSING = 14
};

class ByteWriter {
public:
    std::vector<uint8_t> buf;

    void u8(uint8_t v) { buf.push_back(v); }
    void u16(uint16_t v) {
        buf.push_back(uint8_t(v & 0xFF));
        buf.push_back(uint8_t((v >> 8) & 0xFF));
    }
    void i16(int16_t v) { u16(static_cast<uint16_t>(v)); }
    void u32(uint32_t v) {
        buf.push_back(uint8_t(v & 0xFF));
        buf.push_back(uint8_t((v >> 8) & 0xFF));
        buf.push_back(uint8_t((v >> 16) & 0xFF));
        buf.push_back(uint8_t((v >> 24) & 0xFF));
    }
    void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
    void u64(uint64_t v) {
        u32(static_cast<uint32_t>(v & 0xFFFFFFFFull));
        u32(static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFull));
    }
    void f32(float v) {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        u32(bits);
    }
    void vec3(const Vec3& v) { f32(v.x); f32(v.y); f32(v.z); }
    void vec4(const Vec4& v) { f32(v.x); f32(v.y); f32(v.z); f32(v.w); }
    void str(const std::string& s, size_t max_len = 255) {
        size_t n = std::min(s.size(), max_len);
        u16(static_cast<uint16_t>(n));
        buf.insert(buf.end(), s.begin(), s.begin() + ptrdiff_t(n));
    }
};

class ByteReader {
public:
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    bool ok = true;

    ByteReader(const uint8_t* d, size_t n) : data(d), size(n) {}

    bool need(size_t n) {
        if (!ok || pos + n > size) {
            ok = false;
            return false;
        }
        return true;
    }

    uint8_t u8() {
        if (!need(1)) return 0;
        return data[pos++];
    }
    uint16_t u16() {
        if (!need(2)) return 0;
        uint16_t v = uint16_t(data[pos]) | (uint16_t(data[pos + 1]) << 8);
        pos += 2;
        return v;
    }
    int16_t i16() { return static_cast<int16_t>(u16()); }
    uint32_t u32() {
        if (!need(4)) return 0;
        uint32_t v = uint32_t(data[pos]) |
                     (uint32_t(data[pos + 1]) << 8) |
                     (uint32_t(data[pos + 2]) << 16) |
                     (uint32_t(data[pos + 3]) << 24);
        pos += 4;
        return v;
    }
    int32_t i32() { return static_cast<int32_t>(u32()); }
    uint64_t u64() {
        uint64_t lo = u32();
        uint64_t hi = u32();
        return lo | (hi << 32);
    }
    float f32() {
        uint32_t bits = u32();
        float v = 0.0f;
        std::memcpy(&v, &bits, sizeof(v));
        return v;
    }
    Vec3 vec3() {
        Vec3 v{};
        v.x = f32();
        v.y = f32();
        v.z = f32();
        return v;
    }
    Vec4 vec4() {
        Vec4 v{};
        v.x = f32();
        v.y = f32();
        v.z = f32();
        v.w = f32();
        return v;
    }
    std::string str(size_t max_len = 255) {
        uint16_t n = u16();
        if (n > max_len || !need(n)) {
            ok = false;
            return {};
        }
        std::string out(reinterpret_cast<const char*>(data + pos), n);
        pos += n;
        return out;
    }
};

void set_tcp_nodelay(SockType s) {
    int yes = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof(yes));
}

void write_player_state(ByteWriter& w, const NetPlayerState& p) {
    w.u32(p.id);
    w.str(p.name, 32);
    w.vec3(p.position);
    w.f32(p.yaw);
    w.f32(p.pitch);
    w.f32(p.body_yaw);
    w.f32(p.walk_phase);
    w.f32(p.move_speed_norm);
    w.f32(p.arm_swing);
    uint8_t flags = (p.sneaking ? 1u : 0u) | (p.hurt ? 2u : 0u);
    w.u8(flags);
    w.i16(p.hp);
    w.vec4(p.tint);
}

NetPlayerState read_player_state(ByteReader& r) {
    NetPlayerState p{};
    p.id = r.u32();
    p.name = r.str(32);
    p.position = r.vec3();
    p.yaw = r.f32();
    p.pitch = r.f32();
    p.body_yaw = r.f32();
    p.walk_phase = r.f32();
    p.move_speed_norm = r.f32();
    p.arm_swing = r.f32();
    uint8_t flags = r.u8();
    p.sneaking = (flags & 1u) != 0;
    p.hurt = (flags & 2u) != 0;
    p.hp = r.i16();
    p.tint = r.vec4();
    return p;
}

void append_framed_packet(std::vector<uint8_t>& out, uint8_t type, const std::vector<uint8_t>& payload) {
    uint32_t frame_len = static_cast<uint32_t>(1 + payload.size());
    out.push_back(uint8_t(frame_len & 0xFF));
    out.push_back(uint8_t((frame_len >> 8) & 0xFF));
    out.push_back(uint8_t((frame_len >> 16) & 0xFF));
    out.push_back(uint8_t((frame_len >> 24) & 0xFF));
    out.push_back(type);
    out.insert(out.end(), payload.begin(), payload.end());
}

} // namespace

std::string default_player_name() {
    const char* env_u = std::getenv("USER");
    if (!env_u || !*env_u) env_u = std::getenv("USERNAME");
    if (env_u && *env_u) {
        std::string s(env_u);
        if (s.size() > 16) s.resize(16);
        return s;
    }
    return "Player";
}

std::string get_local_lan_ip() {
    ensure_net_init();
#ifndef _WIN32
    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) == 0 && ifaddr) {
        std::string best;
        for (auto* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
            char buf[INET_ADDRSTRLEN]{};
            auto* sin = reinterpret_cast<sockaddr_in*>(ifa->ifa_addr);
            if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
                std::string ip(buf);
                if (ip.rfind("192.168.", 0) == 0 || ip.rfind("10.", 0) == 0 || ip.rfind("172.", 0) == 0) {
                    best = ip;
                    break;
                }
                if (best.empty()) best = ip;
            }
        }
        freeifaddrs(ifaddr);
        if (!best.empty()) return best;
    }
#else
    char host[256]{};
    if (gethostname(host, sizeof(host)) == 0) {
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        if (getaddrinfo(host, nullptr, &hints, &res) == 0 && res) {
            for (auto* p = res; p; p = p->ai_next) {
                auto* sin = reinterpret_cast<sockaddr_in*>(p->ai_addr);
                char buf[INET_ADDRSTRLEN]{};
                if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
                    std::string ip(buf);
                    if (ip != "127.0.0.1") {
                        freeaddrinfo(res);
                        return ip;
                    }
                }
            }
            freeaddrinfo(res);
        }
    }
#endif
    return "127.0.0.1";
}

Vec4 player_tint_for_id(uint32_t player_id) {
    static const Vec4 palette[8] = {
        {1.00f, 1.00f, 1.00f, 1.0f}, // Host
        {0.82f, 0.94f, 1.00f, 1.0f}, // Client 2
        {0.88f, 1.00f, 0.84f, 1.0f}, // Client 3
        {1.00f, 0.90f, 0.78f, 1.0f}, // Client 4
        {0.96f, 0.84f, 1.00f, 1.0f}, // Client 5
        {1.00f, 0.98f, 0.78f, 1.0f}, // Client 6
        {0.82f, 1.00f, 0.96f, 1.0f}, // Client 7
        {1.00f, 0.84f, 0.88f, 1.0f}  // Client 8
    };
    return palette[(player_id > 0 ? (player_id - 1) : 0) % 8];
}

// ============================================================
// LanDiscoveryListener
// ============================================================

LanDiscoveryListener::LanDiscoveryListener() = default;

LanDiscoveryListener::~LanDiscoveryListener() {
    stop();
}

bool LanDiscoveryListener::start(uint16_t discovery_port) {
    ensure_net_init();
    stop();

    SockType s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidSock) return false;

    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
#ifdef SO_REUSEPORT
    setsockopt(s, SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&yes), sizeof(yes));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(discovery_port);

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close_raw_socket(s);
        return false;
    }

    set_nonblocking(s);
    sock_ = static_cast<intptr_t>(s);
    running_ = true;
    return true;
}

void LanDiscoveryListener::stop() {
    if (running_ && sock_ != -1) {
        close_raw_socket(static_cast<SockType>(sock_));
    }
    sock_ = -1;
    running_ = false;
}

void LanDiscoveryListener::poll(double now_sec) {
    if (!running_ || sock_ == -1) return;
    SockType s = static_cast<SockType>(sock_);

    uint8_t buf[512];
    for (int iter = 0; iter < 32; ++iter) {
        sockaddr_in from{};
        socklen_t from_len = sizeof(from);
        int n = static_cast<int>(recvfrom(s, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                                          reinterpret_cast<sockaddr*>(&from), &from_len));
        if (n <= 0) break;
        if (n < 22) continue;
        if (std::memcmp(buf, kDiscoveryMagic, 4) != 0) continue;

        ByteReader r(buf + 4, size_t(n - 4));
        uint16_t proto = r.u16();
        if (proto != kLanProtocolVersion) continue;

        LanServerEntry entry{};
        entry.session_id = r.u64();
        entry.port = r.u16();
        entry.player_count = r.u8();
        entry.max_players = r.u8();
        entry.creative_mode = r.u8() != 0;
        entry.seed = r.i32();
        entry.world_name = r.str(48);
        entry.host_name = r.str(32);
        if (!r.ok || entry.port == 0) continue;

        char ip_str[INET_ADDRSTRLEN]{};
        if (!inet_ntop(AF_INET, &from.sin_addr, ip_str, sizeof(ip_str))) continue;
        entry.ip = ip_str;
        entry.last_seen_sec = now_sec;

        bool found = false;
        for (auto& existing : servers_) {
            if (existing.session_id == entry.session_id) {
                // Prefer non-loopback IP when available, otherwise update in place
                if (existing.ip == "127.0.0.1" && entry.ip != "127.0.0.1") {
                    existing.ip = entry.ip;
                } else if (existing.ip != "127.0.0.1" && entry.ip == "127.0.0.1") {
                    entry.ip = existing.ip;
                }
                existing = entry;
                found = true;
                break;
            }
        }
        if (!found) {
            servers_.push_back(std::move(entry));
        }
    }

    // Expire stale LAN announcements (> 4.5s without heartbeat)
    servers_.erase(
        std::remove_if(servers_.begin(), servers_.end(),
                       [now_sec](const LanServerEntry& e) { return (now_sec - e.last_seen_sec) > 4.5; }),
        servers_.end());
}

// ============================================================
// LanHost
// ============================================================

LanHost::LanHost() = default;

LanHost::~LanHost() {
    stop();
}

bool LanHost::start(const std::string& world_name,
                    const std::string& host_name,
                    int32_t seed,
                    bool creative_mode,
                    uint16_t preferred_port,
                    uint16_t discovery_port,
                    uint8_t max_players) {
    ensure_net_init();
    stop();

    SockType ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == kInvalidSock) return false;

    int yes = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(preferred_port);

    if (bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        // Fallback to any free ephemeral port
        addr.sin_port = 0;
        if (bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            close_raw_socket(ls);
            return false;
        }
    }

    sockaddr_in bound{};
    socklen_t blen = sizeof(bound);
    if (getsockname(ls, reinterpret_cast<sockaddr*>(&bound), &blen) != 0) {
        close_raw_socket(ls);
        return false;
    }
    game_port_ = ntohs(bound.sin_port);

    if (listen(ls, 16) != 0) {
        close_raw_socket(ls);
        return false;
    }
    set_nonblocking(ls);

    // UDP broadcast socket for LAN discovery
    SockType us = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (us != kInvalidSock) {
        int bcast = 1;
        setsockopt(us, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));
        set_nonblocking(us);
    }

    std::random_device rd;
    std::mt19937_64 rng(rd());
    session_id_ = rng();
    if (session_id_ == 0) session_id_ = 0x123456789ABCDEF0ull;

    listen_sock_ = static_cast<intptr_t>(ls);
    udp_sock_ = (us != kInvalidSock) ? static_cast<intptr_t>(us) : -1;
    discovery_port_ = discovery_port;
    max_players_ = std::max<uint8_t>(2, max_players);
    world_name_ = world_name;
    host_name_ = host_name.empty() ? default_player_name() : host_name;
    seed_ = seed;
    creative_mode_ = creative_mode;
    next_player_id_ = 2;
    host_state_.id = 1;
    host_state_.name = host_name_;
    host_state_.tint = player_tint_for_id(1);
    last_broadcast_sec_ = -10.0;
    last_player_snap_sec_ = -10.0;
    last_mob_snap_sec_ = -10.0;
    running_ = true;

    send_discovery_broadcast();
    return true;
}

void LanHost::stop(const std::string& reason) {
    if (running_) {
        ByteWriter w;
        w.str(reason, 128);
        for (auto& c : clients_) {
            queue_packet(c, MSG_S2C_HOST_CLOSING, w.buf);
            flush_send(c);
            if (c.sock != -1) {
                close_raw_socket(static_cast<SockType>(c.sock));
            }
        }
    }
    clients_.clear();
    if (listen_sock_ != -1) {
        close_raw_socket(static_cast<SockType>(listen_sock_));
        listen_sock_ = -1;
    }
    if (udp_sock_ != -1) {
        close_raw_socket(static_cast<SockType>(udp_sock_));
        udp_sock_ = -1;
    }
    running_ = false;
    pending_block_edits_.clear();
    pending_attacks_.clear();
    pending_chats_.clear();
    pending_status_.clear();
}

size_t LanHost::client_count() const {
    size_t n = 0;
    for (const auto& c : clients_) {
        if (c.welcomed) ++n;
    }
    return n;
}

void LanHost::set_world_meta(const std::string& world_name, bool creative_mode, float time_hour, float time_scale) {
    world_name_ = world_name;
    creative_mode_ = creative_mode;
    time_hour_ = time_hour;
    time_scale_ = time_scale;
}

void LanHost::update_host_player(const NetPlayerState& host_state) {
    host_state_ = host_state;
    host_state_.id = 1;
    host_state_.name = host_name_;
    host_state_.tint = player_tint_for_id(1);
}

void LanHost::send_discovery_broadcast() {
    if (udp_sock_ == -1) return;
    SockType us = static_cast<SockType>(udp_sock_);

    ByteWriter w;
    w.buf.insert(w.buf.end(), kDiscoveryMagic, kDiscoveryMagic + 4);
    w.u16(kLanProtocolVersion);
    w.u64(session_id_);
    w.u16(game_port_);
    w.u8(static_cast<uint8_t>(std::min<size_t>(255, total_player_count())));
    w.u8(max_players_);
    w.u8(creative_mode_ ? 1 : 0);
    w.i32(seed_);
    w.str(world_name_, 48);
    w.str(host_name_, 32);

    auto send_to_addr = [&](uint32_t net_ipv4) {
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(discovery_port_);
        dst.sin_addr.s_addr = net_ipv4;
        sendto(us, reinterpret_cast<const char*>(w.buf.data()), static_cast<int>(w.buf.size()), 0,
               reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
    };

    // Global LAN broadcast + loopback (for local testing on same PC)
    send_to_addr(htonl(INADDR_BROADCAST));
    send_to_addr(htonl(INADDR_LOOPBACK));

#ifndef _WIN32
    // Also send to each active interface's subnet broadcast address
    struct ifaddrs* ifaddr = nullptr;
    if (getifaddrs(&ifaddr) == 0 && ifaddr) {
        for (auto* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
            if (!ifa->ifa_broadaddr || ifa->ifa_broadaddr->sa_family != AF_INET) continue;
            if (!(ifa->ifa_flags & IFF_UP) || !(ifa->ifa_flags & IFF_BROADCAST)) continue;
            auto* bsin = reinterpret_cast<sockaddr_in*>(ifa->ifa_broadaddr);
            if (bsin->sin_addr.s_addr != htonl(INADDR_BROADCAST) &&
                bsin->sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
                send_to_addr(bsin->sin_addr.s_addr);
            }
        }
        freeifaddrs(ifaddr);
    }
#endif
}

void LanHost::accept_new_clients(double now_sec) {
    if (listen_sock_ == -1) return;
    SockType ls = static_cast<SockType>(listen_sock_);

    for (int iter = 0; iter < 8; ++iter) {
        sockaddr_in caddr{};
        socklen_t clen = sizeof(caddr);
        SockType cs = accept(ls, reinterpret_cast<sockaddr*>(&caddr), &clen);
        if (cs == kInvalidSock) break;

        if (clients_.size() + 1 >= max_players_) {
            close_raw_socket(cs);
            continue;
        }

        set_nonblocking(cs);
        set_tcp_nodelay(cs);

        ClientPeer peer{};
        peer.sock = static_cast<intptr_t>(cs);
        peer.id = next_player_id_++;
        char ip_buf[INET_ADDRSTRLEN]{};
        if (inet_ntop(AF_INET, &caddr.sin_addr, ip_buf, sizeof(ip_buf))) {
            peer.ip = ip_buf;
        }
        peer.state.id = peer.id;
        peer.state.name = "Player" + std::to_string(peer.id);
        peer.state.tint = player_tint_for_id(peer.id);
        peer.last_rx_sec = now_sec;
        clients_.push_back(std::move(peer));
    }
}

void LanHost::queue_packet(ClientPeer& peer, uint8_t type, const std::vector<uint8_t>& payload) {
    if (peer.send_buf.size() > 8u * 1024u * 1024u) return; // safety cap
    append_framed_packet(peer.send_buf, type, payload);
}

void LanHost::broadcast_packet(uint8_t type, const std::vector<uint8_t>& payload, uint32_t exclude_id) {
    for (auto& c : clients_) {
        if (!c.welcomed || c.id == exclude_id) continue;
        queue_packet(c, type, payload);
    }
}

bool LanHost::flush_send(ClientPeer& peer) {
    if (peer.send_buf.empty()) return true;
    SockType s = static_cast<SockType>(peer.sock);
    while (!peer.send_buf.empty()) {
        int sent = static_cast<int>(send(s, reinterpret_cast<const char*>(peer.send_buf.data()),
                                         static_cast<int>(peer.send_buf.size()), send_flags()));
        if (sent > 0) {
            peer.send_buf.erase(peer.send_buf.begin(), peer.send_buf.begin() + sent);
        } else if (sent < 0 && sock_would_block()) {
            break;
        } else {
            return false;
        }
    }
    return true;
}

void LanHost::handle_client_packet(ClientPeer& peer,
                                   uint8_t type,
                                   const uint8_t* data,
                                   size_t len,
                                   const Vec3& spawn_pos,
                                   const std::function<std::vector<BlockEditEntry>()>& get_world_edits) {
    ByteReader r(data, len);
    switch (type) {
        case MSG_C2S_HELLO: {
            uint16_t proto = r.u16();
            std::string pname = r.str(32);
            if (!r.ok || proto != kLanProtocolVersion) return;
            if (!pname.empty()) peer.state.name = pname;
            peer.state.position = spawn_pos;
            peer.state.tint = player_tint_for_id(peer.id);
            peer.welcomed = true;

            // Send WELCOME
            ByteWriter w;
            w.u32(peer.id);
            w.i32(seed_);
            w.u8(creative_mode_ ? 1 : 0);
            w.f32(time_hour_);
            w.f32(time_scale_);
            w.vec3(spawn_pos);
            w.str(world_name_, 48);
            queue_packet(peer, MSG_S2C_WELCOME, w.buf);

            // Send existing world edits in batches so client sees all prior builds/digs
            if (get_world_edits) {
                auto edits = get_world_edits();
                constexpr size_t kBatch = 2048;
                for (size_t off = 0; off < edits.size(); off += kBatch) {
                    size_t cnt = std::min(kBatch, edits.size() - off);
                    ByteWriter ew;
                    ew.u32(static_cast<uint32_t>(cnt));
                    for (size_t i = 0; i < cnt; ++i) {
                        const auto& e = edits[off + i];
                        ew.i32(e.wx);
                        ew.i32(e.wy);
                        ew.i32(e.wz);
                        ew.u32(e.block);
                    }
                    queue_packet(peer, MSG_S2C_WORLD_EDITS, ew.buf);
                }
            }

            std::string join_msg = peer.state.name + " joined the game";
            pending_status_.push_back(join_msg);
            broadcast_chat(0, "LAN", join_msg);
            send_discovery_broadcast();
            break;
        }
        case MSG_C2S_PLAYER_STATE: {
            if (!peer.welcomed) return;
            Vec3 pos = r.vec3();
            float yaw = r.f32();
            float pitch = r.f32();
            float body_yaw = r.f32();
            float walk_phase = r.f32();
            float move_norm = r.f32();
            float arm_swing = r.f32();
            uint8_t flags = r.u8();
            int16_t hp = r.i16();
            if (!r.ok) return;
            peer.state.position = pos;
            peer.state.yaw = yaw;
            peer.state.pitch = pitch;
            peer.state.body_yaw = body_yaw;
            peer.state.walk_phase = walk_phase;
            peer.state.move_speed_norm = move_norm;
            peer.state.arm_swing = arm_swing;
            peer.state.sneaking = (flags & 1u) != 0;
            peer.state.hurt = (flags & 2u) != 0;
            peer.state.hp = hp;
            break;
        }
        case MSG_C2S_SET_BLOCK: {
            if (!peer.welcomed) return;
            int32_t wx = r.i32();
            int32_t wy = r.i32();
            int32_t wz = r.i32();
            voxel::Block blk = r.u32();
            if (!r.ok) return;
            pending_block_edits_.push_back({wx, wy, wz, blk, peer.id});
            broadcast_block_edit(wx, wy, wz, blk, peer.id);
            break;
        }
        case MSG_C2S_ATTACK_MOB: {
            if (!peer.welcomed) return;
            uint32_t mob_id = r.u32();
            float dmg = r.f32();
            Vec3 dir = r.vec3();
            if (!r.ok) return;
            pending_attacks_.push_back({peer.id, mob_id, dmg, dir});
            break;
        }
        case MSG_C2S_CHAT: {
            if (!peer.welcomed) return;
            std::string txt = r.str(200);
            if (!r.ok || txt.empty()) return;
            pending_chats_.push_back({peer.id, peer.state.name, txt});
            broadcast_chat(peer.id, peer.state.name, txt);
            break;
        }
        default:
            break;
    }
}

void LanHost::poll(double now_sec,
                   const Vec3& spawn_pos,
                   const std::function<std::vector<BlockEditEntry>()>& get_world_edits,
                   const std::vector<NetMobState>& mobs,
                   const std::vector<NetProjectileState>& projectiles) {
    if (!running_) return;

    // Periodic LAN discovery broadcast (every 1.0s)
    if (now_sec - last_broadcast_sec_ >= 1.0) {
        last_broadcast_sec_ = now_sec;
        send_discovery_broadcast();
    }

    accept_new_clients(now_sec);

    uint8_t tmp[8192];
    for (auto it = clients_.begin(); it != clients_.end();) {
        SockType cs = static_cast<SockType>(it->sock);
        bool alive = true;
        bool peer_eof = false;

        // Read available bytes
        for (int iter = 0; iter < 16; ++iter) {
            int n = static_cast<int>(recv(cs, reinterpret_cast<char*>(tmp), sizeof(tmp), 0));
            if (n > 0) {
                it->recv_buf.insert(it->recv_buf.end(), tmp, tmp + n);
                it->last_rx_sec = now_sec;
            } else if (n == 0) {
                peer_eof = true;
                break;
            } else {
                if (!sock_would_block()) alive = false;
                break;
            }
        }

        // Parse framed packets (always drain before honoring peer_eof)
        while (alive && it->recv_buf.size() >= 4) {
            uint32_t frame_len = uint32_t(it->recv_buf[0]) |
                                 (uint32_t(it->recv_buf[1]) << 8) |
                                 (uint32_t(it->recv_buf[2]) << 16) |
                                 (uint32_t(it->recv_buf[3]) << 24);
            if (frame_len == 0 || frame_len > kMaxPacketPayload) {
                alive = false;
                break;
            }
            if (it->recv_buf.size() < 4u + frame_len) break;

            uint8_t msg_type = it->recv_buf[4];
            const uint8_t* payload = it->recv_buf.data() + 5;
            size_t payload_len = frame_len - 1;
            handle_client_packet(*it, msg_type, payload, payload_len, spawn_pos, get_world_edits);
            it->recv_buf.erase(it->recv_buf.begin(), it->recv_buf.begin() + ptrdiff_t(4u + frame_len));
        }

        if (peer_eof) alive = false;

        if (alive && !flush_send(*it)) {
            alive = false;
        }

        // Drop un-welcomed stale connections after 8s
        if (alive && !it->welcomed && (now_sec - it->last_rx_sec) > 8.0) {
            alive = false;
        }

        if (!alive) {
            bool was_welcomed = it->welcomed;
            std::string left_name = it->state.name;
            close_raw_socket(cs);
            it = clients_.erase(it);
            if (was_welcomed) {
                std::string left_msg = left_name + " left the game";
                pending_status_.push_back(left_msg);
                broadcast_chat(0, "LAN", left_msg);
                send_discovery_broadcast();
            }
        } else {
            ++it;
        }
    }

    // Broadcast player snapshots (~20 Hz)
    if (!clients_.empty() && (now_sec - last_player_snap_sec_) >= 0.05) {
        last_player_snap_sec_ = now_sec;
        ByteWriter w;
        w.f32(time_hour_);
        w.u8(creative_mode_ ? 1 : 0);

        uint16_t pcount = 1;
        for (const auto& c : clients_) {
            if (c.welcomed) ++pcount;
        }
        w.u16(pcount);
        write_player_state(w, host_state_);
        for (const auto& c : clients_) {
            if (c.welcomed) write_player_state(w, c.state);
        }
        broadcast_packet(MSG_S2C_PLAYERS_SNAPSHOT, w.buf);
    }

    // Broadcast mob snapshots (~15 Hz)
    if (!clients_.empty() && (now_sec - last_mob_snap_sec_) >= 0.066) {
        last_mob_snap_sec_ = now_sec;
        ByteWriter w;
        uint16_t mcnt = static_cast<uint16_t>(std::min<size_t>(mobs.size(), 512));
        w.u16(mcnt);
        for (uint16_t i = 0; i < mcnt; ++i) {
            const auto& m = mobs[i];
            w.u32(m.id);
            w.u8(m.type);
            w.vec3(m.position);
            w.f32(m.yaw);
            w.f32(m.head_yaw);
            w.f32(m.walk_phase);
            w.f32(m.move_speed_norm);
            w.f32(m.hp);
            w.f32(m.max_hp);
            w.f32(m.hurt_timer);
            w.vec4(m.tint);
        }
        uint16_t pcnt = static_cast<uint16_t>(std::min<size_t>(projectiles.size(), 128));
        w.u16(pcnt);
        for (uint16_t i = 0; i < pcnt; ++i) {
            w.vec3(projectiles[i].position);
            w.vec3(projectiles[i].velocity);
        }
        broadcast_packet(MSG_S2C_MOBS_SNAPSHOT, w.buf);
    }

    // Flush outgoing buffers
    for (auto& c : clients_) {
        flush_send(c);
    }
}

void LanHost::broadcast_block_edit(int32_t wx, int32_t wy, int32_t wz, voxel::Block block, uint32_t actor_id) {
    if (!running_) return;
    ByteWriter w;
    w.i32(wx);
    w.i32(wy);
    w.i32(wz);
    w.u32(block);
    w.u32(actor_id);
    broadcast_packet(MSG_S2C_SET_BLOCK, w.buf, actor_id);
}

void LanHost::broadcast_chat(uint32_t sender_id, const std::string& sender_name, const std::string& text) {
    if (!running_) return;
    ByteWriter w;
    w.u32(sender_id);
    w.str(sender_name, 32);
    w.str(text, 200);
    broadcast_packet(MSG_S2C_CHAT, w.buf);
}

void LanHost::send_attack_result(uint32_t client_id, const NetAttackMobResult& res) {
    if (!running_) return;
    for (auto& c : clients_) {
        if (c.id == client_id && c.welcomed) {
            ByteWriter w;
            w.u8(res.killed ? 1 : 0);
            w.u8(res.mob_type);
            w.u16(res.experience);
            w.str(res.msg, 128);
            const size_t drop_count = std::min<size_t>(res.drops.size(), 64);
            w.u8(static_cast<uint8_t>(drop_count));
            for (size_t i = 0; i < drop_count; ++i) {
                w.u16(res.drops[i].item_id);
                w.u16(res.drops[i].count);
            }
            queue_packet(c, MSG_S2C_ATTACK_RESULT, w.buf);
            break;
        }
    }
}

void LanHost::send_player_damage(uint32_t client_id, const NetPlayerDamage& dmg) {
    if (!running_) return;
    for (auto& c : clients_) {
        if (c.id == client_id && c.welcomed) {
            ByteWriter w;
            w.i16(dmg.damage);
            w.vec3(dmg.knockback);
            queue_packet(c, MSG_S2C_PLAYER_DAMAGE, w.buf);
            break;
        }
    }
}

std::vector<NetBlockEdit> LanHost::take_block_edits() {
    std::vector<NetBlockEdit> out;
    out.swap(pending_block_edits_);
    return out;
}

std::vector<NetAttackMobReq> LanHost::take_attack_requests() {
    std::vector<NetAttackMobReq> out;
    out.swap(pending_attacks_);
    return out;
}

std::vector<NetChatMessage> LanHost::take_chat_messages() {
    std::vector<NetChatMessage> out;
    out.swap(pending_chats_);
    return out;
}

std::vector<std::string> LanHost::take_status_events() {
    std::vector<std::string> out;
    out.swap(pending_status_);
    return out;
}

std::vector<NetPlayerState> LanHost::remote_players() const {
    std::vector<NetPlayerState> out;
    out.reserve(clients_.size());
    for (const auto& c : clients_) {
        if (c.welcomed) out.push_back(c.state);
    }
    return out;
}

// ============================================================
// LanClient
// ============================================================

LanClient::LanClient() = default;

LanClient::~LanClient() {
    disconnect();
}

bool LanClient::connect(const std::string& ip, uint16_t port, const std::string& player_name, std::string& out_error) {
    ensure_net_init();
    disconnect();
    out_error.clear();

    if (ip.empty() || port == 0) {
        out_error = "Invalid server address.";
        return false;
    }

    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    std::string port_str = std::to_string(port);
    if (getaddrinfo(ip.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
        out_error = "Could not resolve host: " + ip;
        return false;
    }

    SockType s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == kInvalidSock) {
        freeaddrinfo(res);
        out_error = "Failed to create socket.";
        return false;
    }

    set_nonblocking(s);
    set_tcp_nodelay(s);

    int rc = ::connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen));
    freeaddrinfo(res);

    if (rc != 0 && !sock_would_block()) {
        close_raw_socket(s);
        out_error = "Connection refused by " + ip + ":" + port_str;
        return false;
    }

    sock_ = static_cast<intptr_t>(s);
    connected_ = true;
    connecting_ = (rc != 0);
    hello_sent_ = false;
    welcomed_ = false;
    player_id_ = 0;
    player_name_ = player_name.empty() ? default_player_name() : player_name;
    server_ip_ = ip;
    server_port_ = port;
    disconnect_reason_.clear();
    recv_buf_.clear();
    send_buf_.clear();
    remote_players_.clear();
    total_players_ = 1;
    connect_start_sec_ = -1.0;
    last_rx_sec_ = -1.0;
    last_state_send_sec_ = -10.0;
    has_pending_welcome_ = false;
    has_mob_snapshot_ = false;
    has_world_sync_ = false;

    if (!connecting_) {
        ByteWriter w;
        w.u16(kLanProtocolVersion);
        w.str(player_name_, 32);
        queue_packet(MSG_C2S_HELLO, w.buf);
        hello_sent_ = true;
        flush_send();
    }
    return true;
}

void LanClient::close_socket(const std::string& reason) {
    if (sock_ != -1) {
        close_raw_socket(static_cast<SockType>(sock_));
        sock_ = -1;
    }
    connected_ = false;
    connecting_ = false;
    hello_sent_ = false;
    welcomed_ = false;
    if (!reason.empty()) disconnect_reason_ = reason;
}

void LanClient::disconnect() {
    close_socket("");
    recv_buf_.clear();
    send_buf_.clear();
    remote_players_.clear();
    pending_block_edits_.clear();
    pending_attack_results_.clear();
    pending_damages_.clear();
    pending_chats_.clear();
    latest_mobs_.clear();
    latest_projs_.clear();
    has_pending_welcome_ = false;
    has_mob_snapshot_ = false;
    has_world_sync_ = false;
    player_id_ = 0;
}

void LanClient::queue_packet(uint8_t type, const std::vector<uint8_t>& payload) {
    if (!connected_) return;
    if (send_buf_.size() > 4u * 1024u * 1024u) return;
    append_framed_packet(send_buf_, type, payload);
}

bool LanClient::flush_send() {
    if (!connected_ || sock_ == -1 || send_buf_.empty()) return true;
    SockType s = static_cast<SockType>(sock_);
    while (!send_buf_.empty()) {
        int sent = static_cast<int>(send(s, reinterpret_cast<const char*>(send_buf_.data()),
                                         static_cast<int>(send_buf_.size()), send_flags()));
        if (sent > 0) {
            send_buf_.erase(send_buf_.begin(), send_buf_.begin() + sent);
        } else if (sent < 0 && sock_would_block()) {
            break;
        } else {
            return false;
        }
    }
    return true;
}

void LanClient::handle_packet(uint8_t type, const uint8_t* data, size_t len) {
    ByteReader r(data, len);
    switch (type) {
        case MSG_S2C_WELCOME: {
            NetWelcomeData wd{};
            wd.assigned_player_id = r.u32();
            wd.seed = r.i32();
            wd.creative_mode = r.u8() != 0;
            wd.time_hour = r.f32();
            wd.time_scale = r.f32();
            wd.spawn_pos = r.vec3();
            wd.world_name = r.str(48);
            if (!r.ok) return;
            player_id_ = wd.assigned_player_id;
            welcomed_ = true;
            pending_welcome_ = wd;
            has_pending_welcome_ = true;
            server_time_hour_ = wd.time_hour;
            server_creative_mode_ = wd.creative_mode;
            break;
        }
        case MSG_S2C_WORLD_EDITS: {
            uint32_t cnt = r.u32();
            if (!r.ok || cnt > 65536) return;
            pending_block_edits_.reserve(pending_block_edits_.size() + cnt);
            for (uint32_t i = 0; i < cnt && r.ok; ++i) {
                int32_t wx = r.i32();
                int32_t wy = r.i32();
                int32_t wz = r.i32();
                voxel::Block blk = r.u32();
                if (r.ok) pending_block_edits_.push_back({wx, wy, wz, blk, 0});
            }
            break;
        }
        case MSG_S2C_PLAYERS_SNAPSHOT: {
            float hour = r.f32();
            bool creative = r.u8() != 0;
            uint16_t cnt = r.u16();
            if (!r.ok || cnt > 128) return;
            std::vector<NetPlayerState> others;
            others.reserve(cnt);
            for (uint16_t i = 0; i < cnt && r.ok; ++i) {
                NetPlayerState ps = read_player_state(r);
                if (r.ok && ps.id != player_id_) {
                    others.push_back(std::move(ps));
                }
            }
            if (!r.ok) return;
            remote_players_ = std::move(others);
            total_players_ = cnt;
            server_time_hour_ = hour;
            server_creative_mode_ = creative;
            has_world_sync_ = true;
            break;
        }
        case MSG_S2C_SET_BLOCK: {
            int32_t wx = r.i32();
            int32_t wy = r.i32();
            int32_t wz = r.i32();
            voxel::Block blk = r.u32();
            uint32_t actor = r.u32();
            if (!r.ok) return;
            if (actor != player_id_) {
                pending_block_edits_.push_back({wx, wy, wz, blk, actor});
            }
            break;
        }
        case MSG_S2C_MOBS_SNAPSHOT: {
            uint16_t mcnt = r.u16();
            if (!r.ok || mcnt > 512) return;
            std::vector<NetMobState> mobs;
            mobs.reserve(mcnt);
            for (uint16_t i = 0; i < mcnt && r.ok; ++i) {
                NetMobState m{};
                m.id = r.u32();
                m.type = r.u8();
                m.position = r.vec3();
                m.yaw = r.f32();
                m.head_yaw = r.f32();
                m.walk_phase = r.f32();
                m.move_speed_norm = r.f32();
                m.hp = r.f32();
                m.max_hp = r.f32();
                m.hurt_timer = r.f32();
                m.tint = r.vec4();
                if (r.ok) mobs.push_back(m);
            }
            uint16_t pcnt = r.u16();
            if (!r.ok || pcnt > 128) return;
            std::vector<NetProjectileState> projs;
            projs.reserve(pcnt);
            for (uint16_t i = 0; i < pcnt && r.ok; ++i) {
                NetProjectileState p{};
                p.position = r.vec3();
                p.velocity = r.vec3();
                if (r.ok) projs.push_back(p);
            }
            if (!r.ok) return;
            latest_mobs_ = std::move(mobs);
            latest_projs_ = std::move(projs);
            has_mob_snapshot_ = true;
            break;
        }
        case MSG_S2C_ATTACK_RESULT: {
            NetAttackMobResult res{};
            res.killed = r.u8() != 0;
            res.mob_type = r.u8();
            res.experience = r.u16();
            res.msg = r.str(128);
            const uint8_t drop_count = r.u8();
            if (drop_count > 64) { r.ok = false; break; }
            res.drops.reserve(drop_count);
            for (uint8_t i = 0; i < drop_count && r.ok; ++i) {
                NetMobDrop drop{};
                drop.item_id = r.u16();
                drop.count = r.u16();
                if (drop.item_id == 0 || drop.count == 0) { r.ok = false; break; }
                res.drops.push_back(drop);
            }
            if (r.ok) pending_attack_results_.push_back(std::move(res));
            break;
        }
        case MSG_S2C_PLAYER_DAMAGE: {
            NetPlayerDamage dmg{};
            dmg.damage = r.i16();
            dmg.knockback = r.vec3();
            if (r.ok) pending_damages_.push_back(dmg);
            break;
        }
        case MSG_S2C_CHAT: {
            NetChatMessage cm{};
            cm.sender_id = r.u32();
            cm.sender_name = r.str(32);
            cm.text = r.str(200);
            if (r.ok) pending_chats_.push_back(std::move(cm));
            break;
        }
        case MSG_S2C_HOST_CLOSING: {
            std::string reason = r.str(128);
            close_socket(reason.empty() ? "Host closed the world." : reason);
            break;
        }
        default:
            break;
    }
}

void LanClient::poll(double now_sec) {
    if (!connected_ || sock_ == -1) return;
    if (connect_start_sec_ < 0.0) connect_start_sec_ = now_sec;
    if (last_rx_sec_ < 0.0) last_rx_sec_ = now_sec;

    SockType s = static_cast<SockType>(sock_);

    if (connecting_) {
        fd_set wfds, efds;
        FD_ZERO(&wfds);
        FD_ZERO(&efds);
        FD_SET(s, &wfds);
        FD_SET(s, &efds);
        timeval tv{0, 0};
        int ready = select(static_cast<int>(s) + 1, nullptr, &wfds, &efds, &tv);
        if (ready > 0) {
            int err = 0;
            socklen_t elen = sizeof(err);
            if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &elen) != 0 || err != 0) {
                close_socket("Could not connect to " + server_ip_ + ":" + std::to_string(server_port_));
                return;
            }
            connecting_ = false;
            last_rx_sec_ = now_sec;
            if (!hello_sent_) {
                ByteWriter w;
                w.u16(kLanProtocolVersion);
                w.str(player_name_, 32);
                queue_packet(MSG_C2S_HELLO, w.buf);
                hello_sent_ = true;
            }
        } else if (now_sec - connect_start_sec_ > 4.0) {
            close_socket("Connection timed out.");
            return;
        } else {
            return;
        }
    }

    if (!flush_send()) {
        close_socket("Disconnected from host.");
        return;
    }

    uint8_t tmp[16384];
    bool peer_eof = false;
    bool rx_err = false;
    for (int iter = 0; iter < 32 && connected_; ++iter) {
        int n = static_cast<int>(recv(s, reinterpret_cast<char*>(tmp), sizeof(tmp), 0));
        if (n > 0) {
            recv_buf_.insert(recv_buf_.end(), tmp, tmp + n);
            last_rx_sec_ = now_sec;
        } else if (n == 0) {
            peer_eof = true;
            break;
        } else {
            if (!sock_would_block()) {
                rx_err = true;
            }
            break;
        }
    }

    while (connected_ && recv_buf_.size() >= 4) {
        uint32_t frame_len = uint32_t(recv_buf_[0]) |
                             (uint32_t(recv_buf_[1]) << 8) |
                             (uint32_t(recv_buf_[2]) << 16) |
                             (uint32_t(recv_buf_[3]) << 24);
        if (frame_len == 0 || frame_len > kMaxPacketPayload) {
            close_socket("Protocol error.");
            return;
        }
        if (recv_buf_.size() < 4u + frame_len) break;

        uint8_t msg_type = recv_buf_[4];
        const uint8_t* payload = recv_buf_.data() + 5;
        size_t payload_len = frame_len - 1;
        handle_packet(msg_type, payload, payload_len);
        if (!connected_) return;
        recv_buf_.erase(recv_buf_.begin(), recv_buf_.begin() + ptrdiff_t(4u + frame_len));
    }

    if (peer_eof) {
        close_socket(disconnect_reason_.empty() ? "Host disconnected." : disconnect_reason_);
        return;
    }
    if (rx_err) {
        close_socket("Connection lost.");
        return;
    }

    if (connected_ && !welcomed_ && (now_sec - connect_start_sec_) > 5.0) {
        close_socket("Timed out waiting for host handshake.");
        return;
    }

    flush_send();
}

void LanClient::send_player_state(const NetPlayerState& state, double now_sec) {
    if (!connected_ || !welcomed_) return;
    if (now_sec - last_state_send_sec_ < 0.05) return;
    last_state_send_sec_ = now_sec;

    ByteWriter w;
    w.vec3(state.position);
    w.f32(state.yaw);
    w.f32(state.pitch);
    w.f32(state.body_yaw);
    w.f32(state.walk_phase);
    w.f32(state.move_speed_norm);
    w.f32(state.arm_swing);
    uint8_t flags = (state.sneaking ? 1u : 0u) | (state.hurt ? 2u : 0u);
    w.u8(flags);
    w.i16(state.hp);
    queue_packet(MSG_C2S_PLAYER_STATE, w.buf);
}

void LanClient::send_set_block(int32_t wx, int32_t wy, int32_t wz, voxel::Block block) {
    if (!connected_ || !welcomed_) return;
    ByteWriter w;
    w.i32(wx);
    w.i32(wy);
    w.i32(wz);
    w.u32(block);
    queue_packet(MSG_C2S_SET_BLOCK, w.buf);
}

void LanClient::send_attack_mob(uint32_t mob_id, float damage, const Vec3& ray_dir) {
    if (!connected_ || !welcomed_) return;
    ByteWriter w;
    w.u32(mob_id);
    w.f32(damage);
    w.vec3(ray_dir);
    queue_packet(MSG_C2S_ATTACK_MOB, w.buf);
}

void LanClient::send_chat(const std::string& text) {
    if (!connected_ || !welcomed_ || text.empty()) return;
    ByteWriter w;
    w.str(text, 200);
    queue_packet(MSG_C2S_CHAT, w.buf);
}

bool LanClient::take_welcome(NetWelcomeData& out) {
    if (!has_pending_welcome_) return false;
    out = pending_welcome_;
    has_pending_welcome_ = false;
    return true;
}

std::vector<NetBlockEdit> LanClient::take_block_edits() {
    std::vector<NetBlockEdit> out;
    out.swap(pending_block_edits_);
    return out;
}

std::vector<NetAttackMobResult> LanClient::take_attack_results() {
    std::vector<NetAttackMobResult> out;
    out.swap(pending_attack_results_);
    return out;
}

std::vector<NetPlayerDamage> LanClient::take_player_damages() {
    std::vector<NetPlayerDamage> out;
    out.swap(pending_damages_);
    return out;
}

std::vector<NetChatMessage> LanClient::take_chat_messages() {
    std::vector<NetChatMessage> out;
    out.swap(pending_chats_);
    return out;
}

bool LanClient::take_mob_snapshot(std::vector<NetMobState>& out_mobs, std::vector<NetProjectileState>& out_projs) {
    if (!has_mob_snapshot_) return false;
    out_mobs = std::move(latest_mobs_);
    out_projs = std::move(latest_projs_);
    has_mob_snapshot_ = false;
    return true;
}

bool LanClient::take_server_world_sync(float& out_hour, bool& out_creative) {
    if (!has_world_sync_) return false;
    out_hour = server_time_hour_;
    out_creative = server_creative_mode_;
    has_world_sync_ = false;
    return true;
}

} // namespace vox
