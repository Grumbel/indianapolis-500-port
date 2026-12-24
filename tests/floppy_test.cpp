// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// The MFM track encoder and decoder must be inverse to each other.
#include "amiga/floppy.hpp"

#include <cstdio>

int main() {
  std::vector<uint8_t> image(amiga::ADF_SIZE);
  uint32_t x = 1;
  for (auto& b : image) { x = x * 1103515245 + 12345; b = uint8_t(x >> 16); }
  amiga::Floppy src, dst;
  src.insert(image);
  dst.insert(std::vector<uint8_t>(amiga::ADF_SIZE));
  auto both = [&](uint8_t prb) { src.control(prb); dst.control(prb); };
  both(0x7F);
  both(0x75);  // select, motor on, towards the centre
  for (int cyl = 0; cyl < amiga::Floppy::CYLINDERS; ++cyl) {
    for (int side = 0; side < 2; ++side) {
      both(uint8_t(side ? 0x71 : 0x75));
      std::vector<uint16_t> raw;
      bool index = false;
      while (!index) raw.push_back(src.read_word(index));
      for (size_t i = 0; i + 1 < raw.size(); ++i) {
        uint32_t w = uint32_t(raw[i]) << 16 | raw[i + 1];
        if (w & (w >> 1)) { printf("adjacent MFM ones on track %d\n", src.track()); return 1; }
      }
      if (int n = dst.write_track(raw); n != 11) { printf("track %d: %d sectors\n", dst.track(), n); return 1; }
    }
    both(0x74);
    both(0x75);
  }
  if (dst.image() != image) { printf("decoded image differs\n"); return 1; }
  if (!(src.status() & 0x10)) { printf("track 0 reported at the last cylinder\n"); return 1; }
  return 0;
}
