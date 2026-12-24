// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Indianapolis 500: The Simulation -- SDL2 front end.
#include "amiga/machine.hpp"
#include "game/scene.hpp"
#include "gl/renderer.hpp"
#include "keymap.hpp"
#include "script.hpp"

#include <SDL.h>
#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace fs = std::filesystem;

namespace {

constexpr int AUDIO_RATE = 48000;
constexpr const char* TITLE = "Indianapolis 500: The Simulation";

struct Options {
  amiga::Machine::Config machine;
  std::string disk, script, wav, save_dir;
  int scale = 3;
  bool fullscreen = false, headless = false, save = true, opengl = false;
  int msaa = 8;
  long frames = -1;
};

void usage(FILE* out) {
  fprintf(out,
          "Usage: indy500 [options] DISK\n"
          "\n"
          "DISK is the original game disk, an ADF image or a ZIP file with one inside.\n"
          "\n"
          "  --pal              50 Hz PAL Amiga (default: 60 Hz NTSC)\n"
          "  --cpu-speed N      N times the speed of the Amiga 500's CPU (1-16, default 1)\n"
          "  --disk-speed N     N times the speed of the disk drive (1-100, default 1)\n"
          "  --scale N          window size, N x 320x240 (default 3)\n"
          "  --fullscreen       start in full screen (toggle: F11 or Alt+Return)\n"
          "  --opengl           draw the 3D view with OpenGL at the window's resolution\n"
          "                     (toggle: Alt+G)\n"
          "  --msaa N           antialiasing samples for --opengl (1-16, default 8)\n"
          "  --save-dir DIR     where changes to the disk are kept\n"
          "                     (default: $XDG_DATA_HOME/indianapolis500)\n"
          "  --no-save          discard changes to the disk\n"
          "\n"
          "Testing:\n"
          "  --headless         no window and no sound, as fast as possible\n"
          "  --script FILE      play back scripted input (see src/script.hpp)\n"
          "  --frames N         quit after N frames\n"
          "  --wav FILE         record the sound\n"
          "  --verbose          log disk accesses\n");
}

// Writes a picture with every line repeated `repeat` times.
bool write_ppm(const std::string& path, const std::vector<uint32_t>& pixels, int w, int h, int repeat) {
  std::ofstream out(path, std::ios::binary);
  out << "P6\n" << w << " " << h * repeat << "\n255\n";
  for (int y = 0; y < h * repeat; ++y)
    for (int x = 0; x < w; ++x) {
      uint32_t c = pixels[size_t(y / repeat) * size_t(w) + size_t(x)];
      out.put(char(c >> 16)).put(char(c >> 8)).put(char(c));
    }
  return bool(out.flush());
}

class WavWriter {
public:
  bool open(const std::string& path) {
    out_.open(path, std::ios::binary);
    header();
    return bool(out_);
  }
  void add(const int16_t* s, size_t frames) {
    if (!out_.is_open()) return;
    for (size_t i = 0; i < frames * 2; ++i) put(uint16_t(s[i]), 2);
    bytes_ += uint32_t(frames * 4);
  }
  ~WavWriter() {
    if (!out_.is_open()) return;
    out_.seekp(0);
    header();
  }

private:
  void put(uint32_t v, int n) { for (; n; --n, v >>= 8) out_.put(char(v)); }
  void header() {
    out_ << "RIFF"; put(36 + bytes_, 4);
    out_ << "WAVEfmt "; put(16, 4); put(1, 2); put(2, 2);
    put(AUDIO_RATE, 4); put(AUDIO_RATE * 4, 4); put(4, 2); put(16, 2);
    out_ << "data"; put(bytes_, 4);
  }
  std::ofstream out_;
  uint32_t bytes_ = 0;
};

// The game saves to its own disk. The original image is never modified: the
// changed disk is kept as a copy, named after the original's checksum.
class DiskStore {
public:
  bool open(const Options& opt, std::vector<uint8_t>& image) {
    std::string error;
    image = amiga::load_disk_image(opt.disk, error);
    if (image.empty()) {
      fprintf(stderr, "indy500: %s: %s\n", opt.disk.c_str(), error.c_str());
      return false;
    }
    if (!opt.save) return true;
    fs::path dir = opt.save_dir;
    if (dir.empty()) {
      const char* xdg = getenv("XDG_DATA_HOME");
      const char* home = getenv("HOME");
      if (xdg && *xdg) dir = fs::path(xdg) / "indianapolis500";
      else if (home) dir = fs::path(home) / ".local/share/indianapolis500";
      else return true;
    }
    char name[32];
    snprintf(name, sizeof name, "disk-%08lx.adf", crc32(0, image.data(), uInt(image.size())));
    path_ = dir / name;
    if (!fs::exists(path_)) return true;
    std::vector<uint8_t> saved = amiga::load_disk_image(path_.string(), error);
    if (saved.empty()) {
      fprintf(stderr, "indy500: %s: %s\n", path_.c_str(), error.c_str());
      return false;
    }
    image = std::move(saved);
    return true;
  }

