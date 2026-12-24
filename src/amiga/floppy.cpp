// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "amiga/floppy.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <zlib.h>

namespace amiga {

namespace {

constexpr uint32_t MFM_MASK = 0x55555555;
constexpr uint16_t SYNC = 0x4489;

uint32_t le(const std::vector<uint8_t>& b, size_t at, int n) {
  uint32_t v = 0;
  for (int i = 0; i < n; ++i) v |= uint32_t(b[at + size_t(i)]) << (8 * i);
  return v;
}

// First *.adf member of a ZIP archive.
std::vector<uint8_t> unzip_adf(const std::vector<uint8_t>& z, std::string& error) {
  if (z.size() < 22) { error = "truncated ZIP file"; return {}; }
  size_t eocd = z.size() - 22;
  while (le(z, eocd, 4) != 0x06054B50) {
    if (eocd == 0) { error = "ZIP file without a directory"; return {}; }
    --eocd;
  }
  size_t count = le(z, eocd + 10, 2), at = le(z, eocd + 16, 4);
  for (size_t i = 0; i < count && at + 46 <= z.size(); ++i) {
    if (le(z, at, 4) != 0x02014B50) break;
    uint32_t method = le(z, at + 10, 2), csize = le(z, at + 20, 4), size = le(z, at + 24, 4);
    size_t nlen = le(z, at + 28, 2), skip = nlen + le(z, at + 30, 2) + le(z, at + 32, 2);
    size_t local = le(z, at + 42, 4);
    if (at + 46 + nlen > z.size()) break;
    std::string name(z.begin() + long(at + 46), z.begin() + long(at + 46 + nlen));
    at += 46 + skip;
    std::string ext = name.size() >= 4 ? name.substr(name.size() - 4) : "";
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(tolower(c)); });
    if (ext != ".adf" || size != ADF_SIZE) continue;
    if (local + 30 > z.size()) break;
    size_t data = local + 30 + le(z, local + 26, 2) + le(z, local + 28, 2);
    if (data > z.size() || csize > z.size() - data) break;
    std::vector<uint8_t> out(size);
    if (method == 0 && csize == size) {
      std::copy_n(z.begin() + long(data), size, out.begin());
      return out;
    }
    if (method != 8) { error = "unsupported ZIP compression"; return {}; }
    z_stream s{};
    if (inflateInit2(&s, -MAX_WBITS) != Z_OK) { error = "zlib failure"; return {}; }
    s.next_in = const_cast<Bytef*>(z.data() + data);
    s.avail_in = csize;
    s.next_out = out.data();
    s.avail_out = size;
    int r = inflate(&s, Z_FINISH);
    inflateEnd(&s);
    if (r != Z_STREAM_END || s.total_out != size) { error = "corrupt ZIP file"; return {}; }
    return out;
  }
  error = "no 880 KB .adf disk image inside the ZIP file";
  return {};
}

}  // namespace

std::vector<uint8_t> load_disk_image(const std::string& path, std::string& error) {
  std::ifstream in(path, std::ios::binary);
  if (!in) { error = "cannot open file"; return {}; }
  std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)), {});
  if (b.size() >= 4 && std::memcmp(b.data(), "PK\3\4", 4) == 0) return unzip_adf(b, error);
  if (b.size() != ADF_SIZE) { error = "not an 880 KB ADF disk image"; return {}; }
  return b;
}

void Floppy::insert(std::vector<uint8_t> image) {
  image_ = std::move(image);
  mfm_track_ = -1;
  changed_ = false;
  writes = 0;
}

void Floppy::control(uint8_t prb) {
  uint8_t old = prb_;
  prb_ = prb;
  bool was_selected = selected_;
  selected_ = !(prb & 0x08);
  side_ = (prb & 0x04) ? 0 : 1;
  if (!selected_) return;
  if (!was_selected) motor_ = !(prb & 0x80);  // latched by the select edge
  if ((old & 1) && !(prb & 1)) {
    cylinder_ = std::clamp(cylinder_ + ((prb & 2) ? -1 : 1), 0, CYLINDERS - 1);
    changed_ = image_.empty();
  }
}

uint8_t Floppy::status() const {
  uint8_t v = 0x3C;
  if (!selected_) return v;
  if (changed_ || image_.empty()) v &= uint8_t(~0x04);
  if (cylinder_ == 0) v &= uint8_t(~0x10);
  if (motor_ && !image_.empty()) v &= uint8_t(~0x20);
  return v;
}

