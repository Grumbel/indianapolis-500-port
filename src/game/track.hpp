// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// The shape of the track and conversion from positions on it to the world, as
// $ab17e does in integers (docs/graphics.md). World units are 1/6 foot.
#pragma once

#include <algorithm>
#include <cmath>

namespace game {

constexpr float UNITS_PER_METER = 19.685f;
constexpr float PI = 3.14159265f;

struct Vec3 { float x = 0, y = 0, z = 0; };
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float f) { return {a.x * f, a.y * f, a.z * f}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
inline Vec3 normalize(Vec3 a) { return a * (1 / std::max(length(a), 1e-9f)); }

constexpr float LAP = 39600;  // positions are in units of two world units
// The cars' and cameras' reference point is this far above the ground.
constexpr float CAR_HEIGHT = 15;

struct TrackPoint {
  Vec3 ground;     // on the surface
  float heading;   // of the track, radians, clockwise from +x seen from above
  float slope;     // rise per unit to the outside
};

// `position` as the cars have it (it decreases while driving), `lateral` from
// the inner edge.
inline TrackPoint track_point(float position, float lateral) {
  constexpr float START = 6930, HALF = LAP / 2;
  constexpr float LONG = 9900, TURN = 3960, SHORT = 1980;    // lengths, as positions
  constexpr float X = 9900, Y = 1980, RADIUS = 4742;         // turn centers and inner edge
  constexpr float FLAT = 252, SLOPE = 0.15953f, EASE = 660;  // banking
  float d = std::fmod(START - position, LAP);
  if (d < 0) d += LAP;
  const bool back = d >= HALF;  // the other half is the same, turned by 180 degrees
  if (back) d -= HALF;

  TrackPoint p{};
  const float r = RADIUS + lateral;
  auto turn = [&](float t, float angle, float cx, float cy) {
    p.slope = SLOPE * std::clamp(std::min(t, TURN - t) / EASE, 0.0f, 1.0f);
    p.heading = angle + t / TURN * PI / 2;
    p.ground = {cx + r * std::sin(p.heading), cy + r * std::cos(p.heading), std::max(lateral - FLAT, 0.0f) * p.slope};
    if (lateral < FLAT) p.slope = 0;
  };
  if (d <= LONG) {
    p.ground = {2 * d - X, Y + r, 0};
  } else if ((d -= LONG) < TURN) {
    turn(d, 0, X, Y);
  } else if ((d -= TURN) <= SHORT) {
    p.heading = PI / 2;
    p.ground = {X + r, Y - 2 * d, 0};
  } else {
    turn(d - SHORT, PI / 2, X, -Y);
  }
  if (back) {
    p.ground.x = -p.ground.x;
    p.ground.y = -p.ground.y;
    p.heading += PI;
  }
  return p;
}

}  // namespace game
