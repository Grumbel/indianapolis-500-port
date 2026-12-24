// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Savestate files: a header with the time and a small picture, then the
// compressed state of the machine.
#pragma once

#include "amiga/machine.hpp"

#include <zlib.h>

#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

struct StateHeader {
  static constexpr int W = 160, H = 100;
  char magic[8] = {'I', 'N', 'D', 'Y', '5', '0', '0', 'S'};
  uint32_t version = 1, disk = 0;  // checksum of the original disk
  int64_t time = 0;
  uint32_t size = 0, crc = 0;      // of the uncompressed state
  uint32_t picture[W * H] = {};    // XRGB
};

// Returns an error message, or an empty string.
inline std::string write_state(const std::filesystem::path& path, amiga::Machine& machine, uint32_t disk) {
  StateHeader h;
  std::vector<uint8_t> raw = machine.save_state();
  h.disk = disk;
  h.time = int64_t(std::time(nullptr));
  h.size = uint32_t(raw.size());
  h.crc = uint32_t(crc32(0, raw.data(), uInt(raw.size())));
  const std::vector<uint32_t>& fb = machine.framebuffer();
  for (int y = 0; y < h.H; ++y)
    for (int x = 0; x < h.W; ++x) h.picture[y * h.W + x] = fb[size_t(y * 2 * amiga::FB_W + x * 4)] & 0xFFFFFF;
  uLongf n = compressBound(uLong(raw.size()));
  std::vector<uint8_t> packed(n);
  if (compress2(packed.data(), &n, raw.data(), uLong(raw.size()), 6) != Z_OK) return "cannot compress the state";
  std::error_code ec;
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
  std::filesystem::path tmp = path;
  tmp += ".tmp";
  std::ofstream out(tmp, std::ios::binary);
  out.write(reinterpret_cast<const char*>(&h), sizeof h);
  out.write(reinterpret_cast<const char*>(packed.data()), std::streamsize(n));
  out.close();
  if (out) std::filesystem::rename(tmp, path, ec);
  return !out || ec ? "cannot write " + path.string() : "";
}

inline bool read_state_header(std::istream& in, StateHeader& h) {
  const StateHeader expected;
  return in.read(reinterpret_cast<char*>(&h), sizeof h) && !std::memcmp(h.magic, expected.magic, sizeof h.magic) &&
         h.version == expected.version;
}

inline std::string read_state(const std::filesystem::path& path, amiga::Machine& machine, uint32_t disk) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return "cannot read " + path.string();
  StateHeader h;
  if (!read_state_header(in, h) || h.size > (16u << 20)) return "not a savestate of this version";
  if (h.disk != disk) return "the savestate belongs to another disk";
  std::vector<uint8_t> packed((std::istreambuf_iterator<char>(in)), {}), raw(h.size);
  uLongf n = h.size;
  if (uncompress(raw.data(), &n, packed.data(), uLong(packed.size())) != Z_OK || n != h.size ||
      crc32(0, raw.data(), uInt(n)) != h.crc || !machine.load_state(std::move(raw)))
    return "the savestate is damaged";
  return "";
}
