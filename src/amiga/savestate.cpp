// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Savestates: everything that determines how the machine goes on, except for
// the contents of the disk (see machine.hpp). Taken between two frames.
#include "amiga/machine.hpp"
#include "amiga/state.hpp"

namespace amiga {

namespace {
constexpr uint32_t VERSION = 1;  // increase when anything below changes
}

void Cia::serialize(State& s) {
  for (Timer& t : timer_) s(t.latch, t.count, t.cr);
  s(sdr, icr_, mask_, ddr_, tod_, tod_latch_, alarm_, tod_latched_, tod_stopped_);
}

void Floppy::serialize(State& s) {
  s(cylinder_, side_, pos_, motor_, selected_, changed_, prb_);
  if (!s.reading()) return;
  mfm_track_ = -1;
  if (cylinder_ < 0 || cylinder_ >= CYLINDERS || side_ < 0 || side_ > 1 || pos_ >= size_t(TRACK_WORDS)) s.fail();
}

void Machine::serialize(State& s) {
  uint32_t version = VERSION;
  bool pal = config_.video == Video::PAL;
  int speed = config_.cpu_speed;
  s(version, pal, speed);
  if (version != VERSION || speed < 1 || speed > MAX_CPU_SPEED) { s.fail(); return; }
  if (s.reading()) {
    set_video(pal ? Video::PAL : Video::NTSC);
    config_.cpu_speed = speed;
  }

  s(cpu.d, cpu.a, cpu.osp, cpu.pc, cpu.s, cpu.t, cpu.imask, cpu.fx, cpu.fn, cpu.fz, cpu.fv, cpu.fc);
  s(cpu.stopped, cpu.cycles, cpu.op_pc);
  s.bytes(chip_.data(), chip_.size());
  floppy.serialize(s);
  for (Cia& c : cia_) c.serialize(s);

  s(line_start_, vpos_, irq_level_, blit_done_, blit_busy_);
  s(regs_, dmacon_, intena_, intreq_, adkcon_, color_);
  s(cia_pra_, cia_prb_, eclock_, keys_, key_waiting_, key_delay_);
  s(dsk_pt_, dsk_len_, dsk_byte_, dsk_remaining_, dsk_active_, dsk_write_, dsk_synced_, dsk_out_, dsk_words_);
  s(cop_pc_, cop_ir1_, cop_ir2_, cop_waiting_, cop_done_, cop_h_, bpl_pt_);
  for (Sprite& p : sprite_) s(p.pt, p.pos, p.ctl, p.data, p.armed);
  s(blt_pt_, blt_dat_, blt_zero_);
  for (AudioChannel& a : aud_) s(a.lc, a.pt, a.len, a.per, a.vol, a.remaining, a.low_byte, a.sample, a.active, a.left);
  s(audio_frac_, rc_, led_, mouse_x_, mouse_y_);
  if (vpos_ < 0 || vpos_ >= lines_) s.fail();
}

std::vector<uint8_t> Machine::save_state() {
  State s;
  serialize(s);
  return s.take();
}

bool Machine::load_state(std::vector<uint8_t> data) {
  std::vector<uint8_t> before = save_state();
  const int speed = config_.cpu_speed;
  State s(std::move(data));
  serialize(s);
  const bool ok = s.complete();
  if (!ok) {
    State undo(std::move(before));
    serialize(undo);
  }
  set_cpu_speed(speed);
  audio_.clear();
  color_writes_.clear();
  in_line_ = false;
  return ok;
}

// The clock counts CPU cycles, so that everything measured in it is rescaled.
void Machine::set_cpu_speed(int speed) {
  speed = std::clamp(speed, 1, MAX_CPU_SPEED);
  const int old = config_.cpu_speed;
  if (speed == old) return;
  const int64_t into_line = cpu.cycles - line_start_, blit_left = blit_done_ - cpu.cycles;
  line_start_ = line_start_ / old * speed;
  cpu.cycles = line_start_ + into_line * speed / old;
  blit_done_ = cpu.cycles + blit_left * speed / old;
  config_.cpu_speed = speed;
}

}  // namespace amiga
