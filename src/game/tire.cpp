// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/tire.hpp"

#include "game/track.hpp"
#include "menu_font.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace game {

namespace {

struct Paint { float rubber = 0, white = 0; };

float hash(int x, int y) {
  uint32_t h = uint32_t(x) * 0x9E3779B1u ^ uint32_t(y) * 0x85EBCA77u;
  h = (h ^ h >> 15) * 0x2C1B3C6Du;
  h = (h ^ h >> 12) * 0x297A2D39u;
  return float((h ^ h >> 15) & 0xFFFF) / 65535;
}

float step(float from, float to, float x) {
  const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
}

// Smooth random numbers from 0 to 1, `around` of them once around the wheel.
float noise(float u, float v, int around, float across, int salt) {
  const float x = u * float(around), y = v * across;
  const int i = int(std::floor(x)), k = int(std::floor(y));
  const float fx = step(0, 1, x - float(i)), fy = step(0, 1, y - float(k));
  auto at = [&](int a, int b) { return hash(((a % around) + around) % around + salt * 7919, b); };
  return (at(i, k) * (1 - fx) + at(i + 1, k) * fx) * (1 - fy) + (at(i, k + 1) * (1 - fx) + at(i + 1, k + 1) * fx) * fy;
}

// How far from the nearest of `count` equal marks around the wheel, in turns.
float from_mark(float u, int count) { return std::abs(std::remainder(u, 1.0f / float(count))); }

// In units of the world the tread is about 38 around and 6 across.
Paint tread(float u, float v) {
  const float edge = std::abs(v - 0.5f) * 2;
  // Rubber is torn into fine ridges across the direction of travel.
  const float ridges = noise(u + 0.004f * noise(u, v, 40, 9, 1), v, 260, 7, 2), grain = noise(u, v, 512, 60, 3);
  const float patches = noise(u, v, 9, 3, 4) * 0.6f + noise(u, v, 23, 5, 5) * 0.4f;
  float c = 0.86f + 0.26f * (ridges - 0.5f) + 0.20f * (grain - 0.5f) + 0.34f * (patches - 0.5f);
  // Lines where the wheel slid on the track, all the way around.
  c += 0.14f * (noise(0.5f, v, 1, 44, 6) - 0.5f);
  // Clean and shiny where it runs, dull towards the shoulders.
  c += 0.10f * (1 - step(0.35f, 0.75f, edge));
  // Bits of rubber picked up beside the racing line.
  if (edge > 0.55f && edge < 0.92f && noise(u, v, 150, 30, 7) > 0.80f) c -= 0.30f;
  // Holes that show the wear.
  int row = 0;
  for (float at : {0.18f, 0.39f, 0.61f, 0.82f}) {
    const float x = from_mark(u + (row++ & 1 ? 1.0f / 24 : 0), 12) * 38, y = (v - at) * 6;
    c *= 1 - 0.75f * (1 - step(0.10f, 0.19f, std::sqrt(x * x + y * y)));
  }
  // The seam of the mold.
  c += 0.10f * (1 - step(0.004f, 0.012f, std::abs(v - 0.5f)));
  c *= 1 - 0.45f * step(0.80f, 1.0f, edge);
  // The crew's chalk mark.
  const float chalk = (1 - step(0.004f, 0.006f, std::abs(u - 0.31f))) * step(0.70f, 0.74f, v) * (1 - step(0.92f, 0.95f, v));
  return {c, 0.55f * chalk * (0.5f + 0.5f * grain)};
}

// White letters from the menu's font. x and y from 0 to 1 over the whole text.
float letters(std::string_view text, float x, float y) {
  const menu_font::Font& font = menu_font::title::FONT;
  float width = 0;
  for (char ch : text) width += float(font.glyphs[ch - 32].advance);
  x *= width;
  // Capitals reach from the base line to about 0.72 of the size.
  const float row = float(font.ascent) - (1 - y) * 0.72f * float(font.size);
  for (char ch : text) {
    const menu_font::Glyph& g = font.glyphs[ch - 32];
    if (x < float(g.advance)) {
      const float gx = x - float(g.x_off) - 0.5f, gy = row - float(g.y_off) - 0.5f;
      const int i = int(std::floor(gx)), k = int(std::floor(gy));
      auto at = [&](int a, int b) { return a < 0 || b < 0 || a >= g.w || b >= g.h ? 0.0f : float(font.bitmap[g.offset + uint32_t(b * g.w + a)]) / 255; };
      const float fx = gx - float(i), fy = gy - float(k);
      return (at(i, k) * (1 - fx) + at(i + 1, k) * fx) * (1 - fy) + (at(i, k + 1) * (1 - fx) + at(i + 1, k + 1) * fx) * fy;
    }
    x -= float(g.advance);
  }
  return 0;
}

// v from the rim to the shoulder.
Paint sidewall(float u, float v) {
  float c = 0.46f + 0.10f * (noise(u, v, 300, 24, 8) - 0.5f) + 0.12f * (noise(u, v, 11, 3, 9) - 0.5f);
  // Raised ribs: light on one side, dark on the other.
  for (float at : {0.10f, 0.17f, 0.86f, 0.93f}) {
    const float d = (v - at) / 0.028f;
    if (std::abs(d) < 1) c += 0.42f * d * (1 - std::abs(d)) * 2 + 0.12f * (1 - std::abs(d));
  }
  // Fine radial knurling at the bead.
  if (v < 0.08f) c += 0.12f * std::cos(u * 2 * PI * 180);
  c += 0.25f * step(0.93f, 1.0f, v);
  // The name twice, small print between.
  constexpr float LONG = 0.24f, SMALL = 0.10f;
  const float x = u * 2 - std::floor(u * 2);
  float white = 0;
  if (x < LONG * 2) white = letters("SPEC-89", x / (LONG * 2), (0.78f - v) / 0.52f) * float(v > 0.24f && v < 0.80f);
  else if (x > 0.62f && x < 0.62f + SMALL * 2) c += 0.35f * letters("INDIANAPOLIS", (x - 0.62f) / (SMALL * 2), (0.62f - v) / 0.20f) * float(v > 0.40f && v < 0.64f);
  return {c * (1 - white), white * (0.86f - 0.20f * noise(u, v, 90, 12, 10))};
}

// v from the hub to the edge of the rim.
Paint rim(float u, float v) {
  constexpr int SPOKES = 10;
  const float r = 0.26f + 0.74f * v;  // of the rim's radius
  // As wide everywhere, and wider where they meet the rim.
  const float across = from_mark(u, SPOKES) * 2 * PI * r, half = 0.055f + 0.05f * step(0.7f, 1.0f, v) + 0.03f * step(0.3f, 0.0f, v);
  const float spoke = 1 - step(half - 0.012f, half + 0.012f, across);
  float metal = std::max({spoke * (0.92f - 2.2f * across), step(0.80f, 0.86f, v) * 0.88f, (1 - step(0.16f, 0.20f, v)) * 0.72f});
  // Behind the spokes: the dark brake.
  metal = std::max(metal, 0.10f + 0.06f * step(0.45f, 0.40f, std::abs(v - 0.45f)));
  // The groove of the lip, and its bolts.
  metal *= 1 - 0.45f * (1 - step(0.01f, 0.025f, std::abs(v - 0.90f)));
  const float x = from_mark(u + 0.5f / 20, 20) * 2 * PI * r, y = (v - 0.96f) * 0.74f;
  metal *= 1 - 0.6f * (1 - step(0.010f, 0.020f, std::sqrt(x * x + y * y)));
  return {0, metal};
}

}  // namespace

