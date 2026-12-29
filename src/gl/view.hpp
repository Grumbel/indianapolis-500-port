// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Where the scene is seen from, and how it is projected.
#pragma once

#include "game/car_model.hpp"
#include "game/scene.hpp"

#include <algorithm>
#include <cmath>

namespace gl {

struct View {
  game::Vec3 eye;
  game::Vec3 right, up, forward;
  // Tangents of the angles from the line of sight to the edges of the picture.
  float left = -1, right_edge = 1, top = 0.75f, bottom = -0.75f;
  float pixel = 1 / 160.0f;  // tangent of one lores pixel, the unit of line widths
  float nearest = 1;         // along the line of sight; nothing closer is seen
};

// $9334c in floating point.
inline void set_direction(View& v, const game::Camera& c) {
  const float ch = std::cos(c.heading), sh = -std::sin(c.heading);
  const float cp = std::cos(c.pitch), sp = std::sin(c.pitch), cr = std::cos(c.roll), sr = std::sin(c.roll);
  v.forward = {ch * cp, sh * cp, sp};
  v.right = {-sp * sr * ch - sh * cr, -sp * sr * sh + ch * cr, cp * sr};
  v.up = {-sp * cr * ch + sh * sr, -sp * cr * sh - ch * sr, cp * cr};
}

// Tangents relative to the original picture. 90 degrees across its 4:3 width
// is exactly 1, so that choice does not move a single pixel.
inline float fov_scale(float degrees) {
  if (degrees == 90.f) return 1.f;
  return std::tan(std::clamp(degrees, 40.f, 150.f) * game::PI / 360.f);
}

// The original's: 320 pixels are 90 degrees wide, its center is line 62.5 of
// the 3D view. Covers the whole screen; the view is only a part of it.
// `scale` multiplies the tangents (see fov_scale).
inline View screen_view(const game::Camera& c, float scale = 1) {
  View v;
  v.eye = c.at;
  set_direction(v, c);
  constexpr float PIXEL_Y = 1.2f / 160;  // the up axis times 17617/8192, 62 pixels
  v.left = -scale;
  v.right_edge = scale;
  v.top = (float(game::VIEW_TOP) + 62.5f) * PIXEL_Y * scale;
  v.bottom = v.top - 200 * PIXEL_Y * scale;
  v.pixel = scale / 160.f;
  return v;
}

// The mirrors: glass 40 lores pixels wide at the left and right edge of the
// screen, 6 lines above and 9 below the horizon. As in the original ($937b2) both
// belong to one picture of what is behind, 80 pixels wide. The original places cars
// with a focal length of 18 pixels, but they are as large as with 25 to 36.
constexpr int GLASS_W = 40, GLASS_TOP = 150, GLASS_H = 15;
// `wider`: so many pixels are added on the outside.
inline View mirror_view(const game::Camera& c, bool right, int wider = 0) {
  constexpr float PIXEL = 1.0f / 28, LINE = 1.2f / 28;
  View v;
  v.eye = c.at;
  set_direction(v, c);
  v.forward = v.forward * -1;  // but the right side stays on the right
  v.left = right ? 0 : -float(GLASS_W + wider) * PIXEL;
  v.right_edge = right ? float(GLASS_W + wider) * PIXEL : 0;
  v.top = 6 * LINE;
  v.bottom = v.top - GLASS_H * LINE;
  v.pixel = PIXEL / 2;
  return v;
}

// Can something inside of this sphere be on the picture? `margin`: tangent of
// how much wider it may become on the screen, for lines.
inline bool in_sight(const View& v, game::Vec3 center, float radius, float margin = 0) {
  const game::Vec3 d = center - v.eye;
  const float x = dot(d, v.right), y = dot(d, v.up), z = dot(d, v.forward);
  if (z + radius < v.nearest) return false;
  // Distance to the plane through the eye and an edge of the picture.
  auto beyond = [&](float a, float edge) { return a - edge * z > radius * std::sqrt(1 + edge * edge); };
  return !beyond(x, v.right_edge + margin) && !beyond(-x, -v.left + margin) && !beyond(y, v.top + margin) && !beyond(-y, -v.bottom + margin);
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

// ---- the player's car around the seat ----

// The seat's owner is the driver.
inline game::Placement own_place(const View& seat) {
  game::Placement p;
  p.forward = seat.forward;
  p.right = seat.right;
  p.up = seat.up;
  p.origin = seat.eye - seat.forward * game::DRIVER.x - seat.up * game::DRIVER.z;
  return p;
}

// A mirror on the player's car. `aimed`: turned as a real one has to be, so that
// from the seat its middle shows what is behind, a little to the outside.
inline game::Placement mirror_place(const game::Placement& body, int side, bool aimed) {
  using namespace game;
  const Vec3 center = mirror_center(side);
  Placement p = body;
  p.origin = body.origin + body.forward * center.x + body.right * center.y + body.up * center.z;
  if (!aimed) return p;
  constexpr float OUTWARD = 0.07f, DOWN = 0.012f;  // tangents
  const Vec3 seen = normalize({-1, side ? OUTWARD : -OUTWARD, -DOWN});
  // Halfway between the driver's eyes and what they see; the glass looks there.
  const Vec3 normal = normalize(normalize(DRIVER - center) + seen);
  const Vec3 right = normalize({normal.y, -normal.x, 0});
  const Vec3 up = cross(right, normal);
  auto turn = [&body](Vec3 a) { return body.forward * a.x + body.right * a.y + body.up * a.z; };
  p.forward = turn(normal * -1);
  p.right = turn(right);
  p.up = turn(up);
  return p;
}

// What an eye sees in a flat mirror: the same as its mirror image sees through
// the glass as a window. That is why each eye needs a picture of its own.
inline View reflection(game::Vec3 eye, const game::Placement& mirror) {
  using namespace game;
  View v;
  v.forward = mirror.forward * -1;
  v.right = mirror.right;
  v.up = mirror.up;
  const Vec3 glass = mirror.origin + mirror.forward * GLASS_X;
  // An eye almost in the glass, or behind it, does not see it anyway.
  const float distance = std::max(dot(eye - glass, v.forward), 0.1f);
  v.eye = eye - v.forward * (2 * distance);
  const float x = dot(glass - v.eye, v.right), y = dot(glass - v.eye, v.up);
  v.left = (x - GLASS_HALF_W) / distance;
  v.right_edge = (x + GLASS_HALF_W) / distance;
  v.top = (y + GLASS_HALF_H) / distance;
  v.bottom = (y - GLASS_HALF_H) / distance;
  v.nearest = distance + 0.05f;  // not the mirror itself and what is in front of it
  return v;
}

}  // namespace gl
