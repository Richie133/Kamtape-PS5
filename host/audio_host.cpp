// KamTape PS5 - PC stand-in for audio output: keeps time, plays nothing.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "kt/audio.hpp"

#include <chrono>
#include <atomic>
#include <thread>

namespace hui::kt::audio_out
{

static std::atomic<bool> pcm{false};
bool received_pcm() { return pcm.load(); }

bool open() { return true; }

void write(const short *data)
{
    if (!pcm)
        for (int i = 0; i < 512; ++i)
            if (data[i])
            {
                pcm = true;
                break;
            }
    std::this_thread::sleep_for(std::chrono::microseconds(256 * 1000000 / 48000));
}

} // namespace hui::kt::audio_out
