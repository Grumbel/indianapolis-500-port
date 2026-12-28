// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Analog driving. The game turns keys, joystick and mouse into a steering
// angle, throttle and brake, 15 times per second. A gamepad, joystick or
// wheel puts its values in their place (docs/simulation.md). Mouse and keys
// stay on the game's own path.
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
  // The brake works as reverse when it is pressed at a standstill, until the
  // throttle is used.
  bool reversing() const { return reverse_ && brake_ > 0; }

  // The screen above the 3D view: 0 to 9 are those of F1 to F10, PIT_CREW
  // appears in the pit box; -1 if unknown.
  static constexpr int PIT_CREW = 10;
  int screen() const;
  bool in_pit_box() const;
  void show_pit_crew();

  // Largest steering angle relative to the standard.
  void set_sensitivity(float s) { sensitivity_ = s; }
  // The stick's curve and speed limit, or a lock that follows the deflection.
  void set_linear(bool linear) { linear_ = linear; }
  // Keep writing the angle, including zero, so a wheel's center stays put.
  void hold(bool hold) { hold_ = hold; }

  void execute(amiga::Machine& machine, uint32_t pc) override;

private:
  uint32_t operand(uint32_t known) const { return m_.read32(known + delta_ + 2); }

  amiga::Machine& m_;
  int16_t signed16(uint32_t addr) const { return int16_t(m_.read16(addr)); }

  bool attached_ = false;
  uint32_t delta_ = 0;
  int age_ = 1000;  // frames since the game last read the controls

  float steer_ = 0, throttle_ = 0, brake_ = 0, sensitivity_ = 1;
  bool linear_ = false, hold_ = false;
  bool steering_ = false, throttling_ = false, braking_ = false;  // set the last time
  bool brake_down_ = false, reverse_ = false;
};

}  // namespace game