  // Called every frame; writes the disk once it has been idle for a second.
  void update(const amiga::Floppy& floppy, bool now = false) {
    if (floppy.writes != seen_) { seen_ = floppy.writes; idle_ = 0; }
    if (path_.empty() || seen_ == saved_ || (!now && ++idle_ < 60)) return;
    saved_ = seen_;
    std::error_code ec;
    fs::create_directories(path_.parent_path(), ec);
    fs::path tmp = path_;
    tmp += ".tmp";
    std::ofstream out(tmp, std::ios::binary);
    out.write(reinterpret_cast<const char*>(floppy.image().data()), std::streamsize(floppy.image().size()));
    out.close();
    if (out) fs::rename(tmp, path_, ec);
    if (!out || ec) fprintf(stderr, "indy500: cannot save the disk to %s\n", path_.c_str());
  }

private:
  fs::path path_;
  uint64_t seen_ = 0, saved_ = 0;
  int idle_ = 0;
};

class Frontend : public amiga::Host {
public:
  Frontend(const Options& opt, amiga::Machine& machine) : opt_(opt), m_(machine) {}

  ~Frontend() override {
    if (audio_) SDL_CloseAudioDevice(audio_);
    if (pad_) SDL_GameControllerClose(pad_);
    if (tex_) SDL_DestroyTexture(tex_);
    if (ren_) SDL_DestroyRenderer(ren_);
    gl_.reset();
    if (context_) SDL_GL_DeleteContext(context_);
    if (win_) SDL_DestroyWindow(win_);
    if (!opt_.headless || opt_.opengl) SDL_Quit();
  }

  bool init() {
    if (!opt_.script.empty() && !load_script(opt_.script, script_)) {
      fprintf(stderr, "indy500: cannot read %s\n", opt_.script.c_str());
      return false;
    }
    if (!opt_.wav.empty() && !wav_.open(opt_.wav)) {
      fprintf(stderr, "indy500: cannot write %s\n", opt_.wav.c_str());
      return false;
    }
    if (opt_.headless) {
      if (!opt_.opengl) return true;
      SDL_SetHint(SDL_HINT_VIDEODRIVER, "offscreen");  // SDL_VIDEODRIVER overrides this
      if (SDL_Init(SDL_INIT_VIDEO) != 0) return sdl_error("SDL_Init");
      return open_gl_window(SDL_WINDOW_HIDDEN);
    }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) return sdl_error("SDL_Init");
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    const Uint32 flags = SDL_WINDOW_RESIZABLE | (opt_.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    if (!(opt_.opengl ? open_gl_window(flags) : open_window(flags))) return false;
    SDL_AudioSpec want{};
    want.freq = AUDIO_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    audio_ = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
    if (audio_) SDL_PauseAudioDevice(audio_, 0);
    else fprintf(stderr, "indy500: no sound: %s\n", SDL_GetError());
    next_frame_ = SDL_GetPerformanceCounter();
    return true;
  }

private:
  bool open_window(Uint32 flags) {
    win_ = SDL_CreateWindow(TITLE, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 320 * opt_.scale, 240 * opt_.scale, flags);
    if (!win_) return sdl_error("SDL_CreateWindow");
    ren_ = SDL_CreateRenderer(win_, -1, 0);
    if (!ren_) return sdl_error("SDL_CreateRenderer");
    // 320x200 fills a 4:3 screen on an NTSC monitor.
    SDL_RenderSetLogicalSize(ren_, 640, 480);
    tex_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, amiga::FB_W, amiga::FB_H);
    return tex_ || sdl_error("SDL_CreateTexture");
  }

