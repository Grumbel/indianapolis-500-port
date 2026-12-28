// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Host steering for a wheel, gamepad or joystick. The numbers are the ones
// the front end used for a gamepad, so that path stays the same.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pad {

enum class Response { Device = 0, Linear = 1, Curved = 2 };

// A wheel is linear unless the player asks for the stick's curve. A stick
// stays curved unless the player asks for linear.
inline bool linear_steering(Response response, bool wheel) {
  return response == Response::Linear || (response == Response::Device && wheel);
}

// -1..1 after a dead zone. `full` is the end of the travel.
inline float axis(int raw, int dead, int full) {
  const float traveled = (std::abs(float(raw)) - float(dead)) / float(full - dead);
  return std::copysign(std::clamp(traveled, 0.0f, 1.0f), float(raw));
}

// Finer around the center: half a deflection is about a third of the lock.
inline float curve(float x) {
  const float a = std::abs(x);
  return std::copysign(a * (0.35f + 0.65f * a), x);
}

inline float gamepad_stick(int raw, bool curved) {
  const float x = axis(raw, 3500, 32000);
  return curved ? curve(x) : x;
}

// A wheel rests more cleanly than a stick, so the dead zone is smaller and
// the ends of the axis are the ends of the travel.
inline float wheel_axis(int raw, bool curved) {
  const float x = axis(raw, 500, 32767);
  return curved ? curve(x) : x;
}

// A trigger rests at 0 and is pressed toward 32767.
inline float trigger(int raw) {
  return std::clamp((float(raw) - 1500.0f) / (32000.0f - 1500.0f), 0.0f, 1.0f);
}

// Pedals rest against one stop. A stick axis rests near the middle.
inline bool pedal_axis(int rest) { return std::abs(rest) >= 20000; }

// 0 at the pedal's rest, 1 at the opposite end. An axis that rests in the
// middle (some wheels do) is pressed by moving either way.
inline float pedal_from_rest(int raw, int rest) {
  if (std::abs(rest) >= 20000) {
    const float full = rest < 0 ? 32767.0f : -32768.0f;
    return std::clamp((float(raw) - float(rest)) / (full - float(rest)), 0.0f, 1.0f);
  }
  return std::clamp(std::abs(float(raw)) / 32767.0f, 0.0f, 1.0f);
}

struct Pedals {
  int throttle = -1;
  int brake = -1;
};

// One axis is a throttle. Two are throttle, then brake. Three or more skip
// the first (the clutch on a Logitech wheel) and use the next two.
inline Pedals assign_pedals(const int* axes, int n) {
  Pedals p;
  if (!axes || n <= 0) return p;
  if (n == 1) p.throttle = axes[0];
  else if (n == 2) { p.throttle = axes[0]; p.brake = axes[1]; }
  else { p.throttle = axes[1]; p.brake = axes[2]; }
  return p;
}

// Fraction of full lock for a deflection already in -1..1.
// Linear follows the deflection and clamps. Curved keeps the stick's speed
// limit: full lock at a standstill, less as speed rises, and a larger
// sensitivity only pushes that limit back out.
inline float lock_fraction(float steer, float sensitivity, float mph, bool linear) {
  const float amount = std::abs(steer);
  if (linear) return std::min(amount * sensitivity, 1.0f);
  const float limit = std::min(1.0f, sensitivity / (1.0f + std::pow(mph / 92.0f, 1.6f)));
  return std::min(amount * limit, 1.0f);
}

// Prefer a wheel, then a mapped gamepad, then whatever is plugged in.
// `wheel` and `mapped` are 0 or nonzero per device. -1 when there is none.
inline int choose_device(const uint8_t* wheel, const uint8_t* mapped, int n) {
  int mapped_i = -1;
  for (int i = 0; i < n; ++i) {
    if (wheel[i]) return i;
    if (mapped_i < 0 && mapped[i]) mapped_i = i;
  }
  if (mapped_i >= 0) return mapped_i;
  return n > 0 ? 0 : -1;
}

// Face buttons in the order Linux reports for an Xbox pad, as the values of
// SDL_GamepadButton. Anything else is not one of those buttons.
inline int raw_button(int index) {
  constexpr int map[] = {0, 1, 2, 3, 9, 10, 4, 6, 5, 7, 8};  // A B X Y LB RB Back Start Guide L3 R3
  if (index < 0 || index >= int(sizeof map / sizeof map[0])) return -1;
  return map[index];
}

inline bool name_is_wheel(const char* name) {
  if (!name) return false;
  auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c - 'A' + 'a') : c; };
  for (const char* p = name; *p; ++p) {
    const char* w = "wheel";
    const char* q = p;
    while (*w && lower(static_cast<unsigned char>(*q)) == static_cast<unsigned char>(*w)) { ++q; ++w; }
    if (!*w) return true;
  }
  return false;
}

// Hat bits are SDL's: up 1, right 2, down 4, left 8.
struct DPad {
  bool up = false, down = false, left = false, right = false;
};

inline DPad hat(int value) {
  return {bool(value & 1), bool(value & 4), bool(value & 8), bool(value & 2)};
}

}  // namespace pad
