// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/controls.hpp"

#include "game/locate.hpp"

#include <cmath>

namespace game {

namespace {

struct Hook { uint32_t addr; uint16_t opcode; };
constexpr Hook STORE_STEERING = {0x895E6, 0x33C1};  // move.w d1, steering angle
constexpr Hook PEDALS_DONE = {0x89770, 0x4279};     // throttle and brake are computed

// Instructions whose operand is the address of a variable.
enum : uint32_t {
  REF_THROTTLE = 0x89776,  // 0 to $E000
  REF_BRAKE    = 0x8977C,
  REF_CRUISE   = 0x89694,  // speed to hold, 0 = off
  REF_SPEED    = 0x895FE,  // 256 = 1 world unit per tick = 1.7 mph
};
constexpr uint32_t REF_DEVICE = 0x89484 - 8;  // 16 bit immediate first: 1 = keys, 3 = mouse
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
    for (const Hook& h : {STORE_STEERING, PEDALS_DONE})
      if (m_.read16(h.addr + delta_) != h.opcode) return;
    attached_ = true;
    for (const Hook& h : {STORE_STEERING, PEDALS_DONE}) m_.hook(this, h.addr + delta_);
  }
}

void Controls::execute(amiga::Machine&, uint32_t pc) {
  age_ = 0;
  // Positive angles are to the left. The value after the last one from the gamepad is zero; then the game's
  // own handling of the keys goes on from there.
  if (pc - delta_ == STORE_STEERING.addr) {
    if (steer_ == 0 && !steering_) return;
    steering_ = steer_ != 0;
    const float mph = float(m_.read16(operand(REF_SPEED))) / 256 * 1.7045f;
    // Full deflection turns the wheels a little further than the tires can
    // follow: measured, that is 500 of $C80 at 94 mph and about 200 at 200.
    const float limit = std::min(1.0f, sensitivity_ / (1 + std::pow(mph / 46, 1.6f)));
    m_.cpu.d[1] = uint16_t(int16_t(std::lround(-steer_ * limit * float(MAX_ANGLE))));
    m_.write16(m_.read32(REF_DEVICE + delta_ + 4), 1);
    return;
  }
  auto pedal = [this](float value, bool& active, uint32_t ref) {
    if (value <= 0 && !active) return;
    active = value > 0;
    m_.write16(operand(ref), uint16_t(std::lround(std::min(value, 1.0f) * float(MAX_PEDAL))));
    if (active) m_.write16(operand(REF_CRUISE), 0);
  };
  pedal(throttle_, throttling_, REF_THROTTLE);
  pedal(brake_, braking_, REF_BRAKE);
}

}  // namespace game