  bool open_gl_window(Uint32 flags) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    win_ = SDL_CreateWindow(TITLE, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 320 * opt_.scale, 240 * opt_.scale,
                            flags | SDL_WINDOW_OPENGL);
    if (!win_) return sdl_error("SDL_CreateWindow");
    context_ = SDL_GL_CreateContext(win_);
    if (!context_) return sdl_error("OpenGL 3.3");
    SDL_GL_SetSwapInterval(0);  // pace() keeps the time
    scene_ = std::make_unique<game::SceneCapture>(m_);
    gl_ = std::make_unique<gl::Renderer>(opt_.msaa);
    if (gl_->ok()) return true;
    fprintf(stderr, "indy500: OpenGL: %s\n", gl_->error().c_str());
    return false;
  }

public:
  int run(DiskStore& store) {
    m_.set_host(this);
    while (!quit_ && !m_.halted()) {
      run_script();
      if (!opt_.headless) poll_events();
      if (quit_) break;
      if (scene_) scene_->update();
      m_.run_frame();
      store.update(m_.floppy);
      if (opt_.frames >= 0 && m_.frame_count() >= uint64_t(opt_.frames)) break;
    }
    store.update(m_.floppy, true);
    return m_.halted() ? 1 : 0;
  }

  int audio_rate() const override { return AUDIO_RATE; }

  void frame(const uint32_t* pixels, const int16_t* audio, size_t n) override {
    wav_.add(audio, n);
    if (opt_.headless) return;
    if (gl_) {
      int w = 0, h = 0;
      SDL_GL_GetDrawableSize(win_, &w, &h);
      gl_->draw(m_, *scene_, w, h, smooth_);
      SDL_GL_SwapWindow(win_);
      pace(audio, n);
      return;
    }
    SDL_UpdateTexture(tex_, nullptr, pixels, amiga::FB_W * 4);
    SDL_SetRenderDrawColor(ren_, 0, 0, 0, 255);
    SDL_RenderClear(ren_);
    SDL_RenderCopy(ren_, tex_, nullptr, nullptr);
    SDL_RenderPresent(ren_);
    pace(audio, n);
  }

