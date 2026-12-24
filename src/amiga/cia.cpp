// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "amiga/cia.hpp"

namespace amiga {

int64_t Cia::run(int i, int64_t ticks) {
  Timer& t = timer_[i];
  if (!(t.cr & 1) || ticks <= 0) return 0;
  if (ticks <= t.count) {
    t.count = uint16_t(t.count - ticks);
    return 0;
  }
  ticks -= int64_t(t.count) + 1;
  icr_ |= uint8_t(i == 0 ? TA : TB);
  t.count = t.latch;
  if (t.cr & 8) {  // one-shot
    t.cr &= uint8_t(~1);
    return 1;
  }
  int64_t period = int64_t(t.latch) + 1;
  t.count = uint16_t(t.latch - ticks % period);
  return 1 + ticks / period;
}

void Cia::advance(int64_t ticks) {
  int64_t underflows = run(0, ticks);
  switch ((timer_[1].cr >> 5) & 3) {
    case 0: run(1, ticks); break;
    case 2: case 3: run(1, underflows); break;  // chained to timer A
    default: break;                             // CNT pin: not connected
  }
}

void Cia::tod_tick() {
  if (tod_stopped_) return;
  tod_ = (tod_ + 1) & 0xFFFFFF;
  if (tod_ == alarm_) icr_ |= ALARM;
}

uint8_t Cia::read(int reg) {
  switch (reg) {
    case 0x2: case 0x3: return ddr_[reg - 2];
    case 0x4: return uint8_t(timer_[0].count);
    case 0x5: return uint8_t(timer_[0].count >> 8);
    case 0x6: return uint8_t(timer_[1].count);
    case 0x7: return uint8_t(timer_[1].count >> 8);
    case 0x8: {
      uint8_t v = uint8_t(tod_latched_ ? tod_latch_ : tod_);
      tod_latched_ = false;
      return v;
    }
    case 0x9: return uint8_t((tod_latched_ ? tod_latch_ : tod_) >> 8);
    case 0xA:
      tod_latch_ = tod_;
      tod_latched_ = true;
      return uint8_t(tod_ >> 16);
    case 0xC: return sdr;
    case 0xD: {  // reading acknowledges all sources
      uint8_t v = uint8_t(icr_ | (irq() ? 0x80 : 0));
      icr_ = 0;
      return v;
    }
    case 0xE: return timer_[0].cr;
    case 0xF: return timer_[1].cr;
  }
  return 0xFF;
}

void Cia::write(int reg, uint8_t v) {
  switch (reg) {
    case 0x2: case 0x3: ddr_[reg - 2] = v; break;
    case 0x4: case 0x6: {
      Timer& t = timer_[(reg - 4) >> 1];
      t.latch = uint16_t((t.latch & 0xFF00) | v);
      break;
    }
    case 0x5: case 0x7: {
      Timer& t = timer_[(reg - 4) >> 1];
      t.latch = uint16_t((t.latch & 0x00FF) | v << 8);
      if (!(t.cr & 1)) {
        t.count = t.latch;
        if (t.cr & 8) t.cr |= 1;  // 8520: writing the high byte starts a one-shot
      }
      break;
    }
    case 0x8: case 0x9: case 0xA: {
      int shift = (reg - 8) * 8;
      uint32_t& r = (timer_[1].cr & 0x80) ? alarm_ : tod_;
      r = (r & ~(0xFFu << shift)) | uint32_t(v) << shift;
      if (!(timer_[1].cr & 0x80)) tod_stopped_ = reg != 8;
      break;
    }
    case 0xC: sdr = v; break;
    case 0xD:
      if (v & 0x80) mask_ |= v & 0x1F;
      else mask_ &= uint8_t(~v);
      break;
    case 0xE: case 0xF: {
      Timer& t = timer_[reg - 0xE];
      t.cr = v & uint8_t(~0x10);
      if (v & 0x10) t.count = t.latch;  // force load
      break;
    }
  }
}

}  // namespace amiga
