#pragma once
// Mirrored in Sender/src/remote_shortcuts.hpp so each app builds independently.
#include "lan_discovery.hpp"
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/crypto.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#endif
#include <array>
#include <optional>
#include <string_view>
#include <utility>

namespace remote_shortcuts {
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
using namespace std::chrono_literals;
static constexpr uint16_t port = 39571;
static constexpr auto lease_time = 650ms;
static constexpr auto request_time = 220ms;
static constexpr auto pulse = 125ms;
static constexpr auto retry_time = 50ms;

using Key = std::array<uint8_t, 32>;
enum class Type : uint8_t { hello = 1, challenge, request, result };
// Control packets carry actions, never pressed keys or raw mouse commands.
enum class Action : uint8_t {
    ping, arm, disarm, show_preview, hide_preview, show_status, next_model,
    previous_page, next_page, test, goodbye, capture,
};
enum class Outcome : uint8_t { none, applied, blocked };
struct Binding { Action action; uint8_t key; };
inline constexpr Binding fixed_bindings[] = {
    {Action::arm, 'A'}, {Action::disarm, 0x79}, // F10; Ctrl+Alt+Delete is reserved on Windows.
    {Action::show_preview, 'V'}, {Action::hide_preview, 'H'}, {Action::show_status, 'U'},
    {Action::previous_page, 'Q'}, {Action::next_page, 'E'}, {Action::capture, 'C'},
};
inline bool usable_model_key(uint8_t key) {
    if (key < 8 || key > 254 || key == 0x2E || key == 0x10 || key == 0x11 || key == 0x12 ||
        (key >= 0xA0 && key <= 0xA5)) return false;
    return std::none_of(std::begin(fixed_bindings), std::end(fixed_bindings),
                        [key](Binding binding) { return binding.key == key; });
}

enum State : uint8_t { armed = 1, preview_shown = 2, model_key_enabled = 4 };
struct Message {
    Type type{};
    Action action{};
    Outcome outcome{};
    uint64_t client{}, token{}, sequence{};
    uint8_t state{}, model_key{};
};
inline bool random_bytes(std::span<uint8_t> bytes) {
#ifdef _WIN32
    return BCryptGenRandom(nullptr, bytes.data(), ULONG(bytes.size()),
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    return RAND_bytes(bytes.data(), int(bytes.size())) == 1;
#endif
}
inline uint64_t random_token() {
    uint64_t result{};
    if (!random_bytes({reinterpret_cast<uint8_t*>(&result), sizeof(result)}))
        return 0;
    return result;
}
inline std::optional<Key> new_key() {
    Key key{};
    return random_bytes(key) ? std::optional<Key>{key} : std::nullopt;
}
inline std::string key_text(const Key& key) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(64);
    for (const auto b : key) {
        result.push_back(hex[b >> 4]);
        result.push_back(hex[b & 15]);
    }
    return result;
}
inline std::optional<Key> parse_key(std::string_view text) {
    if (text.size() != 64) return {};
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    Key key{};
    for (size_t i = 0; i < key.size(); ++i) {
        const int a = digit(text[i * 2]), b = digit(text[i * 2 + 1]);
        if (a < 0 || b < 0) return {};
        key[i] = uint8_t(a * 16 + b);
    }
    return key;
}
inline bool sign(const Key& key, std::span<const uint8_t> data, std::span<uint8_t, 32> tag) {
#ifdef _WIN32
    struct Algorithm {
        BCRYPT_ALG_HANDLE handle{};
        Algorithm() {
            if (BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr,
                                            BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0)
                handle = nullptr;
        }
        ~Algorithm() { if (handle) BCryptCloseAlgorithmProvider(handle, 0); }
    };
    static const Algorithm hmac;
    return hmac.handle &&
        BCryptHash(hmac.handle, const_cast<PUCHAR>(key.data()), ULONG(key.size()),
                   const_cast<PUCHAR>(data.data()), ULONG(data.size()), tag.data(), ULONG(tag.size())) == 0;
#else
    unsigned len = 0;
    return HMAC(EVP_sha256(), key.data(), int(key.size()), data.data(), data.size(),
                tag.data(), &len) && len == tag.size();
#endif
}
inline bool tags_equal(std::span<const uint8_t, 32> a, std::span<const uint8_t, 32> b) {
#ifdef _WIN32
    // Volatile read/write per iteration keeps the loop independent of the matching prefix.
    volatile uint8_t difference = 0;
    for (size_t i = 0; i < a.size(); ++i)
        difference = uint8_t(difference | (a[i] ^ b[i]));
    return difference == 0;
#else
    return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
#endif
}
using Packet = std::array<uint8_t, 72>;
inline bool valid(const Message& m) {
    if (!m.client || (m.state & ~uint8_t(7)) || (m.model_key && m.model_key < 8) ||
        uint8_t(m.action) > uint8_t(Action::capture))
        return false;
    switch (m.type) {
    case Type::hello:
        return !m.token && !m.sequence && m.action == Action::ping &&
               m.outcome == Outcome::none && !m.state && !m.model_key;
    case Type::challenge:
        return m.token && !m.sequence && m.action == Action::ping && m.outcome == Outcome::none;
    case Type::request:
        return m.token && m.sequence && m.outcome == Outcome::none && !m.state && !m.model_key;
    case Type::result:
        return m.token && m.sequence && (m.outcome == Outcome::applied || m.outcome == Outcome::blocked);
    }
    return false;
}
inline std::optional<Packet> encode(const Message& m, const Key& key) {
    if (!valid(m)) return {};
    Packet p{};
    std::memcpy(p.data(), "UVK1", 4);
    p[4] = uint8_t(m.type); p[5] = uint8_t(m.action); p[6] = uint8_t(m.outcome);
    lan_discovery::put64(p.data() + 8, m.client);
    lan_discovery::put64(p.data() + 16, m.token);
    lan_discovery::put64(p.data() + 24, m.sequence);
    p[32] = m.state; p[33] = m.model_key;
    if (!sign(key, {p.data(), 40}, std::span<uint8_t, 32>{p.data() + 40, 32})) return {};
    return p;
}
inline std::optional<Message> decode(std::span<const uint8_t> p, const Key& key) {
    if (p.size() != Packet{}.size() || std::memcmp(p.data(), "UVK1", 4) || p[7] ||
        std::any_of(p.begin() + 34, p.begin() + 40, [](auto b) { return b != 0; }))
        return {};
    Key tag{};
    if (!sign(key, p.first(40), tag) || !tags_equal(tag, std::span<const uint8_t, 32>{p.data() + 40, 32}))
        return {};
    Message m{Type(p[4]), Action(p[5]), Outcome(p[6]), lan_discovery::get64(p.data() + 8),
              lan_discovery::get64(p.data() + 16), lan_discovery::get64(p.data() + 24), p[32], p[33]};
    return valid(m) ? std::optional<Message>{m} : std::nullopt;
}
inline bool same_endpoint(const lan_discovery::Endpoint& a, const lan_discovery::Endpoint& b) {
    return a.port == b.port && a.ip == b.ip;
}
struct StateSnapshot { uint8_t flags{}, model_key{}; };

class Server {
    lan_discovery::Socket socket_;
    Key key_;
    uint64_t client_{}, token_{}, last_seq_{};
    Time ends_{}, last_renewed_{};
    lan_discovery::Endpoint peer_{};
    std::optional<Message> last_reply_;
    bool confirmed_{false};
    void send(const Message& m) {
        if (const auto p = encode(m, key_)) socket_.send(*p, peer_);
    }
    template<class Lost>
    void expire(Lost& lost) {
        if (confirmed_) lost();
        client_ = token_ = last_seq_ = 0;
        last_reply_.reset();
        confirmed_ = false;
    }

