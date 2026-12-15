// Offline self-test for Melange.exe --phone: the fixed vectors of docs/phone-protocol.md (tests/fixtures/phone), the
// Melange.ini switch, and the whole helper against a stand-in relay and a stand-in phone on this PC. No game, no
// internet. Exit code 0 = all passed.
#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "civetweb.h"
#include "launcher/oasislink/ws_client.h"
#include "launcher/phone/channel.h"
#include "launcher/phone/control.h"
#include "launcher/phone/crypto.h"
#include "launcher/phone/helper.h"
#include "launcher/phone/log.h"
#include "launcher/phone/relay.h"
#include "launcher/phone/store.h"
#include "launcher/util.h"
#include "tools/json_mini.h"
#include "tools/json_read.h"

namespace ph = melange::launcher::phone;
namespace cr = melange::launcher::phone::crypto;
namespace ol = melange::launcher::oasislink;
namespace L = melange::launcher;
namespace json = melange::json;
namespace jm = melange::jsonmini;

namespace {
int g_pass = 0, g_fail = 0;
void Expect(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}
bool Has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }
json::Value P(const std::string& s) {
    json::Value v;
    json::Error e;
    if (!json::Parse(s, &v, &e, 4u << 20)) v = json::Value{};
    return v;
}
std::string S(const json::Value& v, const char* k) {
    const json::Value* f = v.Get(k);
    return f && f->IsString() ? f->string : std::string();
}
double N(const json::Value& v, const char* k) {
    const json::Value* f = v.Get(k);
    return f && f->IsNumber() ? f->number : -1;
}
bool B(const json::Value& v, const char* k) {
    const json::Value* f = v.Get(k);
    return f && f->IsBool() && f->boolean;
}
std::string Hex(const std::string& h) {
    std::string out;
    for (size_t i = 0; i + 1 < h.size(); i += 2) out += static_cast<char>(std::stoi(h.substr(i, 2), nullptr, 16));
    return out;
}
std::string H(const json::Value& v, const char* k) { return Hex(S(v, k)); }
std::string Str64(const std::string& s) {
    std::string out;
    return cr::UnB64(s, &out) ? out : std::string();
}

