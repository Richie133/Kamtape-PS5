// KamTape XL native player. GL work stays on the app thread.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kt/worker.hpp"
#include <cstdint>
#include <memory>
#include <string>

namespace hui::kt
{
class Player
{
  public:
    ~Player();
    void start(const std::string &id, double at = 0);
    void stop();
    void toggle();
    void seek(int delta);
    void pump(float dt);
    struct State
    {
        double position = 0, duration = 0;
        bool paused = false, buffering = true, ended = false, failed = false;
        std::uint32_t texture = 0;
        float aspect = 1;
    };
    const State &state() const { return state_; }

  private:
    struct Session;
    std::shared_ptr<Session> session_;
    State state_;
    std::string id_;
    JobWorker worker_;
};
}
