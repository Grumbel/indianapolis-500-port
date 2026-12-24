// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Checks the shape of the track and the motion between the game's pictures.
#include "game/timeline.hpp"

#include <cstdio>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
  if (!ok) { printf("FAIL: %s\n", what); ++failures; }
}
bool near(float a, float b, float e) { return std::abs(a - b) <= e; }

void track() {
  // Continuous all around, in place and direction.
  float gap = 0, bend = 0;
  for (int p = 0; p < 39600; ++p) {
    const game::TrackPoint a = game::track_point(float(p), 400), b = game::track_point(float(p - 1), 400);
    gap = std::max(gap, length(a.ground - b.ground));
    bend = std::max(bend, std::abs(std::remainder(a.heading - b.heading, 2 * game::PI)));
  }
  check(gap < 2.5f, "gaps in the track");
  check(bend < 0.001f, "bends in the track");
  // Corners of the outer wall, as in the game's data.
  const game::TrackPoint start = game::track_point(6930, 600), end = game::track_point(6930 - 9900, 600);
  check(near(start.ground.x, -9900, 1) && near(start.ground.y, 7322, 1), "start of the main straight");
  check(near(end.ground.x, 9900, 1) && near(end.ground.y, 7322, 1), "end of the main straight");
  const game::TrackPoint turn = game::track_point(6930 - 9900 - 1980, 766);
  check(near(turn.ground.z, 82, 1.5f), "banking");
}

void timeline() {
  // Pictures of 4 steps of 1/60 s, that come up to a frame late.
  constexpr float SPEED = 200;  // per step
  constexpr int JITTER[] = {0, 1, 0, 1, 1, 0, 0, 1, 0, 0};
  game::Timeline t;
  float last = 0, slowest = 1e9f, fastest = 0;
  uint64_t n = 0;
  for (int frame = 0; frame < 600; ++frame) {
    if (frame >= int(n) * 4 + JITTER[n % 10]) {
      auto s = std::make_shared<game::Snapshot>();
      s->serial = ++n;
      s->tick = n;
      s->camera.at.x = SPEED * float(n);
      s->camera.heading = std::remainder(0.05f * float(n), 2 * game::PI);
      t.show(s);
    }
    t.advance(1.0 / 60);
    const float x = t.at(true).camera.at.x;
    if (frame > 60) {
      slowest = std::min(slowest, x - last);
      fastest = std::max(fastest, x - last);
    }
    last = x;
  }
  printf("camera: %.1f to %.1f per frame, ideal %.1f\n", slowest, fastest, SPEED / 4);
  check(slowest > SPEED / 4 * 0.75f && fastest < SPEED / 4 * 1.25f, "smooth motion");

  auto cut = std::make_shared<game::Snapshot>();
  cut->serial = ++n;
  cut->tick = n;
  t.show(cut);
  check(t.at(true).camera.at.x == 0, "a cut to another camera is not interpolated");

  game::Snapshot a, b;
  a.camera.heading = 3.1f;
  b.camera.heading = -3.1f;
  check(std::abs(game::interpolate(a, b, 0.5f).camera.heading) > 3.1f, "angles take the short way");
  a.cars = {{7, 100, 50, 0, {}}};
  b.cars = {{7, 39500, 60, 0, {}}};
  const game::Snapshot m = game::interpolate(a, b, 0.5f);
  check(m.cars.size() == 1 && near(std::remainder(m.cars[0].position, game::LAP), 0, 1), "cars cross the end of the lap");
}
}  // namespace

int main() {
  track();
  timeline();
  if (!failures) printf("PASS\n");
  return failures != 0;
}
