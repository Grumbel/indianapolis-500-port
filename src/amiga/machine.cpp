// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Boot, scheduling, interrupts, the bus and the register file.
#if defined(_WIN32)
// clock_gettime is declared by winpthreads. This port links mcfgthread, and
// -std=c++20 does not include that header. libstdc++ defines NOMINMAX itself
// once a C++ header is included, so this has to come first.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
#include "amiga/machine.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#if !defined(_WIN32)
#include <ctime>
#endif

namespace amiga {

namespace {
constexpr uint32_t CHIP_SIZE = 0x100000;
constexpr uint32_t CUSTOM = 0xDFF000;
constexpr uint32_t EXEC_BASE = 0x4000;   // stub exec.library, only used by the boot block
constexpr uint32_t BOOT_ADDR = 0x70000;  // boot block (position independent)
constexpr uint32_t BOOT_STACK = 0x6F000;
constexpr uint32_t BOOT_IOREQ = 0x6F800;  // the trackdisk.device request passed to the boot block
constexpr uint32_t CHIP_FREE = CHIP_SIZE - 0x10000;  // reported by AvailMem
constexpr int EXEC_VECTORS = 105;
constexpr uint16_t EXEC_TRAP = 0xA000;

uint64_t mono_ns() {
#if defined(_WIN32)
  static const uint64_t freq = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return uint64_t(f.QuadPart);
  }();
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  const uint64_t ticks = uint64_t(now.QuadPart);
  return ticks / freq * 1000000000ull + ticks % freq * 1000000000ull / freq;
#else
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
#endif
}
}  // namespace

Machine::Machine(const Config& config)
    : config_(config), chip_(CHIP_SIZE), fb_(size_t(FB_W) * FB_H) {
  ram = chip_.data();
  ram_size = CHIP_SIZE;
  set_video(config.video);
  config_.cpu_speed = std::clamp(config.cpu_speed, 1, MAX_CPU_SPEED);
  config_.disk_speed = std::clamp(config.disk_speed, 1, 100);
  cpu.bus = this;
  cpu.line_a = [this](m68k::Cpu&, uint16_t op) { return op == EXEC_TRAP && exec_call(); };
  cpu.fatal = [this](m68k::Cpu& c, int vector) {
    fprintf(stderr, "machine: unhandled exception %d at pc=%06x (instruction at %06x)\n", vector, c.pc, c.op_pc);
    for (int i = 0; i < 8; ++i) fprintf(stderr, "  d%d=%08x a%d=%08x\n", i, c.d[i], i, c.a[i]);
    halted_ = true;
  };
}

void Machine::set_video(Video video) {
  const bool pal = video == Video::PAL;
  config_.video = video;
  clock_hz_ = pal ? 7093790.0 : 7159090.0;
  line_clocks_ = pal ? 454 : 455;
  lines_ = pal ? 313 : 263;
}

void Machine::log(const char* fmt, ...) {
  if (!config_.verbose) return;
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "[%6llu %3d] ", (unsigned long long)frame_count_, vpos_);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
}

bool Machine::boot(std::vector<uint8_t> disk) {
  if (disk.size() != ADF_SIZE || std::memcmp(disk.data(), "DOS", 3) != 0) return false;
  std::copy_n(disk.begin(), 1024, chip_.begin() + BOOT_ADDR);
  floppy.insert(std::move(disk));
  write32(4, EXEC_BASE);
  for (uint32_t i = 1; i <= EXEC_VECTORS; ++i) {
    write16(EXEC_BASE - i * 6, EXEC_TRAP);
    write16(EXEC_BASE - i * 6 + 2, 0x4E75);  // rts
  }
  cpu.a[6] = EXEC_BASE;
  cpu.a[1] = BOOT_IOREQ;
  cpu.a[7] = BOOT_STACK;
  cpu.osp = BOOT_STACK - 0x1000;
  cpu.set_sr(0);  // user mode, interrupts enabled
  cpu.pc = BOOT_ADDR + 12;
  return true;
}

