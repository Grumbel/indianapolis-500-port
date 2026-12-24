// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Draws the display with OpenGL 3.3: the 3D view from the track model and a
// snapshot of what moves, everything else from the emulated screen.
#pragma once

#include "amiga/machine.hpp"
#include "game/scene.hpp"
#include "gl/view.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace gl {

struct Look {
  int haze = 1;  // 0 = off, 1 = light, 2 = strong
  bool shadows = true;
};

class Renderer {
public:
  // Needs a current OpenGL 3.3 core context, also for all other calls.
  explicit Renderer(int samples);
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  bool ok() const { return error_.empty(); }
  const std::string& error() const { return error_; }

  // Draws to the window of the given size, as a 4:3 picture. Without a
  // snapshot the 3D view is the original's, too.
  void draw(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot, Look look, int w, int h);
  // The same as XRGB pixels.
  std::vector<uint32_t> picture(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot,
                                Look look, int w, int h);
  // Drawn over everything: premultiplied ARGB, or null for nothing.
  void set_menu(const uint32_t* pixels, int w, int h);

private:
  struct Target { unsigned fbo = 0, color = 0, depth = 0; };
  struct Range { int first = 0, count = 0; };
  struct Buffer { unsigned vao = 0, vbo = 0; };

  unsigned program(const char* vertex, const char* fragment);
  Buffer buffer();
  void resize(int w, int h);
  // Renders to resolved_ at w_ x h_.
  void render(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot, Look look, int w, int h);

  void upload_world(const game::SceneCapture& capture);
  void upload_palette(const amiga::Machine& machine, const game::World& world);
  void upload_moving(const game::Snapshot& snapshot);
  // Draws the scene to the current framebuffer, into the current viewport,
  // which is `width` pixels wide.
  void draw_scene(const View& view, Look look, int width);

  std::string error_;
  int samples_;
  int w_ = 0, h_ = 0;
  Target multisampled_, resolved_;
  unsigned scene_program_ = 0, screen_program_ = 0, empty_vao_ = 0;
  Buffer world_, moving_, car_;
  Range sky_, ground_, banking_, markings_, solid_, lines_, trees_;       // in world_
  Range moving_solid_, smoke_;               // in moving_
  Range car_range_;                          // in car_
  std::vector<game::Car> cars_;
  uint64_t world_serial_ = 0;
  unsigned screen_tex_ = 0, palette_tex_ = 0, crowd_tex_ = 0, menu_tex_ = 0;
  uint32_t sky_color_ = 0;
  std::vector<uint32_t> crowd_palette_;
  bool menu_ = false;
  std::vector<uint32_t> pixels_;
};

// The scene that belongs to the picture now on display, or null.
const game::Scene* displayed_scene(const amiga::Machine& machine, const game::SceneCapture& capture);

}  // namespace gl
