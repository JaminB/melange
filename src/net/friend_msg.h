#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// Short messages between Steam friends for the phone companion (docs/phone-protocol.md section 11): Steam P2P on a
// channel of Melange's own, friends only both ways, small and rate limited. All functions: main thread.
namespace melange::net::friendmsg {
constexpr int kChannel = 8;            // the game uses 0, Wormsign 5, the peer bus 6, LocalNet's self-test 7
constexpr size_t kMaxData = 1000;      // bytes of UTF-8 text

// Sends `data` to that friend. "" or an error code: unsupported, not_friend, too_big, rate, send_failed.
std::string Send(uint64_t to, std::string_view data);

// Once a frame. `listening`: somebody wants the messages; without that no session is accepted and what arrives is
// dropped. `fn` gets each message of a friend; `from` is the sender Steam reports.
using RecvFn = void (*)(uint64_t from, std::string_view data, void* user);
void Poll(bool listening, RecvFn fn, void* user);
}  // namespace melange::net::friendmsg
