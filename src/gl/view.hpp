// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Where the scene is seen from, and how it is projected.
#pragma once

#include "game/scene.hpp"

namespace gl {

struct View {
  game::Vec3 eye;
  game::Vec3 right, up, forward;
  // Tangents of the angles from the line of sight to the edges of the picture.
  float left = -1, right_edge = 1, top = 0.75f, bottom = -0.75f;
  float pixel = 1 / 160.0f;  // tangent of one lores pixel, the unit of line widths
};

// $9334c in floating point.
inline void set_direction(View& v, const game::Camera& c) {
  const float ch = std::cos(c.heading), sh = -std::sin(c.heading);
  const float cp = std::cos(c.pitch), sp = std::sin(c.pitch), cr = std::cos(c.roll), sr = std::sin(c.roll);
  v.forward = {ch * cp, sh * cp, sp};
  v.right = {-sp * sr * ch - sh * cr, -sp * sr * sh + ch * cr, cp * sr};
  v.up = {-sp * cr * ch + sh * sr, -sp * cr * sh - ch * sr, cp * cr};
}

// The original's: 320 pixels are 90 degrees wide, its center is line 62.5 of
// the 3D view. Covers the whole screen; the view is only a part of it.
inline View screen_view(const game::Camera& c) {
  View v;
  v.eye = c.at;
  set_direction(v, c);
  constexpr float PIXEL_Y = 1.2f / 160;  // the up axis times 17617/8192, 62 pixels
  v.left = -1;
  v.right_edge = 1;
  v.top = (float(game::VIEW_TOP) + 62.5f) * PIXEL_Y;
  v.bottom = v.top - 200 * PIXEL_Y;
  return v;
}

// The mirrors: glass 40 lores pixels wide at the left and right edge of the
// screen, 6 lines above and 9 below the horizon. As in the original ($937b2) both
// belong to one picture of what is behind, 80 pixels wide. The original places cars
// with a focal length of 18 pixels, but they are as large as with 25 to 36.
constexpr int GLASS_W = 40, GLASS_TOP = 150, GLASS_H = 15;
inline View mirror_view(const game::Camera& c, bool right) {
  constexpr float PIXEL = 1.0f / 28, LINE = 1.2f / 28;
  View v;
  v.eye = c.at;
  set_direction(v, c);
  v.forward = v.forward * -1;  // but the right side stays on the right
  v.left = right ? 0 : -GLASS_W * PIXEL;
  v.right_edge = right ? GLASS_W * PIXEL : 0;
  v.top = 6 * LINE;
  v.bottom = v.top - GLASS_H * LINE;
  v.pixel = PIXEL / 2;
  return v;
}

// An eye of a headset, relative to the seat: x to the right, y up, z forward.
struct Eye {
  game::Vec3 right{1, 0, 0}, up{0, 1, 0}, forward{0, 0, 1};
  game::Vec3 at;  // meters
  float left = -1, right_edge = 1, top = 1, bottom = -1;  // as in View
};

// An eye `side` meters from the middle of a head that is turned to the right,
// up and clockwise (radians), 90 degrees wide. For tests.
inline Eye turned_eye(float yaw, float pitch, float roll, float side) {
  const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
  const game::Vec3 right{cy, 0, -sy}, up{-sy * sp, cp, -cy * sp};
  Eye e;
  e.forward = {sy * cp, sp, cy * cp};
  e.right = right * std::cos(roll) - up * std::sin(roll);
  e.up = up * std::cos(roll) + right * std::sin(roll);
  e.at = e.right * side;
  return e;
}

// The seat is where the game's camera is. `level`: it does not tilt with the car.
inline View eye_view(game::Camera c, const Eye& e, bool level) {
  if (level) c.pitch = c.roll = 0;  // the player's car, too: it is fixed to the seat
  View seat, v;
  set_direction(seat, c);
  auto turn = [&seat](game::Vec3 a) { return seat.right * a.x + seat.up * a.y + seat.forward * a.z; };
  v.eye = c.at + turn(e.at) * game::UNITS_PER_METER;
  v.right = turn(e.right);
  v.up = turn(e.up);
  v.forward = turn(e.forward);
  v.left = e.left;
  v.right_edge = e.right_edge;
  v.top = e.top;
  v.bottom = e.bottom;
  return v;
}

}  // namespace gl
