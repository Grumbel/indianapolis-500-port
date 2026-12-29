// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// The whole track as one 3D model, built from the game's display lists in
// memory (docs/graphics.md, "The world").
#pragma once

#include "amiga/machine.hpp"
#include "game/track.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace game {

enum class Surface : uint8_t {
  Plain,       // palette color
  Crowd,       // + pattern 0-2: textured with the grandstands' pattern
  Ground,      // the infinite plane z = 0
  Sky,
  Disc,        // smoke: u and v run from -1 to 1
  Screen,      // the game's own picture: u and v in lores pixels
  Glass,       // of the mirrors, the same
  Tire,        // spinning tire: u = around the wheel [0,1], v = 2 * TireTexture::Band + [0,1], or 6 + for a mirrored sidewall
};

struct Style {
  uint8_t color = 0;  // palette index
  uint8_t alpha = 255;
  Surface surface = Surface::Plain;
  uint8_t shade = 255;  // brightness
};

// Triangles of world points, or of lines and discs that the renderer expands.
struct Vertex {
  Vec3 at;
  float w = 1;               // 0: at is a direction, infinitely far away
  Vec3 other;                // line: the other end; disc: offset to the right and up
  float side = 0;            // line: which side of it, -1 or 1
  float u = 0, v = 0;        // line: u = half of its thickness, or if w is 0, of its width in lores pixels
  float layer = 0;           // of two surfaces in the same place the higher one is seen
  float range = 0;           // not drawn farther away than this, if not 0
  Style style;
  Vec3 normal, smooth;       // triangle: of its face, and averaged with its neighbors; either side can be in front
  uint8_t kind = 0;          // 0 = triangle, 1 = line, 2 = disc
  uint8_t pattern = 0;       // crowd texture
  uint8_t crowd = 0;         // that texture is drawn from this session on ($893e0)
  uint8_t pad = 0;
};

class Mesh {
public:
  std::vector<Vertex> vertices;
  float layer = 0, range = 0;

  void triangle(Vec3 a, Vec3 b, Vec3 c, Style style);
  void polygon(const std::vector<Vec3>& points, Style style, float w = 1);
  // `from_session`: 0 practice, 1 qualifying, 2 race. The pattern is drawn from then on.
  void crowd(const std::vector<Vec3>& points, int pattern, uint8_t color, uint8_t from_session);
  void line(Vec3 a, Vec3 b, Style style, float thickness, float w = 1);
  void disc(Vec3 center, float radius, Style style);
  // Fills in the smooth normals: faces that meet in a point are averaged,
  // unless there is an edge of more than `crease` radians between them.
  void smooth(float crease);
  // For a depth buffer without the precision for `layer`: replaces it by a
  // number as small as possible. Surfaces in the same place still differ.
  void rank_layers();

private:
  void add(const Vertex& v) { vertices.push_back(v); vertices.back().layer = layer; vertices.back().range = range; }
};

constexpr int CROWD_W = 320, CROWD_H = 9, CROWDS = 3;

struct World {
  Mesh sky;     // infinitely far
  Mesh ground;  // flat, in painter's order, without depth
  Mesh banking;   // in the turns, lies on the ground and has depth
  Mesh markings;  // painted on both, without depth
  Mesh solid;   // everything that stands, needs a depth buffer
  Mesh lines;   // posts, wires, edges; can be thinner than a pixel, so after the rest
  Mesh trees;   // see-through
  std::array<std::array<uint8_t, CROWD_W * CROWD_H>, CROWDS> crowd{};  // palette indices
};

// `delta` is from find_game().
World load_world(const amiga::Machine& machine, uint32_t delta);

}  // namespace game
