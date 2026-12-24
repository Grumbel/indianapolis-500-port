// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// The game has only pictures of cars, so this is a new 3D model of a car of
// that time, in the colors the game gives to each team.
#pragma once

#include "game/scene.hpp"
#include "game/world.hpp"

namespace game {

// The model: x forward, y right, z up from the ground. Vertices have kind 3
// and a normal in `other`; colors 16 and 17 stand for Car::color.
Mesh car_mesh();

// Where the model's axes are in the world.
struct Placement { Vec3 origin, forward, right, up; };
Placement place(const Car& car);

// Direction to the sun.
inline const Vec3 LIGHT = normalize({0.35f, 0.5f, 1});
// The model pressed flat on the ground along the light: the car's shadow.
Placement shadow(const Placement& car);

// Everything else that moves.
struct Moving {
  Mesh solid;  // flying parts
  Mesh smoke;
};
Moving build_moving(const Snapshot& snapshot);

}  // namespace game
