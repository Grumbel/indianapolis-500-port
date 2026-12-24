// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Paula sound: four DMA channels, resampled to the host rate by averaging,
// followed by the A500's output filters.
#include "amiga/machine.hpp"

#include <algorithm>
#include <cmath>

namespace amiga {

void Machine::audio_start(int ch) {
  AudioChannel& a = aud_[ch];
  a.active = true;
  a.pt = a.lc;
  a.remaining = a.len ? a.len : 0x10000;
  a.low_byte = 0;
  a.left = 0;
  raise(uint16_t(INT_AUD0 << ch));  // location and length may be rewritten now
}

void Machine::audio_line() {
  const int rate = host_ ? host_->audio_rate() : 48000;
  const double clocks = clock_hz_ / 2 / rate;  // colour clocks per output sample
  const double pi = 3.14159265358979;
  const double rc_k = 1 - std::exp(-2 * pi * 4400 / rate);
  const double led_k = 1 - std::exp(-2 * pi * 4900 / rate);  // two poles: -3 dB near 3.2 kHz
  const bool led = !(cia_pra_[0] & 2);

  audio_frac_ += line_clocks_ * double(rate) / clock_hz_;
  for (; audio_frac_ >= 1; audio_frac_ -= 1) {
    double mix[2] = {};
    for (int ch = 0; ch < 4; ++ch) {
      AudioChannel& a = aud_[ch];
      double sum = 0, todo = clocks;
      if (!a.active) {
        sum = a.sample * todo;
      } else {
        while (a.left < todo) {
          sum += a.sample * a.left;
          todo -= a.left;
          uint16_t w = read16(a.pt);
          a.sample = int8_t(a.low_byte ? w & 0xFF : w >> 8);
          a.left = a.per < 124 ? 124 : a.per;
          a.low_byte ^= 1;
          if (a.low_byte) continue;
          a.pt += 2;
          if (--a.remaining == 0) {
            a.pt = a.lc;
            a.remaining = a.len ? a.len : 0x10000;
            raise(uint16_t(INT_AUD0 << ch));
          }
        }
        sum += a.sample * todo;
        a.left -= todo;
      }
      mix[ch == 1 || ch == 2] += sum / clocks * a.vol;
    }
    for (int side = 0; side < 2; ++side) {
      double v = rc_[side] += rc_k * (mix[side] - rc_[side]);
      double* f = led_[side];
      f[0] += led_k * (v - f[0]);
      f[1] += led_k * (f[0] - f[1]);
      if (led) v = f[1];
      audio_.push_back(int16_t(std::clamp(v * 2, -32768.0, 32767.0)));
    }
  }
}

}  // namespace amiga
