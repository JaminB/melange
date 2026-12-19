#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "launcher/phone/brain.h"

namespace melange::launcher::phone {
// The game is called here, one call at a time and commands first, so that a busy game holds up nothing else.
class GameThread {
public:
    explicit GameThread(std::function<void()> wake) : wake_(std::move(wake)), thread_([this] { Loop(); }) {}
    ~GameThread() {
        {
            std::lock_guard lk(mx_);
            stop_ = true;
        }
        cv_.notify_all();
        thread_.join();
    }
    void Submit(Brain::Work work, bool command) {
        {
            std::lock_guard lk(mx_);
            (command ? commands_ : reads_).push_back(std::move(work));
        }
        cv_.notify_one();
    }
    // What the finished calls left to do, for the helper's own thread.
    void Drain() {
        std::vector<std::function<void()>> done;
        {
            std::lock_guard lk(mx_);
            done.swap(done_);
        }
        for (auto& d : done)
            if (d) d();
    }

    static constexpr int kCommandsInARow = 3;   // then a read that waits has its turn: what is shown must go on

private:
    void Loop() {
        for (;;) {
            Brain::Work work;
            {
                std::unique_lock lk(mx_);
                cv_.wait(lk, [this] { return stop_ || !commands_.empty() || !reads_.empty(); });
                if (stop_) return;
                const bool read = commands_.empty() || (!reads_.empty() && inARow_ >= kCommandsInARow);
                inARow_ = read ? 0 : inARow_ + 1;
                auto& q = read ? reads_ : commands_;
                work = std::move(q.front());
                q.pop_front();
            }
            auto done = work();
            {
                std::lock_guard lk(mx_);
                done_.push_back(std::move(done));
            }
            wake_();
        }
    }
    std::function<void()> wake_;
    std::mutex mx_;
    std::condition_variable cv_;
    std::deque<Brain::Work> commands_, reads_;
    std::vector<std::function<void()>> done_;
    bool stop_ = false;
    int inARow_ = 0;       // commands since the last read
    std::thread thread_;   // last: it uses the rest
};
}  // namespace melange::launcher::phone
