// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Watches the running game draw its 3D view (see docs/graphics.md).
//
// Each time it starts a picture, the camera and the cars are read from memory;
// smoke and flying parts are added when their drawing routines are entered.
// The track itself is loaded once (world.hpp). Next to that, a mask records
// which pixels of a screen buffer were drawn on top of the 3D view by the 2D
// code (cockpit, text).
#pragma once

#include "amiga/machine.hpp"
#include "game/world.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace game {

// The 3D view inside the 320x200 screen.
constexpr int VIEW_W = 320, VIEW_H = 124, VIEW_TOP = 24;
constexpr int ROW_BYTES = 40, PLANE_BYTES = 8000, BUFFER_BYTES = 4 * PLANE_BYTES;

struct Camera {
  Vec3 at;
  float heading = 0, pitch = 0, roll = 0;  // radians; heading 0 is +x, a quarter turn is -y
};

struct Car {
  uint32_t id = 0;
  float position = 0, lateral = 0;  // see track_point()
  float heading = 0;                // relative to the track, radians
  uint8_t color[2] = {};            // palette indices
};

// Smoke and flying parts.
struct Effect {
  struct Point { uint32_t id; Vec3 at; };
  enum class Kind { Polygon, Line, Disc } kind = Kind::Polygon;
  Style style;
  float radius = 0;
  std::vector<Point> points;
};

struct Snapshot {
  uint64_t serial = 0;
  uint64_t tick = 0;     // simulation steps, 15 per second
  bool cockpit = false;  // seen by the driver, not a replay
  uint8_t session = 2;   // $893e0: 0 practice, 1 qualifying, 2 race
  float steering = 0;    // angle of the player's front wheels, positive to the left
  // Player's wheels: 0 front-left, 1 front-right, 2 rear-left, 3 rear-right.
  uint8_t damaged_wheels = 0;         // bit i set: tire i is blown/shredded
  std::array<double, 4> wheel_turns{};   // cumulative physical revolutions, positive forward
  std::array<double, 4> streak_turns{};  // Nyquist-safe visual revolutions for high-speed tread motion
  std::array<float, 4> wheel_speed{};    // signed revolutions per second
  uint8_t color[2] = {}; // of the player's car
  Camera camera;
  std::vector<Car> cars;
  std::vector<Effect> effects;
};

struct Scene {
  uint32_t buffer = 0;  // screen buffer the game draws this scene to
  std::shared_ptr<Snapshot> snapshot;
  // One bit per pixel, 1 = drawn over the scene by 2D code (whole screen).
  std::array<uint8_t, PLANE_BYTES> overlay{};
};

class SceneCapture : public amiga::Observer {
public:
  explicit SceneCapture(amiga::Machine& machine);

  // Call once per video frame: finds the game in memory once it is loaded.
  void update();
  bool attached() const { return attached_; }
  // The machine's state was replaced: forget everything.
  void reset() { detach(); }

  // The scene in the buffer at this address, or null.
  const Scene* scene(uint32_t buffer) const;
  // The track; changes only if the serial number does. Null before the first scene.
  const World* world() const { return world_.get(); }
  std::shared_ptr<const World> world_ptr() const { return world_; }
  uint64_t world_serial() const { return world_serial_; }

  void execute(amiga::Machine& machine, uint32_t pc) override;
  void memory_write(uint32_t addr, uint16_t opaque) override;

private:
  uint32_t code(uint32_t known) const { return known + delta_; }
  uint32_t operand(uint32_t known) const { return m_.read32(code(known) + 2); }
  int16_t word(uint32_t addr) const { return int16_t(m_.read16(addr)); }

  bool find_code();
  void detach();
  void begin_scene();
  void watch_buffers();
  void enter_drawing();
  void read_cars(Snapshot& s) const;
  Effect::Point point(uint16_t offset) const;
  void polylines(uint32_t list);
  void polygons(uint32_t list);
  void circle(uint32_t list);

  amiga::Machine& m_;
  bool attached_ = false;
  uint32_t delta_ = 0;  // where the code is, relative to the addresses in scene.cpp
  std::shared_ptr<World> world_;
  uint64_t world_serial_ = 0;

  Scene scenes_[2];
  Scene* current_ = nullptr;
  uint64_t serial_ = 0, tick_ = 0;
  std::array<double, 4> wheel_turns_{};
  std::array<double, 4> streak_turns_{};

  bool drawing_ = false;  // inside one of the scene drawing routines
  uint32_t return_pc_ = 0, return_sp_ = 0;
};

}  // namespace game
