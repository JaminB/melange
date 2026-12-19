#pragma once
// What the two kinds of Table talk have in common (docs/phone-protocol.md sections 11 and 15): the limits, the cleaning and
// the messages to and from a phone. social_chat.cpp has the code, and the chat of a lobby; party_chat.h that of a party.
#include <cstdint>
#include <deque>
#include <string>

#include "tools/json_read.h"

namespace melange::launcher::phone {
constexpr size_t kChatChars = 120, kChatBytes = 400, kChatItems = 30;
constexpr uint64_t kChatRateMs = 10000;    // at most kChatRateCount messages from one sender in this long
constexpr size_t kChatRateCount = 5;

struct ChatItem {                          // one line or text
    uint64_t n = 0;
    int from = 0, seat = -1;               // the sender's number, 0 for the phone's own; their place at the table
    static constexpr int kNotSaid = -2;
    int team = kNotSaid;                   // the team they play in the match that is on, -1 for none; kNotSaid is left out
    std::string name, k, l, x;
};
// Text as Table talk carries it: control characters and bidi controls removed, spaces trimmed. Ok, or why not.
enum class ChatTextIs { Ok, Empty, TooLong, Bad };
ChatTextIs CleanChatText(const std::string& in, std::string* out);
// One code point of strict UTF-8 at s[*i]; false for anything malformed, overlong, a surrogate or past U+10FFFF.
bool NextCodePoint(const std::string& s, size_t* i, uint32_t* cp);
// `k` and `l` or `x` of something said, checked and cleaned, into *out; nothing else of `m` is read. "", or the ack's code.
std::string ReadChat(const json::Value& m, ChatItem* out);
// The app message `chat`.
std::string ChatMessage(const std::string& table, int peers, const std::deque<ChatItem>& items);

class ChatLimit {
public:
    // False: over the limit; else counted.
    bool Take(uint64_t now, size_t most = kChatRateCount) {
        while (!times_.empty() && now - times_.front() >= kChatRateMs) times_.pop_front();
        if (times_.size() >= most) return false;
        times_.push_back(now);
        return true;
    }

private:
    std::deque<uint64_t> times_;
};
}  // namespace melange::launcher::phone