private:
  static bool sdl_error(const char* what) {
    fprintf(stderr, "indy500: %s: %s\n", what, SDL_GetError());
    return false;
  }

  // Follow the frame rate of the emulated machine by the host clock, nudged
  // so that the sound queue stays near 50 ms.
  void pace(const int16_t* audio, size_t n) {
    const double freq = double(SDL_GetPerformanceFrequency());
    double length = 1 / m_.frames_per_second();
    if (audio_) {
      double queued = SDL_GetQueuedAudioSize(audio_) / 4.0 / AUDIO_RATE;
      if (queued < 0.2) SDL_QueueAudio(audio_, audio, Uint32(n * 4));
      length *= 1 + std::clamp((queued - 0.05) * 0.2, -0.01, 0.01);
    }
    next_frame_ += Uint64(length * freq);
    Uint64 now = SDL_GetPerformanceCounter();
    if (now < next_frame_) SDL_Delay(Uint32(double(next_frame_ - now) / freq * 1000));
    else if (double(now - next_frame_) > freq * 0.1) next_frame_ = now;  // too slow: do not catch up
  }

  void set_grab(bool on) {
    grab_ = on;
    SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE);
    SDL_SetWindowTitle(win_, on ? (std::string(TITLE) + "  [F12 releases the mouse]").c_str() : TITLE);
    if (!on) { m_.mouse_button(0, false); m_.mouse_button(1, false); }
  }

  void poll_events() {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      switch (e.type) {
        case SDL_QUIT: quit_ = true; break;
        case SDL_KEYDOWN: case SDL_KEYUP: {
          if (e.key.repeat) break;
          bool down = e.type == SDL_KEYDOWN;
          SDL_Scancode sc = e.key.keysym.scancode;
          if (down && (sc == SDL_SCANCODE_F11 || (sc == SDL_SCANCODE_RETURN && (e.key.keysym.mod & KMOD_ALT)))) {
            bool full = SDL_GetWindowFlags(win_) & SDL_WINDOW_FULLSCREEN_DESKTOP;
            SDL_SetWindowFullscreen(win_, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
          } else if (down && gl_ && sc == SDL_SCANCODE_G && (e.key.keysym.mod & KMOD_ALT)) {
            smooth_ = !smooth_;
          } else if (sc == SDL_SCANCODE_F12) {
            if (down) set_grab(!grab_);
          } else if (int code = amiga_rawkey(sc); code >= 0 && held_[sc] != down) {
            held_[sc] = down;
            m_.key(uint8_t(code), down);
          }
          break;
        }
        case SDL_WINDOWEVENT:
          if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) release_all();
          break;
        case SDL_MOUSEMOTION: if (grab_) move_mouse(e.motion.xrel, e.motion.yrel); break;
        case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: {
          bool down = e.type == SDL_MOUSEBUTTONDOWN;
          if (!grab_) { if (down && e.button.button == SDL_BUTTON_LEFT) set_grab(true); break; }
          if (e.button.button == SDL_BUTTON_LEFT) m_.mouse_button(0, down);
          if (e.button.button == SDL_BUTTON_RIGHT) m_.mouse_button(1, down);
          break;
        }
        case SDL_CONTROLLERDEVICEADDED: if (!pad_) pad_ = SDL_GameControllerOpen(e.cdevice.which); break;
        case SDL_CONTROLLERDEVICEREMOVED:
          if (pad_ && !SDL_GameControllerGetAttached(pad_)) {
            SDL_GameControllerClose(pad_);
            pad_ = nullptr;
            m_.joystick(false, false, false, false, false);
          }
          break;
      }
    }
    if (pad_) {
      auto axis = [this](SDL_GameControllerAxis a) { return SDL_GameControllerGetAxis(pad_, a); };
      auto button = [this](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(pad_, b) != 0; };
      constexpr int DEAD = 12000;
      int x = axis(SDL_CONTROLLER_AXIS_LEFTX), y = axis(SDL_CONTROLLER_AXIS_LEFTY);
      m_.joystick(y < -DEAD || button(SDL_CONTROLLER_BUTTON_DPAD_UP), y > DEAD || button(SDL_CONTROLLER_BUTTON_DPAD_DOWN),
                  x < -DEAD || button(SDL_CONTROLLER_BUTTON_DPAD_LEFT), x > DEAD || button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT),
                  button(SDL_CONTROLLER_BUTTON_A) || button(SDL_CONTROLLER_BUTTON_B));
    }
  }

  // Window pixels to lores mouse counts, keeping the fraction.
  void move_mouse(int dx, int dy) {
    int w = 1, h = 1;
    SDL_GetWindowSize(win_, &w, &h);
    double f = 320.0 / std::max(1, std::min(w, h * 4 / 3));
    mouse_[0] += dx * f;
    mouse_[1] += dy * f;
    int x = int(mouse_[0]), y = int(mouse_[1]);
    mouse_[0] -= x;
    mouse_[1] -= y;
    m_.mouse_move(x, y);
  }

  void release_all() {
    for (int sc = 0; sc < SDL_NUM_SCANCODES; ++sc)
      if (held_[sc]) {
        held_[sc] = false;
        m_.key(uint8_t(amiga_rawkey(SDL_Scancode(sc))), false);
      }
    if (grab_) set_grab(false);
  }

  void run_script() {
    uint64_t now = m_.frame_count();
    for (auto it = releases_.begin(); it != releases_.end();)
      if (it->first <= now) { m_.key(it->second, false); it = releases_.erase(it); }
      else ++it;
    for (; script_pos_ < script_.size() && script_[script_pos_].frame <= now; ++script_pos_) {
      const ScriptEvent& e = script_[script_pos_];
      auto arg = [&e](size_t i) { return i < e.args.size() ? e.args[i] : std::string(); };
      auto num = [&arg](size_t i) { return std::atoi(arg(i).c_str()); };
      if (e.cmd == "key") {
        std::string name = arg(0);
        std::replace(name.begin(), name.end(), '_', ' ');
        int code = amiga_rawkey(SDL_GetScancodeFromName(name.c_str()));
        if (code < 0) { bad_script(e); return; }
        if (arg(1) != "up") m_.key(uint8_t(code), true);
        if (arg(1) == "up") m_.key(uint8_t(code), false);
        else if (arg(1) != "down") releases_.push_back({now + 6, uint8_t(code)});
      } else if (e.cmd == "joy") {
        auto has = [s = arg(0)](char c) { return s.find(c) != std::string::npos; };
        m_.joystick(has('u'), has('d'), has('l'), has('r'), has('f'));
      } else if (e.cmd == "mouse") {
        m_.mouse_move(num(0), num(1));
      } else if (e.cmd == "lmb" || e.cmd == "rmb") {
        m_.mouse_button(e.cmd == "rmb", num(0) != 0);
      } else if (e.cmd == "shot") {
        if (!write_ppm(arg(0), m_.framebuffer(), amiga::FB_W, amiga::FB_H, 2)) fprintf(stderr, "indy500: cannot write %s\n", arg(0).c_str());
      } else if (e.cmd == "glshot") {
        if (!gl_) { bad_script(e); return; }
        const int w = 320 * opt_.scale, h = 240 * opt_.scale;
        if (!write_ppm(arg(0), gl_->picture(m_, *scene_, w, h), w, h, 1))
          fprintf(stderr, "indy500: cannot write %s\n", arg(0).c_str());
      } else if (e.cmd == "ram") {
        std::ofstream out(arg(0), std::ios::binary);
        out.write(reinterpret_cast<const char*>(m_.ram), std::streamsize(m_.ram_size));
      } else if (e.cmd == "profile") {
        if (!m_.profile) {
          m_.profile = std::make_unique<amiga::Machine::Profile>();
          m_.profile->count.resize(m_.ram_size / 2);
        } else {
          m_.write_profile(arg(0));
          m_.profile.reset();
        }
      } else if (e.cmd == "quit") {
        quit_ = true;
      } else {
        bad_script(e);
      }
    }
  }

  void bad_script(const ScriptEvent& e) {
    fprintf(stderr, "indy500: bad script event: %s %s\n", e.cmd.c_str(), e.args.empty() ? "" : e.args[0].c_str());
    quit_ = true;
  }

  const Options& opt_;
  amiga::Machine& m_;
  SDL_Window* win_ = nullptr;
  SDL_Renderer* ren_ = nullptr;
  SDL_Texture* tex_ = nullptr;
  SDL_GLContext context_ = nullptr;
  std::unique_ptr<game::SceneCapture> scene_;
  std::unique_ptr<gl::Renderer> gl_;
  bool smooth_ = true;  // draw the 3D view with OpenGL
  SDL_AudioDeviceID audio_ = 0;
  SDL_GameController* pad_ = nullptr;
  Uint64 next_frame_ = 0;
  bool quit_ = false, grab_ = false;
  bool held_[SDL_NUM_SCANCODES] = {};
  double mouse_[2] = {};
  WavWriter wav_;
  std::vector<ScriptEvent> script_;
  size_t script_pos_ = 0;
  std::vector<std::pair<uint64_t, uint8_t>> releases_;
};

