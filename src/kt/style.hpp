// KamTape PS5 - the colours every screen shares.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "gfx/draw_list.hpp"

namespace hui::kt::style
{

inline const gfx::Color kBgTop = gfx::Color::rgb(0x1c1f29);
inline const gfx::Color kBgBottom = gfx::Color::rgb(0x0b0c10);
inline const gfx::Color kPanel = gfx::Color::rgb(0x101010);
inline const gfx::Color kPanelHi = gfx::Color::rgb(0x333333);
inline const gfx::Color kLine = gfx::Color::rgb(0x344d6d);
inline const gfx::Color kBadge = gfx::Color::rgb(0x505050);
inline const gfx::Color kText = gfx::Color::rgb(0xffffff);
inline const gfx::Color kMuted = gfx::Color::rgb(0xaaaaaa);
inline const gfx::Color kDim = gfx::Color::rgb(0x6f7383);
inline const gfx::Color kAccent = gfx::Color::rgb(0xffcc00);
inline const gfx::Color kAccentText = gfx::Color::rgb(0xffff66);
inline const gfx::Color kOnAccent = gfx::Color::rgb(0x000000);
inline const gfx::Color kAmber = gfx::Color::rgb(0xe5221a);
inline const gfx::Color kError = gfx::Color::rgb(0xff6b5a);
inline const gfx::Color kClear{0.0f, 0.0f, 0.0f, 0.0f};

} // namespace hui::kt::style
