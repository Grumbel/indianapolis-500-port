// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// The surface of the player's tires, painted once at the start: a slick with
// scrubbed rubber, a sidewall with raised ribs and lettering, and a spoked rim.
// Each also as it looks while the wheel turns during an exposure.
#pragma once

#include <cstdint>
#include <vector>

namespace game {

struct TireTexture {
  enum Band { Tread, Sidewall, Rim, BANDS };
  // Level 0 is sharp. Level n is smeared over 2^(n - BLURS) turns.
  static constexpr int BLURS = 7;
  int w = 0, h = 0;             // once around the wheel, and across
  std::vector<uint8_t> pixels;  // two bytes: how much of the rubber's color and how much white; layer = band * BLURS + level
};
TireTexture tire_texture(int w, int h);

// The level, between 0 and BLURS - 1, for a wheel that makes so many turns
// while the picture is taken.
float tire_blur(float turns);

}  // namespace game