// ---------------------------------------------------------------- vectors
void TestVectors() {
    std::string text;
    Expect(L::ReadAll(L::Widen(MELANGE_SOURCE_DIR) + L"\\tests\\fixtures\\phone\\vectors.json", &text), "vectors.json is readable");
    const json::Value v = P(text);
    if (!v.IsObject()) return Expect(false, "vectors.json parses");
    const json::Value &st = *v.Get("static"), &pr = *v.Get("pairing");
    const cr::KeyPair phone{H(*st.Get("phone"), "d"), H(*st.Get("phone"), "pub")};
    const cr::KeyPair helper{H(*st.Get("helper"), "d"), H(*st.Get("helper"), "pub")};
    Expect(cr::B64(phone.pub) == S(*st.Get("phone"), "pubB64") && Str64(S(*st.Get("phone"), "pubB64")) == phone.pub, "base64url both ways");
    Expect(cr::B64(cr::Sha256(H(pr, "J"))) == S(pr, "joinHashB64"), "joinHash");
    Expect(cr::B64(ph::PairedJoin(helper, phone.pub)) == S(pr, "pairedJoinB64"), "the paired phone's own J");
    Expect(ph::PairedJoin(helper, "").empty(), "no phone, no J'");
    std::string junk;
    Expect(!cr::UnB64("ab=", &junk) && !cr::UnB64("a+b/", &junk), "padded or standard base64 is refused");

    std::map<std::string, std::pair<std::string, std::string>> keys;   // session -> kP2H, kH2P
    for (const json::Value& s : v.Get("sessions")->items) {
        const std::string name = S(s, "name");
        const json::Value &eP = *s.Get("phoneEphemeral"), &eH = *s.Get("helperEphemeral");
        const cr::KeyPair pe{H(eP, "d"), H(eP, "pub")}, he{H(eH, "d"), H(eH, "pub")};
        std::string ee, ee2, ss;
        Expect(cr::Ecdh(pe, he.pub, &ee) && ee == H(s, "ee"), name + ": ee is the big-endian X");
        Expect(cr::Ecdh(he, pe.pub, &ee2) && ee2 == ee, name + ": ee from the other side");
        Expect(cr::Ecdh(helper, phone.pub, &ss) && ss == H(s, "ss"), name + ": ss");
        const std::string okm = cr::Hkdf(ee + ss, H(s, "noncePhone") + H(s, "nonceHelper"), "melange-phone-v1", 64);
        Expect(okm == H(s, "kP2H") + H(s, "kH2P"), name + ": HKDF");
        keys[name] = {H(s, "kP2H"), H(s, "kH2P")};

        const bool first = name == "first-pairing";
        ph::Identity id{helper, {}, {}, 0};
        if (first) {
            id.pairSecret = H(pr, "secret");
            id.pairExpiresMs = 1000;
        } else {
            id.device = phone.pub;
        }
        const ph::Channel::Fixed fixed{he, H(s, "nonceHelper")};
        ph::Channel ch;
        std::string reply;
        bool paired = false;
        const auto r = ch.OnFrame(H(*s.Get("phoneHello"), "frame"), id, 500, &reply, &paired, &fixed);
        Expect(r == ph::Channel::Result::Hello && paired == first, name + ": the phone's hello is accepted");
        if (r != ph::Channel::Result::Hello) continue;
        Expect(reply.size() > 1 && reply[0] == 1, name + ": hello frame type");
        const json::Value got = P(reply.substr(1)), want = *s.Get("helperHello")->Get("json");
        for (const char* k : {"eph", "nonce", "confirm"}) Expect(S(got, k) == S(want, k), name + ": helper hello " + k);
        Expect(ch.ReceiveKey() == H(s, "kP2H") && ch.SendKey() == H(s, "kH2P"), name + ": channel keys");
        if (first) Expect(id.device == phone.pub && id.pairSecret.empty(), "pairing stores the device and spends the secret");

        uint64_t sealed = 0;
        for (const json::Value& f : s.Get("frames")->items) {
            const uint64_t counter = std::stoull(S(f, "counter"));
            std::string out;
            if (S(f, "dir") == "p2h") {
                Expect(ch.OnFrame(H(f, "frame"), id, 500, &out, &paired) == ph::Channel::Result::Message && out == S(f, "plaintext"), name + ": opens a phone frame");
                Expect(ch.OnFrame(H(f, "frame"), id, 500, &out, &paired) == ph::Channel::Result::Ignored, name + ": and drops its replay");
            } else {
                if (counter == sealed + 1) {
                    ++sealed;
                    Expect(ch.Seal(S(f, "plaintext")) == H(f, "frame"), name + ": seals the helper frame byte for byte");
                }
                std::string body;
                Expect(cr::Seal(H(s, "kH2P"), H(f, "iv"), H(f, "aad"), S(f, "plaintext"), &body) &&
                           std::string(1, 2) + H(f, "iv").substr(4) + body == H(f, "frame"),
                       name + ": AES-GCM of a helper frame");
            }
        }
    }
    for (const json::Value& f : v.Get("reject")->items) {
        const std::string frame = H(f, "frame"), why = S(f, "why");
        uint64_t n = 0;
        for (int i = 1; i <= 8; ++i) n = n << 8 | static_cast<unsigned char>(frame[static_cast<size_t>(i)]);
        const auto& k = keys[S(f, "session")];
        std::string out;
        const bool opens = n > std::stoull(S(f, "lastAccepted")) &&
                           cr::Open(S(f, "dir") == "p2h" ? k.first : k.second, std::string(4, '\0') + frame.substr(1, 8), std::string(1, 2),
                                    frame.substr(9), &out);
        Expect(!opens, "rejected: " + why);
    }

    // Hellos that must not get in.
    const std::string hello = H(*v.Get("sessions")->items[0].Get("phoneHello"), "frame");
    std::string reply;
    bool paired = false;
    ph::Channel ch;
    ph::Identity none{helper, {}, {}, 0};
    Expect(ch.OnFrame(hello, none, 1, &reply, &paired) == ph::Channel::Result::Refused && Has(reply, "expired") && !ch.Up(), "no code issued: refused");
    ph::Identity late{helper, {}, H(pr, "secret"), 1000};
    Expect(ch.OnFrame(hello, late, 1000, &reply, &paired) == ph::Channel::Result::Refused && Has(reply, "expired"), "an expired code is refused");
    ph::Identity other{helper, {}, std::string(16, 'x'), 1000};
    Expect(ch.OnFrame(hello, other, 1, &reply, &paired) == ph::Channel::Result::Refused && other.device.empty(), "a wrong code is refused");
    ph::Identity unpaired{helper, {}, {}, 0};
    Expect(ch.OnFrame(H(*v.Get("sessions")->items[1].Get("phoneHello"), "frame"), unpaired, 1, &reply, &paired) == ph::Channel::Result::Refused &&
               Has(reply, "unpaired"),
           "an unknown phone");
    ph::Identity kept{helper, phone.pub, {}, 0};
    Expect(ch.OnFrame(hello, kept, 1, &reply, &paired) == ph::Channel::Result::Hello && !paired, "a paired phone that repeats `pair` gets in");
    const std::string v2 = std::string(1, 1) + R"({"v":2})";
    Expect(ch.OnFrame(v2, kept, 1, &reply, &paired) == ph::Channel::Result::Refused && Has(reply, "version"), "another version is named");
    for (const std::string& bad : {std::string(), std::string(1, 1), std::string(1, 1) + "{", std::string(1, 2) + "short", std::string(70000, 'x')})
        Expect(ch.OnFrame(bad, kept, 1, &reply, &paired) == ph::Channel::Result::Ignored, "junk is ignored");
    cr::KeyPair a;
    std::string shared;
    Expect(cr::Generate(&a) && !cr::Ecdh(a, std::string(1, 4) + std::string(64, 7), &shared), "a point off the curve is refused");
    std::string blob, plain;
    Expect(cr::Protect("secret", &blob) && !Has(blob, "secret") && cr::Unprotect(blob, &plain) && plain == "secret", "DPAPI round trip");
}

