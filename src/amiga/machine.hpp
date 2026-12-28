// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// A bare Amiga 500 (68000, OCS, 1 MB chip RAM, one floppy drive) as far as
// software that takes over the hardware needs it. There is no Kickstart: the
// boot block gets a stub exec.library that only knows the memory calls.
#pragma once

#include "amiga/cia.hpp"
#include "amiga/floppy.hpp"
#include "m68k/cpu.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace amiga {

// Visible part of the display: 320x200 lores pixels at the standard position,
// stored with two host pixels per lores pixel so that hires fits as well.
constexpr int FB_W = 640, FB_H = 200;
constexpr int FB_HSTART = 0x81, FB_VSTART = 0x2C;

enum class Video { NTSC, PAL };
constexpr int MAX_CPU_SPEED = 16;

class Host {
public:
  virtual ~Host() = default;
  virtual int audio_rate() const = 0;
  // Once per frame: FB_W x FB_H XRGB pixels and interleaved stereo samples.
  virtual void frame(const uint32_t* pixels, const int16_t* audio, size_t audio_frames) = 0;
};

class Machine;

// Watches the running program.
class Observer {
public:
  virtual ~Observer() = default;
  // The CPU is about to execute an instruction marked with Machine::hook().
  virtual void execute(Machine& machine, uint32_t pc) = 0;
  // A word in the watched memory range is written. `opaque` has the bits whose
  // new value does not depend on what was there before.
  virtual void memory_write(uint32_t /*addr*/, uint16_t /*opaque*/) {}
};

// How a line of the framebuffer was displayed.
struct LineInfo {
  uint32_t plane0 = 0;  // address of its first bitplane word
  int planes = 0;
  std::array<uint16_t, 32> palette{};
};

class Machine final : public m68k::Bus {
public:
  struct Config {
    Video video = Video::NTSC;
    int cpu_speed = 1;   // multiple of the A500's 7 MHz
    int disk_speed = 1;  // multiple of the real drive's data rate
    bool verbose = false;
  };

  explicit Machine(const Config& config);

  // Insert a disk and prepare the CPU to run its boot block.
  bool boot(std::vector<uint8_t> disk);
  // Emulate until the end of the current video frame.
  void run_frame();
  void set_disk_speed(int speed) { config_.disk_speed = std::clamp(speed, 1, 100); }

  void set_host(Host* host) { host_ = host; }
  bool halted() const { return halted_; }
  uint64_t frame_count() const { return frame_count_; }
  double frames_per_second() const { return clock_hz_ / (line_clocks_ * double(lines_)); }
  const std::vector<uint32_t>& framebuffer() const { return fb_; }

  // XRGB pixels; the top byte is 255 where a hardware sprite is on top.
  const std::array<LineInfo, FB_H>& lines() const { return line_info_; }

  // Up to 8; each gets only the hooks it asked for.
  void add_observer(Observer* observer) { observers_.push_back(observer); hooks_.resize(ram_size / 2); }
  void hook(const Observer* observer, uint32_t pc) { if (pc / 2 < hooks_.size()) hooks_[pc / 2] |= bit(observer); }
  void clear_hooks(const Observer* observer) { for (uint8_t& h : hooks_) h &= uint8_t(~bit(observer)); }

  // Savestates hold everything but the contents of the disk, so that loading
  // an old one does not take back what the game has saved since. Only between
  // two frames. If loading fails, nothing changes.
  std::vector<uint8_t> save_state();
  bool load_state(std::vector<uint8_t> data);
  int cpu_speed() const { return config_.cpu_speed; }
  void set_cpu_speed(int speed);

  void key(uint8_t rawkey, bool down);
  void mouse_move(int dx, int dy);
  void mouse_button(int button, bool down);  // 0 = left, 1 = right
  void joystick(bool up, bool down, bool left, bool right, bool fire);

  // Execution profile for reverse engineering: per instruction address the
  // number of executions, and the calls (JSR/BSR) seen. Off unless enabled.
  struct Profile {
    std::vector<uint32_t> count;                      // by address / 2
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> calls;  // caller, callee
    std::map<uint32_t, std::pair<uint32_t, uint64_t>> blits;  // pc: blits, words
  };
  std::unique_ptr<Profile> profile;
  bool write_profile(const std::string& path) const;

  // Host time inside the emulator, for --stats. Nothing is recorded until enabled.
  struct HostTime {
    uint64_t cpu = 0;      // the interpreter, without blits and observer hooks
    uint64_t blit = 0;     // area and line blits, carried out at once
    uint64_t display = 0;  // copper, bitplanes and sprites
    uint64_t disk = 0;     // floppy DMA, including MFM encoding
    uint64_t audio = 0;
    uint64_t hooks = 0;    // observers, such as the OpenGL scene capture
    uint64_t rest = 0;     // keyboard, CIAs and the end of the scanline
    uint64_t blits = 0;
    uint64_t blit_words = 0;
    uint64_t disk_words = 0;
  };
  void enable_host_time() { host_time_on_ = true; }
  const HostTime& host_time() const { return host_time_; }

  m68k::Cpu cpu;
  Floppy floppy;

private:
  uint8_t bit(const Observer* o) const {
    return uint8_t(1 << (std::find(observers_.begin(), observers_.end(), o) - observers_.begin()));
  }
  void set_video(Video video);
  void serialize(State& state);

