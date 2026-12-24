// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Blitter area and line modes. A blit is carried out at once; the machine
// keeps it "busy" for the time the real one takes.
#include "amiga/blitter_fill.hpp"
#include "amiga/blitter_minterm.hpp"
#include "amiga/machine.hpp"

namespace amiga {

void Machine::blit(int w, int h) {
  const uint16_t con0 = reg(0x040), con1 = reg(0x042);
  const bool use[4] = {(con0 & 0x800) != 0, (con0 & 0x400) != 0, (con0 & 0x200) != 0, (con0 & 0x100) != 0};
  const uint8_t lf = uint8_t(con0);
  const int ash = con0 >> 12, bsh = con1 >> 12;
  const bool desc = con1 & 2, fill = con1 & 0x18, exclusive = con1 & 0x10;
  const uint32_t inc = desc ? uint32_t(-2) : 2;
  const int32_t sign = desc ? -1 : 1;
  const uint32_t mod[4] = {
      uint32_t(sign * int16_t(reg(0x064) & 0xFFFE)), uint32_t(sign * int16_t(reg(0x062) & 0xFFFE)),
      uint32_t(sign * int16_t(reg(0x060) & 0xFFFE)), uint32_t(sign * int16_t(reg(0x066) & 0xFFFE))};
  uint16_t aold = 0, bold = 0;
  bool zero = true;
  auto watched = [this](uint32_t addr) { return addr - watch_start < watch_size; };
  for (int y = 0; y < h; ++y) {
    bool carry = con1 & 4;
    for (int x = 0; x < w; ++x) {
      // The channel that reads back what D is about to overwrite.
      const bool back_b = use[1] && blt_pt_[1] == blt_pt_[3], back_c = use[2] && blt_pt_[2] == blt_pt_[3];
      for (size_t ch = 0; ch < 3; ++ch)
        if (use[ch]) { blt_dat_[ch] = read16(blt_pt_[ch]); blt_pt_[ch] += inc; }
      uint16_t a = blt_dat_[0], b = blt_dat_[1];
      if (x == 0) a &= reg(0x044);
      if (x == w - 1) a &= reg(0x046);
      uint16_t as, bs;
      if (!desc) {
        as = uint16_t((uint32_t(aold) << 16 | a) >> ash);
        bs = uint16_t((uint32_t(bold) << 16 | b) >> bsh);
      } else {
        as = uint16_t((uint32_t(a) << 16 | aold) >> (16 - ash));
        bs = uint16_t((uint32_t(b) << 16 | bold) >> (16 - bsh));
      }
      aold = a;
      bold = b;
      uint16_t d = blitter_minterm(lf, as, bs, blt_dat_[2]);
      if (fill) d = blitter_fill_word(d, carry, exclusive);
      if (d) zero = false;
      if (use[3] && watched(blt_pt_[3])) [[unlikely]] {
        uint16_t opaque = 0xFFFF;
        if (!fill && back_b) opaque = uint16_t(~(blitter_minterm(lf, as, 0, blt_dat_[2]) ^ blitter_minterm(lf, as, 0xFFFF, blt_dat_[2])));
        else if (!fill && back_c) opaque = uint16_t(~(blitter_minterm(lf, as, bs, 0) ^ blitter_minterm(lf, as, bs, 0xFFFF)));
        for (Observer* o : observers_) o->memory_write(blt_pt_[3], opaque);
      }
      if (use[3]) { write16(blt_pt_[3], d); blt_pt_[3] += inc; }
    }
    for (size_t ch = 0; ch < 4; ++ch)
      if (use[ch]) blt_pt_[ch] += mod[ch];
  }
  blt_zero_ = zero;
}

void Machine::blit_line(int len) {
  uint16_t con0 = reg(0x040), con1 = reg(0x042);
  const uint8_t lf = uint8_t(con0);
  int ashift = con0 >> 12, bshift = con1 >> 12;
  const bool sing = con1 & 2, sud = con1 & 0x10, sul = con1 & 0x08, aul = con1 & 0x04;
  bool sign = con1 & 0x40;
  int16_t err = int16_t(blt_pt_[0] & 0xFFFF);
  uint32_t cpt = blt_pt_[2], dpt = blt_pt_[3];
  const uint32_t cmod = uint32_t(int32_t(int16_t(reg(0x060) & 0xFFFE)));
  const int16_t amod = int16_t(reg(0x064) & 0xFFFE), bmod = int16_t(reg(0x062) & 0xFFFE);
  const uint16_t texture = blt_dat_[1], pen = blt_dat_[0] & reg(0x044);
  bool onedot = false, zero = true;

  auto incx = [&] { if (++ashift == 16) { ashift = 0; cpt += 2; } };
  auto decx = [&] { if (ashift-- == 0) { ashift = 15; cpt -= 2; } };
  auto incy = [&] { cpt += cmod; onedot = false; };
  auto decy = [&] { cpt -= cmod; onedot = false; };

  for (int i = 0; i < len; ++i) {
    uint16_t c = (con0 & 0x200) ? read16(cpt) : blt_dat_[2];
    bool draw = !(sing && onedot);
    uint16_t a = draw ? uint16_t(pen >> ashift) : uint16_t(0);
    uint16_t b = ((texture >> bshift) & 1) ? 0xFFFF : 0;
    uint16_t d = blitter_minterm(lf, a, b, c);
    onedot = true;
    if (d) zero = false;
    uint32_t at = dpt;
    if (!sign) {
      if (sud) { if (sul) decy(); else incy(); }
      else { if (sul) decx(); else incx(); }
    }
    if (sud) { if (aul) decx(); else incx(); }
    else { if (aul) decy(); else incy(); }
    err = int16_t(err + (sign ? bmod : amod));
    sign = err < 0;
    bshift = (bshift - 1) & 15;
    if ((con0 & 0x100) && draw) {
      if (at - watch_start < watch_size) [[unlikely]]
        for (Observer* o : observers_)
          o->memory_write(at, uint16_t(~(blitter_minterm(lf, a, b, 0) ^ blitter_minterm(lf, a, b, 0xFFFF))));
      write16(at, d);
    }
    dpt = cpt;
  }
  blt_pt_[0] = (blt_pt_[0] & 0xFFFF0000) | uint16_t(err);
  blt_pt_[2] = cpt;
  blt_pt_[3] = dpt;
  regs_[0x040 >> 1] = uint16_t((con0 & 0x0FFF) | ashift << 12);
  regs_[0x042 >> 1] = uint16_t((con1 & 0x0FBF) | bshift << 12 | (sign ? 0x40 : 0));
  blt_zero_ = zero;
}

}  // namespace amiga
