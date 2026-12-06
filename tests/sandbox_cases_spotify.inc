// sandbox_selftest cases for wum.spotify (Melange 0.13; 0.14.1 adds the in-game setup, cancel and transfer). Included in
// the test file's anonymous namespace after the helpers (SetMod, Eval, Frames, Expect, ExpectEq); defines TestSpotify(),
// run before the docs check. The Spotify host is a fake (sandbox_fakes_spotify.inc), so these cases cover the binding:
// argument types and values, the click (consumed by connect and openDashboard, kept by setClientId, pasteClientId and
// copy), callbacks, owner-only events, premium unknown (nil), handles freed per answer, one cleanup per generation and
// the cleanup on unload and reload.
void TestSpotifySetup();
void TestSpotify() {
    namespace fs = fake_spotify;
    using spotify::logic::Op;
    auto starts = [](const std::string& s, const char* p) { return s.rfind(p, 0) == 0; };
    auto has = [](const std::string& s, const char* p) { return s.find(p) != std::string::npos; };
    auto last = []() -> const fs::Submitted* { return fs::g_submitted.empty() ? nullptr : &fs::g_submitted.back(); };

    // ---- the namespace
    ExpectEq(Eval(nullptr, "return type(wum.spotify)"), "table", "wum.spotify exists");
    Expect(starts(Eval(nullptr, "return pcall(function() wum.spotify.play = print end)"), "false"), "wum.spotify is frozen");
    Expect(starts(Eval(nullptr, "return pcall(function() wum.spotify.x = 1 end)"), "false"), "no new fields in wum.spotify");

    // ---- available() and status() (they work in the console too)
    ExpectEq(Eval(nullptr, "return tostring(wum.spotify.available())"), "true", "available() with the host up");
    for (const char* reason : {"disabled", "unavailable", "no-client-id"}) {
        fs::g_available = false;
        fs::g_reason = reason;
        ExpectEq(Eval(nullptr, "local a, b = wum.spotify.available() return tostring(a) .. ':' .. tostring(b)"), std::string("false:") + reason,
                 std::string("available() passes the reason ") + reason);
    }
    fs::g_available = true;
    ExpectEq(Eval(nullptr, "local s = wum.spotify.status() return s.state .. ' ' .. tostring(s.premium) .. ' ' .. tostring(s.linked) .. ' ' .. "
                           "tostring(s.user) .. ' ' .. tostring(s.error)"),
             "disconnected nil false nil nil", "status(): the console sees the global state (premium unknown is nil)");
    for (const char* fn : {"connect()", "disconnect()", "library({kind = 'tracks'}, print)", "devices(print)", "play({uri = 'x'})",
                           "pause()", "resume()", "seek(1)", "volume(1)", "playback(print)", "setClientId('x')", "setClientId(nil)",
                           "pasteClientId()", "copy('redirectUri')", "openDashboard()", "transfer({deviceId = 'a'})"})
        Expect(has(Eval(nullptr, std::string("return pcall(function() return wum.spotify.") + fn + " end)"), "needs a mod context"),
               std::string("console: ") + fn + " needs a mod context");

    SetMod("spo", "evs = {} wum.events.on('melange.spotify', function(e) evs[#evs + 1] = e.type .. ':' .. e.state end)");
    SetMod("spo2", "evs = {} wum.events.on('melange.spotify', function(e) evs[#evs + 1] = e.type .. ':' .. e.state end)");
    Expect(sandbox::LoadMod("spo") && sandbox::LoadMod("spo2"), "spotify mods load");

    fs::g_status = {"connected", "Ann", true, true, "", ""};
    ExpectEq(Eval("spo", "local s = wum.spotify.status() return s.state .. ' ' .. tostring(s.linked) .. ' ' .. tostring(s.user)"),
             "disconnected true nil", "status(): linked but not granted to this mod");
    Expect(fs::g_touched.count("spo") == 1, "status() touches the mod (it gets events)");
    fs::g_granted.insert("spo2");
    ExpectEq(Eval("spo2", "local s = wum.spotify.status() return s.state .. ' ' .. s.user .. ' ' .. tostring(s.premium) .. ' ' .. tostring(s.linked)"),
             "connected Ann true true", "status(): the granted mod sees the account");
    fs::g_status = {"connected", "Ann", false, true, "", ""};
    ExpectEq(Eval("spo2", "return tostring(wum.spotify.status().premium)"), "false", "status(): premium false for a known Free account");
    fs::g_status = {"connected", "Ann", std::nullopt, true, "", ""};
    ExpectEq(Eval("spo2", "local s = wum.spotify.status() return s.state .. ' ' .. tostring(s.premium)"), "connected nil",
             "status(): premium nil while the plan is unknown (not false)");
    fs::g_granted.clear();
    fs::g_status = {"error", "", std::nullopt, false, "denied", ""};
    ExpectEq(Eval("spo", "local s = wum.spotify.status() return s.state .. ' ' .. s.error"), "error denied", "status(): the error code");
    fs::g_status = {"disconnected", "", std::nullopt, false, "", ""};

    // ---- connect(): a click on the mod's own region
    ExpectEq(Eval("spo", "local a, b = wum.spotify.connect() return tostring(a) .. ':' .. tostring(b)"), "nil:gesture", "connect without a click");
    input::gesture::Mark("spo", false);
    ExpectEq(Eval("spo", "local a, b = wum.spotify.connect() return tostring(a) .. ':' .. tostring(b)"), "nil:gesture",
             "connect after a click that is not consent-grade");
    input::gesture::Mark("spo2", true);
    ExpectEq(Eval("spo", "local a, b = wum.spotify.connect() return tostring(a) .. ':' .. tostring(b)"), "nil:gesture",
             "another mod's click does not count");
    input::gesture::Mark("spo", true);
    ExpectEq(Eval("spo", "return tostring(wum.spotify.connect())"), "true", "connect right after a consent-grade click");
    Expect(fs::g_connects.size() == 1 && fs::g_connects[0] == "spo", "host::Connect called once, for the clicking mod");
    Expect(!input::gesture::Recent("spo", 60000, false), "connect consumed the click");
    ExpectEq(Eval("spo", "local a, b = wum.spotify.connect() return tostring(a) .. ':' .. tostring(b)"), "nil:gesture", "one click, one connect");
    fs::g_granted.insert("spo");
    ExpectEq(Eval("spo", "return tostring(wum.spotify.connect())"), "true", "connect when already granted needs no click");
    Expect(fs::g_connects.size() == 1, "and does not call the host");
    fs::g_granted.clear();
    fs::g_connectOk = false;
    for (const char* reason : {"busy", "port-busy", "browser", "no-client-id"}) {
        fs::g_connectReason = reason;
        input::gesture::Mark("spo", true);
        ExpectEq(Eval("spo", "local a, b = wum.spotify.connect() return tostring(a) .. ':' .. tostring(b)"), std::string("nil:") + reason,
                 std::string("connect passes the host's reason ") + reason);
    }
    Expect(input::gesture::Recent("spo", 2000), "a failed connect keeps the click");
    fs::g_connectOk = true;
    input::gesture::Clear("spo");
    fs::g_available = false;
    fs::g_reason = "no-client-id";
    ExpectEq(Eval("spo", "local a, b = wum.spotify.connect() return tostring(a) .. ':' .. tostring(b)"), "nil:no-client-id",
             "connect when unavailable");
    fs::g_available = true;

    // ---- requests before the mod is granted
    ExpectEq(Eval("spo", "local a, b = wum.spotify.devices(print) return tostring(a) .. ':' .. tostring(b)"), "nil:auth",
             "a request without a grant is auth");
    fs::g_granted.insert("spo");

    // ---- argument types raise, bad values are "invalid"
    Expect(starts(Eval("spo", "return pcall(wum.spotify.play, 'spotify:track:4uLU6hMCjMI75M1A2tKUQC')"), "false"), "play: opts must be a table");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.play, {uri = 5})"), "false"), "play: a non-string uri raises");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.play, {uris = 'x'})"), "false"), "play: uris must be a table");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.play, {uris = {1}})"), "false"), "play: uris must hold strings");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.play, {uri = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC'}, 5)"), "false"),
           "play: fn must be a function");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.library, 'tracks', print)"), "false"), "library: opts must be a table");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.library, {kind = 'tracks'})"), "false"), "library: fn is required");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.library, {}, print)"), "false"), "library: kind is required");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.library, {kind = 'tracks', offset = '1'}, print)"), "false"),
           "library: a string offset raises");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.seek, 'soon')"), "false"), "seek: a non-number raises");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.seek, '1000')"), "false"), "seek: a numeric string raises too");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.volume, '50')"), "false"), "volume: a numeric string raises");
    Expect(starts(Eval("spo", "return pcall(wum.spotify.devices)"), "false"), "devices: fn is required");
    const size_t before = fs::g_submitted.size();
    for (const char* bad : {"wum.spotify.play{uri = 'spotify:album:4uLU6hMCjMI75M1A2tKUQC'}", "wum.spotify.play{uris = {}}",
                            "wum.spotify.play{uri = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC', context = 'spotify:playlist:37i9dQZF1DXcBWIGoYBM5M'}",
                            "wum.spotify.play{}",
                            "wum.spotify.play{uri = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC', positionMs = -1}",
                            "wum.spotify.play{uri = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC', positionMs = 0/0}",
                            "wum.spotify.play{uri = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC', positionMs = 1.5}",
                            "wum.spotify.play{uri = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC', deviceId = 'a b'}",
                            "wum.spotify.play{uri = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC', offset = 1}",
                            "wum.spotify.play{context = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC'}",
                            "wum.spotify.play{context = 'spotify:playlist:37i9dQZF1DXcBWIGoYBM5M', offset = 'spotify:album:4uLU6hMCjMI75M1A2tKUQC'}",
                            "wum.spotify.library({kind = 'nope'}, print)", "wum.spotify.library({kind = 'playlist'}, print)",
                            "wum.spotify.library({kind = 'playlist', id = '../me'}, print)", "wum.spotify.library({kind = 'tracks', limit = 51}, print)",
                            "wum.spotify.library({kind = 'tracks', offset = -1}, print)", "wum.spotify.seek(-5)", "wum.spotify.seek(1/0)",
                            "wum.spotify.volume(101)", "wum.spotify.volume(50.5)"}) {
        const std::string r = Eval("spo", std::string("local a, b = ") + bad + " return tostring(a) .. ':' .. tostring(b)");
        ExpectEq(r, "nil:invalid", std::string("invalid: ") + bad);
    }
    Expect(fs::g_submitted.size() == before, "nothing invalid reached the host");
    std::string uris51 = "local t = {} for i = 1, 51 do t[i] = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC' end ";
    ExpectEq(Eval("spo", uris51 + "local a, b = wum.spotify.play{uris = t} return tostring(a) .. ':' .. tostring(b)"), "nil:invalid", "play: 51 uris");

    // ---- good requests reach the host
    ExpectEq(Eval("spo", "RID = wum.spotify.play({uri = 'spotify:track:4uLU6hMCjMI75M1A2tKUQC', positionMs = 1500, deviceId = 'dev_1'}, "
                         "function(r) GOT = r; N = (N or 0) + 1 end) return math.type(RID)"),
             "integer", "play returns an integer request id");
    const fs::Submitted* s = last();
    Expect(s && s->mod == "spo" && s->req.op == Op::Play && s->req.uris.size() == 1 && s->req.uris[0] == "spotify:track:4uLU6hMCjMI75M1A2tKUQC" &&
               s->req.positionMs == 1500 && s->req.deviceId == "dev_1" && s->req.context.empty() && s->token != 0,
           "play: the request's fields");
    const uint32_t playRid = s ? s->rid : 0;
    ExpectEq(Eval("spo", "return tostring(RID)"), std::to_string(playRid), "the rid is the host's");
    ExpectEq(Eval("spo", "return math.type(wum.spotify.play{context = 'spotify:playlist:37i9dQZF1DXcBWIGoYBM5M', offset = 3})"), "integer",
             "play a playlist from an index, without fn");
    s = last();
    Expect(s && s->req.context == "spotify:playlist:37i9dQZF1DXcBWIGoYBM5M" && s->req.offsetIndex == 3 && s->req.offsetUri.empty() &&
               s->req.positionMs == -1 && s->token == 0,
           "play: context and offset index, no callback");
    Eval("spo", "wum.spotify.play{context = 'spotify:playlist:37i9dQZF1DXcBWIGoYBM5M', offset = 'spotify:track:1301WleyT98MSxVHPZCA6M'}");
    s = last();
    Expect(s && s->req.offsetIndex == -1 && s->req.offsetUri == "spotify:track:1301WleyT98MSxVHPZCA6M", "play: offset by uri");
    Eval("spo", "wum.spotify.play{uris = {'spotify:track:4uLU6hMCjMI75M1A2tKUQC', 'spotify:track:1301WleyT98MSxVHPZCA6M'}}");
    s = last();
    Expect(s && s->req.uris.size() == 2, "play: uris in order");
    Eval("spo", "wum.spotify.library({kind = 'playlist', id = '37i9dQZF1DXcBWIGoYBM5M', offset = 50, limit = 10}, print)");
    s = last();
    Expect(s && s->req.op == Op::PlaylistTracks && s->req.id == "37i9dQZF1DXcBWIGoYBM5M" && s->req.offset == 50 && s->req.limit == 10,
           "library: a playlist's tracks");
    Eval("spo", "wum.spotify.library({kind = 'playlists'}, print)");
    s = last();
    Expect(s && s->req.op == Op::Playlists && s->req.offset == 0 && s->req.limit == 50, "library: playlists with the defaults");
    Eval("spo", "wum.spotify.seek(61000) wum.spotify.volume(35) wum.spotify.pause() wum.spotify.resume(print)");
    const size_t n = fs::g_submitted.size();
    Expect(n >= 4 && fs::g_submitted[n - 4].req.op == Op::Seek && fs::g_submitted[n - 4].req.positionMs == 61000 &&
               fs::g_submitted[n - 3].req.op == Op::Volume && fs::g_submitted[n - 3].req.volume == 35 &&
               fs::g_submitted[n - 2].req.op == Op::Pause && fs::g_submitted[n - 1].req.op == Op::Resume && fs::g_submitted[n - 1].token != 0,
           "seek, volume, pause, resume");

    // ---- answers: once
    fs::AnswerRequest(playRid, R"({"ok":true})");
    ExpectEq(Eval("spo", "return tostring(GOT.ok) .. ' ' .. N"), "true 1", "the answer reaches fn as a table");
    fs::AnswerRequest(playRid, R"({"error":"rate","message":"x","retryAfter":3})");
    ExpectEq(Eval("spo", "return tostring(GOT.ok) .. ' ' .. N"), "true 1", "a second answer is ignored (done killed the callback)");
    ExpectEq(Eval("spo", "RID2 = wum.spotify.playback(function(r) PB = r end) return math.type(RID2)"), "integer", "playback");
    s = last();
    const uint32_t pbRid = s ? s->rid : 0;
    fs::AnswerRequest(pbRid, R"({"error":"no-device","message":"No active device"})");
    ExpectEq(Eval("spo", "return PB.error .. ' ' .. PB.message"), "no-device No active device", "a failure reaches fn as {error, message}");

    // ---- an answered request frees its handle, and a generation gets one cleanup however many requests it makes
    {
        sandbox::ModRec* rec = sandbox::FindMod("spo");
        const size_t cleanups = rec && rec->gen ? rec->gen->cleanups.size() : 0;
        int ok = 0;
        for (int i = 0; i < 5000; ++i) {
            if (Eval("spo", "return math.type(wum.spotify.playback(function(r) POLLS = (POLLS or 0) + 1 end))") != "integer") break;
            const fs::Submitted* p = last();
            if (p) fs::AnswerRequest(p->rid, R"({"active":false})");
            ++ok;
        }
        Expect(ok == 5000, "5000 answered playback polls never run out of handles (" + std::to_string(ok) + ")");
        ExpectEq(Eval("spo", "return tostring(POLLS)"), "5000", "every poll's callback ran");
        Expect(rec && rec->gen && rec->gen->cleanups.size() == cleanups, "no cleanup per request (" +
                   std::to_string(rec && rec->gen ? rec->gen->cleanups.size() : 0) + " vs " + std::to_string(cleanups) + ")");
        const fs::Submitted* p = last();
        Expect(p && rec && rec->gen && p->gen == rec->gen->serial, "a request carries its generation");
    }

    // ---- owner-only events
    fs::EmitStatus("spo", R"({"type":"status","state":"connected","user":"Ann","premium":true,"linked":true})");
    Frames(1);
    ExpectEq(Eval("spo", "return table.concat(evs, ',')"), "status:connected", "a melange.spotify event reaches its mod");
    ExpectEq(Eval("spo2", "return table.concat(evs, ',')"), "", "and only that mod");

    // ---- disconnect needs no click and leaves nothing to pause
    ExpectEq(Eval("spo2", "return tostring(wum.spotify.disconnect())"), "true", "disconnect");
    Expect(fs::g_disconnects.size() == 1 && fs::g_disconnects[0] == "spo2", "host::Disconnect called");
    fs::g_granted.insert("spo");

    // ---- unload cancels outstanding requests (and never calls the host to pause)
    ExpectEq(Eval("spo", "OUT = wum.spotify.devices(function() end) return math.type(OUT)"), "integer", "an outstanding request");
    s = last();
    const uint32_t outRid = s ? s->rid : 0;
    const size_t submittedBefore = fs::g_submitted.size();
    sandbox::UnloadMod("spo");
    Expect(outRid && fs::Cancelled(outRid), "unloading cancels the mod's outstanding request");
    Expect(fs::g_submitted.size() == submittedBefore, "unloading queues nothing (no pause)");
    fs::AnswerRequest(outRid, R"({"items":[]})");  // a late answer for an unloaded mod is dropped
    sandbox::UnloadMod("spo2");

    // ---- a reload cancels the old generation's requests only, never the new one's (sent from its top level)
    fs::g_granted.insert("spr");
    SetMod("spr", "RID = wum.spotify.playback(function(r) PB = r end)");
    Expect(sandbox::LoadMod("spr"), "spr loads");
    const fs::Submitted* first = last();
    const uint32_t oldRid = first ? first->rid : 0, oldGen = first ? first->gen : 0;
    Expect(sandbox::ReloadMod("spr"), "spr reloads");
    const fs::Submitted* second = last();
    const uint32_t newRid = second ? second->rid : 0;
    Expect(oldRid && newRid && newRid != oldRid && fs::Cancelled(oldRid), "the reload cancels the old generation's request");
    Expect(!fs::Cancelled(newRid), "and not the new generation's");
    Expect(fs::g_cancelGens.size() >= 1 && fs::g_cancelGens.back() == std::make_pair(std::string("spr"), oldGen), "CancelGen(mod, old serial)");
    fs::AnswerRequest(newRid, R"({"active":false})");
    ExpectEq(Eval("spr", "return tostring(PB and PB.active)"), "false", "the new generation's answer arrives");
    sandbox::UnloadMod("spr");
    fs::g_granted.clear();
    TestSpotifySetup();
}

