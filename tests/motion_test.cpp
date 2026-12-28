// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Checks the shape of the track and the motion between the game's pictures.
#include "game/timeline.hpp"
#include "gl/view.hpp"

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
  a.wheel_turns = {10.0, 10.0, 9.0, 9.0};
  b.wheel_turns = {16.0, 16.0, 14.0, 14.0};
  a.streak_turns = {1.0, 1.0, 1.0, 1.0};
  b.streak_turns = {2.0, 2.0, 2.0, 2.0};
  a.wheel_speed = {20.0f, 20.0f, 18.0f, 18.0f};
  b.wheel_speed = {40.0f, 40.0f, 36.0f, 36.0f};
  a.damaged_wheels = 0;
  b.damaged_wheels = 0x03;
  const game::Snapshot m = game::interpolate(a, b, 0.5f);
  check(m.cars.size() == 1 && near(std::remainder(m.cars[0].position, game::LAP), 0, 1), "cars cross the end of the lap");
  check(near(float(m.wheel_turns[0]), 13.0f, 1e-4f) && near(float(m.streak_turns[0]), 1.5f, 1e-4f) &&
            near(m.wheel_speed[0], 30.0f, 1e-4f),
        "wheel spin interpolates smoothly across revolutions");
  check(game::interpolate(a, b, 0.25f).damaged_wheels == 0 && game::interpolate(a, b, 0.75f).damaged_wheels == 0x03,
        "damaged wheel flags follow nearest snapshot");
}
}  // namespace

void eyes() {
  const game::Camera c{{100, 200, 15}, 0.7f, 0.05f, 0.1f};
  gl::View plain;
  gl::set_direction(plain, c);
  auto same = [](game::Vec3 a, game::Vec3 b) { return length(a - b) < 1e-3f; };
  const gl::View v = gl::eye_view(c, gl::Eye{}, false);
  check(same(v.forward, plain.forward) && same(v.right, plain.right) && same(v.up, plain.up) && same(v.eye, c.at), "eye of a head at rest");
  const gl::View right = gl::eye_view(c, gl::turned_eye(game::PI / 2, 0, 0, 0), false);
  check(same(right.forward, plain.right) && same(right.up, plain.up), "looking to the right");
  const gl::View up = gl::eye_view(c, gl::turned_eye(0, game::PI / 2, 0, 0), false);
  check(same(up.forward, plain.up) && same(up.right, plain.right), "looking up");
  const gl::View side = gl::eye_view(c, gl::turned_eye(0, 0, 0, 0.032f), false);
  check(same(side.eye, c.at + plain.right * (0.032f * game::UNITS_PER_METER)), "place of the right eye");
  check(near(gl::eye_view(c, gl::Eye{}, true).up.z, 1, 1e-6f), "level horizon");
}

// Light from a point behind the car goes over the mirror to the eye as the
// law of reflection says, where the picture on the glass has it.
void mirrors() {
  const game::Camera c{{100, 200, 15}, 0.7f, 0.05f, 0.1f};
  const gl::View seat = gl::eye_view(c, gl::Eye{}, false);
  const game::Placement body = gl::own_place(seat);
  for (int side = 0; side < 2; ++side) {
    const game::Placement m = gl::mirror_place(body, side, true);
    const game::Vec3 normal = m.forward * -1, glass = m.origin + m.forward * game::GLASS_X;
    check(dot(m.right, body.right) > 0.8f && dot(m.up, body.up) > 0.8f, "mirror is upright");
    check(near(dot(m.right, m.up), 0, 1e-5f) && near(dot(m.right, normal), 0, 1e-5f) && near(dot(m.up, normal), 0, 1e-5f), "axes of the mirror");
    game::Vec3 seen[2];
    for (int i = 0; i < 2; ++i) {
      const game::Vec3 eye = gl::eye_view(c, gl::turned_eye(side ? 0.7f : -0.7f, 0, 0, (float(i) - 0.5f) * 0.064f), false).eye;
      const gl::View v = gl::reflection(eye, m);
      const game::Vec3 point = c.at - seat.forward * 300 + seat.right * (side ? 40.0f : -40.0f), p = point - v.eye;
      const float x = dot(p, v.right) / dot(p, v.forward), y = dot(p, v.up) / dot(p, v.forward);
      check(x > v.left && x < v.right_edge && y > v.bottom && y < v.top, "what is behind is in the mirror");
      // From the place in the picture to the place on the glass.
      const game::Vec3 at = glass + m.right * (((x - v.left) / (v.right_edge - v.left) * 2 - 1) * game::GLASS_HALF_W)
                                  + m.up * (((y - v.bottom) / (v.top - v.bottom) * 2 - 1) * game::GLASS_HALF_H);
      const game::Vec3 in = normalize(at - eye), out = normalize(point - at);
      check(length(in - normal * (2 * dot(in, normal)) - out) < 1e-3f, "law of reflection");
      seen[i] = at;
    }
    check(length(seen[0] - seen[1]) > 0.5f, "each eye sees it elsewhere on the glass");
  }
}

int main() {
  eyes();
  mirrors();
  track();
  timeline();
  if (!failures) printf("PASS\n");
  return failures != 0;
}
