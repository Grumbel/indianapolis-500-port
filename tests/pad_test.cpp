// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Steering math shared by a wheel, a gamepad and a plain joystick.
#include "pad.hpp"

#include <cmath>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char* what) {
  if (ok) return;
  fprintf(stderr, "FAIL: %s\n", what);
  ++failures;
}

static bool near(float a, float b) { return std::abs(a - b) < 1e-5f; }

int main() {
  auto old_stick = [](int v) {
    const float x = std::clamp((std::abs(float(v)) - 3500.0f) / (32000.0f - 3500.0f), 0.0f, 1.0f);
    return std::copysign(x * (0.35f + 0.65f * x), float(v));
  };
  for (int v : {0, 3499, 3500, 3600, 17750, 32000, 32767, -3500, -17750, -32000})
    check(near(pad::gamepad_stick(v, true), old_stick(v)), "curved stick matches the old gamepad");
  check(pad::gamepad_stick(0, false) == 0 && pad::gamepad_stick(3500, false) == 0, "stick dead zone");
  check(near(pad::gamepad_stick(17750, false), 0.5f), "linear stick is halfway");
  check(pad::gamepad_stick(32000, false) == 1 && pad::gamepad_stick(-32000, false) == -1, "linear stick ends");
  check(pad::gamepad_stick(500, false) == 0, "a stick ignores a wheel's small movement");

  check(pad::wheel_axis(0, false) == 0 && pad::wheel_axis(500, false) == 0, "wheel dead zone");
  check(pad::wheel_axis(501, false) > 0, "wheel moves just outside the dead zone");
  check(pad::wheel_axis(32767, false) == 1 && pad::wheel_axis(-32768, false) == -1, "wheel ends");
  check(near(pad::wheel_axis(32767, true), 1.0f), "curved wheel still reaches full lock");

  check(near(pad::trigger(0), 0) && near(pad::trigger(1500), 0), "trigger dead zone");
  check(near(pad::trigger(32000), 1) && near(pad::trigger(40000), 1), "trigger full");

  check(pad::pedal_axis(20000) && pad::pedal_axis(-20000) && !pad::pedal_axis(19999), "pedal rest");
  check(near(pad::pedal_from_rest(-32768, -32768), 0) && near(pad::pedal_from_rest(32767, -32768), 1), "pedal from the low stop");
  check(near(pad::pedal_from_rest(32767, 32767), 0) && near(pad::pedal_from_rest(-32768, 32767), 1), "pedal from the high stop");
  check(near(pad::pedal_from_rest(0, 0), 0) && near(pad::pedal_from_rest(-32767, 0), 1), "pedal that rests in the middle");

  const int one[] = {4};
  const int two[] = {2, 3};
  const int three[] = {1, 2, 3, 5};
  const pad::Pedals a = pad::assign_pedals(one, 1), b = pad::assign_pedals(two, 2), c = pad::assign_pedals(three, 4);
  check(a.throttle == 4 && a.brake < 0, "one pedal is the throttle");
  check(b.throttle == 2 && b.brake == 3, "two pedals");
  check(c.throttle == 2 && c.brake == 3, "three pedals skip the clutch");
  check(pad::assign_pedals(nullptr, 0).throttle < 0, "no pedals");

  check(near(pad::lock_fraction(1, 1, 0, false), 1), "curved full lock at a standstill");
  check(near(pad::lock_fraction(1, 0.4f, 0, true), 0.4f), "linear amount scales the lock");
  check(near(pad::lock_fraction(0.6f, 2, 0, true), 1), "linear amount clamps at full lock");
  check(near(pad::lock_fraction(-0.5f, 1, 0, true), 0.5f), "the fraction is the size of the deflection");
  const float at_speed = 1.0f / (1.0f + std::pow(187.0f / 92.0f, 1.6f));
  check(at_speed > 0.15f && at_speed < 0.30f, "high speed leaves a fraction of the lock");
  check(near(pad::lock_fraction(1, 1, 187, false), at_speed), "curved uses the speed limit");
  check(near(pad::lock_fraction(1, 1, 187, true), 1), "linear keeps full lock at speed");
  check(near(pad::lock_fraction(1, 2, 187, false), std::min(1.0f, 2 * at_speed)), "sensitivity counters the speed limit");

  const uint8_t wheels[] = {0, 0, 1};
  const uint8_t mapped[] = {1, 0, 0};
  check(pad::choose_device(wheels, mapped, 3) == 2, "a wheel wins over a gamepad");
  const uint8_t no_wheel[] = {0, 0};
  const uint8_t second_mapped[] = {0, 1};
  check(pad::choose_device(no_wheel, second_mapped, 2) == 1, "a gamepad wins over a plain joystick");
  const uint8_t neither[] = {0, 0};
  check(pad::choose_device(neither, neither, 2) == 0, "otherwise the first joystick");
  check(pad::choose_device(nullptr, nullptr, 0) == -1, "nothing plugged in");

  check(pad::raw_button(0) == 0 && pad::raw_button(4) == 9 && pad::raw_button(10) == 8, "raw buttons");
  check(pad::raw_button(-1) < 0 && pad::raw_button(11) < 0, "other raw buttons are left out");

  check(pad::name_is_wheel("Logitech G29 Driving Force Racing Wheel"), "wheel in the name");
  check(pad::name_is_wheel("WHEEL") && !pad::name_is_wheel("Xbox 360") && !pad::name_is_wheel(nullptr), "wheel name");

  const pad::DPad up = pad::hat(1), right = pad::hat(2), down = pad::hat(4), left = pad::hat(8), idle = pad::hat(0);
  check(up.up && !up.down && !up.left && !up.right, "hat up");
  check(right.right && down.down && left.left && !idle.up && !idle.left, "hat directions");
  const pad::DPad both = pad::hat(1 | 2);
  check(both.up && both.right && !both.down, "hat diagonal");

  check(pad::linear_steering(pad::Response::Device, true) && !pad::linear_steering(pad::Response::Device, false), "by the device");
  check(pad::linear_steering(pad::Response::Linear, false) && !pad::linear_steering(pad::Response::Curved, true), "forced response");

  if (!failures) printf("ok\n");
  return failures != 0;
}