// Melange 0.14.1: setup(), setClientId(), pasteClientId(), copy(), openDashboard(), cancel(), transfer(), status().app.
void TestSpotifySetup() {
    namespace fs = fake_spotify;
    using spotify::logic::Op;
    auto starts = [](const std::string& s, const char* p) { return s.rfind(p, 0) == 0; };
    auto last = []() -> const fs::Submitted* { return fs::g_submitted.empty() ? nullptr : &fs::g_submitted.back(); };
    const std::string kId = "0123456789abcdefABCDEF0123456789";
    auto pair = [](const char* expr) { return std::string("local a, b = ") + expr + " return tostring(a) .. ':' .. tostring(b)"; };

    // ---- detection: the 0.14.1 functions ship together
    for (const char* fn : {"setup", "setClientId", "pasteClientId", "copy", "openDashboard", "cancel", "transfer"})
        ExpectEq(Eval(nullptr, std::string("return type(wum.spotify.") + fn + ")"), "function", std::string("0.14.1: wum.spotify.") + fn);

    // ---- setup(): a table, also in the console; app and appHint only when there is an app
    fs::g_setup = {"builtin", "wxyz", "http://127.0.0.1:8780/callback", true, false};
    ExpectEq(Eval(nullptr, "local s = wum.spotify.setup() return s.app .. ' ' .. s.appHint .. ' ' .. tostring(s.builtin) .. ' ' .. "
                           "tostring(s.ini) .. ' ' .. s.redirectUri .. ' ' .. s.dashboardUrl"),
             "builtin wxyz true false http://127.0.0.1:8780/callback https://developer.spotify.com/dashboard/create", "setup() in the console");
    SetMod("sps", "evs = {} wum.events.on('melange.spotify', function(e) evs[#evs + 1] = e.state .. '/' .. tostring(e.app) end)");
    Expect(sandbox::LoadMod("sps"), "sps loads");
    fs::g_setup = {"", "", "http://127.0.0.1:9000/callback", false, true};
    ExpectEq(Eval("sps", "local s = wum.spotify.setup() return tostring(s.app) .. ' ' .. tostring(s.appHint) .. ' ' .. tostring(s.builtin) .. "
                         "' ' .. tostring(s.ini) .. ' ' .. s.redirectUri"),
             "nil nil false true http://127.0.0.1:9000/callback", "setup(): app and appHint absent without an app");
    Expect(fs::g_touched.count("sps") == 1, "setup() touches the mod");
    fs::g_setup = {"user", "6789", "http://127.0.0.1:8780/callback", true, false};

    // ---- setClientId(): types, the click (kept), trimming, clearing
    input::gesture::Clear("sps");
    Expect(starts(Eval("sps", "return pcall(wum.spotify.setClientId, 5)"), "false"), "setClientId(5) raises");
    Expect(starts(Eval("sps", "return pcall(wum.spotify.setClientId, {})"), "false"), "setClientId({}) raises");
    ExpectEq(Eval("sps", pair(("wum.spotify.setClientId('" + kId + "')").c_str())), "nil:gesture", "setClientId without a click");
    ExpectEq(Eval("sps", pair("wum.spotify.setClientId(nil)")), "nil:gesture", "setClientId(nil) without a click");
    Expect(fs::g_setIds.empty(), "nothing saved without a click");
    input::gesture::Mark("sps", true);
    ExpectEq(Eval("sps", pair("wum.spotify.setClientId('bad')")), "nil:invalid", "setClientId('bad') -> invalid");
    ExpectEq(Eval("sps", pair("wum.spotify.setClientId(string.rep('a', 1025))")), "nil:invalid", "a 1025-byte id -> invalid");
    ExpectEq(Eval("sps", "return tostring(wum.spotify.setClientId('  " + kId + "\\n'))"), "true", "setClientId with whitespace");
    Expect(!fs::g_setIds.empty() && fs::g_setIds.back() == std::make_pair(std::string("sps"), kId), "the host got the trimmed id");
    ExpectEq(Eval("sps", "return tostring(wum.spotify.setClientId(nil))"), "true", "setClientId(nil) clears");
    Expect(fs::g_setIds.back().second.empty(), "nil clears (\"\")");
    ExpectEq(Eval("sps", "return tostring(wum.spotify.setClientId())"), "true", "setClientId() clears");
    ExpectEq(Eval("sps", "return tostring(wum.spotify.setClientId(' \\t'))"), "true", "a blank id clears");
    Expect(fs::g_setIds.back().second.empty(), "a blank id clears (\"\")");
    Expect(input::gesture::Recent("sps", 2000), "setClientId leaves the click");
    fs::g_setOk = false;
    ExpectEq(Eval("sps", pair(("wum.spotify.setClientId('" + kId + "')").c_str())), "nil:io", "setClientId passes the host's io");
    fs::g_setOk = true;
    for (const char* reason : {"unavailable", "disabled"}) {
        fs::g_installed = false;
        fs::g_installedReason = reason;
        ExpectEq(Eval("sps", pair(("wum.spotify.setClientId('" + kId + "')").c_str())), std::string("nil:") + reason,
                 std::string("setClientId with the module down: ") + reason);
    }
    fs::g_installed = true;
    ExpectEq(Eval(nullptr, "return select(2, pcall(wum.spotify.setClientId, 5)):find('mod context') ~= nil"), "true",
             "setClientId in the console raises like connect (before the type check)");

    // ---- one click: paste -> save -> connect
    const size_t connects = fs::g_connects.size(), sets = fs::g_setIds.size();
    input::gesture::Clear("sps");
    input::gesture::Mark("sps", true);
    ExpectEq(Eval("sps", "local id = wum.spotify.pasteClientId() local a = wum.spotify.setClientId(id) local b, c = wum.spotify.connect() "
                         "return tostring(id) .. ' ' .. tostring(a) .. ' ' .. tostring(b) .. ':' .. tostring(c)"),
             kId + " true true:nil", "one click: pasteClientId, setClientId, connect");
    Expect(fs::g_setIds.size() == sets + 1 && fs::g_setIds.back().second == kId, "the pasted id was saved");
    Expect(fs::g_connects.size() == connects + 1 && fs::g_connects.back() == "sps", "and connect started the sign-in");
    Expect(!input::gesture::Recent("sps", 60000, false), "connect consumed the click");
    ExpectEq(Eval("sps", pair(("wum.spotify.setClientId('" + kId + "')").c_str())), "nil:gesture", "after connect the click is gone");

    // ---- pasteClientId()
    ExpectEq(Eval("sps", pair("wum.spotify.pasteClientId()")), "nil:gesture", "pasteClientId without a click");
    input::gesture::Mark("sps", true);
    ExpectEq(Eval("sps", "return wum.spotify.pasteClientId()"), kId, "pasteClientId returns the id found");
    fs::g_clipboardId = "";
    ExpectEq(Eval("sps", pair("wum.spotify.pasteClientId()")), "nil:clipboard", "pasteClientId: nothing usable");
    fs::g_clipboardId = kId;
    Expect(input::gesture::Recent("sps", 2000), "pasteClientId leaves the click");
    fs::g_installed = false;
    fs::g_installedReason = "disabled";
    ExpectEq(Eval("sps", pair("wum.spotify.pasteClientId()")), "nil:disabled", "pasteClientId with the module disabled");
    fs::g_installed = true;

    // ---- copy()
    Expect(starts(Eval("sps", "return pcall(wum.spotify.copy, 1)"), "false"), "copy(1) raises");
    Expect(starts(Eval("sps", "return pcall(wum.spotify.copy)"), "false"), "copy() raises");
    ExpectEq(Eval("sps", pair("wum.spotify.copy('x')")), "nil:invalid", "copy('x') -> invalid");
    ExpectEq(Eval("sps", pair("wum.spotify.copy('redirecturi')")), "nil:invalid", "copy is case-sensitive");
    input::gesture::Clear("sps");
    ExpectEq(Eval("sps", pair("wum.spotify.copy('redirectUri')")), "nil:gesture", "copy without a click");
    Expect(fs::g_copies.empty(), "nothing copied without a click");
    input::gesture::Mark("sps", true);
    ExpectEq(Eval("sps", "return tostring(wum.spotify.copy('redirectUri'))"), "true", "copy('redirectUri')");
    Expect(fs::g_copies.size() == 1 && fs::g_copies[0] == fs::g_setup.redirectUri, "copy wrote setup().redirectUri exactly");
    Expect(input::gesture::Recent("sps", 2000), "copy leaves the click");
    fs::g_copyOk = false;
    ExpectEq(Eval("sps", pair("wum.spotify.copy('redirectUri')")), "nil:clipboard", "copy: clipboard busy");
    fs::g_copyOk = true;

    // ---- openDashboard(): consumes the click
    input::gesture::Clear("sps");
    ExpectEq(Eval("sps", pair("wum.spotify.openDashboard()")), "nil:gesture", "openDashboard without a click");
    input::gesture::Mark("sps", true);
    fs::g_dashboardOk = false;
    ExpectEq(Eval("sps", pair("wum.spotify.openDashboard()")), "nil:browser", "openDashboard: no browser");
    Expect(input::gesture::Recent("sps", 2000), "a failed openDashboard keeps the click");
    fs::g_dashboardOk = true;
    ExpectEq(Eval("sps", "return tostring(wum.spotify.openDashboard())"), "true", "openDashboard after a click");
    Expect(fs::g_dashboards == 1, "the dashboard opened once");
    ExpectEq(Eval("sps", pair("wum.spotify.openDashboard()")), "nil:gesture", "openDashboard consumed the click");
    input::gesture::Mark("sps", true);
    ExpectEq(Eval("sps", "local a = wum.spotify.openDashboard() local b, c = wum.spotify.connect() return tostring(a) .. ' ' .. tostring(b) .. ':' .. tostring(c)"),
             "true nil:gesture", "connect after openDashboard in the same click: gesture");

    // ---- cancel(): no click, console too
    fs::g_cancelOpen = true;
    ExpectEq(Eval(nullptr, "return tostring(wum.spotify.cancel())"), "true", "cancel() from the console");
    Expect(!fs::g_cancels.empty() && fs::g_cancels.back().empty(), "the console cancels as \"\"");
    fs::g_cancelOpen = false;
    ExpectEq(Eval("sps", "return tostring(wum.spotify.cancel())"), "false", "cancel() with nothing open");
    Expect(fs::g_cancels.back() == "sps", "cancel passes the mod");

    // ---- transfer()
    fs::g_granted.insert("sps");
    Expect(starts(Eval("sps", "return pcall(wum.spotify.transfer, 'dev')"), "false"), "transfer: opts must be a table");
    Expect(starts(Eval("sps", "return pcall(wum.spotify.transfer, {deviceId = 'dev', play = 'yes'})"), "false"), "transfer: play must be a boolean");
    Expect(starts(Eval("sps", "return pcall(wum.spotify.transfer, {deviceId = 5})"), "false"), "transfer: a non-string deviceId raises");
    Expect(starts(Eval("sps", "return pcall(wum.spotify.transfer, {deviceId = 'dev'}, 5)"), "false"), "transfer: fn must be a function");
    const size_t before = fs::g_submitted.size();
    ExpectEq(Eval("sps", pair("wum.spotify.transfer({})")), "nil:invalid", "transfer: deviceId missing");
    ExpectEq(Eval("sps", pair("wum.spotify.transfer({deviceId = 'bad id!'})")), "nil:invalid", "transfer: a bad deviceId");
    ExpectEq(Eval("sps", pair("wum.spotify.transfer({deviceId = string.rep('a', 129)})")), "nil:invalid", "transfer: a 129-character deviceId");
    Expect(fs::g_submitted.size() == before, "nothing invalid reached the host");
    ExpectEq(Eval("sps", "RID = wum.spotify.transfer({deviceId = 'dev_1-A', play = true}, function(r) TR = r end) return math.type(RID)"),
             "integer", "transfer returns a request id");
    const fs::Submitted* t = last();
    Expect(t && t->mod == "sps" && t->req.op == Op::Transfer && t->req.deviceId == "dev_1-A" && t->req.play && t->token != 0,
           "transfer: Request{Transfer, deviceId, play = true}");
    if (t) fs::AnswerRequest(t->rid, R"({"ok":true})");
    ExpectEq(Eval("sps", "return tostring(TR and TR.ok)"), "true", "transfer: the answer reaches fn");
    ExpectEq(Eval("sps", "return math.type(wum.spotify.transfer{deviceId = 'abc'})"), "integer", "transfer without play and fn");
    t = last();
    Expect(t && t->req.op == Op::Transfer && !t->req.play && t->token == 0, "transfer: play defaults to false, no callback");
    Eval("sps", "wum.spotify.transfer{deviceId = 'abc', play = false}");
    t = last();
    Expect(t && !t->req.play, "transfer: play = false");
    fs::g_granted.erase("sps");
    ExpectEq(Eval("sps", pair("wum.spotify.transfer({deviceId = 'abc'})")), "nil:auth", "transfer without a grant: auth");
    fs::g_available = false;
    fs::g_reason = "no-client-id";
    ExpectEq(Eval("sps", pair("wum.spotify.transfer({deviceId = 'abc'})")), "nil:no-client-id", "transfer when unavailable");
    fs::g_available = true;

    // ---- status().app and the event's app
    fs::g_status = {"disconnected", "", std::nullopt, false, "", "user"};
    ExpectEq(Eval("sps", "return tostring(wum.spotify.status().app)"), "user", "status().app");
    fs::g_status = {"error", "", std::nullopt, false, "not-allowlisted", "builtin"};
    ExpectEq(Eval("sps", "local s = wum.spotify.status() return s.state .. ' ' .. s.error .. ' ' .. s.app .. ' ' .. tostring(s.linked)"),
             "error not-allowlisted builtin false", "status(): not-allowlisted");
    fs::g_status = {"disconnected", "", std::nullopt, false, "", ""};
    ExpectEq(Eval("sps", "return tostring(wum.spotify.status().app)"), "nil", "status().app absent without an app");
    fs::EmitStatus("sps", R"({"type":"status","state":"disconnected","linked":false,"app":"user"})");
    Frames(1);
    ExpectEq(Eval("sps", "return table.concat(evs, ',')"), "disconnected/user", "the event carries app");
    sandbox::UnloadMod("sps");
    input::gesture::Clear("sps");
}
