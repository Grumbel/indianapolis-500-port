// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/timeline.hpp"

#include <algorithm>
#include <cmath>

namespace game {

namespace {

// By the shortest way around.
float mix_cyclic(float a, float b, float t, float period) { return a + std::remainder(b - a, period) * t; }
float mix(float a, float b, float t) { return a + (b - a) * t; }

// Is this another camera rather than the same one moving?
bool is_cut(const Snapshot& a, const Snapshot& b) {
  const float steps = float(std::clamp<uint64_t>(b.tick - a.tick, 1, 8));
  return a.cockpit != b.cockpit || length(b.camera.at - a.camera.at) > 450 * steps ||
         std::abs(std::remainder(b.camera.heading - a.camera.heading, 2 * PI)) > 0.6f * steps;
}

}  // namespace

void Timeline::show(std::shared_ptr<const Snapshot> s) {
  if (!s || (count_ > 0 && history_[count_ - 1]->serial == s->serial)) return;
  if (count_ > 0 && (s->serial < history_[count_ - 1]->serial || s->tick > history_[count_ - 1]->tick + 30 || is_cut(*history_[count_ - 1], *s)))
    clear();
  if (count_ == 0) now_ = double(s->tick);
  if (count_ == history_.size()) {
    for (size_t i = 1; i < count_; ++i) history_[i - 1] = std::move(history_[i]);
    --count_;
  }
  history_[count_++] = std::move(s);
  since_ = 0;
}

void Timeline::advance(double seconds) {
  if (count_ == 0) return;
  const double steps = seconds * STEPS_PER_SECOND;
  now_ += steps;
  since_ += steps;
  if (count_ < 2) { now_ = double(history_[count_ - 1]->tick); return; }
  // The pictures come at irregular times: follow them gently, with a margin
  // for those that are a frame late.
  constexpr double MARGIN = 0.3;
  const double last = double(history_[count_ - 1]->tick), interval = last - double(history_[count_ - 2]->tick);
  const double ideal = last - interval - MARGIN + since_, error = ideal - now_;
  if (std::abs(error) > interval + 1) now_ = ideal;
  else now_ += error * std::min(1.0, seconds * 4);
  now_ = std::clamp(now_, double(history_[0]->tick), last);
}

Snapshot Timeline::at(bool smooth, double ahead) const {
  if (count_ == 0) return {};
  const double t = now_ + ahead * STEPS_PER_SECOND;
  if (!smooth || count_ < 2 || t >= double(history_[count_ - 1]->tick)) return *history_[count_ - 1];
  size_t i = 0;
  while (i + 2 < count_ && double(history_[i + 1]->tick) <= t) ++i;
  const Snapshot &a = *history_[i], &b = *history_[i + 1];
  return interpolate(a, b, std::clamp(float((t - double(a.tick)) / double(b.tick - a.tick)), 0.0f, 1.0f));
}

Snapshot interpolate(const Snapshot& a, const Snapshot& b, float t) {
  Snapshot s = t < 0.5f ? a : b;
  s.camera.at = a.camera.at + (b.camera.at - a.camera.at) * t;
  s.camera.heading = mix_cyclic(a.camera.heading, b.camera.heading, t, 2 * PI);
  s.camera.pitch = mix_cyclic(a.camera.pitch, b.camera.pitch, t, 2 * PI);
  s.camera.roll = mix_cyclic(a.camera.roll, b.camera.roll, t, 2 * PI);

  s.steering = a.steering + (b.steering - a.steering) * t;
  for (size_t i = 0; i < 4; ++i) {
    s.wheel_turns[i] = a.wheel_turns[i] + (b.wheel_turns[i] - a.wheel_turns[i]) * double(t);
    s.streak_turns[i] = a.streak_turns[i] + (b.streak_turns[i] - a.streak_turns[i]) * double(t);
    s.wheel_speed[i] = a.wheel_speed[i] + (b.wheel_speed[i] - a.wheel_speed[i]) * t;
  }

  s.cars.clear();
  for (Car c : b.cars) {
    const auto from = std::find_if(a.cars.begin(), a.cars.end(), [&c](const Car& o) { return o.id == c.id; });
    if (from != a.cars.end() && std::abs(std::remainder(c.position - from->position, LAP)) < 1000) {
      c.position = mix_cyclic(from->position, c.position, t, LAP);
      c.lateral = mix(from->lateral, c.lateral, t);
      c.heading = mix_cyclic(from->heading, c.heading, t, 2 * PI);
    }
    s.cars.push_back(c);
  }

  // Particles are the same if their points are kept in the same place.
  s.effects = b.effects;
  size_t hint = 0;
  for (Effect& e : s.effects) {
    const size_t n = a.effects.size();
    for (size_t k = 0; k < n; ++k) {
      const Effect& from = a.effects[(hint + k) % n];
      if (from.kind != e.kind || from.points.size() != e.points.size() || from.points[0].id != e.points[0].id) continue;
      hint = (hint + k + 1) % n;
      if (length(e.points[0].at - from.points[0].at) > 400) break;
      for (size_t i = 0; i < e.points.size(); ++i) e.points[i].at = from.points[i].at + (e.points[i].at - from.points[i].at) * t;
      e.radius = mix(from.radius, e.radius, t);
      break;
    }
  }
  return s;
}

}  // namespace game