  public:
    explicit Server(Key key, const std::string& bind_ip = "0.0.0.0", uint16_t bind_port = port)
        : socket_(bind_port, bind_ip), key_(key) {}
    bool connected() const { return confirmed_ && Clock::now() < ends_; }
    uint16_t bound_port() const { return socket_.port(); }

    // The action callback runs once per request, on the application's owning thread.
    template<class Dispatch, class Snapshot, class Lost>
    void poll(Dispatch dispatch, Snapshot snapshot, Lost lost) {
        if (client_ && Clock::now() >= ends_) expire(lost);
        Packet packet{};
        for (int count = 0; count < 16; ++count) {
            lan_discovery::Endpoint from;
            const int n = socket_.receive(packet, from, 0);
            if (n <= 0) break;
            const auto m = decode({packet.data(), size_t(n)}, key_);
            if (!m) continue;
            const auto now = Clock::now();
            if (client_ && now >= ends_) expire(lost);
            if (m->type == Type::hello) {
                if (!client_) {
                    token_ = random_token();
                    if (!token_) continue;
                    client_ = m->client;
                    peer_ = from;
                    ends_ = now + lease_time;
                }
                if (!confirmed_ && m->client == client_ && same_endpoint(from, peer_)) {
                    const auto state = snapshot();
                    send({Type::challenge, Action::ping, Outcome::none, client_, token_, 0,
                          state.flags, state.model_key});
                }
                continue;
            }
            if (m->type != Type::request || m->client != client_ || m->token != token_ ||
                !same_endpoint(from, peer_) || m->sequence < last_seq_)
                continue;
            if (m->sequence == last_seq_) {
                if (last_reply_ && last_reply_->action == m->action) send(*last_reply_);
                continue; // Duplicates never dispatch or renew the lease.
            }
            if (!confirmed_ && m->action != Action::ping) continue;
            const bool stale = confirmed_ && now - last_renewed_ >= request_time &&
                m->action != Action::ping && m->action != Action::disarm && m->action != Action::goodbye;
            last_seq_ = m->sequence;
            confirmed_ = true;
            if (!stale) {
                last_renewed_ = now;
                ends_ = now + lease_time;
            }
            const auto outcome = stale ? Outcome::blocked : dispatch(m->action, ends_);
            const auto state = snapshot();
            last_reply_ = Message{Type::result, m->action, outcome, client_, token_, last_seq_,
                                  state.flags, state.model_key};
            send(*last_reply_);
            if (m->action == Action::goodbye) expire(lost);
        }
    }
};

class Client {
    lan_discovery::Socket socket_{0, "0.0.0.0"};
    lan_discovery::Endpoint receiver_;
    Key key_;
    uint64_t client_{}, token_{}, sequence_{};
    Time next_{}, last_confirmed_{}, pending_deadline_{};
    std::optional<Message> pending_;
    std::optional<Message> last_result_;
    StateSnapshot state_{};
    bool command_timeout_{false};
    bool have_link_{false};
    void send(const Message& m) {
        if (const auto p = encode(m, key_)) socket_.send(*p, receiver_);
    }
    void begin(Action action, Time now) {
        pending_ = Message{Type::request, action, Outcome::none, client_, token_, ++sequence_};
        pending_deadline_ = now + request_time;
        next_ = now + retry_time;
        if (action != Action::ping) {
            command_timeout_ = false;
            last_result_.reset();
        }
        send(*pending_);
    }
    void reset() {
        client_ = random_token();
        if (!client_) throw std::runtime_error("Could not create a secure shortcut session");
        token_ = sequence_ = 0;
        have_link_ = false;
        pending_.reset();
        next_ = Time{};
    }

