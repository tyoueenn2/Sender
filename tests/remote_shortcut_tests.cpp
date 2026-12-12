// Same protocol lifecycle coverage is kept in Receiver and Sender.
#include "remote_shortcuts.hpp"
#include "../src/hotkeys.hpp"
#include <cstdlib>
#include <iostream>
#include <thread>

using namespace remote_shortcuts;
namespace {
void require(bool condition, const char* detail) {
    if (condition) return;
    std::cerr << detail << '\n';
    std::exit(1);
}
void binding_tests() {
    using namespace shortcuts;
    auto map = defaults();
    require(validate(map).empty(), "default hotkeys");
    map[1] = map[0];
    require(!validate(map).empty(), "duplicate rejected");
    map[1] = {6, 0x2e};
    require(!validate(map).empty(), "Delete reserved");
    map[1] = {0, 'S'};
    require(!validate(map).empty(), "no bare global keys");
    map[1] = {6, 'S'};
    map[2].key = map[3].key = 0;
    const auto dir = std::filesystem::temp_directory_path() /
        ("Sender-hotkeys-" + std::to_string(Clock::now().time_since_epoch().count()));
    const auto file = dir / "hotkeys.txt";
    require(save(file, defaults()) && save(file, map), "replace hotkeys");
    Map result{};
    require(load(file, result) && result == map, "reload custom and disabled bindings");
    std::ofstream(file) << "hotkeys-v1\n2 3 65";
    require(!load(file, result) && result == map, "ignore partial file");
    std::filesystem::remove(file);
    std::filesystem::remove(dir);
}
void codec_tests() {
    binding_tests();
    const Key key{};
    const auto encoded = encode({Type::request, Action::test, Outcome::none, 9, 10, 11}, key);
    require(bool(encoded), "test request encoded");
    const auto expected = parse_key("397d4562e7c72b95f3f77f177df5b4c966279c5e802ca6c633b665c58e9d5e30");
    require(expected && std::equal(expected->begin(), expected->end(), encoded->begin() + 40),
            "HMAC-SHA256 matches independent known answer");
    const auto m = decode(*encoded, key);
    require(m && m->sequence == 11 && m->client == 9 && m->token == 10 && m->action == Action::test,
            "test request decoded");
    auto changed = *encoded;
    changed[5] = uint8_t(Action::arm);
    require(!decode(changed, key), "cannot change the named action");
    changed = *encoded;
    changed[70] ^= 1;
    require(!decode(changed, key), "corrupted authentication rejected");
    require(!decode(std::span(*encoded).first(71), key), "truncated message rejected");
    require(!encode({Type::request, Action(255), Outcome::none, 9, 10, 11}, key), "unknown action rejected");
    require(!encode({Type::request, Action::arm, Outcome::none, 9, 0, 11}, key), "missing token rejected");
    require(!parse_key("1234") && !parse_key(std::string(64, 'z')), "invalid pairing keys rejected");
    require(parse_key(key_text(key)) == key, "key formatting round-trips");
    require(usable_model_key(220) && !usable_model_key('A') && !usable_model_key(0x79),
            "fixed action keys have priority over configurable model key");
}
struct Fixture {
    const Key key{};
    Server server{key, "127.0.0.1", 0};
    int arm_calls = 0, preview_calls = 0, tests = 0, expired = 0;
    bool is_armed = false;

