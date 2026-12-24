// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/locate.hpp"

namespace game {

namespace {
constexpr uint32_t POINT_TRANSFORM = 0x9362C;
constexpr uint32_t CODE_BYTES = 86;
constexpr uint64_t CODE_HASH = 0xFAEA72B15287ED3Eull;
constexpr uint8_t CODE_START[4] = {0xD8, 0x59, 0xDA, 0x59};
}  // namespace

bool game_at(const amiga::Machine& m, uint32_t delta) {
  const uint32_t at = POINT_TRANSFORM + delta;
  if (at >= m.ram_size || m.ram_size - at < CODE_BYTES) return false;
  uint64_t h = 0xCBF29CE484222325ull;
  for (uint32_t i = 0; i < CODE_BYTES; ++i) h = (h ^ m.ram[at + i]) * 0x100000001B3ull;
  return h == CODE_HASH;
}

bool find_game(const amiga::Machine& m, uint32_t& delta) {
  for (uint32_t a = 0; a + CODE_BYTES < m.ram_size; a += 2)
    if (std::equal(CODE_START, CODE_START + 4, m.ram + a) && game_at(m, a - POINT_TRANSFORM)) {
      delta = a - POINT_TRANSFORM;
      return true;
    }
  return false;
}

}  // namespace game
