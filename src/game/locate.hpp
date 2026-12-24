// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Finds the game's code in memory. It is relocatable; all addresses in this
// directory and in docs/ are those of the emulated machine with 1 MB of chip
// RAM, and are used relative to where the point transform is found.
#pragma once

#include "amiga/machine.hpp"

namespace game {

// Is the game loaded at its known addresses plus `delta`?
bool game_at(const amiga::Machine& machine, uint32_t delta);
// Searches all memory: slow, not for every frame.
bool find_game(const amiga::Machine& machine, uint32_t& delta);

}  // namespace game
