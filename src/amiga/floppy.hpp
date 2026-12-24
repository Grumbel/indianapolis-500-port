// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// A 3.5" DD drive (DF0:) with an ADF image: head position, motor and the raw
// MFM bit stream that the game's trackloader reads through disk DMA.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace amiga {

class State;

constexpr size_t ADF_SIZE = 901120;

// Reads an ADF, or the first *.adf inside a ZIP archive. Empty on failure,
// with the reason in `error`.
std::vector<uint8_t> load_disk_image(const std::string& path, std::string& error);

class Floppy {
public:
  static constexpr int CYLINDERS = 80, SECTORS = 11, SECTOR_SIZE = 512;
  static constexpr int TRACK_WORDS = 6250;  // 300 rpm at 2 us per bit cell

  void insert(std::vector<uint8_t> image);
  const std::vector<uint8_t>& image() const { return image_; }

  // CIA-B port B outputs (active low motor, select, side, dir, step).
  void control(uint8_t prb);
  // CIA-A port A inputs /CHNG /WPRO /TK0 /RDY (bits 2..5).
  uint8_t status() const;

  bool spinning() const { return motor_; }
  // Next word passing under the head; `index` is set at the index hole.
  uint16_t read_word(bool& index);
  // Store the sectors contained in raw MFM data written at the current track.
  // Returns the number of sectors written.
  int write_track(const std::vector<uint16_t>& raw);

  // Mechanics only, not the disk.
  void serialize(State& state);

  int track() const { return cylinder_ * 2 + side_; }
  uint64_t writes = 0;  // sectors written since the image was inserted

private:
  void encode();

  std::vector<uint8_t> image_;
  std::vector<uint16_t> mfm_;
  int mfm_track_ = -1;
  int cylinder_ = 0, side_ = 0;
  size_t pos_ = 0;
  bool motor_ = false, selected_ = false, changed_ = false;
  uint8_t prb_ = 0xFF;
};

}  // namespace amiga