// Standard AmigaDOS track: 11 sectors with odd/even split MFM longwords.
void Floppy::encode() {
  mfm_track_ = track();
  mfm_.clear();
  auto put_raw = [&](uint16_t w) { mfm_.push_back(w); };
  // Data bits are given in the 0x5555 positions; insert the clock bits.
  auto put = [&](uint32_t bits) {
    uint32_t prev = mfm_.empty() ? 0 : mfm_.back() & 1u;
    uint32_t left = (bits >> 1) | (prev << 31);
    uint32_t v = bits | (~(left | (bits << 1)) & 0xAAAAAAAAu);
    put_raw(uint16_t(v >> 16));
    put_raw(uint16_t(v));
  };
  const uint8_t* src = image_.data() + size_t(mfm_track_) * SECTORS * SECTOR_SIZE;
  for (int s = 0; s < SECTORS; ++s, src += SECTOR_SIZE) {
    put(0);
    put_raw(SYNC);
    put_raw(SYNC);
    uint32_t info = 0xFF000000u | uint32_t(mfm_track_) << 16 | uint32_t(s) << 8 | uint32_t(SECTORS - s);
    uint32_t sum = 0;
    auto put_sum = [&](uint32_t v) { sum ^= v & MFM_MASK; put(v & MFM_MASK); };
    put_sum(info >> 1);
    put_sum(info);
    for (int i = 0; i < 8; ++i) put_sum(0);  // sector label
    put(0);
    put(sum);
    uint32_t odd[128], even[128];
    sum = 0;
    for (int i = 0; i < 128; ++i) {
      uint32_t v = uint32_t(src[i * 4]) << 24 | uint32_t(src[i * 4 + 1]) << 16 |
                   uint32_t(src[i * 4 + 2]) << 8 | src[i * 4 + 3];
      odd[i] = (v >> 1) & MFM_MASK;
      even[i] = v & MFM_MASK;
      sum ^= odd[i] ^ even[i];
    }
    put(0);
    put(sum);
    for (uint32_t v : odd) put(v);
    for (uint32_t v : even) put(v);
  }
  while (mfm_.size() < TRACK_WORDS) put(0);
}

uint16_t Floppy::read_word(bool& index) {
  index = false;
  if (image_.empty()) return 0;
  if (mfm_track_ != track()) encode();
  uint16_t w = mfm_[pos_];
  if (++pos_ >= mfm_.size()) {
    pos_ = 0;
    index = true;
  }
  return w;
}

int Floppy::write_track(const std::vector<uint16_t>& raw) {
  int written = 0;
  auto lng = [&](size_t at) { return (uint32_t(raw[at]) << 16 | raw[at + 1]) & MFM_MASK; };
  constexpr size_t SECTOR_WORDS = 4 + 16 + 4 + 4 + 512;  // info, label, two sums, data
  // Software may write a track at any bit offset, so a sync mark is only
  // accepted word-aligned, as this drive's own stream always is.
  for (size_t i = 0; i + 1 + SECTOR_WORDS <= raw.size(); ++i) {
    if (raw[i] != SYNC || raw[i + 1] == SYNC) continue;
    size_t at = i + 1;
    uint32_t info = lng(at) << 1 | lng(at + 2);
    uint32_t sum = 0;
    for (size_t k = 0; k < 20; k += 2) sum ^= lng(at + k);
    int trk = int(info >> 16 & 0xFF), sec = int(info >> 8 & 0xFF);
    if ((info >> 24) != 0xFF || trk != track() || sec >= SECTORS) continue;
    if (sum != (lng(at + 20) << 1 | lng(at + 22))) continue;
    size_t data = at + 28;
    sum = 0;
    for (size_t k = 0; k < 512; k += 2) sum ^= lng(data + k);
    if (sum != (lng(at + 24) << 1 | lng(at + 26))) continue;
    uint8_t* dst = image_.data() + size_t(trk * SECTORS + sec) * SECTOR_SIZE;
    for (size_t k = 0; k < 128; ++k) {
      uint32_t v = lng(data + k * 2) << 1 | lng(data + 256 + k * 2);
      for (int b = 0; b < 4; ++b) dst[k * 4 + size_t(b)] = uint8_t(v >> (24 - 8 * b));
    }
    ++written;
  }
  if (written) mfm_track_ = -1;
  writes += uint64_t(written);
  return written;
}

}  // namespace amiga