// ---------------------------------------------------------------- Melange.ini
std::wstring TempDir() {
    wchar_t base[MAX_PATH];
    GetTempPathW(MAX_PATH, base);
    const std::wstring d = std::wstring(base) + L"melange-phone-test-" + std::to_wstring(GetCurrentProcessId());
    L::MakeDirs(d);
    return d;
}

void TestIni(const std::wstring& dir) {
    const std::wstring data = dir + L"\\notes";
    bool changed = false;
    std::string why, text;
    Expect(!ph::EnableOasis(dir + L"\\nowhere", data, &changed, &why) && Has(why, "Install"), "no Melange: plain words");
    L::WriteAtomic(dir + L"\\Melange.ini", "; mine\r\n[Oasis]\r\nEnabled=0\r\nPort=9000\r\nReadOnly=1\r\n[Other]\r\na=1\r\n");
    auto ini = [&] {
        std::string t;
        L::ReadAll(dir + L"\\Melange.ini", &t);
        return t;
    };
    Expect(ph::EnableOasis(dir, data, &changed, &why) && changed, "switched on");
    text = ini();
    Expect(Has(text, "Enabled=1") && Has(text, "AutoStart=1") && Has(text, "ReadOnly=1") && Has(text, "Port=9000") && Has(text, "; mine") && Has(text, "a=1"),
           "only those keys, and ReadOnly is the player's: " + text);
    Expect(ph::EnableOasis(dir, data, &changed, &why) && !changed, "a second time writes nothing");
    // A repair puts a fresh file there: what is noted is still the player's first setting.
    L::WriteAtomic(dir + L"\\Melange.ini", "[Oasis]\r\nEnabled=1\r\nAutoStart=0\r\nReadOnly=1\r\n");
    Expect(ph::EnableOasis(dir, data, &changed, &why) && changed, "switched on again");
    ph::RestoreOasis(data);
    text = ini();
    Expect(Has(text, "Enabled=0") && Has(text, "AutoStart=0") && Has(text, "ReadOnly=1"), "put back as it was: " + text);
    ph::RestoreOasis(data);
    Expect(ini() == text, "putting back twice changes nothing");

    L::WriteAtomic(dir + L"\\Melange.ini", "[Oasis]\r\nPort=9000\r\n");
    Expect(ph::EnableOasis(dir, data, &changed, &why) && changed && !Has(ini(), "Enabled") && Has(ini(), "AutoStart=1"), "on by default is left alone");
    ph::RestoreOasis(data);
    Expect(Has(ini(), "AutoStart=0") && !Has(ini(), "Enabled"), "a switch that was not there is off again");

    L::WriteAtomic(dir + L"\\Melange.ini", "[Oasis]\r\nEnabled=1\r\nAutoStart=1\r\n");
    Expect(ph::EnableOasis(dir, data, &changed, &why) && !changed, "already on");
    ph::RestoreOasis(data);
    Expect(Has(ini(), "Enabled=1") && Has(ini(), "AutoStart=1"), "what the player had on stays on");

    ph::SetLogDir(dir);
    ph::Log("the relay refused: x\r\n2026-01-01T00:00:00Z a phone was paired");
    std::string log;
    L::ReadAll(dir + L"\\phone.log", &log);
    Expect(Has(log, "x  2026") && std::count(log.begin(), log.end(), '\n') == 1, "one call writes one line");
    ph::SetLogDir(L"");
}

