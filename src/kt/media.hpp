// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <string>

namespace hui::kt::http
{
// A single bounded byte range, with the length of the whole object.
struct Range
{
    std::string bytes;
    std::int64_t size = 0;
};
constexpr int kChunk = 1024 * 1024;
Range media_range(const std::string &url, std::int64_t start, const std::atomic<bool> &cancel);
}
