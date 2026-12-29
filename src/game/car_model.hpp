// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// The cars as 3D models, recovered from the game's pictures of them.
#pragma once

#include "game/scene.hpp"
#include "game/world.hpp"

namespace game {

// The model: x forward, y right, z up from the ground. Vertices have kind 3;
// colors 16 and 17 stand for Car::color. Almost all of its triangles are in the
// wheels: from far away the coarser details look the same. 0 is the finest.
constexpr int CAR_DETAILS = 4;
Mesh car_mesh(int detail = 0);
// Everything of a car is so close to a point so far above its origin.
constexpr float CAR_MIDDLE = 8, CAR_REACH = 50;

// Where the model's axes are in the world.
// The player's car as the driver sees it from inside, for headsets: the same model
// with an open cockpit and instruments. All four wheels (front-left, front-right,
// rear-left, rear-right) and mirrors (left, right) are apart, with their center at
// the origin, so they can steer, spin and show tire damage.
constexpr int WHEEL_COUNT = 4;
struct OwnCar { Mesh body, wheel[WHEEL_COUNT], damaged_wheel[WHEEL_COUNT], mirror[2]; };
OwnCar own_car(int wheel_corners = 48);
constexpr Vec3 DRIVER{7, 0, CAR_HEIGHT};  // the eyes, in the model
Vec3 wheel_center(int wheel);             // center of each wheel (0 FL, 1 FR, 2 RL, 3 RR)
float wheel_radius(int wheel);            // outer radius of an intact tire
// The mirrors' glass faces backward, GLASS_X in front of the center.
constexpr float GLASS_X = -0.06f, GLASS_HALF_W = 2.5f, GLASS_HALF_H = GLASS_HALF_W * 18 / 40;
Vec3 mirror_center(int side);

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