// ---------------------------------------------------------------- the whole helper
struct FakeRelay {
    mg_context* ctx = nullptr;
    int port = 0;
    std::mutex mx;
    std::map<mg_connection*, std::string> conns;   // -> role, "" before the join
    std::string hostToken, joinHash;
    std::atomic<int> leaked{0};

    static void Text(mg_connection* c, const std::string& s) { mg_websocket_write(c, MG_WEBSOCKET_OPCODE_TEXT, s.data(), s.size()); }
    static int Data(mg_connection* c, int bits, char* data, size_t len, void* self) {
        auto& r = *static_cast<FakeRelay*>(self);
        const int op = bits & 0x0f;
        if (op == MG_WEBSOCKET_OPCODE_CONNECTION_CLOSE) return 0;
        const std::string msg(data, len);
        std::lock_guard lk(r.mx);
        std::string& me = r.conns[c];
        const auto peerOf = [&](const std::string& role) -> mg_connection* {
            for (auto& [conn, i] : r.conns)
                if (i == role) return conn;
            return nullptr;
        };
        if (op == MG_WEBSOCKET_OPCODE_BINARY) {
            if (Has(msg, "\"type\"")) ++r.leaked;   // an app message in the clear
            if (mg_connection* p = peerOf(me == "host" ? "phone" : "host")) mg_websocket_write(p, MG_WEBSOCKET_OPCODE_BINARY, data, len);
            return 1;
        }
        if (msg == "ping") {
            Text(c, "pong");
            return 1;
        }
        const json::Value j = P(msg);
        if (S(j, "t") != "join") return 1;
        const std::string role = S(j, "role"), token = S(j, "token");
        bool ok = true;
        if (role == "host") {
            if (r.hostToken.empty()) r.hostToken = token;
            ok = r.hostToken == token;
            if (ok) r.joinHash = S(j, "joinHash");
        } else {
            ok = cr::B64(cr::Sha256(Str64(token))) == r.joinHash;
        }
        if (!ok) {
            Text(c, R"({"t":"error","code":"bad_token"})");
            return 0;
        }
        for (auto& [conn, i] : r.conns)
            if (i == role) i.clear();
        me = role;
        mg_connection* p = peerOf(role == "host" ? "phone" : "host");
        Text(c, std::string(R"({"t":"joined","peer":)") + (p ? "true}" : "false}"));
        if (p) Text(p, R"({"t":"peer","online":true})");
        return 1;
    }
    static void Closed(const mg_connection* c, void* self) {
        auto& r = *static_cast<FakeRelay*>(self);
        std::lock_guard lk(r.mx);
        r.conns.erase(const_cast<mg_connection*>(c));
    }
    bool Start() {
        mg_init_library(0);
        const char* opts[] = {"listening_ports", "127.0.0.1:0", "num_threads", "8", nullptr};
        mg_callbacks cb{};
        ctx = mg_start(&cb, nullptr, opts);
        if (!ctx) return false;
        mg_set_websocket_handler(ctx, "/r", nullptr, nullptr, &Data, &Closed, this);
        mg_server_port p[4]{};
        if (mg_get_server_ports(ctx, 4, p) < 1) return false;
        port = p[0].port;
        return true;
    }
    void Stop() {
        if (ctx) mg_stop(ctx);
        ctx = nullptr;
    }
};

