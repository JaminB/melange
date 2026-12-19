#include "launcher/phone/power.h"

#include "tools/json_mini.h"

namespace melange::launcher::phone {
namespace jm = melange::jsonmini;

Power::Power(PcGame& pc, const PowerTimes& t, Clock clock, uint32_t firstRev) : pc_(pc), t_(t), clock_(std::move(clock)), rev_(firstRev) {}

std::string Power::Command(bool restart, double rev) {
    if (message_.empty() || rev != static_cast<double>(rev_)) return "changed";
    if (op_ != Op::None) return "busy";
    const bool can = restart ? state_ == "running" || state_ == "unresponsive" : state_ == "closed" || state_ == "crashed";
    if (!can) return "not_now";
    const uint64_t now = clock_();
    while (!attempts_.empty() && now - attempts_.front() >= static_cast<uint64_t>(t_.spanMs)) attempts_.pop_front();
    if ((endedAt_ && now - endedAt_ < static_cast<uint64_t>(t_.cooldownMs)) || attempts_.size() >= static_cast<size_t>(t_.attempts)) return "too_soon";
    // What the player saw may be a second old: looked at again before anything is done.
    const GameProbe p = pc_.Probe();
    if (p.running != restart) return "changed";
    attempts_.push_back(now);
    failed_.clear();
    if (restart) {
        op_ = Op::Closing;
        opAt_ = now;
        pc_.Close();
    } else {
        BeginLaunch();
    }
    return "ok";
}

void Power::BeginLaunch() {
    op_ = Op::Starting;
    opAt_ = clock_();
    seenProcess_ = updating_ = false;
    std::string stale;
    pc_.LaunchFailed(&stale);
    steam_ = pc_.Steam();   // before: asking Steam for the game starts Steam itself
    blocked_ = steam_.appRunning;   // taken to be running before anything was asked: not by this start
    pc_.Launch();
}

void Power::Finish(const std::string& failed) {
    if (op_ == Op::Starting && !failed.empty()) pc_.GaveUp();
    op_ = Op::None;
    endedAt_ = failedAt_ = clock_();
    failed_ = failed;
    failedRunning_ = probedRunning_;
}

void Power::Advance(const GameProbe& p, const Seen& seen) {
    const uint64_t now = clock_(), since = now - opAt_;
    probedRunning_ = p.running;
    switch (op_) {
        case Op::None:
            break;
        case Op::Closing:
        case Op::Killing:
            if (!p.running) {
                op_ = Op::Relaunching;
                opAt_ = goneAt_ = now;
            } else if (op_ == Op::Closing && since >= static_cast<uint64_t>(t_.closeMs)) {
                op_ = Op::Killing;
                opAt_ = now;
                pc_.Kill();
            } else if (op_ == Op::Killing && since >= static_cast<uint64_t>(t_.killMs)) {
                Finish("Melange couldn't close the game. Close it on your PC, then try again.");
            }
            break;
        case Op::Relaunching:
            if (p.running) Finish("");   // somebody at the PC was quicker
            // Steam refuses to start what it still believes is running.
            else if (now - goneAt_ >= static_cast<uint64_t>(t_.probeMs) * 2) {
                const SteamState s = pc_.Steam();
                if (!s.used || !s.appRunning || since >= static_cast<uint64_t>(t_.steamExitMs)) BeginLaunch();
            }
            break;
        case Op::Starting: {
            std::string words;
            if (pc_.LaunchFailed(&words)) return Finish(words);
            if (p.running) {
                seenProcess_ = true;
                if (p.window && !p.hung && (seen.connected || (windowSince_ && now - windowSince_ >= static_cast<uint64_t>(t_.settledMs))))
                    return Finish("");
                if (since >= static_cast<uint64_t>(t_.windowMs) && (!p.window || p.hung)) return Finish("");   // shown as not responding
                break;
            }
            if (seenProcess_) return Finish("The game closed again while it was starting. Try once more; if it does it again, look at your PC.");
            steam_ = pc_.Steam();
            updating_ |= steam_.used && steam_.updating;
            // Steam accepts the request and starts nothing while it takes the game to be running: another copy of it, or one
            // that Steam has not noticed is gone. (Its own start of the game counts as running too, but then the launcher is there.)
            if (steam_.used && steam_.running && steam_.appRunning && !steam_.updating && !p.launcherUp && !p.launcher &&
                since >= static_cast<uint64_t>(blocked_ || p.elsewhere ? t_.blockedMs : t_.blockedMs * 3)) {
                Finish(p.elsewhere ? "Another copy of Worms is already running on your PC, and Steam only runs one at a time. Close it there, then try again."
                                   : "Steam thinks Worms is already running on your PC. Close it there, then try again.");
                break;
            }
            if (since < static_cast<uint64_t>(updating_ ? t_.updateMs : t_.startMs)) break;
            if (launcherSince_) Finish("The game's launcher is waiting on your PC. Press Play there.");
            else if (updating_) Finish("Steam is still updating the game. Look at Steam on your PC, then try again.");
            else if (steam_.used && !steam_.running) Finish("Steam didn't start on your PC. Look at your PC: something there may need an answer.");
            else if (steam_.used && !steam_.signedIn) Finish("Nobody is signed in to Steam on your PC. Sign in there, then try again.");
            else if (steam_.used) Finish("The game didn't start. Look at your PC: Steam may be asking a question.");
            else Finish("The game didn't start. Look at your PC, then try again.");
            break;
        }
    }
}

void Power::Tick(const Seen& seen) {
    const uint64_t now = clock_();
    const GameProbe p = pc_.Probe();
    if (p.running) {
        if (!wasRunning_) {
            runningSince_ = now;
            hadWindow_ = false;
            noWindowSince_ = hungSince_ = windowSince_ = 0;
        }
        if (p.window) {
            hadWindow_ = true;
            noWindowSince_ = 0;
            if (!windowSince_) windowSince_ = now;
        } else {
            windowSince_ = 0;
            if (!noWindowSince_) noWindowSince_ = now;
        }
        if (!p.hung) hungSince_ = 0;
        else if (!hungSince_) hungSince_ = now;
    } else {
        runningSince_ = windowSince_ = noWindowSince_ = hungSince_ = 0;
        match_ = online_ = demo_ = false;
    }
    wasRunning_ = p.running;
    if (!p.launcher || p.running) launcherSince_ = 0;
    else if (!launcherSince_) launcherSince_ = now;
    // Why the last command failed is said only while it is still true: not once the game has started or closed since
    // (by someone at the PC, say), nor for ever over a game that kept running.
    if (!failed_.empty() && op_ == Op::None && (p.running != failedRunning_ || (p.running && now - failedAt_ >= kFailedNoteMs)))
        failed_.clear();
    if (seen.connected) {
        match_ = seen.match;
        online_ = seen.match && seen.online;
        demo_ = seen.demo;
    }
    Advance(p, seen);
    Publish(p, seen);
}

void Power::Publish(const GameProbe& p, const Seen& seen) {
    const uint64_t now = clock_();
    auto longer = [&](uint64_t from, int ms) { return from && now - from >= static_cast<uint64_t>(ms); };
    std::string note;
    if (op_ == Op::Closing || op_ == Op::Killing) {
        state_ = "starting";
        note = op_ == Op::Closing ? "Closing the game on your PC." : "The game didn't close by itself, so Melange is closing it.";
    } else if (op_ == Op::Relaunching) {
        state_ = "starting";
        note = "Starting the game again.";
    } else if (p.running && (longer(hungSince_, op_ == Op::Starting ? t_.windowMs : t_.hungMs) ||
                             longer(noWindowSince_, hadWindow_ ? t_.hungMs : t_.windowMs))) {
        state_ = "unresponsive";
        note = !failed_.empty() ? failed_ : "The game has stopped answering. Restarting closes it, by force if need be.";
    } else if (op_ == Op::Starting) {
        state_ = "starting";
        if (longer(launcherSince_, t_.playMs)) note = "Press Play on your PC. The game's launcher is waiting there.";
        else if (updating_) note = "Steam is updating the game. It starts by itself when the update is done.";
        else if (steam_.used && !p.running && !steam_.running) note = "Starting Steam on your PC first. This can take a few minutes.";
        else if (steam_.used && !p.running && !steam_.signedIn && now - opAt_ >= 20000)
            note = "Steam on your PC is waiting for someone to sign in. Sign in there and the game starts.";
        else note = "Starting the game on your PC. This takes about a minute.";
    } else if (p.running && !p.window && !hadWindow_) {
        state_ = "starting";
        note = "The game is starting.";
    } else if (p.running) {
        state_ = "running";
        if (!failed_.empty()) note = failed_;
        else if (demo_) note = "The game is playing its demo because nobody has touched it. Press any key on your PC to get the menu back.";
        else if (seen.connected && !match_)
            note = "";   // at its menus: the app says what can be played
    } else {
        state_ = p.crashed ? "crashed" : "closed";
        note = !failed_.empty() ? failed_ : p.crashed ? "The game stopped unexpectedly." : "";
    }
    const bool idle = op_ == Op::None;
    jm::Obj o;
    o.Str("type", "game")
        .Str("state", state_)
        .Bool("canStart", idle && (state_ == "closed" || state_ == "crashed"))
        .Bool("canRestart", idle && (state_ == "running" || state_ == "unresponsive"))
        .Bool("match", match_)
        .Bool("online", online_);
    if (!note.empty()) o.Str("note", note);
    std::string body = o.End();
    if (body == body_ && !message_.empty()) return;
    body_ = body;
    ++rev_;
    body.pop_back();
    message_ = body + ",\"rev\":" + std::to_string(rev_) + "}";
}
}  // namespace melange::launcher::phone
