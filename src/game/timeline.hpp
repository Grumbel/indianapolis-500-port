// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Motion between the game's pictures. The simulation makes 15 steps per
// second. The scene is shown about one step late, so that there is always a
// next one to move towards.
#pragma once

#include "game/scene.hpp"

#include <deque>
#include <memory>

namespace game {

class Timeline {
public:
  static constexpr double STEPS_PER_SECOND = 15;

  // The snapshot now on display; may be the same as before.
  void show(std::shared_ptr<const Snapshot> snapshot);
  // Time passes, in seconds of the emulated machine.
  void advance(double seconds);
  void clear() { history_.clear(); }
  bool empty() const { return history_.empty(); }

  // The scene at the current time plus some seconds. Not smooth: the latest.
  Snapshot at(bool smooth, double ahead = 0) const;

private:
  std::deque<std::shared_ptr<const Snapshot>> history_;  // oldest first, no cuts inside
  double now_ = 0;         // in steps, like Snapshot::tick
  double since_ = 0;       // steps since the last snapshot was shown
};

Snapshot interpolate(const Snapshot& a, const Snapshot& b, float t);

}  // namespace game
