#pragma once
// What the helper keeps between runs, DPAPI-protected in <dir>\keys.bin: the relay room and its two tokens, this PC's
// static key and the paired phone's public key. The one-time pairing secret is never stored.
#include <cstdint>
#include <string>
#include <vector>

#include "launcher/phone/crypto.h"

namespace melange::launcher::phone {
struct Keys {
    std::string room;    // 16 bytes
    std::string host;    // H, 32 bytes
    std::string join;    // J, 16 bytes
    crypto::KeyPair helper;
    std::string device;  // the paired phone, or ""
};
bool NewKeys(Keys* out);
uint64_t UnixMs();
// The paired phone's own join token (docs/phone-protocol.md section 1): HKDF-SHA256(ss, "melange-join-salt",
// "melange-join-v1", 16 bytes), ss = ECDH(this PC's static key, the phone's). Only the two of them can make it, so the J of
// the pairing link (a QR code on a screen, a link pasted into a chat) stops letting anyone into the room once it is used.
// "" when there is no phone.
std::string PairedJoin(const crypto::KeyPair& helper, const std::string& device);
bool LoadKeys(const std::wstring& dir, Keys* out);
bool SaveKeys(const std::wstring& dir, const Keys& k);
void DeleteKeys(const std::wstring& dir);

// The guests (section 15), beside the owner's keys and protected the same way, in <dir>\guests.bin: each one's own room,
// tokens and device key, and who plays which team of the match that the owner's phone started.
constexpr size_t kMaxRevoked = 16;   // an older helper reads the first 8
constexpr size_t kMaxAtDoor = 3;
constexpr uint64_t kDoorMs = 12 * 60 * 60 * 1000;   // a door is open so long at most
constexpr uint64_t kDoorRestMs = 10 * 60 * 1000;    // ... and takes nobody new for so long at a time
constexpr int kMaxSeat = 99;   // a guest's number is 1 to this
struct Guest {
    int seat = 0;        // its number for as long as it stays; given again only after all the others
    int number = 0;      // "Player <number>", 2 to 4, while there is no name
    std::string name;    // "" until the player gives one
    Keys keys;           // keys.helper is the owner's: there is one PC
    std::string label;   // what they are called with that name; it stays theirs. "": not settled
};
// The room of a guest who is out, while the relay has not been told: its old token would still open it.
struct Revoked {
    std::string room, host;
};
// A party's door: one link for any number of phones, which leads no further than to the owner's "Let in".
struct Door {
    Keys keys;                     // of its own; `device` stays "": no phone is the door's
    std::string secret;            // 16 bytes
    uint64_t until = 0;            // Unix ms
    int knocks = 0;                // the new devices so far
    uint64_t rest = 0;             // Unix ms: nobody new is taken until then
    std::vector<std::string> no;   // SHA-256 of the devices that were sent away
    std::vector<Guest> waiting;    // who is at it: no guests yet, they only have a guest's keys
    bool Open() const { return !secret.empty(); }
};
struct Guests {
    std::vector<Guest> list;
    int next = 1;                // the next seat number
    std::string match;           // local.status's name of the match `players` is for, "" for none
    std::vector<int> players;    // the seats that play it, after the owner, in the order of the phone teams; 0: removed since
    bool starting = false;       // a start was asked for and its match is not on yet
    std::string over;            // ... the match that was on then
    std::vector<int> waiting;    // ... and its players
    std::vector<Revoked> revoked;
    Door door;                   // in the file beside the guests, so that an older helper never counts who waits as a player
};
// Only the guests of this owner's phone at this PC: anybody else's are as good as none.
bool LoadGuests(const std::wstring& dir, const Keys& owner, Guests* out);
// No guests, no room to close and no door: no file.
bool SaveGuests(const std::wstring& dir, const Keys& owner, const Guests& g);
void DeleteGuests(const std::wstring& dir);
}  // namespace melange::launcher::phone