// The few calls boot blocks make before they take over the machine.
bool Machine::exec_call() {
  int offset = int(EXEC_BASE) - int(cpu.op_pc);
  switch (offset) {
    case 216:  // AvailMem(requirements:d1)
      cpu.d[0] = (cpu.d[1] & 4) ? 0 : CHIP_FREE;
      return true;
    case 198:  // AllocMem(size:d0, requirements:d1); only asked for fast RAM
      cpu.d[0] = 0;
      return true;
    case 456: {  // DoIO(ioRequest:a1) on the trackdisk.device unit booted from
      uint16_t command = read16(cpu.a[1] + 28) & 0x7FFF;
      uint32_t length = read32(cpu.a[1] + 36), data = read32(cpu.a[1] + 40), offset = read32(cpu.a[1] + 44);
      cpu.d[0] = 0;
      if (command == 2) {  // CMD_READ
        const std::vector<uint8_t>& disk = floppy.image();
        if (offset > disk.size() || length > disk.size() - offset || data > CHIP_SIZE || length > CHIP_SIZE - data) {
          cpu.d[0] = uint32_t(-1);
        } else {
          std::copy_n(disk.begin() + long(offset), length, chip_.begin() + data);
          write32(cpu.a[1] + 32, length);
        }
      }
      write8(cpu.a[1] + 31, uint8_t(cpu.d[0]));
      return true;
    }
    case 120: case 126: case 132: case 138:  // Disable Enable Forbid Permit
      return true;
  }
  fprintf(stderr, "machine: the boot block needs exec.library call -%d, which is not supported\n", offset);
  halted_ = true;
  return true;
}

// ---- scheduling ----------------------------------------------------------

void Machine::sync_cias() {
  int64_t target = cpu.cycles / (10 * config_.cpu_speed);
  int64_t ticks = target - eclock_;
  if (ticks <= 0) return;
  eclock_ = target;
  cia_[0].advance(ticks);
  cia_[1].advance(ticks);
  if (cia_[0].irq()) intreq_ |= INT_PORTS;
  if (cia_[1].irq()) intreq_ |= INT_EXTER;
  update_irq();
}

void Machine::raise(uint16_t bit) {
  intreq_ |= bit;
  update_irq();
}

void Machine::update_irq() {
  // The CIA interrupt lines are level triggered.
  if (cia_[0].irq()) intreq_ |= INT_PORTS;
  if (cia_[1].irq()) intreq_ |= INT_EXTER;
  uint16_t pending = (intena_ & INT_INTEN) ? uint16_t(intena_ & intreq_ & 0x3FFF) : uint16_t(0);
  irq_level_ = pending & 0x2000 ? 6 : pending & 0x1800 ? 5 : pending & 0x0780 ? 4
             : pending & 0x0070 ? 3 : pending & 0x0008 ? 2 : pending & 0x0007 ? 1 : 0;
}

void Machine::finish_blit() {
  blit_busy_ = false;
  raise(INT_BLIT);
}

void Machine::zone_begin(uint64_t& bucket) {
  if (!host_time_on_) return;
  uint64_t n = mono_ns();
  if (zone_depth_) *zone_stack_[zone_depth_ - 1] += n - zone_mark_;
  zone_stack_[zone_depth_++] = &bucket;
  zone_mark_ = n;
}

void Machine::zone_end() {
  if (!host_time_on_) return;
  uint64_t n = mono_ns();
  *zone_stack_[--zone_depth_] += n - zone_mark_;
  zone_mark_ = n;
}

