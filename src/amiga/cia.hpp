// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// MOS 8520 CIA: ports, the two interval timers, TOD counter, serial input
// (keyboard) and the interrupt control register.
#pragma once

#include <cstdint>

namespace amiga {

class State;

class Cia {
public:
  enum Irq : uint8_t { TA = 1, TB = 2, ALARM = 4, SP = 8, FLAG = 16 };

  // Advance the timers by `ticks` E-clock cycles.
  void advance(int64_t ticks);
  void tod_tick();
  // Request an interrupt source (also used for SP and FLAG inputs).
  void request(uint8_t mask) { icr_ |= mask; }
  bool irq() const { return icr_ & mask_ & 0x1F; }

  // Registers other than the port data registers, which the machine handles.
  uint8_t read(int reg);
  void write(int reg, uint8_t v);

  uint8_t sdr = 0;
  void serialize(State& state);
  uint8_t cra() const { return timer_[0].cr; }

private:
  struct Timer {
    uint16_t latch = 0xFFFF;
    uint16_t count = 0xFFFF;
    uint8_t cr = 0;
  };
  // Returns the number of underflows.
  int64_t run(int i, int64_t ticks);

  Timer timer_[2];
  uint8_t icr_ = 0, mask_ = 0;
  uint8_t ddr_[2] = {};
  uint32_t tod_ = 0, tod_latch_ = 0, alarm_ = 0;
  bool tod_latched_ = false, tod_stopped_ = false;
};

}  // namespace amiga
