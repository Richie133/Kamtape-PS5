// Test the actual worker, AVIO callbacks, GL uploads and stereo mixer without a console.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kt/player.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace hui::kt::audio_out
{
bool received_pcm();
}

inline bool check_player()
{
    using namespace std::chrono_literals;
    hui::kt::Player player;
    const auto &s = player.state();
    auto wait = [&](auto predicate) {
        auto limit = std::chrono::steady_clock::now() + 5s;
        do
        {
            std::this_thread::sleep_for(10ms);
            player.pump(0.01f);
            if (predicate())
                return true;
        } while (!s.failed && std::chrono::steady_clock::now() < limit);
        std::fprintf(stderr, "Player timeout or error at %.2f / %.2f, texture %u, failed %d\n",
                     s.position, s.duration, s.texture, int(s.failed));
        return false;
    };
    player.start("clip");
    if (!wait([&] { return s.texture && s.position > 0.2 && hui::kt::audio_out::received_pcm(); }))
        return false;
    if (s.duration < 12 || s.duration > 20 || std::abs(s.aspect - 16.f / 9) > .01f)
        return false;
    player.toggle();
    player.pump(0);
    const double frozen = s.position;
    std::this_thread::sleep_for(120ms);
    player.pump(0.12f);
    if (!s.paused || s.position != frozen)
        return false;
    player.seek(10);
    if (!wait([&] { return s.texture && s.paused && s.position >= 10; }))
        return false;
    player.toggle();
    if (!wait([&] { return s.position > frozen + 10.1; }))
        return false;
    player.seek(10);
    if (!wait([&] { return s.ended && !s.failed; }))
        return false;
    player.toggle();
    if (!wait([&] { return s.texture && s.position > 0 && s.position < 2; }))
        return false;
    player.stop();
    if (s.texture)
        return false;
    unsetenv("KT_TEST_MEDIA");
    player.start("unavailable");
    if (!wait([&] { return s.failed && !s.texture; }))
        return false;
    std::fprintf(stderr, "Player passed decode, PCM, pause, seek, end, replay, stop and failure checks.\n");
    return true;
}
