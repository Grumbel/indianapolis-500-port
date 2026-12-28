// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/scene.hpp"

#include "game/car_model.hpp"
#include "game/locate.hpp"

#include <algorithm>
#include <cmath>

namespace game {

namespace {

// Routines, see game/locate.hpp. The first word of each is checked.
enum : uint32_t {
  VIEW_SETUP      = 0x9334C,  // camera position and angles in d0-d5
  SCREEN_COPIED   = 0x971FC,  // return from the full-screen copy at $971d8
  BACKGROUND      = 0x94CC6,
  POLYLINES_TRACK = 0x9CAA6,
  POLYLINES_WORLD = 0x9CBD4,
  POLYLINES_DIR   = 0x9CD02,
  TRACK_LINES     = 0x9CE8C,
  SEGMENTS        = 0x9CE96,
  QUADS           = 0x9CF68,
  POLYGONS_TRACK  = 0x9D188,
  POLYGONS_WORLD  = 0x9D200,
  POLYGONS_DIR    = 0x9D278,
  POLYGONS_CROWD  = 0x9D30A,
  POLYGONS_DITHER = 0x9D382,
  CIRCLE          = 0x9D3FA,
  CAR             = 0x94FE2,
};
struct Hook { uint32_t addr; uint16_t opcode; };
constexpr Hook HOOKS[] = {
    {VIEW_SETUP, 0x33C0}, {SCREEN_COPIED, 0x4E75}, {BACKGROUND, 0xD040},
    {POLYLINES_TRACK, 0x7000}, {POLYLINES_WORLD, 0x7000},
    {POLYLINES_DIR, 0x7000}, {TRACK_LINES, 0x6000}, {SEGMENTS, 0x4EB9},
    {QUADS, 0x7000}, {POLYGONS_TRACK, 0x7000}, {POLYGONS_WORLD, 0x7000}, {POLYGONS_DIR, 0x7000},
    {POLYGONS_CROWD, 0x7000}, {POLYGONS_DITHER, 0x7000}, {CIRCLE, 0x7000}, {CAR, 0x48E7},
};

// Instructions whose operand is the address of a variable or table.
enum : uint32_t {
  REF_BUFFER = 0x944BC,        // pointer to the screen being drawn
  REF_STEERING = 0x895E6,
  REF_DAMAGE = 0x89786,        // $92718: bits 0 RF, 1 RR, 2 LR, 3 LF
  REF_WHEEL_SPEEDS = 0x8ABD2,  // $925b8..$925be: LR, RR, LF, RF forward velocity (256 = 2 units/step)
  REF_STATE = 0x88E5A,         // copy of the simulation's state; first word: steps since the last picture
  REF_COCKPIT = 0x88E00,       // flags of the picture; bit 0: driver's view
  REF_CARS = 0xA8FE0,          // the player's car, first of a linked list
  REF_REPLAY_CARS = 0xB0D08,   // the cars in a replay, first the player's
  REF_REPLAY_COUNT = 0xB04DA,
  REF_REPLAY_VIEW = 0xB0D00,   // 0 = in the car
};
// Fields of a car, and of a car in a replay.
constexpr uint32_t CAR_POSITION = 0x06, CAR_COLORS = 0x1A, CAR_NEXT = 0x44;
constexpr uint32_t REPLAY_SIZE = 0x16, REPLAY_CAR = 0x0C, REPLAY_POSITION = 0x10;
constexpr int MAX_CARS = 40, OFF_TRACK = -9000;

float angle(int v) { return float(int16_t(v)) * (PI / 32768); }

uint8_t opacity(int pattern) {
  // Solid and the dither patterns with 1/2, 1/4 and 1/8 of the pixels set.
  constexpr uint8_t A[4] = {255, 128, 64, 32};
  return A[pattern & 3];
}

}  // namespace

SceneCapture::SceneCapture(amiga::Machine& machine) : m_(machine) {
  m_.add_observer(this);
}

bool SceneCapture::find_code() {
  if (!find_game(m_, delta_)) return false;
  return std::all_of(std::begin(HOOKS), std::end(HOOKS), [this](const Hook& h) { return m_.read16(code(h.addr)) == h.opcode; });
}

void SceneCapture::detach() {
  attached_ = drawing_ = false;
  world_.reset();
  current_ = nullptr;
  scenes_[0] = scenes_[1] = Scene{};
  wheel_turns_.fill(0);
  streak_turns_.fill(0);
  m_.clear_hooks(this);
  m_.watch_size = 0;
}

void SceneCapture::update() {
  if (attached_) {
    if (!game_at(m_, delta_)) detach();
  } else if (m_.frame_count() % 30 == 0 && find_code()) {
    attached_ = true;
    for (const Hook& h : HOOKS) m_.hook(this, code(h.addr));
  }
}

const Scene* SceneCapture::scene(uint32_t buffer) const {
  for (const Scene& s : scenes_)
    if (s.snapshot && s.buffer == buffer) return &s;
  return nullptr;
}

// ---- following the game ---------------------------------------------------

void SceneCapture::begin_scene() {
  uint32_t buffer = m_.read32(operand(REF_BUFFER)) & 0xFFFFFF;
  current_ = nullptr;
  if (buffer + BUFFER_BYTES > m_.ram_size) return;
  for (Scene& s : scenes_)
    if (s.snapshot && s.buffer == buffer) current_ = &s;
  if (!current_) {
    auto age = [](const Scene& s) { return s.snapshot ? s.snapshot->serial : 0; };
    current_ = age(scenes_[0]) <= age(scenes_[1]) ? &scenes_[0] : &scenes_[1];
    current_->buffer = buffer;
    current_->overlay.fill(0xFF);
  }

  // Not earlier: the code is found while the data is still being read from disk.
  if (!world_) {
    world_ = std::make_shared<World>(load_world(m_, delta_));
    ++world_serial_;
  }

  const m68k::Cpu& c = m_.cpu;
  auto s = std::make_shared<Snapshot>();
  s->serial = ++serial_;
  const int steps = std::clamp<int>(word(operand(REF_STATE)), 1, 60);
  s->tick = tick_ += uint64_t(steps);
  s->cockpit = m_.read8(operand(REF_COCKPIT)) & 1;
  s->session = uint8_t(m_.read16(code(0x893E0)));  // practice, qualifying or a race
  s->camera.at = {float(int16_t(c.d[0])), float(int16_t(c.d[1])), float(int16_t(c.d[2]))};
  s->camera.heading = angle(int(c.d[3]));
  s->camera.pitch = angle(int(c.d[4]));
  s->camera.roll = angle(int(c.d[5]));
  s->steering = angle(word(operand(REF_STEERING)));
  if (s->cockpit) {
    // Map $92718 bits (3 LF, 0 RF, 2 LR, 1 RR) and $925b8 words (LR, RR, LF, RF)
    // to our wheel order: 0 FL, 1 FR, 2 RL, 3 RR.
    constexpr uint8_t DMG_BIT[4] = {3, 0, 2, 1};
    constexpr uint32_t SPD_OFF[4] = {4, 6, 0, 2};
    const uint8_t fail = m_.read8(operand(REF_DAMAGE));
    const uint32_t speeds = operand(REF_WHEEL_SPEEDS);
    const double dt = double(steps) / 15.0;
    // Matches physical rotation at low speed and saturates safely below Nyquist
    // (12 cycles/s for 4 tread streaks = 0.20/frame at 60 Hz).
    constexpr double MAX_VIS_REV_S = 3.0;
    for (int i = 0; i < 4; ++i) {
      if (fail & (1u << DMG_BIT[i])) s->damaged_wheels |= uint8_t(1u << i);
      const double units_per_sec = double(word(speeds + SPD_OFF[i])) * (2.0 / 256.0) * 15.0;
      const double rev_s = units_per_sec / (2.0 * double(PI) * double(wheel_radius(i)));
      const double vis_rev_s = rev_s / (1.0 + std::abs(rev_s) / MAX_VIS_REV_S);
      wheel_turns_[size_t(i)] += rev_s * dt;
      streak_turns_[size_t(i)] += vis_rev_s * dt;
      s->wheel_turns[size_t(i)] = wheel_turns_[size_t(i)];
      s->streak_turns[size_t(i)] = streak_turns_[size_t(i)];
      s->wheel_speed[size_t(i)] = float(rev_s);
    }
  }
  for (uint32_t i = 0; i < 2; ++i) s->color[i] = m_.read8(operand(REF_CARS) + CAR_COLORS + i) & 15;
  read_cars(*s);
  current_->snapshot = std::move(s);
  watch_buffers();
}

void SceneCapture::watch_buffers() {
  uint32_t lo = ~0u, hi = 0;
  for (const Scene& each : scenes_)
    if (each.snapshot) { lo = std::min(lo, each.buffer); hi = std::max(hi, each.buffer + BUFFER_BYTES); }
  m_.watch_start = lo;
  m_.watch_size = hi - lo;
}

// All cars but the one the camera is in. The game itself draws only those
// within 4000 units.
void SceneCapture::read_cars(Snapshot& s) const {
  auto add = [&](uint32_t car, uint32_t place) {
    Car c;
    c.id = car;
    c.position = float(m_.read16(place));
    const int lateral = word(place + 2);
    if (lateral <= OFF_TRACK) return;
    c.lateral = float(lateral) / 16;
    c.heading = angle(word(place + 4));
    c.color[0] = m_.read8(car + CAR_COLORS) & 15;
    c.color[1] = m_.read8(car + CAR_COLORS + 1) & 15;
    s.cars.push_back(c);
  };
  if (s.cockpit) {
    const uint32_t first = operand(REF_CARS);
    uint32_t car = m_.read32(first + CAR_NEXT);
    for (int i = 0; i < MAX_CARS && car != first && car + CAR_NEXT + 4 < m_.ram_size; ++i) {
      add(car, car + CAR_POSITION);
      car = m_.read32(car + CAR_NEXT);
    }
  } else {
    const uint32_t first = operand(REF_REPLAY_CARS);
    const int count = std::min<int>(word(operand(REF_REPLAY_COUNT)), MAX_CARS);
    for (int i = m_.read8(operand(REF_REPLAY_VIEW)) ? 0 : 1; i < count; ++i) {
      const uint32_t entry = first + uint32_t(i) * REPLAY_SIZE;
      add(m_.read32(entry + REPLAY_CAR), entry + REPLAY_POSITION);
    }
  }
}

// Until the routine just entered returns, everything drawn belongs to the scene.
void SceneCapture::enter_drawing() {
  drawing_ = true;
  return_sp_ = m_.cpu.a[7] + 4;
  return_pc_ = m_.read32(m_.cpu.a[7]) & 0xFFFFFF;
  m_.hook(this, return_pc_);
}

void SceneCapture::memory_write(uint32_t addr, uint16_t opaque) {
  for (Scene& s : scenes_) {
    uint32_t offset = addr - s.buffer;
    if (!s.snapshot || offset >= uint32_t(BUFFER_BYTES)) continue;
    uint8_t* mask = &s.overlay[offset % PLANE_BYTES];
    if (drawing_) {
      mask[0] &= uint8_t(~(opaque >> 8));
      mask[1] &= uint8_t(~opaque);
    } else {
      mask[0] |= uint8_t(opaque >> 8);
      mask[1] |= uint8_t(opaque);
    }
  }
}

void SceneCapture::execute(amiga::Machine&, uint32_t pc) {
  const m68k::Cpu& c = m_.cpu;
  if (drawing_ && pc == return_pc_ && c.a[7] == return_sp_) drawing_ = false;
  const uint32_t at = pc - delta_;
  if (at == VIEW_SETUP) { begin_scene(); return; }
  if (at == SCREEN_COPIED) {
    // The game's menu flips buffers without drawing a new scene. A0 and
    // A1 now point just past the source and destination of the copy.
    const uint32_t from = (c.a[0] - BUFFER_BYTES) & 0xFFFFFF;
    const uint32_t to = (c.a[1] - BUFFER_BYTES) & 0xFFFFFF;
    if (from == to || to + BUFFER_BYTES > m_.ram_size) return;
    if (const Scene* source = scene(from)) {
      Scene& dest = source == &scenes_[0] ? scenes_[1] : scenes_[0];
      dest = *source;
      dest.buffer = to;
      watch_buffers();
    }
    return;
  }
  if (!current_ || drawing_) return;  // drawing: a routine that uses another one
  if (std::none_of(std::begin(HOOKS), std::end(HOOKS), [at](const Hook& h) { return h.addr == at; })) return;
  enter_drawing();
  // Things on the track are in world_.
  switch (at) {
    case POLYLINES_WORLD: polylines(c.a[2]); break;
    case POLYGONS_WORLD: polygons(c.a[2]); break;
    case CIRCLE: circle(c.a[2]); break;
    default: break;
  }
}

Effect::Point SceneCapture::point(uint16_t offset) const {
  const uint32_t p = m_.cpu.a[4] + offset;
  return {p, {float(word(p + 2)), float(word(p + 4)), float(word(p + 6))}};
}

void SceneCapture::polylines(uint32_t p) {
  int count = m_.read8(p) + 1;
  Effect e;
  e.kind = Effect::Kind::Line;
  e.style.color = m_.read8(p + 1) & 15;
  for (p += 2; count > 0; --count) {
    int n = m_.read16(p) + 2;
    if (n > 256) return;
    e.points.clear();
    for (p += 2; n > 0; --n, p += 2) e.points.push_back(point(m_.read16(p)));
    current_->snapshot->effects.push_back(e);
  }
}

void SceneCapture::polygons(uint32_t p) {
  int count = m_.read8(p) + 1;
  Effect e;
  e.style.color = m_.read8(p + 1) & 15;
  for (p += 2; count > 0; --count) {
    int n = m_.read16(p) + 2;
    if (n > 256) return;
    e.points.clear();
    for (p += 2; n > 0; --n, p += 2) e.points.push_back(point(m_.read16(p)));
    current_->snapshot->effects.push_back(e);
  }
}

// Smoke and dust.
void SceneCapture::circle(uint32_t p) {
  Effect e;
  e.kind = Effect::Kind::Disc;
  e.style.color = m_.read8(p + 1) & 15;
  e.style.alpha = opacity(m_.read8(p));
  e.points = {point(m_.read16(p + 2))};
  e.radius = float(m_.read16(p + 4));
  current_->snapshot->effects.push_back(e);
}

}  // namespace game
