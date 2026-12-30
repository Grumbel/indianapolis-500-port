// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// A headset through OpenXR (docs/vr.md). It belongs to the window's
// OpenGL context, which must be current for all calls. `--vr` starts it
// with the program; the Graphics menu can start and stop it later, and
// can leave it running so the window takes over while the headset is off.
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
    Idle,    // the session is not running: go on as without one
    Skip,    // waited, but nothing is to be drawn
    Window,  // waited; the headset is not worn: draw the ordinary window
    Render,  // draw both eyes, then end_frame()
  };
  // `window_when_off`: when the headset is not worn, wait the frame out and
  // return Window. The session stays up, with no picture sent to it.
  Step begin_frame(Eye eyes[2], bool window_when_off = false);
  // Someone is wearing the headset. The proximity sensor says so once it
  // has been covered. Without one, this is SteamVR's standby, then a
  // presence extension, then whether the runtime is showing the picture.
  bool worn() const;
  // The runtime has quit or wants the headset back.
  bool ended() const;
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

// Side process (`--openvr-wear`). Reports the proximity button to its parent.
int openvr_wear_report();

}  // namespace gl
