#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Programmatic lobby control (the phone companion's host and join). Everything goes through what the game's own menus
// and invite handling do: the menu buttons' messages, and the "+connect_lobby" invite path for a join by id.
// All functions: main thread.
namespace melange::net::lobbyctl {
enum class State : uint8_t { None, Menu, Hosting, Joined, InGame };
const char* StateName(State s);

struct Member {
    uint64_t id;
    std::string name;
    bool ready;
    bool self, host;
};
struct Op {
    std::string name;    // "host", "join", "leave", "ready", "start"; "" before the first one
    uint32_t seq = 0;    // goes up by one for every accepted call
    bool pending = false;
    std::string error;   // "" on success, else a code (docs/oasis.md)
    std::string detail;  // what the error means, in words
};
struct Status {
    State state = State::None;
    uint64_t lobby = 0;
    bool isHost = false;
    std::vector<Member> members;
    std::string menu;    // the front end's current menu, "" outside the front end
    Op op;
};
Status Read();

// Each starts an operation and returns "" (accepted; watch Read().op), or an error code with `why`.
// `phone`: the player asked from their phone, so their team in this lobby is played from it.
std::string Host(int maxPlayers, bool friendsOnly, std::string* why, bool phone = false);
std::string Join(uint64_t lobby, std::string* why, bool phone = false);
std::string Leave(std::string* why);
std::string Ready(bool ready, std::string* why);
std::string Start(std::string* why);

struct Friend {
    uint64_t id;
    std::string name;
    bool online, inGame, inThisGame;
    uint64_t lobby;  // the friend's lobby of this game, 0 when none
};
std::vector<Friend> Friends();

// This machine is in (or on its way to) a lobby its phone hosted or joined. Over when the lobby is left.
bool PhoneSession();

// For the other start the phone can ask for (local/control.h), which must not run beside one of these.
bool Busy();               // an operation is running
bool AtUsableFrontEnd();   // the menus are up and take messages; ends the idle demo, so ask each frame
std::string CurrentMenu();
bool PostMenu(const char* message);   // what a menu button without arguments posts

void Install();  // subscribes the per-frame step
}  // namespace melange::net::lobbyctl
