// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Reads the 3D scenes out of the running game (see docs/graphics.md).
//
// The game's drawing routines are watched, not replaced: when one is entered,
// its display list is read from memory and projected again in floating point.
// The result is a list of triangles in lores view coordinates that can be drawn
// at any resolution. Next to that, a mask records which pixels of a screen
// buffer were drawn on top of the scene by the 2D code (cockpit, text).
#pragma once

#include "amiga/machine.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace game {

// The 3D view inside the 320x200 screen.
constexpr int VIEW_W = 320, VIEW_H = 124, VIEW_TOP = 24;
constexpr int ROW_BYTES = 40, PLANE_BYTES = 8000, BUFFER_BYTES = 4 * PLANE_BYTES;

// Fill patterns of the grandstands; screen aligned like the original's.
constexpr int PATTERNS = 3;

struct Vertex {
  float x, y;         // lores pixels from the top left corner of the view
  uint8_t color;      // palette index
  uint8_t alpha;      // the original's dither patterns, as opacity
  uint8_t pattern;    // 0 = plain color, else 1 + pattern number
  uint8_t pad = 0;
};

struct Scene {
  uint32_t buffer = 0;  // screen buffer the game draws this scene to
  uint64_t serial = 0;  // changes when a new scene is started
  std::vector<Vertex> triangles;  // in painter's order
  std::array<bool, PATTERNS> pattern_used{};
  std::array<std::vector<uint8_t>, PATTERNS> pattern;  // VIEW_W x VIEW_H palette indices
  // One bit per pixel, 1 = drawn over the scene by 2D code (whole screen).
  std::array<uint8_t, PLANE_BYTES> overlay{};
};

class SceneCapture : public amiga::Observer {
public:
  explicit SceneCapture(amiga::Machine& machine);

  // Call once per video frame: finds the game in memory once it is loaded.
  void update();
  bool attached() const { return attached_; }
  // The machine's state was replaced: forget everything.
  void reset() { detach(); }

  // The scene in the buffer at this address, or null.
  const Scene* scene(uint32_t buffer) const;

  void execute(amiga::Machine& machine, uint32_t pc) override;
  void memory_write(uint32_t addr, uint16_t opaque) override;

private:
  struct Vec { float x, y, z; };  // right, up, forward
  enum class Points { Track, World, Direction };

  uint32_t code(uint32_t known) const { return known + delta_; }
  uint32_t operand(uint32_t known) const { return m_.read32(code(known) + 2); }
  int16_t word(uint32_t addr) const { return int16_t(m_.read16(addr)); }

  bool find_code();
  void detach();
  void begin_scene();
  void enter_drawing();
  void load_camera();
  bool halved() const;

  Vec transform(const int d[3]) const;
  Vec record(uint32_t rec) const;
  Vec point(Points kind, uint16_t offset) const;

  void background();
  void polylines(uint32_t list, int count, int color, Points kind);
  void segments(uint32_t list, int count, int color);
  void polygons(uint32_t list, Points kind, int alpha, bool pattern);
  void quads(uint32_t list);
  void circle(uint32_t list);
  void car();

  void load_pattern(int n);
  void polygon(const std::vector<Vec>& points, Vertex style);
  void line(const Vec& a, const Vec& b, int color);
  void stroke(const Vertex& p, const Vertex& q, float width);
  void fan(const std::vector<Vertex>& v);
  static Vertex project(const Vec& p, Vertex style);

  amiga::Machine& m_;
  bool attached_ = false;
  uint32_t delta_ = 0;  // where the code is, relative to the addresses in scene.cpp
  int track_color_ = 0;

  Scene scenes_[2];
  Scene* current_ = nullptr;
  uint64_t serial_ = 0;

  bool drawing_ = false;  // inside one of the scene drawing routines
  uint32_t return_pc_ = 0, return_sp_ = 0;

  int camera_[3] = {};
  float matrix_[3][3] = {};  // [world axis][x, y, z of the view]
};

}  // namespace game
