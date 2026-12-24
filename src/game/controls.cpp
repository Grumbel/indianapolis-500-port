// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/controls.hpp"

#include "game/locate.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace game {

namespace {

struct Hook { uint32_t addr; uint16_t opcode; };
constexpr Hook STORE_STEERING = {0x895E6, 0x33C1};  // move.w d1, steering angle
constexpr Hook PEDALS_DONE = {0x89770, 0x4279};     // throttle and brake are computed
constexpr Hook REVERSE_DONE = {0x897C2, 0x0C79};    // so is reverse
constexpr Hook HOOKS[] = {STORE_STEERING, PEDALS_DONE, REVERSE_DONE};

// Instructions whose operand is the address of a variable.
enum : uint32_t {
  REF_THROTTLE = 0x89776,  // 0 to $E000
  REF_BRAKE    = 0x8977C,
  REF_CRUISE   = 0x89694,  // speed to hold, 0 = off
  REF_SPEED    = 0x895FE,  // 256 = 2 world units per step = 3.41 mph
  REF_FORWARD  = 0x8AE42,  // the same along the car, negative backward
  REF_REVERSE  = 0x89770,  // not 0: the rear wheels push backward
  REF_SCREEN   = 0x8ED0E,
};
constexpr uint32_t REF_DEVICE = 0x89484 - 8;  // 16 bit immediate first: 1 = keys, 3 = mouse
constexpr uint32_t REF_FAILED = 0x89784 + 2;    // bit 5: the engine is dead
constexpr uint32_t REF_PIT_BOX = 0x8EDEA + 2;   // bit 0
constexpr uint32_t REF_REDRAW = 0x8C1A8 + 2;    // of the screen
constexpr int STANDSTILL = 75;                  // 1 mph
// First item of each screen; the items are the wheels, for example.
constexpr int SCREENS[] = {0, 1, 2, 3, 5, 9, 10, 14, 18, 22, 23, 28};
constexpr int MAX_ANGLE = 0xC80, MAX_PEDAL = 0xE000;

}  // namespace

Controls::Controls(amiga::Machine& machine) : m_(machine) { m_.add_observer(this); }

void Controls::update() {
  if (age_ < 1000) ++age_;
  if (attached_) {
    if (game_at(m_, delta_)) return;
    attached_ = false;
    m_.clear_hooks(this);
  } else if (m_.frame_count() % 30 == 0 && find_game(m_, delta_)) {
    for (const Hook& h : HOOKS)
      if (m_.read16(h.addr + delta_) != h.opcode) return;
    attached_ = true;
    for (const Hook& h : HOOKS) m_.hook(this, h.addr + delta_);
  }
}

int Controls::screen() const {
  if (!attached_) return -1;
  const int item = m_.read16(operand(REF_SCREEN));
  const auto next = std::upper_bound(std::begin(SCREENS), std::end(SCREENS), item);
  return next == std::end(SCREENS) ? -1 : int(next - std::begin(SCREENS)) - 1;
}

bool Controls::in_pit_box() const { return attached_ && (m_.read16(operand(REF_PIT_BOX)) & 0x100); }

void Controls::show_pit_crew() {
  if (!in_pit_box()) return;
  m_.write16(operand(REF_SCREEN), uint16_t(SCREENS[PIT_CREW]));
  const uint32_t redraw = operand(REF_REDRAW);  // a byte at an odd address
  m_.write16(redraw - 1, m_.read16(redraw - 1) | 0xFF);
}

void Controls::execute(amiga::Machine&, uint32_t pc) {
  age_ = 0;
  // Positive angles are to the left. The value after the last one from the gamepad is zero; then the game's
  // own handling of the keys goes on from there.
  if (pc - delta_ == STORE_STEERING.addr) {
    if (steer_ == 0 && !steering_) return;
    steering_ = steer_ != 0;
    const float mph = float(m_.read16(operand(REF_SPEED))) / 256 * 3.41f;
    // Full deflection turns the wheels a little further than the tires can
    // follow: measured, that is 500 of $C80 at 187 mph.
    const float limit = std::min(1.0f, sensitivity_ / (1 + std::pow(mph / 92, 1.6f)));
    m_.cpu.d[1] = uint16_t(int16_t(std::lround(-steer_ * limit * float(MAX_ANGLE))));
    m_.write16(m_.read32(REF_DEVICE + delta_ + 4), 1);
    return;
  }
  if (pc - delta_ == REVERSE_DONE.addr) {
    if (!reversing() || m_.read16(operand(REF_THROTTLE)) || m_.read16(operand(REF_BRAKE))) return;
    if (m_.read16(operand(REF_FAILED)) & 0x2000) return;
    m_.write16(operand(REF_REVERSE), 0xFFFF);
    m_.write16(operand(REF_CRUISE), 0);
    return;
  }
  const int forward = signed16(operand(REF_FORWARD));
  if (throttle_ > 0 || forward > STANDSTILL) reverse_ = false;
  else if (brake_ > 0 && !brake_down_ && m_.read16(operand(REF_SPEED)) <= STANDSTILL) reverse_ = true;
  brake_down_ = brake_ > 0;
  auto pedal = [this](float value, bool& active, uint32_t ref) {
    if (value <= 0 && !active) return;
    active = value > 0;
    m_.write16(operand(ref), uint16_t(std::lround(std::min(value, 1.0f) * float(MAX_PEDAL))));
    if (active) m_.write16(operand(REF_CRUISE), 0);
  };
  pedal(throttle_, throttling_, REF_THROTTLE);
  pedal(reverse_ ? 0 : brake_, braking_, REF_BRAKE);
}

}  // namespace game
