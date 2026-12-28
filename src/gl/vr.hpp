// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// A headset through OpenXR (docs/vr.md). It belongs to the window's
// OpenGL context, which must be current for all calls. `--vr` starts it
// with the program; the Graphics menu can start and stop it later.
//
// Per picture: begin_frame() waits for the headset and says where the eyes
// are, submit() copies a finished picture for each, end_frame() shows them.
#pragma once

#include "gl/view.hpp"

#include <memory>
#include <string>

namespace gl {

class Vr {
public:
  Vr();
  ~Vr();  // while the OpenGL context still exists
  // Starts the session; returns what is wrong, or nothing.
  std::string init();
  const std::string& description() const;

  enum class Step {
    Idle,    // the headset is off or not ready: go on as without one
    Skip,    // waited, but nothing is to be drawn
    Render,  // draw both eyes, then end_frame()
  };
  Step begin_frame(Eye eyes[2]);
  void submit(int eye, unsigned framebuffer);
  void end_frame();

  // Size of an eye's picture.
  int width() const;
  int height() const;

  // Where the head is now becomes the driver's place. Before that
  // it is the origin of the runtime, looking to its front.
  void recenter();

private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};

}  // namespace gl