  public:
    Client(Key key, std::string address, uint16_t control_port = port)
        : receiver_{std::move(address), control_port}, key_(key) { reset(); }
    ~Client() {
        if (have_link_ && sequence_ != UINT64_MAX)
            send({Type::request, Action::goodbye, Outcome::none, client_, token_, sequence_ + 1});
    }
    bool connected() const { return have_link_ && Clock::now() - last_confirmed_ < lease_time; }
    const auto& result() const { return last_result_; }
    const auto& state() const { return state_; }
    bool command_timed_out() const { return command_timeout_; }
    bool command_pending() const { return pending_ && pending_->action != Action::ping; }
    bool trigger(Action action) {
        if (!connected() || action == Action::ping || action == Action::goodbye || sequence_ == UINT64_MAX ||
            (command_pending() && action != Action::disarm))
            return false;
        begin(action, Clock::now());
        return true;
    }
    void poll() {
        const auto now = Clock::now();
        if (have_link_ && !connected()) {
            command_timeout_ = command_timeout_ || command_pending();
            last_result_.reset();
            reset();
        }
        Packet packet{};
        for (int count = 0; count < 16; ++count) {
            lan_discovery::Endpoint from;
            const int n = socket_.receive(packet, from, 0);
            if (n <= 0) break;
            if (!same_endpoint(from, receiver_)) continue;
            const auto m = decode({packet.data(), size_t(n)}, key_);
            if (!m || m->client != client_) continue;
            if (m->type == Type::challenge && !token_) {
                token_ = m->token;
                begin(Action::ping, now);
            } else if (m->type == Type::result && m->token == token_ && pending_ &&
                       now < pending_deadline_ && m->sequence == pending_->sequence &&
                       m->action == pending_->action) {
                if (m->action != Action::ping) last_result_ = m;
                state_ = {m->state, m->model_key};
                last_confirmed_ = now;
                have_link_ = true;
                pending_.reset();
                next_ = now + pulse;
            }
        }
        if (pending_) {
            if (now >= pending_deadline_) {
                if (pending_->action != Action::ping) {
                    command_timeout_ = true;
                    last_result_.reset();
                    // Stop renewing the lease when the outcome of a control action is unknown.
                    reset();
                } else if (!have_link_) {
                    reset();
                } else {
                    pending_.reset();
                    next_ = now;
                }
            } else if (now >= next_) {
                send(*pending_);
                next_ = now + retry_time;
            }
        }
        if (!pending_ && now >= next_) {
            if (token_ && sequence_ != UINT64_MAX)
                begin(Action::ping, now);
            else {
                send({Type::hello, Action::ping, Outcome::none, client_});
                next_ = now + pulse;
            }
        }
    }
};
} // namespace remote_shortcuts