  enum IntBit : uint16_t {
    INT_DSKBLK = 1 << 1, INT_PORTS = 1 << 3, INT_COPER = 1 << 4, INT_VERTB = 1 << 5,
    INT_BLIT = 1 << 6, INT_AUD0 = 1 << 7, INT_DSKSYN = 1 << 12, INT_EXTER = 1 << 13,
    INT_INTEN = 1 << 14,
  };
  enum DmaBit : uint16_t {
    DMA_AUDIO = 0xF, DMA_DISK = 1 << 4, DMA_SPRITE = 1 << 5, DMA_BLITTER = 1 << 6,
    DMA_COPPER = 1 << 7, DMA_BITPLANE = 1 << 8, DMA_MASTER = 1 << 9,
  };
  struct AudioChannel {
    uint32_t lc = 0, pt = 0;
    uint16_t len = 0, per = 0, vol = 0;
    uint32_t remaining = 0;
    int low_byte = 0;
    int8_t sample = 0;
    bool active = false;
    double left = 0;  // colour clocks until the next sample
  };
  struct Sprite {
    uint32_t pt = 0;
    uint16_t pos = 0, ctl = 0, data[2] = {};
    bool armed = false;
  };
  struct ColorWrite { int hx; uint8_t index; uint16_t value; };

  void log(const char* fmt, ...) __attribute__((format(printf, 2, 3)));
  bool dma(uint16_t bit) const { return (dmacon_ & DMA_MASTER) && (dmacon_ & bit); }
  uint16_t reg(uint32_t r) const { return regs_[r >> 1]; }

  // bus
  uint8_t io_read8(uint32_t addr) override;
  uint16_t io_read16(uint32_t addr) override;
  void io_write8(uint32_t addr, uint8_t v) override;
  void io_write16(uint32_t addr, uint16_t v) override;
  uint16_t custom_read(uint32_t r);
  void custom_write(uint32_t r, uint16_t v);
  uint8_t cia_read(int cia, int r);
  void cia_write(int cia, int r, uint8_t v);

  void watched_write(uint32_t addr, int bytes) override;

  // timing
  void sync_cias();
  void run_line();
  void zone_begin(uint64_t& bucket);
  void zone_end();
  void raise(uint16_t bit);
  void update_irq();
  bool exec_call();
  void step_profiled();
  void finish_blit();

  // keyboard
  void keyboard_line();

  // floppy DMA
  void disk_line();
  void disk_finish();

  // display
  void copper_run(int until_h);
  void copper_restart(uint32_t address);
  void render_line();
  void sprite_line();
  bool line_window(int& first, int& last) const;

  // blitter
  void blit(int w, int h);
  void blit_line(int len);

  // Paula
  void audio_start(int ch);
  void audio_line();

  Config config_;
  Host* host_ = nullptr;
  std::vector<uint8_t> chip_;
  std::vector<uint32_t> fb_;
  std::array<LineInfo, FB_H> line_info_{};
  std::vector<Observer*> observers_;
  std::vector<uint8_t> hooks_;  // per instruction word, one bit for each observer
  bool blitting_ = false;  // the blitter reports its writes itself
  bool halted_ = false;

  double clock_hz_ = 0;     // 68000 clock at normal speed
  int line_clocks_ = 0;     // 7 MHz clocks per scanline
  int lines_ = 0;           // scanlines per frame
  int64_t line_start_ = 0;  // cpu.cycles at the start of the current line
  int vpos_ = 0;
  uint64_t frame_count_ = 0;
  bool frame_done_ = false;
  int irq_level_ = 0;
  int64_t blit_done_ = 0;  // cpu.cycles when the running blit completes
  bool blit_busy_ = false;
  bool host_time_on_ = false;
  HostTime host_time_{};
  uint64_t* zone_stack_[8] = {};
  int zone_depth_ = 0;
  uint64_t zone_mark_ = 0;

  std::array<uint16_t, 256> regs_{};
  uint16_t dmacon_ = 0, intena_ = 0, intreq_ = 0, adkcon_ = 0;
  std::array<uint16_t, 32> color_{};

  Cia cia_[2];
  uint8_t cia_pra_[2] = {0xFF, 0xFF}, cia_prb_[2] = {0xFF, 0xFF};
  int64_t eclock_ = 0;  // E-clock ticks the CIAs have been advanced to

  std::deque<uint8_t> keys_;
  bool key_waiting_ = false;  // sent, handshake outstanding
  int key_delay_ = 0;         // lines until the next key may be sent

  uint32_t dsk_pt_ = 0;
  uint16_t dsk_len_ = 0, dsk_byte_ = 0;
  int dsk_remaining_ = 0;
  bool dsk_active_ = false, dsk_write_ = false, dsk_synced_ = false;
  std::vector<uint16_t> dsk_out_;
  double dsk_words_ = 0;

  uint32_t cop_pc_ = 0;
  uint16_t cop_ir1_ = 0, cop_ir2_ = 0;
  bool cop_waiting_ = false, cop_done_ = true;
  int cop_h_ = 0;
  bool in_line_ = false;  // colour writes are being recorded for this line
  std::vector<ColorWrite> color_writes_;
  std::array<uint32_t, 6> bpl_pt_{};
  std::array<Sprite, 8> sprite_{};

  std::array<uint32_t, 4> blt_pt_{};    // A B C D
  std::array<uint16_t, 3> blt_dat_{};   // A B C
  bool blt_zero_ = true;

  AudioChannel aud_[4];
  std::vector<int16_t> audio_;
  double audio_frac_ = 0;
  double rc_[2] = {}, led_[2][2] = {};

  int mouse_x_ = 0, mouse_y_ = 0;
  bool mouse_btn_[2] = {};
  bool joy_up_ = false, joy_down_ = false, joy_left_ = false, joy_right_ = false, joy_fire_ = false;
};

}  // namespace amiga