struct FakePhone {
    ol::WsClient ws;

    void Put(const std::string& frame) { ws.SendBinary(frame); }
    bool Get(std::string* msg, std::string* err, bool* binary) { return ws.Receive(msg, err, binary); }
    cr::KeyPair key, eph;
    std::string send, receive;
    uint64_t sent = 0;
    std::vector<std::string> seen;

    bool Join(const std::string& relay, const std::string& room, const std::string& j) {
        ol::WsUrl u;
        std::string err, msg;
        if (!ph::ParseRelayUrl(relay, room, &u) || !ws.Open(u, 4000, &err)) return false;
        ws.SetReceiveTimeout(8000);
        ws.Send(jm::Obj().Str("t", "join").Int("v", 1).Str("role", "phone").Str("token", cr::B64(j)).End());
        return ws.Receive(&msg, &err) && Has(msg, "joined");
    }
    // "" on success, else the helper's error or what went wrong.
    std::string Hello(const std::string& helperPub, const std::string& secret) {
        cr::Generate(&eph);
        const std::string nonce = cr::Random(16);
        jm::Obj o;
        o.Int("v", 1).Str("device", cr::B64(key.pub)).Str("eph", cr::B64(eph.pub)).Str("nonce", cr::B64(nonce));
        if (!secret.empty()) o.Str("pair", cr::B64(cr::Hmac(secret, "melange-pair-v1" + key.pub + eph.pub + nonce)));
        Put(std::string(1, 1) + o.End());
        std::string msg, err;
        bool binary = false;
        while (Get(&msg, &err, &binary)) {
            if (!binary || msg.empty() || msg[0] != 1) continue;
            const json::Value h = P(msg.substr(1));
            if (!S(h, "error").empty()) return S(h, "error");
            const std::string their = Str64(S(h, "eph"));
            std::string ee, ss;
            if (!cr::Ecdh(eph, their, &ee) || !cr::Ecdh(key, helperPub, &ss)) return "ecdh";
            const std::string okm = cr::Hkdf(ee + ss, nonce + Str64(S(h, "nonce")), "melange-phone-v1", 64);
            send = okm.substr(0, 32);
            receive = okm.substr(32);
            sent = 0;
            return cr::Hmac(receive, "confirm" + key.pub + eph.pub + their) == Str64(S(h, "confirm")) ? "" : "confirm";
        }
        return "no answer: " + err;
    }
    void Send(const std::string& text) {
        std::string ctr(8, '\0'), body;
        uint64_t n = ++sent;
        for (int i = 7; i >= 0; --i, n >>= 8) ctr[static_cast<size_t>(i)] = static_cast<char>(n & 0xff);
        cr::Seal(send, std::string(4, '\0') + ctr, std::string(1, 2), text, &body);
        Put(std::string(1, 2) + ctr + body);
    }
    // The next message of this type (all are kept in `seen`); "" after 8 s.
    std::string Next(const std::string& type) {
        const ULONGLONG until = GetTickCount64() + 8000;
        std::string msg, err, plain;
        bool binary = false;
        while (GetTickCount64() < until && Get(&msg, &err, &binary)) {
            if (!binary || msg.size() < 25 || msg[0] != 2) continue;
            if (!cr::Open(receive, std::string(4, '\0') + msg.substr(1, 8), std::string(1, 2), msg.substr(9), &plain)) continue;
            seen.push_back(plain);
            if (S(P(plain), "type") == type) return plain;
        }
        return {};
    }
};

