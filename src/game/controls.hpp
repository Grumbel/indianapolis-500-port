// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Analog driving. The game turns keys, joystick and mouse into a steering
// angle, throttle and brake, 15 times per second. While the gamepad is used,
// its values are put in their place (docs/simulation.md).
#pragma once

#include "amiga/machine.hpp"

namespace game {

class Controls : public amiga::Observer {
public:
  explicit Controls(amiga::Machine& machine);

  // Call once per video frame.
  void update();
  // Is the player at the wheel, rather than in a menu or watching?
  bool driving() const { return attached_ && age_ < 30; }

  // Steering -1 (left) to 1, throttle and brake 0 to 1. Zeros leave the
  // controls to the game.
  void set(float steer, float throttle, float brake) { steer_ = steer; throttle_ = throttle; brake_ = brake; }
  // Largest steering angle relative to the standard.
  void set_sensitivity(float s) { sensitivity_ = s; }

  void execute(amiga::Machine& machine, uint32_t pc) override;

private:
  uint32_t operand(uint32_t known) const { return m_.read32(known + delta_ + 2); }

  amiga::Machine& m_;
  bool attached_ = false;
  uint32_t delta_ = 0;
  int age_ = 1000;  // frames since the game last read the controls

  float steer_ = 0, throttle_ = 0, brake_ = 0, sensitivity_ = 1;
  bool steering_ = false, throttling_ = false, braking_ = false;  // set the last time
};

}  // namespace game
