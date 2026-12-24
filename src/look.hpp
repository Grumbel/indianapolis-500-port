// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Where the driver looks: a head turned by the right stick of a gamepad.
#pragma once

#include <algorithm>
#include <cmath>

class Head {
public:
  enum class Mode {
    Off,
    Turn,   // the stick turns the head, which stays there; click(): ahead again
    Point,  // the stick is a compass: up is ahead, down is behind; released: ahead
  };
  struct Direction { float yaw = 0, pitch = 0; };  // radians, to the right and up

  void set_mode(Mode m) {
    if (m != mode_) center();
    mode_ = m;
  }
  // -1 to 1, to the right and down, as it comes from the gamepad.
  void stick(float x, float y) { x_ = x; y_ = y; }
  void click() { if (mode_ == Mode::Turn) returning_ = true; }
  // At once, for a new scene.
  void center() { now_ = {}; returning_ = false; }

  void advance(double seconds) {
    now_ = at(seconds);
    if (returning_ && now_.yaw == 0 && now_.pitch == 0) returning_ = false;
  }
  // Some seconds from now, if the stick stays where it is.
  Direction at(double seconds) const {
    const float t = float(seconds), size = std::min(std::hypot(x_, y_), 1.0f);
    Direction d = now_;
    if (mode_ == Mode::Off) return {};
    if (mode_ == Mode::Point) {
      ease(d.yaw, size > 0.5f ? std::atan2(x_, -y_) : 0, t);
      return d;
    }
    if (returning_) {
      ease(d.yaw, 0, t);
      ease(d.pitch, 0, t);
      return d;
    }
    if (size <= DEAD) return d;
    const float push = (size - DEAD) / (1 - DEAD), speed = push * push / std::hypot(x_, y_) * t;
    d.yaw = std::remainder(d.yaw + x_ * speed * TURN, 2 * PI);
    d.pitch = std::clamp(d.pitch - y_ * speed * TILT, -MOST_DOWN, MOST_UP);
    return d;
  }

private:
  static constexpr float PI = 3.14159265f, DEAD = 0.15f;
  static constexpr float TURN = 3.5f, TILT = 1.8f;  // radians per second
  static constexpr float MOST_UP = 0.8f, MOST_DOWN = 0.7f;

  // The shorter way round, slowing down towards the end, and arriving.
  static void ease(float& angle, float to, float t) {
    const float left = std::remainder(to - angle, 2 * PI);
    const float step = std::abs(left) * (1 - std::exp(-14 * t)) + 0.3f * t;
    angle = step >= std::abs(left) ? to : std::remainder(angle + std::copysign(step, left), 2 * PI);
  }

  Mode mode_ = Mode::Off;
  Direction now_;
  float x_ = 0, y_ = 0;
  bool returning_ = false;
};