bool parse_args(int argc, char** argv, Options& opt) {
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto value = [&]() -> std::string {
      if (i + 1 < argc) return argv[++i];
      fprintf(stderr, "indy500: %s needs a value\n", a.c_str());
      std::exit(2);
    };
    auto number = [&]() {
      std::string v = value();
      char* end = nullptr;
      long n = std::strtol(v.c_str(), &end, 10);
      if (v.empty() || *end || n < 1 || n > 1000000000) {
        fprintf(stderr, "indy500: bad number for %s: %s\n", a.c_str(), v.c_str());
        std::exit(2);
      }
      return int(n);
    };
    if (a == "-h" || a == "--help") { usage(stdout); std::exit(0); }
    else if (a == "--pal") opt.machine.video = amiga::Video::PAL;
    else if (a == "--cpu-speed") opt.machine.cpu_speed = number();
    else if (a == "--disk-speed") opt.machine.disk_speed = number();
    else if (a == "--scale") opt.scale = std::min(number(), 16);
    else if (a == "--fullscreen") opt.fullscreen = true;
    else if (a == "--opengl") opt.opengl = true;
    else if (a == "--msaa") opt.msaa = std::min(number(), 16);
    else if (a == "--save-dir") opt.save_dir = value();
    else if (a == "--no-save") opt.save = false;
    else if (a == "--headless") opt.headless = true;
    else if (a == "--script") opt.script = value();
    else if (a == "--frames") opt.frames = number();
    else if (a == "--wav") opt.wav = value();
    else if (a == "--verbose") opt.machine.verbose = true;
    else if (a.size() > 1 && a[0] == '-') { fprintf(stderr, "indy500: unknown option %s\n", a.c_str()); return false; }
    else if (opt.disk.empty()) opt.disk = a;
    else return false;
  }
  return !opt.disk.empty();
}

}  // namespace

int main(int argc, char** argv) {
  Options opt;
  if (!parse_args(argc, argv, opt)) {
    usage(stderr);
    return 2;
  }
  DiskStore store;
  std::vector<uint8_t> image;
  if (!store.open(opt, image)) return 1;
  auto machine = std::make_unique<amiga::Machine>(opt.machine);
  if (!machine->boot(std::move(image))) {
    fprintf(stderr, "indy500: %s is not a bootable Amiga disk\n", opt.disk.c_str());
    return 1;
  }
  Frontend frontend(opt, *machine);
  if (!frontend.init()) return 1;
  return frontend.run(store);
}
