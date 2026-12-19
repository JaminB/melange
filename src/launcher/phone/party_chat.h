#pragma once
#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "launcher/phone/chat.h"
#include "launcher/phone/crypto.h"

namespace melange::launcher::phone {
// Table talk among the phones at one PC (docs/phone-protocol.md section 15, "The party's chat"). In memory only, and nothing
// of it is logged. Whoever calls says which phone a message came from; what the message says of that is never read.
class PartyChat {
public:
    struct Person {
        uint64_t phone = 0;    // of this stay: one who comes in again is a new one
        std::string device;    // ... but the same device
        std::string label;
    };
    // Everybody who is in, the owner first, in the order of the table. With no guest there is no chat.
    void People(const std::vector<Person>& in) {
        if (in.size() < 2) {
            table_.clear();
            items_.clear();
            in_.clear();
            who_.clear();
            return;
        }
        if (table_.empty()) {
            table_ = crypto::B64(crypto::Random(9));
            tables_.insert(table_);
        }
        std::vector<Seat> now;
        for (const Person& p : in) {
            auto [who, fresh] = who_.try_emplace(p.device);
            if (fresh) who->second.number = kFirst + static_cast<int>(who_.size());
            who->second.label = p.label;
            const auto was = std::find_if(in_.begin(), in_.end(), [&](const Seat& s) { return s.phone == p.phone; });
            now.push_back({p.phone, p.device, was != in_.end() ? was->since : n_});
        }
        in_ = std::move(now);
    }
    // Who plays which team of the match that is on, by phone; whoever is not in it plays none. nullopt: no match, or not known.
    void Teams(std::optional<std::map<uint64_t, int>> teams) { teams_ = std::move(teams); }
    bool On() const { return !table_.empty(); }
    // A name this helper has given a party's chat, perhaps an earlier one.
    bool Named(const std::string& table) const { return tables_.count(table) > 0; }
    // The ack's code.
    std::string Send(uint64_t phone, const json::Value& m, uint64_t now) {
        ChatItem said;
        if (const std::string code = ReadChat(m, &said); !code.empty()) return code;
        const Seat* from = Find(phone);
        if (!from) return "nobody";
        const json::Value* table = m.Get("table");
        if (table && (!table->IsString() || (!table->string.empty() && table->string != table_))) return "moved";
        Who& who = who_[from->device];
        if (!who.limit.Take(now)) return "rate";
        said.n = ++n_;
        items_.push_back({who.number, from->device, std::move(said)});
        while (items_.size() > kChatItems) items_.pop_front();
        return "ok";
    }
    // `chat` as this phone is to have it; the empty one for a phone that is not in.
    std::string Message(uint64_t phone) const {
        const Seat* to = Find(phone);
        if (!to) return ChatMessage({}, 0, {});
        std::deque<ChatItem> out;
        for (const Said& s : items_) {
            if (s.item.n <= to->since) continue;
            ChatItem i = s.item;
            const bool own = s.device == to->device;
            const auto at = std::find_if(in_.begin(), in_.end(), [&](const Seat& x) { return x.device == s.device; });
            i.from = own ? 0 : s.number;
            i.seat = at == in_.end() ? -1 : static_cast<int>(at - in_.begin());
            if (teams_) {
                const auto plays = at == in_.end() ? teams_->end() : teams_->find(at->phone);
                i.team = plays == teams_->end() ? -1 : plays->second;
            }
            if (const auto who = who_.find(s.device); !own && who != who_.end()) i.name = who->second.label;
            out.push_back(std::move(i));
        }
        return ChatMessage(table_, static_cast<int>(in_.size()) - 1, out);
    }

private:
    static constexpr int kFirst = 1000000;   // above every friend's number, whose Mute is not for these
    struct Who {
        int number = 0;
        std::string label;
        ChatLimit limit;
    };
    struct Seat {
        uint64_t phone = 0;
        std::string device;
        uint64_t since = 0;    // sees what was said after this one
    };
    struct Said {
        int number = 0;
        std::string device;
        ChatItem item;
    };
    const Seat* Find(uint64_t phone) const {
        const auto it = std::find_if(in_.begin(), in_.end(), [&](const Seat& s) { return s.phone == phone; });
        return it == in_.end() ? nullptr : &*it;
    }

    std::string table_;
    std::set<std::string> tables_;
    std::vector<Seat> in_;
    std::map<std::string, Who> who_;   // by device: everybody this table has had
    std::deque<Said> items_;
    std::optional<std::map<uint64_t, int>> teams_;
    uint64_t n_ = 0;                   // through the helper's run
};
}  // namespace melange::launcher::phone