void Machine::run_line() {
  int64_t end = line_start_ + int64_t(line_clocks_) * config_.cpu_speed;
  zone_begin(host_time_.cpu);
  while (cpu.cycles < end && !halted_) {
    if (blit_busy_ && cpu.cycles >= blit_done_) finish_blit();
    if (irq_level_ > cpu.imask) cpu.interrupt(irq_level_);
    if (cpu.stopped) {
      cpu.cycles = blit_busy_ ? std::clamp(blit_done_, cpu.cycles + 4, end) : end;
      continue;
    }
    if (cpu.pc / 2 < hooks_.size() && hooks_[cpu.pc / 2]) [[unlikely]] {
      const uint8_t who = hooks_[cpu.pc / 2];
      zone_begin(host_time_.hooks);
      for (size_t i = 0; i < observers_.size(); ++i)
        if (who & (1 << i)) observers_[i]->execute(*this, cpu.pc);
      zone_end();
    }
    if (profile) [[unlikely]] {
      step_profiled();
      continue;
    }
    const uint32_t loop_pc = cpu.pc;
    if (!(cpu.sr() & 0x8000) && !(loop_pc & 1) && loop_pc + 10 <= ram_size) {
      const uint16_t op = uint16_t(ram[loop_pc] << 8 | ram[loop_pc + 1]);
      if ((op & 0xF1FF) == 0x3039 || op == 0x0839) [[unlikely]] {
        const bool is_move = (op & 0xF1FF) == 0x3039;
        const uint32_t br_off = is_move ? 6u : 8u;
        const uint16_t br = uint16_t(ram[loop_pc + br_off] << 8 | ram[loop_pc + br_off + 1]);
        const bool valid_br = is_move ? (br == 0x67F8 || br == 0x66F8) : (br == 0x66F6 || br == 0x67F6);
        const uint32_t addr_off = is_move ? 2u : 4u;
        const uint32_t addr = (uint32_t(ram[loop_pc + addr_off]) << 24 | uint32_t(ram[loop_pc + addr_off + 1]) << 16 |
                               uint32_t(ram[loop_pc + addr_off + 2]) << 8 | uint32_t(ram[loop_pc + addr_off + 3])) & 0xFFFFFFu;
        const bool is_ram = addr + (is_move ? 1u : 0u) < ram_size && (!is_move || !(addr & 1));
        const bool is_blit_wait = !is_move && addr == 0xDFF002u && br == 0x66F6 &&
                                  (ram[loop_pc + 3] & 7) == 6 && blit_busy_;
        const size_t br_idx = (loop_pc + br_off) / 2;
        if (valid_br && (is_ram || is_blit_wait) && (br_idx >= hooks_.size() || !hooks_[br_idx])) {
          const int64_t t0 = cpu.cycles;
          const int64_t stop = blit_busy_ ? std::min(end, blit_done_) : end;
          cpu.step();
          if (cpu.pc == loop_pc + br_off && cpu.cycles < stop && !halted_ && !cpu.stopped && irq_level_ <= cpu.imask) {
            cpu.step();
            const int64_t iter = cpu.cycles - t0;
            if (cpu.pc == loop_pc && iter > 0 && cpu.cycles + iter < stop && !halted_ && !cpu.stopped && irq_level_ <= cpu.imask) {
              const int64_t skips = (stop - 1 - cpu.cycles) / iter;
              cpu.cycles += skips * iter;
            }
          }
          continue;
        }
      }
    }
    cpu.step();
  }
  zone_end();
  zone_begin(host_time_.display);
  render_line();
  zone_end();
  zone_begin(host_time_.audio);
  audio_line();
  zone_end();
  zone_begin(host_time_.disk);
  disk_line();
  zone_end();
  zone_begin(host_time_.rest);
  keyboard_line();
  cia_[1].tod_tick();  // horizontal sync
  line_start_ = end;
  if (++vpos_ >= lines_) {
    vpos_ = 0;
    cia_[0].tod_tick();  // vertical sync
    copper_restart(uint32_t(reg(0x080) & 0x1F) << 16 | (reg(0x082) & 0xFFFE));
    raise(INT_VERTB);
    frame_done_ = true;
  }
  sync_cias();
  zone_end();
}

void Machine::run_frame() {
  frame_done_ = false;
  while (!frame_done_ && !halted_) run_line();
  ++frame_count_;
  if (host_) host_->frame(fb_.data(), audio_.data(), audio_.size() / 2);
  audio_.clear();
}

void Machine::step_profiled() {
  uint32_t pc = cpu.pc, sp = cpu.a[7];
  uint16_t op = read16(pc);
  if (pc / 2 < profile->count.size()) ++profile->count[pc / 2];
  cpu.step();
  bool call = (op & 0xFF00) == 0x6100 || (op & 0xFFC0) == 0x4E80;
  if (call && cpu.a[7] == sp - 4) ++profile->calls[{pc, cpu.pc}];
}

bool Machine::write_profile(const std::string& path) const {
  FILE* f = fopen(path.c_str(), "w");
  if (!f) return false;
  for (size_t i = 0; i < profile->count.size(); ++i)
    if (profile->count[i]) fprintf(f, "x %06zx %u\n", i * 2, profile->count[i]);
  for (auto& [c, n] : profile->calls) fprintf(f, "c %06x %06x %u\n", c.first, c.second, n);
  for (auto& [pc, b] : profile->blits) fprintf(f, "b %06x %u %llu\n", pc, b.first, (unsigned long long)b.second);
  return fclose(f) == 0;
}

// ---- bus -----------------------------------------------------------------

void Machine::watched_write(uint32_t addr, int bytes) {
  if (blitting_) return;
  for (Observer* o : observers_) {
    if (bytes == 1) o->memory_write(addr & ~1u, (addr & 1) ? 0x00FF : 0xFF00);
    else for (int i = 0; i < bytes; i += 2) o->memory_write(addr + uint32_t(i), 0xFFFF);
  }
}

