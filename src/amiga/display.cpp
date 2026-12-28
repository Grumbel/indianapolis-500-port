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

const uint64_t* lores_nibble_masks() {
  static const std::array<uint64_t, 16> table = [] {
    std::array<uint64_t, 16> t{};
    for (int n = 0; n < 16; ++n) {
      uint8_t b[8] = {};
      for (int i = 0; i < 4; ++i)
        if (n & (8 >> i)) b[i * 2] = b[i * 2 + 1] = 1;
      std::memcpy(&t[size_t(n)], b, 8);
    }
    return t;
  }();
  return table.data();
}

const uint32_t* hires_nibble_masks() {
  static const std::array<uint32_t, 16> table = [] {
    std::array<uint32_t, 16> t{};
    for (int n = 0; n < 16; ++n) {
      uint8_t b[4] = {};
      for (int i = 0; i < 4; ++i)
        if (n & (8 >> i)) b[i] = 1;
      std::memcpy(&t[size_t(n)], b, 4);
    }
    return t;
  }();
  return table.data();
}

inline void or_u64(uint8_t* dst, uint64_t mask) {
  uint64_t v;
  std::memcpy(&v, dst, 8);
  v |= mask;
  std::memcpy(dst, &v, 8);
}

inline void or_u32(uint8_t* dst, uint32_t mask) {
  uint32_t v;
  std::memcpy(&v, dst, 4);
  v |= mask;
  std::memcpy(dst, &v, 4);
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
  if (active) {
    std::memset(pix, 0, sizeof pix);
    int words = hires ? ((ddfstop - ddfstrt) / 8 + 1) * 2 : (ddfstop - ddfstrt) / 8 + 1;
    int x0 = (ddfstrt * 2 + (hires ? 9 : 17)) * 2;
    int scroll[2] = {(reg(0x102) & 15) * 2, ((reg(0x102) >> 4) & 15) * 2};
    if (!hires) {
      const uint64_t* nib = lores_nibble_masks();
      for (int p = 0; p < planes; ++p) {
        int x = x0 + scroll[p & 1];
        const uint8_t bit = uint8_t(1 << p);
        for (int w = 0; w < words; ++w, bpl_pt_[size_t(p)] += 2, x += 32) {
          const uint16_t data = read16(bpl_pt_[size_t(p)]);
          if (!data) continue;
          if (x + 31 < BEAM_W) {
            uint8_t* dst = pix + x;
            or_u64(dst, nib[(data >> 12) & 15] * bit);
            or_u64(dst + 8, nib[(data >> 8) & 15] * bit);
            or_u64(dst + 16, nib[(data >> 4) & 15] * bit);
            or_u64(dst + 24, nib[data & 15] * bit);
          } else {
            for (int b = 0; b < 16; ++b) {
              const int px = x + b * 2;
              if (!(data & (0x8000 >> b)) || px + 1 >= BEAM_W) continue;
              pix[px] |= bit;
              pix[px + 1] |= bit;
            }
          }
        }
      }
    } else {
      const uint32_t* nib = hires_nibble_masks();
      for (int p = 0; p < planes; ++p) {
        int x = x0 + scroll[p & 1];
        const uint8_t bit = uint8_t(1 << p);
        for (int w = 0; w < words; ++w, bpl_pt_[size_t(p)] += 2, x += 16) {
          const uint16_t data = read16(bpl_pt_[size_t(p)]);
          if (!data) continue;
          if (x + 16 < BEAM_W) {
            uint8_t* dst = pix + x;
            or_u32(dst, nib[(data >> 12) & 15] * bit);
            or_u32(dst + 4, nib[(data >> 8) & 15] * bit);
            or_u32(dst + 8, nib[(data >> 4) & 15] * bit);
            or_u32(dst + 12, nib[data & 15] * bit);
          } else {
            for (int b = 0; b < 16; ++b) {
              const int px = x + b;
              if (!(data & (0x8000 >> b)) || px + 1 >= BEAM_W) continue;
              pix[px] |= bit;
            }
          }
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
    const int vis_start = FB_HSTART * 2, vis_end = vis_start + FB_W;
    if (!ham && !dpf && planes <= 5) {
      uint32_t pal_rgb[32];
      for (int i = 0; i < 32; ++i) pal_rgb[i] = rgb(pal[size_t(i)]);
      int x = std::min(first, vis_start);
      const bool win_ok = window && first < last;
      while (x < vis_end) {
        while (next < color_writes_.size() && color_writes_[next].hx * 2 <= x) {
          const ColorWrite& cw = color_writes_[next++];
          pal[cw.index] = cw.value;
          pal_rgb[cw.index] = rgb(cw.value);
        }
        const int span_end = next < color_writes_.size() ? std::min(color_writes_[next].hx * 2, vis_end) : vis_end;
        const int lo = std::max(x, vis_start);
        if (lo < span_end) {
          if (!win_ok) {
            std::fill(out + (lo - vis_start), out + (span_end - vis_start), pal_rgb[0]);
          } else {
            const int in_lo = std::clamp(first, lo, span_end);
            const int in_hi = std::clamp(last, lo, span_end);
            if (lo < in_lo) std::fill(out + (lo - vis_start), out + (in_lo - vis_start), pal_rgb[0]);
            if (in_lo < in_hi) {
              uint32_t* o = out + (in_lo - vis_start);
              const int count = in_hi - in_lo;
              if (!active && !any_sprite) {
                std::fill(o, o + count, pal_rgb[0]);
              } else if (!any_sprite) {
                const uint8_t* p = pix + in_lo;
                for (int i = 0; i < count; ++i) o[i] = pal_rgb[p[i]];
              } else if (!active) {
                const uint8_t* sp = spr + in_lo;
                for (int i = 0; i < count; ++i) {
                  const uint8_t s = sp[i];
                  o[i] = s ? (pal_rgb[s] | 0xFF000000u) : pal_rgb[0];
                }
              } else {
                const uint8_t* p = pix + in_lo;
                const uint8_t* sp = spr + in_lo;
                const uint8_t* spp = spr_pair + in_lo;
                for (int i = 0; i < count; ++i) {
                  const uint8_t c = p[i];
                  const uint8_t s = sp[i];
                  if (s && (c == 0 || spp[i] < pf2_pri)) o[i] = pal_rgb[s] | 0xFF000000u;
                  else o[i] = pal_rgb[c];
                }
              }
            }
            if (in_hi < span_end) std::fill(out + (in_hi - vis_start), out + (span_end - vis_start), pal_rgb[0]);
          }
        }
        x = span_end;
      }
    } else {
      uint16_t ham_color = pal[0];
      // Start left of the visible part for the HAM and colour change history.
      for (int x = std::min(first, vis_start); x < vis_end; ++x) {
        while (next < color_writes_.size() && color_writes_[next].hx * 2 <= x) {
          pal[color_writes_[next].index] = color_writes_[next].value;
          ++next;
        }
        bool inside = window && x >= first && x < last;
        uint8_t c = inside && active ? pix[x] : 0;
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
        int fx = x - vis_start;
        if (fx >= 0) out[fx] = rgb(color) | (sprite ? 0xFF000000u : 0u);
      }
    }
    info.palette = pal;
    line_info_[size_t(fy)] = info;
  }
  for (const ColorWrite& w : color_writes_) color_[w.index] = w.value;
}

}  // namespace amiga
