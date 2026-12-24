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

}  // namespace gl