uint8_t Machine::io_read8(uint32_t addr) {
  if ((addr & 0xFFF000) == CUSTOM) {
    uint16_t v = custom_read(addr & 0x1FE);
    return (addr & 1) ? uint8_t(v) : uint8_t(v >> 8);
  }
  if ((addr & 0xFFF001) == 0xBFE001) return cia_read(0, (addr >> 8) & 15);
  if ((addr & 0xFFF001) == 0xBFD000) return cia_read(1, (addr >> 8) & 15);
  return 0xFF;
}

uint16_t Machine::io_read16(uint32_t addr) {
  if ((addr & 0xFFF000) == CUSTOM) return custom_read(addr & 0x1FE);
  return uint16_t(io_read8(addr) << 8 | io_read8(addr + 1));
}

void Machine::io_write8(uint32_t addr, uint8_t v) {
  if ((addr & 0xFFF000) == CUSTOM) custom_write(addr & 0x1FE, uint16_t(v << 8 | v));
  else if ((addr & 0xFFF001) == 0xBFE001) cia_write(0, (addr >> 8) & 15, v);
  else if ((addr & 0xFFF001) == 0xBFD000) cia_write(1, (addr >> 8) & 15, v);
}

void Machine::io_write16(uint32_t addr, uint16_t v) {
  if ((addr & 0xFFF000) == CUSTOM) { custom_write(addr & 0x1FE, v); return; }
  io_write8(addr, uint8_t(v >> 8));
  io_write8(addr + 1, uint8_t(v));
}

uint8_t Machine::cia_read(int cia, int r) {
  sync_cias();
  if (cia == 0 && r == 0) {
    uint8_t v = uint8_t(floppy.status() | (cia_pra_[0] & 0x03));
    if (!mouse_btn_[0]) v |= 0x40;
    if (!joy_fire_) v |= 0x80;
    return v;
  }
  if (r == 0) return 0xFF;
  if (r == 1) return cia == 0 ? 0xFF : cia_prb_[1];
  return cia_[cia].read(r);
}

void Machine::cia_write(int cia, int r, uint8_t v) {
  sync_cias();
  if (r == 0) { cia_pra_[cia] = v; return; }
  if (r == 1) {
    cia_prb_[cia] = v;
    if (cia == 1) {
      int track = floppy.track();
      floppy.control(v);
      if (floppy.track() != track) log("disk: track %d\n", floppy.track());
    }
    return;
  }
  uint8_t old = cia_[cia].cra();
  cia_[cia].write(r, v);
  // Keyboard handshake: the serial port is switched to output and back.
  if (cia == 0 && r == 0xE && (old & 0x40) && !(v & 0x40) && key_waiting_) {
    key_waiting_ = false;
    key_delay_ = 16;  // about 1 ms to shift in the next code
  }
  update_irq();
}

// ---- custom registers ----------------------------------------------------

uint16_t Machine::custom_read(uint32_t r) {
  switch (r) {
    case 0x002:  // DMACONR
      if (blit_busy_ && cpu.cycles >= blit_done_) finish_blit();
      return uint16_t((dmacon_ & 0x07FF) | (blt_zero_ ? 0x2000 : 0) | (blit_busy_ ? 0x4000 : 0));
    case 0x004:  // VPOSR
      return uint16_t(0x8000 | (config_.video == Video::PAL ? 0 : 0x1000) | ((vpos_ >> 8) & 1));
    case 0x006: {  // VHPOSR
      int64_t h = (cpu.cycles - line_start_) / (2 * config_.cpu_speed);
      return uint16_t((vpos_ & 0xFF) << 8 | std::clamp<int64_t>(h, 0, 0xE2));
    }
    case 0x00A: return uint16_t((mouse_y_ & 0xFF) << 8 | (mouse_x_ & 0xFF));
    case 0x00C: {  // JOY1DAT
      uint16_t v = 0;
      if (joy_right_) v |= 0x0002;
      if (joy_left_) v |= 0x0200;
      if (joy_right_ != joy_down_) v |= 0x0001;
      if (joy_left_ != joy_up_) v |= 0x0100;
      return v;
    }
    case 0x010: return adkcon_;
    case 0x016: return uint16_t(mouse_btn_[1] ? 0xFB00 : 0xFF00);  // POTGOR
    case 0x018: return 0x3800;  // SERDATR: transmitter empty, line idle
    case 0x01A: {               // DSKBYTR
      uint16_t v = uint16_t(dsk_byte_ | (dma(DMA_DISK) && dsk_active_ ? 0x4000 : 0));
      if (dsk_write_) v |= 0x2000;
      return v;
    }
    case 0x01C: return intena_;
    case 0x01E: return intreq_;
  }
  return 0xFFFF;
}

