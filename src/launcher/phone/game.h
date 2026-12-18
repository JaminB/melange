#pragma once
// The helper's Oasis client and its allow-list (docs/phone-protocol.md section 5). This file is the only place the
// helper speaks to the game, and it can say exactly this: hello, `sub state | entities | explosions | mod.mentat.remote |
// friends.msg`, the calls mod.mentat.state | options | order | answer | terrain and weapons.icons, built here from checked values, and
// lobby.status | host | join | leave | ready | start and friends.list | send (section 11), and mod.landsraad.ai.state | ask |
// stop | decide and mod.landsraad.presets.state | use | undo (section 13). Nothing else has a way through: Oasis also serves lua.eval and mcp.call.
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "launcher/oasislink/link.h"
#include "launcher/phone/brain.h"

namespace melange::launcher::phone {

class OasisGame : public GameApi {
public:
    // On the connection's receive thread.
    struct Sink {
        std::function<void(uint64_t gen, const std::string& channel, const json::Value&)> event;
        std::function<void(uint64_t gen)> closed;
    };
    ~OasisGame() override { Disconnect(); }
    // `gameDir`: its oasis_url.txt (also beside an asi in scripts\ or plugins\). Loopback addresses only.
    bool Connect(const std::wstring& gameDir, const Sink& sink, std::string* why);
    void Disconnect();
    bool Connected() const {
        const auto s = Current();
        return s && s->Connected();
    }
    uint64_t Generation() const { return gen_; }

    Status State(json::Value* out) override;
    Status Options(const std::string& turn, json::Value* out) override;
    Status Terrain(const std::string& map, long long have, json::Value* out) override;
    Status Weapons(const std::string& params, json::Value* out) override;
    Command Order(const std::string& turn, const std::string& destJson, const std::string& weaponJson, const std::string& targetJson,
                  const std::string& stopsJson, bool fire, const std::string& hideJson) override;
    Command Answer(const std::string& turn, int level) override;

    // Sections 11 and 13: one of the eight lobby and friend methods or Landsraad's seven, and no other. NoMentat: the game has no such method.
    Status Social(const std::string& method, const std::string& params, json::Value* out);

private:
    std::shared_ptr<oasislink::Session> Current() const {
        std::lock_guard lk(mx_);
        return session_;
    }
    Status Call(const char* method, const std::string& params, json::Value* out);
    Command Run(const char* method, const std::string& params);

    // The calls of section 5 are made on the helper's game thread, the rest on its own: a call keeps its session alive.
    mutable std::mutex mx_;
    std::shared_ptr<oasislink::Session> session_;
    uint64_t gen_ = 0;
};
}  // namespace melange::launcher::phone