TireTexture tire_texture(int w, int h) {
  TireTexture t;
  t.w = w;
  t.h = h;
  const size_t row = size_t(w) * 2, layer = row * size_t(h);
  t.pixels.resize(layer * size_t(TireTexture::BANDS * TireTexture::BLURS));
  std::vector<float> line(row), sum(row * 2 + 2);
  for (int band = 0; band < TireTexture::BANDS; ++band)
    for (int y = 0; y < h; ++y) {
      const float v = (float(y) + 0.5f) / float(h);
      for (int x = 0; x < w; ++x) {
        const float u = (float(x) + 0.5f) / float(w);
        const Paint p = band == TireTexture::Tread ? tread(u, v) : band == TireTexture::Sidewall ? sidewall(u, v) : rim(u, v);
        // The rubber is lighter than its color in places.
        line[size_t(x) * 2] = std::clamp(p.rubber * 0.5f, 0.0f, 1.0f) * 255;
        line[size_t(x) * 2 + 1] = std::clamp(p.white, 0.0f, 1.0f) * 255;
      }
      for (size_t i = 0; i < row * 2; ++i) sum[i + 2] = sum[i] + line[i % row];
      for (int level = 0; level < TireTexture::BLURS; ++level) {
        uint8_t* out = &t.pixels[layer * size_t(band * TireTexture::BLURS + level) + row * size_t(y)];
        const int wide = level ? std::max(w >> (TireTexture::BLURS - level), 1) : 1;
        for (int x = 0; x < w; ++x)
          for (size_t c = 0; c < 2; ++c) {
            const size_t from = size_t((x - wide / 2 + w) % w) * 2 + c;
            out[size_t(x) * 2 + c] = uint8_t((sum[from + size_t(wide) * 2] - sum[from]) / float(wide) + 0.5f);
          }
      }
    }
  return t;
}

float tire_blur(float turns) {
  constexpr float LAST = float(TireTexture::BLURS - 1), FIRST = 1.0f / float(1 << (TireTexture::BLURS - 1));  // of level 1
  turns = std::abs(turns);
  if (turns < FIRST) return turns / FIRST;
  return std::min(1 + std::log2(turns / FIRST), LAST);
}

}  // namespace game
