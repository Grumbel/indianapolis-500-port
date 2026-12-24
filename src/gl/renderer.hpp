// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Draws the display with OpenGL 3.3: the 3D view from the captured scene at
// the resolution of the window, everything else from the emulated screen.
#pragma once

#include "amiga/machine.hpp"
#include "game/scene.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace gl {

class Renderer {
public:
  // Needs a current OpenGL 3.3 core context, also for all other calls.
  explicit Renderer(int samples);
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  bool ok() const { return error_.empty(); }
  const std::string& error() const { return error_; }

  // Draws to the window of the given size, as a 4:3 picture. Without
  // `replace_view` the 3D view is the original's, too.
  void draw(const amiga::Machine& machine, const game::SceneCapture& capture, int w, int h, bool replace_view);
  // The same as XRGB pixels.
  std::vector<uint32_t> picture(const amiga::Machine& machine, const game::SceneCapture& capture, int w, int h);

  // Drawn over everything: premultiplied ARGB, or null for nothing.
  void set_menu(const uint32_t* pixels, int w, int h);

private:
  struct Target { unsigned fbo = 0, color = 0, stencil = 0; };

  unsigned program(const char* vertex, const char* fragment);
  void resize(int w, int h);
  // Renders to resolved_ at w_ x h_.
  void render(const amiga::Machine& machine, const game::SceneCapture& capture, int w, int h, bool replace_view);

  std::string error_;
  int samples_;
  int w_ = 0, h_ = 0;
  Target multisampled_, resolved_;
  unsigned scene_program_ = 0, screen_program_ = 0;
  unsigned vao_ = 0, empty_vao_ = 0, vbo_ = 0;
  unsigned screen_tex_ = 0, palette_tex_ = 0, pattern_tex_ = 0, menu_tex_ = 0;
  bool menu_ = false;
  std::vector<uint32_t> pixels_;
};

}  // namespace gl