void Machine::custom_write(uint32_t r, uint16_t v) {
  if (config_.verbose && (r == 0x08E || r == 0x090 || r == 0x100) && regs_[r >> 1] != v)
    log("display: %s %04x\n", r == 0x08E ? "DIWSTRT" : r == 0x090 ? "DIWSTOP" : "BPLCON0", v);
  regs_[r >> 1] = v;
  auto setclr = [v](uint16_t& target) {
    if (v & 0x8000) target |= v & 0x7FFF;
    else target &= uint16_t(~v);
  };
  auto pointer = [r, v](uint32_t& p) {
    if (r & 2) p = (p & 0xFFFF0000) | (v & 0xFFFE);
    else p = (p & 0xFFFF) | uint32_t(v & 0x1F) << 16;
  };
  switch (r) {
    case 0x020: case 0x022: pointer(dsk_pt_); return;
    case 0x024: {  // DSKLEN: DMA starts on the second write with bit 15 set
      bool start = (v & 0x8000) && (dsk_len_ & 0x8000);
      dsk_len_ = v;
      if (!(v & 0x8000)) {
        dsk_active_ = false;
      } else if (start && !dsk_active_) {
        dsk_active_ = true;
        dsk_write_ = v & 0x4000;
        dsk_synced_ = !(adkcon_ & 0x0400);
        dsk_remaining_ = v & 0x3FFF;
        dsk_words_ = 0;
        dsk_out_.clear();
        log("disk: %s %d words at %06x, track %d\n", dsk_write_ ? "write" : "read", dsk_remaining_, dsk_pt_, floppy.track());
        if (!dsk_remaining_) disk_finish();
      }
      return;
    }
    case 0x048: case 0x04A: pointer(blt_pt_[2]); return;
    case 0x04C: case 0x04E: pointer(blt_pt_[1]); return;
    case 0x050: case 0x052: pointer(blt_pt_[0]); return;
    case 0x054: case 0x056: pointer(blt_pt_[3]); return;
    case 0x058: {  // BLTSIZE starts the blitter
      int h = v >> 6 ? v >> 6 : 1024, w = v & 0x3F ? v & 0x3F : 64;
      if (blit_busy_) finish_blit();
      if (profile) {
        auto& b = profile->blits[cpu.op_pc];
        ++b.first;
        b.second += uint64_t(h) * uint64_t((reg(0x042) & 1) ? 1 : w);
      }
      int per_word = 8;  // clocks
      blitting_ = true;
      zone_begin(host_time_.blit);
      if (reg(0x042) & 1) {
        blit_line(h);
        w = 1;
      } else {
        blit(w, h);
        int con = reg(0x040);
        per_word = 4 + ((con & 0x400) ? 2 : 0) + ((con & 0x300) == 0x300 ? 2 : 0);
      }
      zone_end();
      blitting_ = false;
      if (host_time_on_) {
        ++host_time_.blits;
        host_time_.blit_words += uint64_t(w) * uint64_t(h);
      }
      blit_busy_ = true;
      blit_done_ = cpu.cycles + int64_t(w) * h * per_word * config_.cpu_speed;
      return;
    }
    case 0x070: blt_dat_[2] = v; return;
    case 0x072: blt_dat_[1] = v; return;
    case 0x074: blt_dat_[0] = v; return;
    case 0x088: copper_restart(uint32_t(reg(0x080) & 0x1F) << 16 | (reg(0x082) & 0xFFFE)); return;
    case 0x08A: copper_restart(uint32_t(reg(0x084) & 0x1F) << 16 | (reg(0x086) & 0xFFFE)); return;
    case 0x096: {
      uint16_t old = dmacon_;
      setclr(dmacon_);
      dmacon_ &= 0x07FF;
      for (int ch = 0; ch < 4; ++ch) {
        bool was = (old & DMA_MASTER) && (old & (1 << ch)), now = dma(uint16_t(1 << ch));
        if (now && !was) audio_start(ch);
        if (!now) aud_[ch].active = false;
      }
      return;
    }
    case 0x09A: setclr(intena_); update_irq(); return;
    case 0x09C: setclr(intreq_); update_irq(); return;
    case 0x09E: setclr(adkcon_); return;
  }
  if (r >= 0x0A0 && r < 0x0E0) {
    AudioChannel& a = aud_[(r - 0x0A0) >> 4];
    switch (r & 0xF) {
      case 0x0: case 0x2: pointer(a.lc); break;
      case 0x4: a.len = v; break;
      case 0x6: a.per = v; break;
      case 0x8: a.vol = std::min<uint16_t>(v & 0x7F, 64); break;
      case 0xA: if (!a.active) a.sample = int8_t(v >> 8); break;
    }
  } else if (r >= 0x0E0 && r < 0x0F8) {
    pointer(bpl_pt_[(r - 0x0E0) >> 2]);
  } else if (r >= 0x120 && r < 0x140) {
    pointer(sprite_[(r - 0x120) >> 2].pt);
  } else if (r >= 0x140 && r < 0x180) {
    Sprite& s = sprite_[(r - 0x140) >> 3];
    switch (r & 6) {
      case 0: s.pos = v; break;
      case 2: s.ctl = v; s.armed = false; break;
      case 4: s.data[0] = v; s.armed = true; break;
      case 6: s.data[1] = v; break;
    }
  } else if (r >= 0x180 && r < 0x1C0) {
    uint8_t index = uint8_t((r - 0x180) >> 1);
    // Copper writes take effect at the beam position (4 pixels late).
    if (in_line_) color_writes_.push_back({cop_h_ * 2 + 4, index, uint16_t(v & 0xFFF)});
    else color_[index] = v & 0xFFF;
  }
}

