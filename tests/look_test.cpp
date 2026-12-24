// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// The driver's head follows the right stick.
#include "look.hpp"

#include <cstdio>

static int failures = 0;
static void check(bool ok, const char* what) {
  if (ok) return;
  fprintf(stderr, "FAIL: %s\n", what);
  ++failures;
}

int main() {
  constexpr float DEGREE = 3.14159265f / 180;
  auto run = [](Head& h, int frames) { for (int i = 0; i < frames; ++i) h.advance(1 / 60.0); };
  auto yaw = [](const Head& h) { return h.at(0).yaw; };
  auto near = [](float a, float b) { return std::abs(std::remainder(a - b, 360 * DEGREE)) < 0.01f; };

  Head h;
  h.stick(1, 0);
  run(h, 60);
  check(yaw(h) == 0, "off: does not move");

  h.set_mode(Head::Mode::Turn);
  h.stick(0.1f, 0.1f);
  run(h, 60);
  check(yaw(h) == 0 && h.at(0).pitch == 0, "turn: dead zone");
  h.stick(1, 0);
  run(h, 20);
  const float there = yaw(h);
  check(there > 30 * DEGREE, "turn: to the right");
  h.stick(0, 0);
  run(h, 60);
  check(yaw(h) == there, "turn: stays");
  h.click();
  run(h, 60);
  check(yaw(h) == 0, "turn: a click looks ahead");
  h.stick(0, -1);
  run(h, 200);
  check(h.at(0).pitch > 0.5f && h.at(0).pitch < 1, "turn: up, to a limit");
  h.stick(-1, 0);
  run(h, 3);
  check(yaw(h) < 0, "turn: works again after the click");

  h.set_mode(Head::Mode::Point);
  check(yaw(h) == 0, "a new mode starts ahead");
  h.stick(1, 0);
  run(h, 60);
  check(near(yaw(h), 90 * DEGREE), "point: right");
  h.stick(0, 1);
  run(h, 60);
  check(near(yaw(h), 180 * DEGREE), "point: behind");
  h.stick(-0.7f, 0.7f);
  run(h, 1);
  check(!near(yaw(h), 180 * DEGREE) && std::cos(yaw(h)) < -0.7f, "point: the short way over the back");
  run(h, 60);
  check(near(yaw(h), -135 * DEGREE), "point: left behind");
  h.stick(0, 0);
  run(h, 60);
  check(yaw(h) == 0, "point: released, ahead");

  if (!failures) printf("ok\n");
  return failures != 0;
}