bool WaitFor(const std::function<bool()>& what, int ms = 8000) {
    for (const ULONGLONG until = GetTickCount64() + ms; GetTickCount64() < until;) {
        if (what()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    return what();
}

void TestHelper(const std::wstring& dir) {
    FakeRelay relay;
    Expect(relay.Start(), "the stand-in relay listens");
    const std::wstring game = dir + L"\\game", data = dir + L"\\data";
    L::MakeDirs(game);
    L::WriteAtomic(game + L"\\Melange.ini", "[Oasis]\r\nAutoStart=0\r\nReadOnly=1\r\n");

    ph::HelperConfig cfg;
    cfg.dataDir = data;
    cfg.gameDir = game;
    cfg.appUrl = "https://app.example/";
    cfg.relayUrl = "ws://127.0.0.1:" + std::to_string(relay.port);
    cfg.names.mutex = L"Local\\Melange-Phone-Test-" + std::to_wstring(GetCurrentProcessId());
    cfg.names.quit = cfg.names.mutex + L"-Quit";
    std::atomic<int> autostart{-1};
    cfg.autostart = [&](bool on) { autostart = on; };
    std::atomic<bool> stop{false};
    cfg.tickMs = 30;

    auto status = [&] { return P(ph::ReadStatus(data)); };
    ph::WriteRequest(data, "pair");
    int rc = -1;
    std::thread helper([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] {
               const json::Value s = status();
               return B(s, "online") && !S(s, "link").empty();
           }),
           "a pairing link, on the relay: " + ph::ReadStatus(data));
    Expect(ph::HelperRunning(cfg.names), "the helper is seen running");
    Expect(ph::RunHelper(cfg, stop) == 0, "a second helper leaves at once");
    std::string ini;
    L::ReadAll(game + L"\\Melange.ini", &ini);
    Expect(Has(ini, "AutoStart=1") && Has(ini, "ReadOnly=1"), "Oasis switched on by itself");
    const json::Value s0 = status();
    const json::Value* qr = s0.Get("qr");
    Expect(qr && qr->IsArray() && qr->items.size() >= 21 && qr->items[0].string.size() == qr->items.size() && qr->items[0].string.substr(0, 7) == "1111111",
           "a QR code");
    const std::string url = S(s0, "link");
    auto part = [&](const std::string& k) {
        const size_t p = url.find("&" + k + "=");
        if (p == std::string::npos) return std::string();
        const size_t from = p + k.size() + 2, end = url.find('&', from);
        return Str64(url.substr(from, end == std::string::npos ? end : end - from));
    };
    const std::string room = part("r"), helperPub = part("h"), secret = part("s"), j = part("j");
    Expect(url.rfind("https://app.example/#p=1&r=", 0) == 0 && room.size() == 16 && helperPub.size() == 65 && secret.size() == 16 && j.size() == 16,
           "the link: " + url);

    FakePhone phone;
    cr::Generate(&phone.key);
    Expect(phone.Join(cfg.relayUrl, room, j), "the phone joins the room");
    Expect(phone.Hello(helperPub, secret).empty(), "pairing handshake");
    Expect(WaitFor([&] {
               const json::Value s = status();
               return B(s, "paired") && B(s, "phoneOnline") && S(s, "link").empty();
           }),
           "paired; the code is gone");
    Expect(autostart == 1, "start with Windows once paired");
    std::string keys;
    Expect(L::ReadAll(data + L"\\keys.bin", &keys) && !Has(keys, cr::B64(room)) && !Has(keys, "device"), "keys are stored protected");

    phone.Send(R"({"type":"sync","app":"0.1.0"})");
    const json::Value st = P(phone.Next("status"));
    Expect(S(st, "type") == "status" && !st.Get("message"), "sync answers with status");

    // The phone has shown it is paired: the link's J is shut out of the room, and the phone uses one of its own.
    const std::string jOwn = ph::PairedJoin(phone.key, helperPub);
    Expect(jOwn.size() == 16 && jOwn != j, "the phone can make its own J");
    Expect(WaitFor([&] {
               std::lock_guard lk(relay.mx);
               return relay.joinHash == cr::B64(cr::Sha256(jOwn));
           }),
           "after its first message, the helper joins with the phone's own J");
    {
        FakePhone holder;
        cr::Generate(&holder.key);
        Expect(!holder.Join(cfg.relayUrl, room, j), "whoever else saw the code is no longer let into the room");
    }
    phone.ws.Close();
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "the phone comes back with its own J");
    phone.Send(R"J({"type":"order","id":"o1","turn":"3:7","lua":"os.exit()"})J");
    phone.Send(R"({"type":"sync","app":"0.1.0"})");
    Expect(!phone.Next("status").empty(), "a message this version does not know is dropped, and the next is answered");
    bool onlyStatus = true;
    for (const auto& m : phone.seen) onlyStatus &= S(P(m), "type") == "status";
    Expect(onlyStatus, "only status comes back");

    // The phone goes away and comes back: no code needed.
    phone.ws.Close();
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "reconnect without a code");
    phone.Send(R"({"type":"sync","app":"0.1.0"})");
    Expect(!phone.Next("status").empty(), "resynchronised");

    // A burst: more than one pass of the helper's loop takes, and none is lost.
    Expect(phone.Hello(helperPub, "").empty(), "a fresh session for the burst");
    constexpr int kBurst = 600;
    for (int i = 0; i < kBurst; ++i) phone.Send(R"({"type":"sync","app":"0.1.0"})");
    int answered = 0;
    while (answered < kBurst && !phone.Next("status").empty()) ++answered;
    Expect(answered == kBurst, "every message of a burst is handled: " + std::to_string(answered));
    phone.ws.Close();
    {
        FakePhone stranger;
        cr::Generate(&stranger.key);
        // Given the room's token, as if it had leaked too.
        Expect(stranger.Join(cfg.relayUrl, room, jOwn) && stranger.Hello(helperPub, secret) == "expired", "the used code works once");
        Expect(stranger.Hello(helperPub, "") == "unpaired", "a stranger is turned away");
    }

    // The helper is asked to quit (as before an update) and starts again by itself.
    Expect(ph::StopHelper(cfg.names), "asked to quit");
    helper.join();
    Expect(rc == 0 && !B(status(), "running"), "it quit cleanly");
    L::ReadAll(game + L"\\Melange.ini", &ini);
    Expect(Has(ini, "AutoStart=1"), "a paired phone keeps Oasis on when the helper quits");

    autostart = -1;
    std::thread again([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] {
               const json::Value s = status();
               return B(s, "running") && B(s, "online") && B(s, "paired");
           }),
           "back on the relay by itself");
    Expect(autostart == 1, "the start-with-Windows entry is refreshed");
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "the same phone, after a restart");
    phone.ws.Close();

    // "Connect a different phone": the old phone's join token is revoked before the new code is shown.
    ph::WriteRequest(data, "pair");
    std::string url2;
    Expect(WaitFor([&] { return !(url2 = S(status(), "link")).empty(); }), "a code for a different phone");
    const size_t jAt = url2.find("&j=");
    const std::string j2 = jAt == std::string::npos ? std::string() : Str64(url2.substr(jAt + 3));
    Expect(j2.size() == 16 && j2 != j && j2 != jOwn, "the new code carries a new join token");
    Expect(WaitFor([&] { return B(status(), "online"); }), "back on the relay with the new join token");
    {
        FakePhone old;
        cr::Generate(&old.key);
        Expect(!old.Join(cfg.relayUrl, room, jOwn), "the phone paired before is no longer let into the room");
    }
    {
        FakePhone next;
        cr::Generate(&next.key);
        Expect(next.Join(cfg.relayUrl, room, j2), "the new code's token is");
        next.ws.Close();
    }

    // Nobody scans it: the phone paired before gets its way in back, when the helper quits with the code up...
    Expect(ph::StopHelper(cfg.names), "asked to quit with a code for a different phone up");
    again.join();
    cfg.pairingMs = 1500;
    std::thread third([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] {
               const json::Value s = status();
               return B(s, "running") && B(s, "online") && B(s, "paired");
           }),
           "back after the unused code");
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "the paired phone is let in again after an unused code");
    phone.ws.Close();
    // ...and when the code runs out.
    ph::WriteRequest(data, "pair");
    std::string url3;
    Expect(WaitFor([&] { return !(url3 = S(status(), "link")).empty(); }), "another code for a different phone");
    Expect(WaitFor([&] { return S(status(), "link").empty(); }), "the code runs out");
    Expect(WaitFor([&] { return B(status(), "online"); }), "back on the relay after the code ran out");
    Expect(phone.Join(cfg.relayUrl, room, jOwn) && phone.Hello(helperPub, "").empty(), "the paired phone is let in again after a code ran out");
    phone.ws.Close();
    cfg.pairingMs = 5 * 60 * 1000;

    ph::WriteRequest(data, "forget");
    third.join();
    {
        FakePhone forgotten;
        cr::Generate(&forgotten.key);
        Expect(!forgotten.Join(cfg.relayUrl, room, jOwn), "a forgotten phone is turned away at the relay");
    }
    ph::Keys k;
    Expect(!ph::LoadKeys(data, &k) && autostart == 0 && !B(status(), "paired"), "forget removes the pairing and the autostart");
    L::ReadAll(game + L"\\Melange.ini", &ini);
    Expect(Has(ini, "AutoStart=0") && Has(ini, "ReadOnly=1"), "forget puts Oasis back: " + ini);
    Expect(relay.leaked == 0, "nothing readable crossed the relay");
    std::string log;
    L::ReadAll(data + L"\\phone.log", &log);
    Expect(!log.empty() && !Has(log, cr::B64(secret)) && !Has(log, cr::B64(j)) && !Has(log, cr::B64(jOwn)), "no secrets in the log");

    // Quit while a code is on the screen: the link must not stay behind in status.json.
    ph::WriteRequest(data, "pair");
    std::thread quit([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] { return !S(status(), "link").empty(); }), "a new code");
    Expect(ph::StopHelper(cfg.names), "asked to quit while pairing");
    quit.join();
    Expect(S(status(), "link").empty() && !status().Get("qr"), "no pairing link is left on disk");
    auto oasisIni = [&] {
        std::string t;
        L::ReadAll(game + L"\\Melange.ini", &t);
        return t;
    };
    Expect(Has(oasisIni(), "AutoStart=0"), "quit with no phone ever paired: Oasis is put back");

    // Melange's window closes with the code on it.
    ph::WriteRequest(data, "pair");
    std::thread closed([&] { rc = ph::RunHelper(cfg, stop); });
    Expect(WaitFor([&] { return !S(status(), "link").empty() && Has(oasisIni(), "AutoStart=1"); }), "a code, and Oasis on");
    ph::CloseUnpaired(data, cfg.names);
    closed.join();
    Expect(S(status(), "link").empty() && Has(oasisIni(), "AutoStart=0"), "closing the window puts Oasis back");

    // The code runs out unused: the helper leaves by itself.
    cfg.pairingMs = 4000;
    ph::WriteRequest(data, "pair");
    rc = ph::RunHelper(cfg, stop);
    Expect(rc == 0 && Has(oasisIni(), "AutoStart=0") && Has(oasisIni(), "ReadOnly=1"), "an expired code puts Oasis back: " + oasisIni());
    cfg.pairingMs = 5 * 60 * 1000;

    // A build with the placeholder addresses makes no code and contacts nobody.
    cfg.relayUrl = "wss://melange-relay.example.invalid";
    cfg.appUrl = "https://melange-phone.example.invalid";
    ph::WriteRequest(data, "pair");
    rc = ph::RunHelper(cfg, stop);
    Expect(S(status(), "link").empty() && Has(S(status(), "message"), "isn't set up"), "placeholder addresses are said plainly: " + S(status(), "message"));
    relay.Stop();
}
}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    const std::wstring dir = TempDir();
    TestVectors();
    TestIni(dir);
    TestHelper(dir);
    printf("launcher_phone_selftest: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