// ---- input ---------------------------------------------------------------

void Machine::key(uint8_t rawkey, bool down) {
  if (keys_.size() < 32) keys_.push_back(uint8_t((rawkey & 0x7F) << 1 | (down ? 0 : 1)));
}

void Machine::keyboard_line() {
  if (key_delay_ > 0) { --key_delay_; return; }
  if (keys_.empty() && !key_waiting_) return;
  if (key_waiting_) {
    key_waiting_ = false;  // no handshake for 143 ms: carry on regardless
    return;
  }
  if (cia_[0].cra() & 0x40) return;
  cia_[0].sdr = uint8_t(~keys_.front());
  keys_.pop_front();
  cia_[0].request(Cia::SP);
  update_irq();
  key_waiting_ = true;
  key_delay_ = 2250;
}

void Machine::mouse_move(int dx, int dy) {
  mouse_x_ = (mouse_x_ + dx) & 0xFF;
  mouse_y_ = (mouse_y_ + dy) & 0xFF;
}

void Machine::mouse_button(int button, bool down) { mouse_btn_[button & 1] = down; }

void Machine::joystick(bool up, bool down, bool left, bool right, bool fire) {
  joy_up_ = up; joy_down_ = down; joy_left_ = left; joy_right_ = right; joy_fire_ = fire;
}

// ---- disk DMA ------------------------------------------------------------

void Machine::disk_line() {
  if (!floppy.spinning()) return;
  // One MFM word every 32 us.
  dsk_words_ += line_clocks_ / clock_hz_ / 32e-6 * (dsk_active_ ? config_.disk_speed : 1);
  for (; dsk_words_ >= 1; dsk_words_ -= 1) {
    if (host_time_on_) ++host_time_.disk_words;
    bool index = false;
    uint16_t w = floppy.read_word(index);
    if (index) { cia_[1].request(Cia::FLAG); update_irq(); }
    bool sync = w == reg(0x07E);
    dsk_byte_ = uint16_t(0x8000 | (sync ? 0x1000 : 0) | (w & 0xFF));
    if (sync) raise(INT_DSKSYN);
    if (!dsk_active_ || !dma(DMA_DISK)) continue;
    if (dsk_write_) {
      dsk_out_.push_back(read16(dsk_pt_));
    } else if (dsk_synced_) {
      write16(dsk_pt_, w);
    } else {
      dsk_synced_ = sync;
      continue;
    }
    dsk_pt_ += 2;
    if (--dsk_remaining_ == 0) disk_finish();
  }
}

void Machine::disk_finish() {
  if (dsk_write_ && !dsk_out_.empty()) {
    int n = floppy.write_track(dsk_out_);
    log("disk: %d sectors written to track %d\n", n, floppy.track());
  }
  dsk_active_ = false;
  raise(INT_DSKBLK);
}

}  // namespace amiga
