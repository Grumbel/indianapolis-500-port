// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Copper, bitplanes and sprites, one scanline at a time.
#include "amiga/machine.hpp"

#include <algorithm>
#include <cstring>

namespace amiga {

namespace {

constexpr int LINE_END_H = 0xE2;
// Pixel buffers cover the horizontal beam range in half lores pixels.
constexpr int BEAM_W = 512 * 2;

uint32_t rgb(uint16_t c) {
  return uint32_t((c >> 8) & 15) * 17 << 16 | uint32_t((c >> 4) & 15) * 17 << 8 | uint32_t(c & 15) * 17;
}

}  // namespace

void Machine::copper_restart(uint32_t address) {
  cop_pc_ = address;
  cop_waiting_ = false;
  cop_done_ = false;
}

// Runs the copper on the current line up to horizontal position `until_h`
// (colour clocks). A MOVE or WAIT takes 4 (8 lores pixels).
void Machine::copper_run(int until_h) {
  if (!dma(DMA_COPPER)) return;
  auto reached = [this](int h) {
    int vmask = ((cop_ir2_ >> 8) & 0x7F) | 0x80, hmask = cop_ir2_ & 0xFE;
    int v = vpos_ & vmask & 0xFF, wv = (cop_ir1_ >> 8) & vmask;
    if (v != wv) return v > wv;
    return (h & hmask) >= (cop_ir1_ & hmask);
  };
  while (!cop_done_ && cop_h_ < until_h) {
    if (cop_waiting_) {
      bool blitter_ok = (cop_ir2_ & 0x8000) || !blit_busy_;
      if (!blitter_ok) return;
      while (cop_h_ < until_h && !reached(cop_h_)) cop_h_ += 2;
      if (cop_h_ >= until_h) return;
      cop_waiting_ = false;
      cop_h_ += 2;
    }
    cop_ir1_ = read16(cop_pc_);
    cop_ir2_ = read16(cop_pc_ + 2);
    cop_pc_ += 4;
    cop_h_ += 4;
    if (!(cop_ir1_ & 1)) {  // MOVE
      uint32_t r = cop_ir1_ & 0x1FE;
      if (r < ((reg(0x02E) & 2) ? 0x20u : 0x40u)) {
        cop_done_ = true;
        return;
      }
      custom_write(r, cop_ir2_);
    } else if (cop_ir2_ & 1) {  // SKIP
      if (reached(cop_h_)) cop_pc_ += 4;
    } else {
      cop_waiting_ = true;
    }
  }
}

// Vertical display window test; horizontal limits in half lores pixels.
bool Machine::line_window(int& first, int& last) const {
  uint16_t start = reg(0x08E), stop = reg(0x090);
  int vstart = start >> 8, vstop = (stop >> 8) | ((stop & 0x8000) ? 0 : 0x100);
  first = (start & 0xFF) * 2;
  last = ((stop & 0xFF) | 0x100) * 2;
  return vpos_ >= vstart && vpos_ < vstop;
}

void Machine::sprite_line() {
  // The first sprite DMA line directly follows the vertical blank.
  const int first_line = config_.video == Video::PAL ? 25 : 20;
  if (!dma(DMA_SPRITE) || vpos_ < first_line) return;
  for (Sprite& s : sprite_) {
    int vstart = s.pos >> 8 | (s.ctl & 4) << 6, vstop = s.ctl >> 8 | (s.ctl & 2) << 7;
    if (vpos_ == first_line || vpos_ == vstop) {
      s.pos = read16(s.pt);
      s.ctl = read16(s.pt + 2);
      s.pt += 4;
      s.armed = false;
    } else if (vpos_ >= vstart && vpos_ < vstop) {
      s.data[0] = read16(s.pt);
      s.data[1] = read16(s.pt + 2);
      s.pt += 4;
      s.armed = true;
    }
  }
}

void Machine::render_line() {
  cop_h_ = 0;
  color_writes_.clear();
  std::array<uint16_t, 32> pal = color_;
  in_line_ = true;

  // Everything the copper sets before the bitplane fetch affects this line.
  int ddfstrt = std::max(reg(0x092) & 0xFC, 0x18), ddfstop = std::min(reg(0x094) & 0xFC, 0xD8);
  copper_run(ddfstrt);
  sprite_line();

  uint16_t con0 = reg(0x100);
  bool hires = con0 & 0x8000, ham = con0 & 0x0800, dpf = con0 & 0x0400;
  int planes = std::min((con0 >> 12) & 7, hires ? 4 : 6);
  int first = 0, last = 0;
  bool window = line_window(first, last);
  bool active = window && planes > 0 && dma(DMA_BITPLANE) && ddfstop >= ddfstrt;

  LineInfo info{bpl_pt_[0], active ? planes : 0, {}};
  static thread_local uint8_t pix[BEAM_W + 64];
  std::memset(pix, 0, sizeof pix);
  if (active) {
    int words = hires ? ((ddfstop - ddfstrt) / 8 + 1) * 2 : (ddfstop - ddfstrt) / 8 + 1;
    int x0 = (ddfstrt * 2 + (hires ? 9 : 17)) * 2;
    int step = hires ? 1 : 2;
    int scroll[2] = {(reg(0x102) & 15) * 2, ((reg(0x102) >> 4) & 15) * 2};
    for (int p = 0; p < planes; ++p) {
      int x = x0 + scroll[p & 1];
      for (int w = 0; w < words; ++w, bpl_pt_[size_t(p)] += 2) {
        uint16_t data = read16(bpl_pt_[size_t(p)]);
        for (int b = 0; b < 16; ++b, x += step) {
          if (!(data & (0x8000 >> b)) || x + 1 >= BEAM_W) continue;
          pix[x] |= uint8_t(1 << p);
          if (step == 2) pix[x + 1] |= uint8_t(1 << p);
        }
      }
    }
  }
  copper_run(LINE_END_H);
  in_line_ = false;
  if (active)
    for (int p = 0; p < planes; ++p)
      bpl_pt_[size_t(p)] += uint32_t(int32_t(int16_t(reg((p & 1) ? 0x10A : 0x108) & 0xFFFE)));

  // Sprite pixels: colour index (0 = transparent) and pair number.
  static thread_local uint8_t spr[BEAM_W], spr_pair[BEAM_W];
  bool any_sprite = false;
  for (int n = 7; n >= 0; --n) {
    const Sprite& s = sprite_[size_t(n)];
    if (!s.armed) continue;
    if (!any_sprite) std::memset(spr, 0, sizeof spr);
    any_sprite = true;
    bool attached = sprite_[size_t(n | 1)].ctl & 0x80;
    int x = ((s.pos & 0xFF) << 1 | (s.ctl & 1)) * 2;
    for (int b = 0; b < 16; ++b, x += 2) {
      int c = ((s.data[0] >> (15 - b)) & 1) | ((s.data[1] >> (15 - b)) & 1) << 1;
      if (!c || x + 1 >= BEAM_W) continue;
      int index;
      if (!attached) index = 16 + (n >> 1) * 4 + c;
      else if (n & 1) index = 16 + c * 4;
      else index = ((spr[x] && spr_pair[x] == n >> 1) ? spr[x] : 16) | c;
      spr[x] = spr[x + 1] = uint8_t(index);
      spr_pair[x] = spr_pair[x + 1] = uint8_t(n >> 1);
    }
  }

  int fy = vpos_ - FB_VSTART;
  if (fy >= 0 && fy < FB_H) {
    uint32_t* out = &fb_[size_t(fy) * FB_W];
    uint16_t con2 = reg(0x104);
    int pf1_pri = con2 & 7, pf2_pri = (con2 >> 3) & 7;
    size_t next = 0;
    uint16_t ham_color = pal[0];
    // Start left of the visible part for the HAM and colour change history.
    for (int x = std::min(first, FB_HSTART * 2); x < (FB_HSTART * 2 + FB_W); ++x) {
      while (next < color_writes_.size() && color_writes_[next].hx * 2 <= x) {
        pal[color_writes_[next].index] = color_writes_[next].value;
        ++next;
      }
      bool inside = window && x >= first && x < last;
      uint8_t c = inside ? pix[x] : 0;
      uint16_t color;
      int behind = pf2_pri;  // sprite pairs below this number are in front
      if (ham && planes >= 5 && !hires) {
        int v = c & 15;
        switch (c >> 4) {
          case 0: ham_color = pal[size_t(v)]; break;
          case 1: ham_color = uint16_t((ham_color & 0xFF0) | v); break;
          case 2: ham_color = uint16_t((ham_color & 0x0FF) | v << 8); break;
          case 3: ham_color = uint16_t((ham_color & 0xF0F) | v << 4); break;
        }
        color = ham_color;
      } else if (dpf) {
        int pf1 = (c & 1) | ((c >> 1) & 2) | ((c >> 2) & 4);
        int pf2 = ((c >> 1) & 1) | ((c >> 2) & 2) | ((c >> 3) & 4);
        bool front2 = pf2 && ((con2 & 0x40) || !pf1);
        color = pal[size_t(front2 ? pf2 + 8 : pf1)];
        if (!front2) behind = pf1_pri;
      } else if (c & 32) {  // extra half-brite
        color = uint16_t((pal[c & 31] >> 1) & 0x777);
      } else {
        color = pal[c];
      }
      bool sprite = any_sprite && inside && spr[x] && (c == 0 || spr_pair[x] < behind);
      if (sprite) color = pal[spr[x]];
      int fx = x - FB_HSTART * 2;
      if (fx >= 0) out[fx] = rgb(color) | (sprite ? 0xFF000000u : 0u);
    }
    info.palette = pal;
    line_info_[size_t(fy)] = info;
  }
  for (const ColorWrite& w : color_writes_) color_[w.index] = w.value;
}

}  // namespace amiga