    void step() {
        server.poll([&](Action action, Time) {
            switch (action) {
            case Action::arm: ++arm_calls; is_armed = true; break;
            case Action::disarm: is_armed = false; break;
            case Action::show_preview: ++preview_calls; break;
            case Action::test: ++tests; break;
            case Action::hide_preview: return Outcome::blocked;
            default: break;
            }
            return Outcome::applied;
        }, [&] {
            return StateSnapshot{uint8_t((is_armed ? armed : 0) | model_key_enabled), 220};
        }, [&] {
            ++expired;
            is_armed = false;
        });
    }
    void until(Client& client, auto done) {
        const auto deadline = Clock::now() + 600ms;
        do {
            client.poll();
            step();
            client.poll();
            if (done()) return;
            std::this_thread::sleep_for(2ms);
        } while (Clock::now() < deadline);
        require(false, "expected client state was not reached");
    }
};
void client_server_tests() {
    Fixture f;
    Key wrong{};
    wrong[31] = 255;
    {
        Client client(wrong, "127.0.0.1", f.server.bound_port());
        require(!client.trigger(Action::arm), "cannot arm before confirmation");
        for (int i = 0; i < 12; ++i) {
            client.poll();
            f.step();
            std::this_thread::sleep_for(15ms);
        }
        require(!client.connected() && !f.server.connected(), "wrong key cannot pair");
    }
    {
        Client client(f.key, "127.0.0.1", f.server.bound_port());
        f.until(client, [&] { return client.connected(); });
        require(client.state().model_key == 220 && f.server.connected(), "binding confirmed on both ends");
        auto command = [&](Action action) -> Message {
            require(client.trigger(action), "named action sent");
            f.until(client, [&] { return bool(client.result()); });
            return *client.result();
        };
        require(command(Action::test).outcome == Outcome::applied && f.tests == 1, "test acknowledged");
        require(command(Action::show_preview).outcome == Outcome::applied && f.preview_calls == 1,
                "preview action acknowledged once");
        require(command(Action::hide_preview).outcome == Outcome::blocked, "blocked action not reported applied");
        require((command(Action::arm).state & armed) && f.arm_calls == 1, "authenticated arm confirmed");
        require(!(command(Action::disarm).state & armed) && !f.is_armed, "authenticated disarm confirmed");
        require((command(Action::arm).state & armed) && f.arm_calls == 2, "second explicit arm confirmed");
        std::this_thread::sleep_for(lease_time + 40ms);
        f.step();
        require(!f.is_armed && !f.server.connected() && f.expired == 1, "dropped link expires and disarms");
        f.until(client, [&] { return client.connected(); });
        require(!(client.state().flags & armed) && f.arm_calls == 2, "reconnect never re-arms");
    }
    f.step();
    require(!f.server.connected() && f.expired == 2, "closing paired Sender immediately releases its lease");
}
void replay_tests() {
    Fixture f;
    lan_discovery::Socket socket;
    lan_discovery::Socket other_socket;
    lan_discovery::Endpoint receiver{"127.0.0.1", f.server.bound_port()};
    constexpr uint64_t client_id = 77;
    auto send = [&](lan_discovery::Socket& from, Message m) {
        const auto p = encode(m, f.key);
        require(p && from.send(*p, receiver), "test packet reaches loopback");
        f.step();
    };
    auto receive = [&] {
        Packet p{};
        lan_discovery::Endpoint from;
        const int length = socket.receive(p, from, 60);
        return decode(std::span(p).first(size_t(length)), f.key);
    };
    send(socket, {Type::hello, Action::ping, Outcome::none, client_id});
    const auto challenge = receive();
    require(challenge && challenge->type == Type::challenge, "Receiver sends a pairing challenge");
    const auto token = challenge->token;
    const auto req = [&](Action action, uint64_t sequence) {
        return Message{Type::request, action, Outcome::none, client_id, token, sequence};
    };
    send(socket, req(Action::arm, 1));
    require(f.arm_calls == 0, "challenge cannot be confirmed by an arm");
    send(socket, req(Action::ping, 1));
    require(receive().has_value() && f.server.connected(), "only ping confirms the challenge");
    send(other_socket, req(Action::arm, 2));
    require(f.arm_calls == 0, "valid MAC from a different source port is rejected");
    send(socket, req(Action::arm, 2));
    require(receive().has_value() && f.arm_calls == 1, "first arm is dispatched");
    send(socket, req(Action::arm, 2));
    require(receive().has_value() && f.arm_calls == 1, "a retry reuses ACK without repeated dispatch");
    send(socket, req(Action::disarm, 4));
    require(receive().has_value() && !f.is_armed, "newer explicit disarm");
    send(socket, req(Action::arm, 3));
    require(f.arm_calls == 1 && !f.is_armed, "stale reordered arm rejected after a disarm");
    std::this_thread::sleep_for(request_time + 30ms);
    send(socket, req(Action::arm, 5));
    const auto blocked = receive();
    require(blocked && blocked->outcome == Outcome::blocked && !f.is_armed,
            "arm outside the recent-confirmation window is blocked");
    std::this_thread::sleep_for(lease_time);
    f.step();
    send(socket, {Type::hello, Action::ping, Outcome::none, client_id});
    const auto new_challenge = receive();
    require(new_challenge && new_challenge->token != token, "a new lease gets a new challenge");
    send(socket, req(Action::arm, 6));
    require(f.arm_calls == 1 && !f.is_armed, "retired challenge cannot authorize an arm");
}
} // namespace
int main() {
    codec_tests();
    client_server_tests();
    replay_tests();
}
