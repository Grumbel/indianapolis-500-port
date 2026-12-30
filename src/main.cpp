// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Indianapolis 500: Spec-89 -- SDL3 front end.

// Before every include. keymap.hpp includes SDL3/SDL.h, and SDL otherwise
// renames main() to SDL_main. On Windows that makes the startup call WinMain.
#define SDL_MAIN_HANDLED
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include "amiga/machine.hpp"
#include "app_icon.h"
#include "game/controls.hpp"
#include "game/scene.hpp"
#include "game/timeline.hpp"
#include "gl/renderer.hpp"
#include "gl/vr.hpp"
#include "intro.hpp"
#include "keymap.hpp"
#include "look.hpp"
#include "menu.hpp"
#include "pad.hpp"
#include "script.hpp"
#include "settings.hpp"
#include "slots.hpp"
#include "startup_report.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <zlib.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if !defined(_WIN32)
#include <ctime>
#endif
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// pad::raw_button and pad::hat use these numbers. South/east/west/north are Xbox A/B/X/Y.
static_assert(SDL_GAMEPAD_BUTTON_SOUTH == 0 && SDL_GAMEPAD_BUTTON_EAST == 1 && SDL_GAMEPAD_BUTTON_WEST == 2);
static_assert(SDL_GAMEPAD_BUTTON_NORTH == 3 && SDL_GAMEPAD_BUTTON_BACK == 4 && SDL_GAMEPAD_BUTTON_GUIDE == 5);
static_assert(SDL_GAMEPAD_BUTTON_START == 6 && SDL_GAMEPAD_BUTTON_LEFT_STICK == 7);
static_assert(SDL_GAMEPAD_BUTTON_RIGHT_STICK == 8 && SDL_GAMEPAD_BUTTON_LEFT_SHOULDER == 9);
static_assert(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER == 10);
static_assert(SDL_GAMEPAD_BUTTON_DPAD_UP == 11 && SDL_GAMEPAD_BUTTON_DPAD_DOWN == 12);
static_assert(SDL_GAMEPAD_BUTTON_DPAD_LEFT == 13 && SDL_GAMEPAD_BUTTON_DPAD_RIGHT == 14);
static_assert(SDL_GAMEPAD_AXIS_LEFTX == 0 && SDL_GAMEPAD_AXIS_LEFTY == 1 && SDL_GAMEPAD_AXIS_RIGHTX == 2);
static_assert(SDL_GAMEPAD_AXIS_RIGHTY == 3 && SDL_GAMEPAD_AXIS_LEFT_TRIGGER == 4 && SDL_GAMEPAD_AXIS_RIGHT_TRIGGER == 5);
static_assert(pad::BTN_SOUTH == SDL_GAMEPAD_BUTTON_SOUTH && pad::BTN_RIGHT_SHOULDER == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
static_assert(pad::BTN_DPAD_RIGHT == SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
static_assert(SDL_HAT_UP == 0x01 && SDL_HAT_RIGHT == 0x02 && SDL_HAT_DOWN == 0x04 && SDL_HAT_LEFT == 0x08);

namespace fs = std::filesystem;

namespace {

// The web build keeps saves in IndexedDB (the page mounts it). No-op elsewhere.
void persist_files() {
#ifdef __EMSCRIPTEN__
  EM_ASM({ FS.syncfs(false, function(err) { if (err) console.warn("indy89: saving failed", err); }); });
#endif
}

constexpr int AUDIO_RATE = 48000;
constexpr const char* TITLE = "Indianapolis 500: Spec-89";

uint64_t mono_ns() {
#if defined(_WIN32)
  // Same clock as amiga::Machine: QueryPerformanceCounter, not clock_gettime.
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

// Emulated frame bundled with the scene timeline so the render thread can
// interpolate and draw without touching the running Machine.
struct PublishedFrame {
  gl::Frame frame;
  game::Timeline timeline;
  uint64_t seq = 0;
  uint64_t published_ns = 0;
  double fps = 60.0;
  bool cockpit = true;
};

// Triple-buffered mailbox: emulation writes to write_, swaps into ready_;
// rendering swaps ready_ into read_. Neither thread allocates or blocks on
// the other's work.
class FrameMailbox {
public:
  PublishedFrame& write_slot() { return slots_[write_]; }

  void publish() {
    {
      std::lock_guard lock(mutex_);
      write_slot().seq = ++seq_;
      std::swap(write_, ready_);
      has_ready_ = true;
    }
    cv_.notify_one();
  }

  bool fetch(uint64_t seen_seq, std::chrono::nanoseconds timeout, bool wait) {
    std::unique_lock lock(mutex_);
    if (wait && seq_ == seen_seq)
      cv_.wait_for(lock, timeout, [&] { return seq_ != seen_seq || wake_; });
    wake_ = false;
    if (!has_ready_ || seq_ == seen_seq) return false;
    std::swap(read_, ready_);
    has_ready_ = false;
    return true;
  }

  void wake() {
    {
      std::lock_guard lock(mutex_);
      wake_ = true;
    }
    cv_.notify_one();
  }

  const PublishedFrame& read_slot() const { return slots_[read_]; }
  bool has_frame() const { return slots_[read_].seq != 0; }

private:
  PublishedFrame slots_[3];
  int write_ = 0, ready_ = 1, read_ = 2;
  uint64_t seq_ = 0;
  bool has_ready_ = false;
  bool wake_ = false;
  std::mutex mutex_;
  std::condition_variable cv_;
};

struct EmuCmd {
  enum class Kind { Key, MouseMove, MouseButton, Joystick, Tap, TapPrevItem, ShowPitCrew, ApplySettings };
  Kind kind = Kind::Key;
  int a = 0, b = 0, c = 0, d = 0, e = 0;
  float sens = 1.0f;
};

struct MainCmd {
  enum class Kind { MenuToggle, MenuKey, Look, Button, Set };
  Kind kind = Kind::Look;
  std::string text;
  int a = 0;
  bool b = false;
  float x = 0, y = 0;
};

struct ShotRequest {
  std::string path;
  int w = 0, h = 0;
  bool smooth = false, vr = false;
  float yaw = 0, pitch = 0, roll = 0;
  bool pending = false;
};

struct Options {
  amiga::Machine::Config machine;
  std::string disk, script, wav;
  bool show_paths = false;
  int scale = 3, cpu_speed = 0;
  bool fullscreen = false, original = false, headless = false, save = true, skip_intro = false, vr = false, stats = false;
#if defined(INDY89_GLES) && !defined(__EMSCRIPTEN__)
  bool handheld = true;  // see gl::Renderer
#else
  bool handheld = false;
#endif
  int opengl = -1;  // -1: if there is a window
  int msaa = 8;
  long frames = -1;
};

void usage(FILE* out) {
  fprintf(out,
          "Usage: indy89 [options] [DISK]\n"
          "\n"
          "DISK is the original game disk, an ADF image or a ZIP file with one inside.\n"
          "With no DISK, indy89 uses an ADF or ZIP file in the current directory.\n"
          "\n"
          "  --pal              50 Hz PAL Amiga (default: 60 Hz NTSC)\n"
          "  --cpu-speed N      N times the speed of the Amiga 500's CPU (1-16); changes the\n"
          "                     setting in the menu (default there: 8; headless: 1)\n"
          "  --disk-speed N     N times the speed of the disk drive (1-100, default 1)\n"
          "  --skip-intro       go straight to the game's menu this time; \"Skip intro\"\n"
          "                     in the menu keeps the choice\n"
          "  --scale N          window size, N x 320x240 (default 3)\n"
          "  -f, --fullscreen   start in full screen (toggle: F11 or Alt+Return)\n"
          "  --original         start with the original's 3D view (Alt+G switches)\n"
          "  --no-opengl        show only the original's picture\n"
          "  --opengl           use OpenGL also without a window\n"
          "  --vr               start in a headset (OpenXR, see docs/vr.md); the menu can turn it on or to auto\n"
          "  --msaa N           antialiasing samples (1-16, default 8)\n"
          "  --config-dir DIR   where settings are kept (default: $XDG_CONFIG_HOME/indy89)\n"
          "  --state-dir DIR    where changes to the disk and savestates are kept\n"
          "                     (default: $XDG_STATE_HOME/indy89)\n"
          "  --show-paths       print these directories and exit\n"
          "  --no-save          discard changes to the disk\n"
          "  -h, --help         print this and exit\n"
          "  -v, --version      print the version and exit\n"
          "\n"
          "Testing:\n"
          "  --headless         no window and no sound, as fast as possible\n"
          "  --script FILE      play back scripted input (see src/script.hpp)\n"
          "  --frames N         quit after N frames\n"
          "  --wav FILE         record the sound\n"
          "  --handheld         draw as on the R36S: less memory traffic, less exact depth\n"
          "  --stats            print host time in the CPU, blitter, display and disk\n"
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
      fprintf(stderr, "indy89: %s: %s\n", opt.disk.c_str(), error.c_str());
      return false;
    }
    checksum_ = uint32_t(crc32(0, image.data(), uInt(image.size())));
    dir_ = user_path(USER_STATE);
    if (dir_.empty()) return true;
    char name[32];
    snprintf(name, sizeof name, "disk-%08x", checksum_);
    states_ = dir_ / "savestates" / name;
    if (!opt.save) return true;
    path_ = dir_ / "files" / (std::string(name) + ".adf");
    if (!fs::exists(path_)) return true;
    std::vector<uint8_t> saved = amiga::load_disk_image(path_.string(), error);
    if (saved.empty()) {
      fprintf(stderr, "indy89: %s: %s\n", path_.string().c_str(), error.c_str());
      return false;
    }
    image = std::move(saved);
    loaded_save_ = true;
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
    if (!out || ec) fprintf(stderr, "indy89: cannot save the disk to %s\n", path_.string().c_str());
    else persist_files();
  }

  uint32_t checksum() const { return checksum_; }
  const fs::path& dir() const { return dir_; }
  const fs::path& save_path() const { return path_; }
  const fs::path& states_dir() const { return states_; }
  bool loaded_save() const { return loaded_save_; }
  fs::path state(int slot) const { return states_.empty() ? states_ : states_ / ("slot-" + std::to_string(slot) + ".state"); }

private:
  fs::path dir_, path_, states_;
  uint32_t checksum_ = 0;  // of the original disk
  bool loaded_save_ = false;
  uint64_t seen_ = 0, saved_ = 0;
  int idle_ = 0;
};

class Frontend : public amiga::Host {
public:
  Frontend(const Options& opt, amiga::Machine& machine, DiskStore& store)
      : opt_(opt), m_(machine), store_(store), controls_(machine) {}

  ~Frontend() override {
    if (audio_) SDL_DestroyAudioStream(audio_);
    if (pedals_) SDL_CloseJoystick(pedals_);
    if (pad_) SDL_CloseGamepad(pad_);
    if (joy_) SDL_CloseJoystick(joy_);
    if (menu_tex_) SDL_DestroyTexture(menu_tex_);
    if (tex_) SDL_DestroyTexture(tex_);
    if (ren_) SDL_DestroyRenderer(ren_);
    vr_.reset();
    gl_.reset();
    if (context_) SDL_GL_DestroyContext(context_);
    if (win_) SDL_DestroyWindow(win_);
    if (!opt_.headless || use_gl_) SDL_Quit();
  }

  bool init() {
    SDL_SetMainReady();
#ifdef INDY89_GLES
    // Mali (ArkOS on the R36S) and WebGL: an ES context, not desktop GL.
    // Set before SDL_Init so the video driver does not try GLX.
    SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "1");
#endif
#ifdef SDL_HINT_KMSDRM_ATOMIC
    // SDL's atomic way needs a fence extension that Mali's EGL does not have on
    // the R36S. Without it each swap waits until the picture is on the display,
    // and the GPU then waits for the CPU: every other refresh is missed. The
    // old way queues the picture.
    if (opt_.handheld) SDL_SetHint(SDL_HINT_KMSDRM_ATOMIC, "0");
#endif
    if (!opt_.script.empty() && !load_script(opt_.script, script_)) {
      fprintf(stderr, "indy89: cannot read %s\n", opt_.script.c_str());
      return false;
    }
    if (!opt_.wav.empty() && !wav_.open(opt_.wav)) {
      fprintf(stderr, "indy89: cannot write %s\n", opt_.wav.c_str());
      return false;
    }
    if (opt_.vr && (opt_.headless || opt_.opengl == 0)) {
      fprintf(stderr, "indy89: --vr needs a window and OpenGL\n");
      return false;
    }
    use_gl_ = opt_.opengl < 0 ? !opt_.headless : opt_.opengl != 0;
    if (!opt_.headless) {
      const fs::path dir = user_path(USER_CONFIG);
      if (!dir.empty()) {
        settings_path_ = dir / "settings.conf";
        std::error_code ec;
        settings_loaded_ = fs::is_regular_file(settings_path_, ec);
        settings_.load(settings_path_);
      }
    }
    if (opt_.original) settings_.new_view = 0;
    if (opt_.cpu_speed) settings_.cpu_speed = opt_.cpu_speed;
    else if (opt_.headless) settings_.cpu_speed = 1;
    apply_settings();
    if (opt_.headless) {
      if (!use_gl_) {
        print_startup_info();
        return true;
      }
      // The offscreen driver draws with EGL. Windows desktop GL is WGL, so a
      // hidden window is used there instead. SDL_VIDEODRIVER overrides this.
#ifndef _WIN32
      SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
#endif
      if (!SDL_Init(SDL_INIT_VIDEO)) return sdl_error("SDL_Init");
      if (!open_gl_window(SDL_WINDOW_HIDDEN)) return false;
      print_startup_info();
      return true;
    }
    // With a headset the window often does not have the focus.
    if (opt_.vr) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) return sdl_error("SDL_Init");
    const SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | (opt_.fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
    if (use_gl_ && !open_gl_window(flags)) {
      if (opt_.opengl > 0 || opt_.vr) return false;
      fprintf(stderr, "indy89: continuing without OpenGL\n");
      scene_.reset();
      gl_.reset();
      if (context_) SDL_GL_DestroyContext(context_);
      if (win_) SDL_DestroyWindow(win_);
      context_ = nullptr;
      win_ = nullptr;
      use_gl_ = false;
    }
    if (!use_gl_ && !open_window(flags)) return false;
    if (opt_.vr) {
      if (const std::string error = start_headset(); !error.empty()) {
        fprintf(stderr, "indy89: --vr: %s\n", error.c_str());
        return false;
      }
      headset_ = HeadsetMode::On;
    }
    SDL_AudioSpec want{};
    want.freq = AUDIO_RATE;
    want.format = SDL_AUDIO_S16;
    want.channels = 2;
    // The queue is filled from pace(). The device starts paused.
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
    audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, nullptr, nullptr);
    if (audio_) SDL_ResumeAudioStreamDevice(audio_);
    else fprintf(stderr, "indy89: no sound: %s\n", SDL_GetError());
    print_startup_info();
    next_frame_ = SDL_GetPerformanceCounter();
    return true;
  }

private:
  bool open_window(SDL_WindowFlags flags) {
    win_ = SDL_CreateWindow(TITLE, 320 * opt_.scale, 240 * opt_.scale, flags);
    if (!win_) return sdl_error("SDL_CreateWindow");
    app_icon_set(win_);
    ren_ = SDL_CreateRenderer(win_, nullptr);
    if (!ren_) return sdl_error("SDL_CreateRenderer");
    // 320x200 fills a 4:3 screen on an NTSC monitor.
    SDL_SetRenderLogicalPresentation(ren_, 640, 480, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    tex_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, amiga::FB_W, amiga::FB_H);
    menu_tex_ = SDL_CreateTexture(ren_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, Menu::W, Menu::H);
    if (!tex_ || !menu_tex_) return sdl_error("SDL_CreateTexture");
    SDL_SetTextureScaleMode(tex_, SDL_SCALEMODE_NEAREST);
    SDL_SetTextureScaleMode(menu_tex_, SDL_SCALEMODE_LINEAR);
    SDL_SetTextureBlendMode(menu_tex_, SDL_BLENDMODE_BLEND);
    return true;
  }

  bool open_gl_window(SDL_WindowFlags flags) {
#ifdef INDY89_GLES
    // ES 3.0 is this renderer's OpenGL 3.3 (texture arrays, integer attributes,
    // multisample resolve). Do not pin channel sizes: that has failed to
    // create an EGL surface on ArkOS.
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#endif
    if (opt_.handheld) {
      // Of the window itself. Without it the renderer uses buffers of its own.
      SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
      SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
      SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, opt_.msaa > 1);
      SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, opt_.msaa > 1 ? opt_.msaa : 0);
    }
    for (int attempt = 0; !context_ && attempt < (opt_.handheld ? 2 : 1); ++attempt) {
      if (attempt) {
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
      }
      if (win_) SDL_DestroyWindow(win_);
      win_ = SDL_CreateWindow(TITLE, 320 * opt_.scale, 240 * opt_.scale, flags | SDL_WINDOW_OPENGL);
      if (win_) context_ = SDL_GL_CreateContext(win_);
    }
    if (!win_) return sdl_error("SDL_CreateWindow");
    app_icon_set(win_);
    if (!context_) return sdl_error(
#ifdef INDY89_GLES
        "OpenGL ES 3.0"
#else
        "OpenGL 3.3"
#endif
    );
    // pace() keeps the time. A handheld's display is always the whole screen, and
    // the emulation has a thread of its own: there every refresh gets a picture.
    vsync_ = opt_.handheld && !opt_.headless && SDL_GL_SetSwapInterval(1);
    if (!vsync_) SDL_GL_SetSwapInterval(0);
    scene_ = std::make_unique<game::SceneCapture>(m_);
    gl_ = std::make_unique<gl::Renderer>(opt_.msaa, opt_.handheld);
    if (gl_->ok()) return true;
    fprintf(stderr, "indy89: OpenGL: %s\n", gl_->error().c_str());
    return false;
  }

public:
  int run() {
    m_.set_host(this);
    if (opt_.stats) {
      m_.enable_host_time();
      stat_start_ = mono_ns();
    }
#ifdef __EMSCRIPTEN__
    if (opt_.skip_intro || settings_.skip_intro) begin_skip();
    // A blocking loop never returns to the browser, so input and WebGL stall.
    emscripten_set_main_loop_arg([](void* p) {
      auto* self = static_cast<Frontend*>(p);
      if (!self->tick()) {
        self->finish();
        emscripten_cancel_main_loop();
      }
    }, this, 0, 1);
    return 0;
#else
    threaded_ = gl_ && !opt_.headless;
    if (opt_.skip_intro || settings_.skip_intro) begin_skip();
    if (threaded_) return run_threaded();
    while (tick()) {}
    finish();
    return m_.halted() ? 1 : 0;
#endif
  }

private:
#ifndef __EMSCRIPTEN__
  int run_threaded() {
    want_cpu_speed_.store(settings_.cpu_speed);
    want_sens_.store(float(settings_.steering) / 100);
    want_linear_.store(settings_.steer_response == int(pad::Response::Linear));
    emu_thread_ = std::thread([this] { emu_main(); });

    uint64_t seen_seq = 0;
    uint64_t last_render_ns = mono_ns();
    while (!quit_.load()) {
      const bool had_input = poll_events();
      drain_main_cmds();
      sync_emu_pause();
      if (quit_.load()) break;
      if (had_input) menu_dirty_ = true;

      if (handle_shot_request(seen_seq)) continue;

      const bool menu_open = menu_.open();
      const bool want_smooth = settings_.new_view && settings_.smooth && !menu_open;
      const double target_hz = display_refresh_rate();
      const uint64_t target_ns = uint64_t(1e9 / target_hz);
      const uint64_t now_ns = mono_ns();
      const uint64_t elapsed_ns = now_ns - last_render_ns;

      const bool have_frame = mailbox_.has_frame();
      const bool interpolating = have_frame && want_smooth && mailbox_.read_slot().frame.has_scene &&
                                 !mailbox_.read_slot().timeline.empty();

      bool got_new = false;
      bool handled_shot = false;
      if (vr_) {
        got_new = mailbox_.fetch(seen_seq, {}, false);
      } else if (interpolating) {
        // Pace to the display refresh rate and pick up the latest frame when
        // it is time to draw, avoiding double-renders when emulation and
        // display are both near 60 Hz.
        if (elapsed_ns < target_ns && !menu_dirty_ && !vsync_) {
          const auto wait = std::chrono::nanoseconds(target_ns - elapsed_ns);
          const uint64_t wait_until = now_ns + uint64_t(wait.count());
          for (;;) {
            const uint64_t cur = mono_ns();
            if (cur >= wait_until || quit_.load()) break;
            if (mailbox_.fetch(seen_seq, std::chrono::nanoseconds(wait_until - cur), true)) {
              seen_seq = mailbox_.read_slot().seq;
              if (mailbox_.read_slot().frame.has_scene && !mailbox_.read_slot().cockpit)
                head_.center();
              got_new = true;
            }
            if (handle_shot_request(seen_seq)) { handled_shot = true; break; }
          }
        } else {
          got_new = mailbox_.fetch(seen_seq, {}, false);
        }
      } else {
        const auto wait = std::chrono::milliseconds(8);
        got_new = mailbox_.fetch(seen_seq, wait, !menu_dirty_);
      }
      if (handled_shot) continue;
      if (got_new) {
        seen_seq = mailbox_.read_slot().seq;
        if (mailbox_.read_slot().frame.has_scene && !mailbox_.read_slot().cockpit)
          head_.center();
      }
      if (handle_shot_request(seen_seq)) continue;
      if (quit_.load()) break;

      const uint64_t render_now = mono_ns();
      const double head_dt = std::clamp(double(render_now - last_render_ns) / 1e9, 0.0, 0.05);
      if (!menu_open) head_.advance(head_dt);

      const bool need_draw = vr_ || got_new || menu_dirty_ || interpolating ||
                             (mailbox_.has_frame() && elapsed_ns >= uint64_t(1e9 / 30.0));
      if (!need_draw) continue;

      last_render_ns = render_now;
      menu_dirty_ = false;
      if (mailbox_.has_frame()) {
        const PublishedFrame& pf = mailbox_.read_slot();
        double ahead = 0;
        if (want_smooth && pf.frame.has_scene && !pf.timeline.empty())
          ahead = std::clamp((double(picture_time(render_now, target_ns)) - double(pf.published_ns)) / 1e9, 0.0, 2.0 / pf.fps);
        if (!vr_picture(pf, ahead)) present_frame(pf, ahead);
      } else {
        SDL_Delay(2);
      }
    }

    quit_.store(true);
    set_emu_paused(false);
    emu_cv_.notify_all();
    {
      std::lock_guard lock(shot_mutex_);
      shot_cv_.notify_all();
    }
    if (emu_thread_.joinable()) emu_thread_.join();
    finish();
    return m_.halted() ? 1 : 0;
  }

  // When the picture that is drawn now counts as seen. The swap returns a bit
  // earlier or later each time, but the display's refreshes are regular, and
  // so has to be the motion.
  uint64_t picture_time(uint64_t now, uint64_t period) {
    if (!vsync_) return now;
    const double next = picture_ns_ + double(period), error = double(now) - next;
    if (std::abs(error) > 4 * double(period)) picture_ns_ = double(now);
    else picture_ns_ = next + std::round(error / double(period)) * double(period);
    picture_ns_ += (double(now) - picture_ns_) * 0.05;
    return uint64_t(picture_ns_);
  }

  void emu_main() {
    next_frame_ = SDL_GetPerformanceCounter();
    while (!quit_.load() && !m_.halted()) {
      {
        std::unique_lock lock(emu_mutex_);
        if (emu_paused_) {
          emu_parked_ = true;
          emu_cv_.notify_all();
          emu_cv_.wait(lock, [&] { return !emu_paused_ || quit_.load(); });
          emu_parked_ = false;
          emu_cv_.notify_all();
          if (quit_.load()) break;
          next_frame_ = SDL_GetPerformanceCounter();
        }
      }
      if (skipping_.load()) {
        if (!tick_skip()) break;
        continue;
      }
      drain_emu_cmds();
      run_script();
      if (quit_.load()) break;
      if (scene_) {
        const uint64_t t = opt_.stats ? mono_ns() : 0;
        scene_->update();
        if (opt_.stats) stat_scene_ += mono_ns() - t;
      }
      controls_.update();
      ctrl_driving_.store(controls_.driving());
      ctrl_screen_.store(controls_.screen());
      ctrl_in_pit_box_.store(controls_.in_pit_box());
      m_.run_frame();
      store_.update(m_.floppy);
      if (opt_.frames >= 0 && m_.frame_count() >= uint64_t(opt_.frames)) {
        quit_.store(true);
        break;
      }
    }
    {
      std::lock_guard lock(emu_mutex_);
      emu_parked_ = true;
      emu_done_ = true;
    }
    emu_cv_.notify_all();
    quit_.store(true);
    mailbox_.wake();
  }

  void publish_frame(bool cockpit = true) {
    const uint64_t t0 = opt_.stats ? mono_ns() : 0;
    PublishedFrame& pf = mailbox_.write_slot();
    capture_frame(m_, *scene_, pf.frame);
    pf.timeline = timeline_;
    // When the frame is due, not when it is done: some take longer than others.
    const double late = double(Sint64(SDL_GetPerformanceCounter() - next_frame_)) / double(SDL_GetPerformanceFrequency());
    pf.published_ns = mono_ns() - uint64_t(int64_t(std::clamp(late, -0.1, 0.1) * 1e9));
    pf.fps = m_.frames_per_second();
    pf.cockpit = cockpit;
    mailbox_.publish();
    if (opt_.stats) stat_publish_ += mono_ns() - t0;
  }

  void set_emu_paused(bool paused) {
    if (!threaded_) return;
    std::unique_lock lock(emu_mutex_);
    emu_paused_ = paused;
    emu_cv_.notify_all();
    if (paused) emu_cv_.wait(lock, [&] { return emu_parked_ || emu_done_; });
  }

  void sync_emu_pause() {
    if (!threaded_) return;
    const bool want = menu_.open();
    if (want == emu_was_paused_) return;
    emu_was_paused_ = want;
    set_emu_paused(want);
  }

  void push_emu_cmd(const EmuCmd& cmd) {
    std::lock_guard lock(cmd_mutex_);
    emu_cmds_.push_back(cmd);
  }

  void drain_emu_cmds() {
    std::deque<EmuCmd> cmds;
    {
      std::lock_guard lock(cmd_mutex_);
      cmds.swap(emu_cmds_);
    }
    for (const EmuCmd& c : cmds) {
      switch (c.kind) {
        case EmuCmd::Kind::Key: m_.key(uint8_t(c.a), c.b != 0); break;
        case EmuCmd::Kind::MouseMove: m_.mouse_move(c.a, c.b); break;
        case EmuCmd::Kind::MouseButton: m_.mouse_button(c.a, c.b != 0); break;
        case EmuCmd::Kind::Joystick: m_.joystick(c.a != 0, c.b != 0, c.c != 0, c.d != 0, c.e != 0); break;
        case EmuCmd::Kind::Tap:
          m_.key(uint8_t(c.a), true);
          releases_.push_back({m_.frame_count() + uint64_t(c.b), uint8_t(c.a)});
          break;
        case EmuCmd::Kind::TapPrevItem:
          if (!c.a) {
            m_.key(uint8_t(c.b), true);
            releases_.push_back({m_.frame_count() + 4, uint8_t(c.b)});
          }
          m_.key(uint8_t(c.c), true);
          releases_.push_back({m_.frame_count() + 3, uint8_t(c.c)});
          break;
        case EmuCmd::Kind::ShowPitCrew: controls_.show_pit_crew(); break;
        case EmuCmd::Kind::ApplySettings:
          m_.set_cpu_speed(c.a);
          controls_.set_linear(c.b != 0);
          controls_.set_sensitivity(c.sens);
          break;
      }
    }
    if (ctrl_dirty_.exchange(false)) {
      controls_.set(ctrl_steer_.load(), ctrl_throttle_.load(), ctrl_brake_.load());
      controls_.hold(ctrl_hold_.load());
      controls_.set_linear(ctrl_linear_.load());
    }
  }

  void push_main_cmd(MainCmd cmd) {
    std::lock_guard lock(main_cmd_mutex_);
    main_cmds_.push_back(std::move(cmd));
  }

  void drain_main_cmds() {
    if (clear_held_.exchange(false)) {
      for (bool& held : held_) held = false;
      head_.center();
    }
    std::deque<MainCmd> cmds;
    {
      std::lock_guard lock(main_cmd_mutex_);
      cmds.swap(main_cmds_);
    }
    for (const MainCmd& c : cmds) {
      switch (c.kind) {
        case MainCmd::Kind::MenuToggle: toggle_menu(); break;
        case MainCmd::Kind::MenuKey: menu_.key(Menu::Key(c.a)); break;
        case MainCmd::Kind::Look: head_.stick(c.x, c.y); break;
        case MainCmd::Kind::Button: script_button(SDL_GamepadButton(c.a), c.b); break;
        case MainCmd::Kind::Set:
          settings_.each([&](const char* key, int& value, int least, int most) {
            if (c.text == key) value = std::clamp(c.a, least, most);
          });
          head_.set_mode(Head::Mode(settings_.look));
          menu_dirty_ = true;
          break;
      }
    }
  }

  bool handle_shot_request(uint64_t& seen_seq) {
    ShotRequest req;
    {
      std::lock_guard lock(shot_mutex_);
      if (!shot_req_.pending) return false;
      req = shot_req_;
    }
    if (mailbox_.fetch(seen_seq, {}, false)) {
      seen_seq = mailbox_.read_slot().seq;
      if (mailbox_.read_slot().frame.has_scene && !mailbox_.read_slot().cockpit)
        head_.center();
    }
    const PublishedFrame& pf = mailbox_.read_slot();
    if (req.vr) {
      if (!write_eyes(pf, req.path, req.yaw, req.pitch, req.roll))
        fprintf(stderr, "indy89: cannot write %s\n", req.path.c_str());
    } else {
      send_menu();
      const game::Snapshot snap = pf.timeline.at(req.smooth);
      if (!write_ppm(req.path, gl_->picture(pf.frame, pf.timeline.empty() ? nullptr : &snap, look(), window(), req.w, req.h),
                     req.w, req.h, 1))
        fprintf(stderr, "indy89: cannot write %s\n", req.path.c_str());
    }
    {
      std::lock_guard lock(shot_mutex_);
      shot_req_.pending = false;
    }
    shot_cv_.notify_all();
    return true;
  }

#endif
  double display_refresh_rate() const {
    if (!win_) return 60.0;
    const SDL_DisplayID display = SDL_GetDisplayForWindow(win_);
    const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr;
    if (!mode || mode->refresh_rate <= 0) return 60.0;
    return std::clamp(double(mode->refresh_rate), 30.0, 240.0);
  }

  void send_key(uint8_t rawkey, bool down) {
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) { push_emu_cmd({EmuCmd::Kind::Key, rawkey, down ? 1 : 0}); return; }
#endif
    m_.key(rawkey, down);
  }
  void send_mouse_move(int dx, int dy) {
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) { push_emu_cmd({EmuCmd::Kind::MouseMove, dx, dy}); return; }
#endif
    m_.mouse_move(dx, dy);
  }
  void send_mouse_button(int button, bool down) {
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) { push_emu_cmd({EmuCmd::Kind::MouseButton, button, down ? 1 : 0}); return; }
#endif
    m_.mouse_button(button, down);
  }
  void send_joystick(bool up, bool down, bool left, bool right, bool fire) {
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) { push_emu_cmd({EmuCmd::Kind::Joystick, up, down, left, right, fire}); return; }
#endif
    m_.joystick(up, down, left, right, fire);
  }
  void send_controls(float steer, float throttle, float brake) {
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) {
      ctrl_steer_.store(steer);
      ctrl_throttle_.store(throttle);
      ctrl_brake_.store(brake);
      ctrl_dirty_.store(true);
      return;
    }
#endif
    controls_.set(steer, throttle, brake);
  }
  void send_hold(bool on) {
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) {
      ctrl_hold_.store(on);
      ctrl_dirty_.store(true);
      return;
    }
#endif
    controls_.hold(on);
  }
  void send_linear(bool linear) {
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) {
      ctrl_linear_.store(linear);
      ctrl_dirty_.store(true);
      return;
    }
#endif
    controls_.set_linear(linear);
  }
  void send_show_pit_crew() {
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) { push_emu_cmd({EmuCmd::Kind::ShowPitCrew}); return; }
#endif
    controls_.show_pit_crew();
  }
  bool is_driving() const { return threaded_ ? ctrl_driving_.load() : controls_.driving(); }
  int current_screen() const { return threaded_ ? ctrl_screen_.load() : controls_.screen(); }
  bool is_in_pit_box() const { return threaded_ ? ctrl_in_pit_box_.load() : controls_.in_pit_box(); }

  void finish() {
    if (opt_.stats) print_stats();
    store_.update(m_.floppy, true);
  }

  void print_startup_info() const {
    report_program("indy89", INDY89_VERSION);
    user_dirs_show(stderr);
    fprintf(stderr, "  disk:        %s (crc32 %08x)\n", opt_.disk.c_str(), store_.checksum());
    if (!opt_.save)
      fprintf(stderr, "  save disk:   disabled (--no-save)\n");
    else if (store_.save_path().empty())
      fprintf(stderr, "  save disk:   disabled (no save directory)\n");
    else
      fprintf(stderr, "  save disk:   %s (%s)\n", store_.save_path().string().c_str(),
             store_.loaded_save() ? "loaded" : "new, written on change");
    if (store_.dir().empty())
      fprintf(stderr, "  save dir:    none (no home directory)\n");
    else
      fprintf(stderr, "  save dir:    %s\n", store_.dir().string().c_str());
    if (store_.states_dir().empty())
      fprintf(stderr, "  savestates:  none (no home directory)\n");
    else
      fprintf(stderr, "  savestates:  %s\n", store_.states_dir().string().c_str());
    if (opt_.headless)
      fprintf(stderr, "  config:      disabled (headless)\n");
    else if (settings_path_.empty())
      fprintf(stderr, "  config:      none (no home directory)\n");
    else
      fprintf(stderr, "  config:      %s (%s)\n", settings_path_.string().c_str(),
             settings_loaded_ ? "loaded" : "defaults");
    fprintf(stderr, "  system:      %s (%.2f Hz), cpu %dx, disk %dx\n",
           opt_.machine.video == amiga::Video::PAL ? "PAL" : "NTSC", m_.frames_per_second(),
           settings_.cpu_speed, opt_.machine.disk_speed);
    if (gl_) {
#ifdef INDY89_GLES
      const char* gl_api = "OpenGL ES 3.0";
#else
      const char* gl_api = "OpenGL 3.3";
#endif
#ifndef _WIN32
      const char* where = opt_.headless ? " (offscreen)" : "";
#else
      const char* where = "";
#endif
      if (opt_.msaa > 1)
        fprintf(stderr, "  renderer:    %s%s, MSAA %dx\n", gl_api, where, opt_.msaa);
      else
        fprintf(stderr, "  renderer:    %s%s, no MSAA\n", gl_api, where);
    } else {
      fprintf(stderr, "  renderer:    %s\n", opt_.headless ? "none (headless)" : "software (original picture)");
    }
    if (vr_) fprintf(stderr, "  headset:     %s (OpenXR)\n", vr_->description().c_str());
    if (opt_.headless)
      fprintf(stderr, "  audio:       disabled (headless)\n");
    else if (audio_)
      fprintf(stderr, "  audio:       %d Hz stereo\n", AUDIO_RATE);
    else
      fprintf(stderr, "  audio:       none\n");
    if (opt_.skip_intro || settings_.skip_intro)
      fprintf(stderr, "  skip intro:  on (%s)\n", opt_.skip_intro ? "--skip-intro" : "config");
    if (!opt_.script.empty()) fprintf(stderr, "  script:      %s\n", opt_.script.c_str());
    if (!opt_.wav.empty()) fprintf(stderr, "  wav:         %s\n", opt_.wav.c_str());
    if (opt_.frames >= 0) fprintf(stderr, "  frames:      %ld\n", opt_.frames);
    if (!opt_.headless) {
      fprintf(stderr, "  controls:    F12 menu, F11/Alt+Return fullscreen");
      if (gl_) fprintf(stderr, ", Alt+G original/OpenGL");
      if (vr_) fprintf(stderr, ", Ctrl+R recenter VR");
      fprintf(stderr, "\n");
    }
    
    if (win_) report_video(win_);
    if (ren_) report_renderer(ren_);
    if (audio_) report_audio(SDL_GetAudioStreamDevice(audio_));
  }

  void print_stats() const {
    const uint64_t frames = m_.frame_count();
    const double wall = double(mono_ns() - stat_start_) / 1e9;
    const double emu = frames / m_.frames_per_second();
    const amiga::Machine::HostTime& t = m_.host_time();
    fprintf(stderr, "stats: %llu frames, %.2f s emulated, %.2f s wall (%.2fx)\n",
            (unsigned long long)frames, emu, wall, wall > 0 ? emu / wall : 0);
    auto row = [&](const char* name, uint64_t ns, uint64_t count) {
      const double ms = double(ns) / 1e6;
      fprintf(stderr, "  %-12s %8.0f ms  %6.2f ms/frame\n", name, ms, count ? ms / double(count) : 0);
    };
    row("cpu", t.cpu, frames);
    row("blitter", t.blit, frames);
    row("display", t.display, frames);
    row("disk", t.disk, frames);
    row("audio", t.audio, frames);
    row("hooks", t.hooks, frames);
    row("chip rest", t.rest, frames);
    row("scene", stat_scene_, frames);
    if (threaded_) {
      row("publish", stat_publish_, frames);
      row("pace", stat_pace_, frames);
      const uint64_t accounted = t.cpu + t.blit + t.display + t.disk + t.audio + t.hooks + t.rest
                               + stat_scene_ + stat_publish_ + stat_pace_;
      row("unaccounted", uint64_t(std::max(0.0, wall * 1e9 - double(accounted))), frames);
    } else {
      row("gl draw", stat_draw_, frames);
      row("gl swap", stat_swap_, frames);
      row("soft present", stat_soft_, frames);
      row("pace", stat_pace_, frames);
      const uint64_t accounted = t.cpu + t.blit + t.display + t.disk + t.audio + t.hooks + t.rest
                               + stat_scene_ + stat_draw_ + stat_swap_ + stat_soft_ + stat_pace_;
      row("unaccounted", uint64_t(std::max(0.0, wall * 1e9 - double(accounted))), frames);
    }
    fprintf(stderr, "  blits %llu, words %llu; disk words %llu\n",
            (unsigned long long)t.blits, (unsigned long long)t.blit_words, (unsigned long long)t.disk_words);
    if (threaded_) {
      const double rfps = wall > 0 ? double(stat_render_frames_) / wall : 0;
      fprintf(stderr, "render: %llu frames (%.1f fps)\n", (unsigned long long)stat_render_frames_, rfps);
      row("gl draw", stat_draw_, stat_render_frames_);
      row("gl swap", stat_swap_, stat_render_frames_);
      if (stat_intervals_.size() > 1) {
        std::vector<float> v = stat_intervals_;
        std::sort(v.begin(), v.end());
        double sum = 0;
        for (float ms : v) sum += ms;
        auto part = [&v](double p) { return double(v[size_t(p * double(v.size() - 1))]); };
        const double refresh = 1000 / display_refresh_rate();
        fprintf(stderr, "3D view: %zu pictures, %.1f fps; ms between them: median %.1f, 99%% %.1f, most %.1f; %td later than a refresh of %.1f ms\n",
                v.size(), 1000 * double(v.size()) / sum, part(0.5), part(0.99), part(1),
                v.end() - std::upper_bound(v.begin(), v.end(), float(refresh * 1.5)), refresh);
      }
      fprintf(stderr, "emulation: %llu frames not done in time\n", (unsigned long long)stat_late_);
    }
  }

  void begin_skip() {
    skipping_.store(true);
    m_.set_disk_speed(100);
    m_.set_cpu_speed(1);  // less work for the host
  }

  void end_skip() {
    skipping_.store(false);
    m_.set_disk_speed(opt_.machine.disk_speed);
    if (threaded_) {
      m_.set_cpu_speed(want_cpu_speed_.load());
      controls_.set_sensitivity(want_sens_.load());
      controls_.set_linear(want_linear_.load());
    } else {
      apply_settings();
    }
    store_.update(m_.floppy);
    next_frame_ = SDL_GetPerformanceCounter();
  }

  // One emulated frame, or a slice of --skip-intro. False when it is time to stop.
  bool tick() {
    if (quit_.load() || m_.halted()) return false;
    if (skipping_.load()) return tick_skip();
#ifdef __EMSCRIPTEN__
    // Once per screen refresh. Skip the call until the Amiga's next frame is due.
    if (!(menu_.open() && !opt_.headless) && next_frame_ != 0) {
      const Uint64 now = SDL_GetPerformanceCounter();
      if (now + SDL_GetPerformanceFrequency() / 1000 < next_frame_) return true;
    }
#endif
    run_script();
    if (!opt_.headless) poll_events();
    if (quit_.load()) return false;
    if (menu_.open() && !opt_.headless) {  // the game waits
      if (!vr_picture(0)) {
        present();
#ifndef __EMSCRIPTEN__
        SDL_Delay(10);
#endif
      }
      next_frame_ = SDL_GetPerformanceCounter();
      return true;
    }
    if (scene_) {
      const uint64_t t = opt_.stats ? mono_ns() : 0;
      scene_->update();
      if (opt_.stats) stat_scene_ += mono_ns() - t;
    }
    controls_.update();
    head_.advance(1 / m_.frames_per_second());
    m_.run_frame();
    store_.update(m_.floppy);
    if (opt_.frames >= 0 && m_.frame_count() >= uint64_t(opt_.frames)) return false;
    return true;
  }

  // As fast as possible, with a picture now and then. On the web, a few
  // milliseconds at a time so the page can still draw and be closed.
  bool tick_skip() {
    const Uint64 start = SDL_GetPerformanceCounter();
    const double freq = double(SDL_GetPerformanceFrequency());
#ifdef __EMSCRIPTEN__
    const double budget = 0.012;
#else
    const double budget = 1e9;
#endif
    while (!quit_.load() && !m_.halted()) {
      if (!threaded_ && !opt_.headless) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
          if (e.type == SDL_EVENT_QUIT) quit_.store(true);
          device_event(e);  // the ones that are there from the start are announced now
        }
      }
      if (quit_.load()) return false;
      if (scene_) scene_->update();
      if (!intro_.step(m_)) {
        end_skip();
        return !m_.halted();
      }
      m_.run_frame();
      if (!opt_.headless && m_.frame_count() % 60 == 0) {
#ifndef __EMSCRIPTEN__
        if (threaded_) publish_frame(false);
        else
#endif
        if (!vr_picture(0)) present();
      }
      if (double(SDL_GetPerformanceCounter() - start) / freq > budget) return true;
    }
    return false;
  }

public:

  int audio_rate() const override { return AUDIO_RATE; }

  void frame(const uint32_t*, const int16_t* audio, size_t n) override {
    if (skipping_.load()) return;
    wav_.add(audio, n);
    bool cockpit = true;
    if (scene_) {
      if (const game::Scene* s = gl::displayed_scene(m_, *scene_)) {
        timeline_.show(s->snapshot);
        cockpit = s->snapshot->cockpit;
        if (!cockpit && !threaded_) head_.center();
      }
      timeline_.advance(1 / m_.frames_per_second());
    }
    if (opt_.headless) return;
#ifndef __EMSCRIPTEN__
    if (threaded_) {
      publish_frame(cockpit);
      const uint64_t t = opt_.stats ? mono_ns() : 0;
      pace(audio, n);
      if (opt_.stats) stat_pace_ += mono_ns() - t;
      return;
    }
#endif
    if (!vr_) present();
    const uint64_t t = opt_.stats ? mono_ns() : 0;
    pace(audio, n);
    if (opt_.stats) stat_pace_ += mono_ns() - t;
  }

private:
  // More than one if the display is at least twice as fast as the Amiga's.
  int pictures_per_frame() const {
    const SDL_DisplayID display = SDL_GetDisplayForWindow(win_);
    const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr;
    if (!mode || mode->refresh_rate <= 0) return 1;
    return std::clamp(int(mode->refresh_rate / m_.frames_per_second() + 0.1), 1, 4);
  }

  void present_frame(const PublishedFrame& pf, double ahead = 0) {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(win_, &w, &h);
    if (opt_.stats && !stat_size_) {
      stat_size_ = true;
      fprintf(stderr, "stats: opengl picture %dx%d, msaa %d\n", w, h, opt_.msaa);
    }
    send_menu();
    const game::Snapshot now = pf.timeline.at(settings_.smooth, ahead);
    const uint64_t t0 = opt_.stats ? mono_ns() : 0;
    gl_->draw(pf.frame, settings_.new_view && !pf.timeline.empty() ? &now : nullptr, look(), window(ahead), w, h);
    const uint64_t t1 = opt_.stats ? mono_ns() : 0;
    SDL_GL_SwapWindow(win_);
    if (opt_.stats) {
      const uint64_t t2 = mono_ns();
      stat_draw_ += t1 - t0;
      stat_swap_ += t2 - t1;
      ++stat_render_frames_;
      if (pf.frame.has_scene && stat_last_ns_) stat_intervals_.push_back(float(double(t2 - stat_last_ns_) / 1e6));
      stat_last_ns_ = pf.frame.has_scene ? t2 : 0;
    }
  }

  // `ahead`: seconds after the emulated frame, for faster displays.
  void present(double ahead = 0) {
    if (gl_) {
      int w = 0, h = 0;
      SDL_GetWindowSizeInPixels(win_, &w, &h);
      if (opt_.stats && !stat_size_) {
        stat_size_ = true;
        fprintf(stderr, "stats: opengl picture %dx%d, msaa %d\n", w, h, opt_.msaa);
      }
      capture_frame(m_, *scene_, scratch_frame_);
      send_menu();
      const game::Snapshot now = timeline_.at(settings_.smooth, ahead);
      const uint64_t t0 = opt_.stats ? mono_ns() : 0;
      gl_->draw(scratch_frame_, settings_.new_view && !timeline_.empty() ? &now : nullptr, look(), window(ahead), w, h);
      const uint64_t t1 = opt_.stats ? mono_ns() : 0;
      SDL_GL_SwapWindow(win_);
      if (opt_.stats) {
        const uint64_t t2 = mono_ns();
        stat_draw_ += t1 - t0;
        stat_swap_ += t2 - t1;
      }
      return;
    }
    const uint64_t t0 = opt_.stats ? mono_ns() : 0;
    SDL_UpdateTexture(tex_, nullptr, m_.framebuffer().data(), amiga::FB_W * 4);
    SDL_SetRenderDrawColor(ren_, 0, 0, 0, 255);
    SDL_RenderClear(ren_);
    SDL_RenderTexture(ren_, tex_, nullptr, nullptr);
    if (menu_.open()) {
      SDL_UpdateTexture(menu_tex_, nullptr, draw_menu().data(), Menu::W * 4);
      SDL_RenderTexture(ren_, menu_tex_, nullptr, nullptr);
    }
    SDL_RenderPresent(ren_);
    if (opt_.stats) stat_soft_ += mono_ns() - t0;
  }

  // In the headset, with the middle of an eye's picture in the window. Waits
  // until the headset wants a picture. False if the window should be drawn
  // as usual. Auto draws that window while the headset is off.
  bool vr_picture(const PublishedFrame& pf, double ahead) {
    if (!vr_ || headset_ended()) return false;
    gl::Eye eyes[2];
    switch (vr_->begin_frame(eyes, headset_ == HeadsetMode::Auto)) {
      case gl::Vr::Step::Idle: return false;
      case gl::Vr::Step::Skip: return true;
      case gl::Vr::Step::Window:
        note_auto_view(false);
        present_frame(pf, ahead);
        return true;
      case gl::Vr::Step::Render: break;
    }
    note_auto_view(true);
    prepare_eyes(pf, ahead);
    for (int i = 1; i >= 0; --i) vr_->submit(i, gl_->draw_eye(eyes[i], look(), room(), vr_->width(), vr_->height()));
    vr_->end_frame();
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(win_, &w, &h);
    gl_->mirror(w, h);
    SDL_GL_SwapWindow(win_);
    if (opt_.stats) ++stat_render_frames_;
    return true;
  }

  bool vr_picture(double ahead) {
    if (!vr_ || headset_ended()) return false;
    gl::Eye eyes[2];
    switch (vr_->begin_frame(eyes, headset_ == HeadsetMode::Auto)) {
      case gl::Vr::Step::Idle: return false;
      case gl::Vr::Step::Skip: return true;
      case gl::Vr::Step::Window:
        note_auto_view(false);
        present(ahead);
        return true;
      case gl::Vr::Step::Render: break;
    }
    note_auto_view(true);
    prepare_eyes(ahead);
    for (int i = 1; i >= 0; --i) vr_->submit(i, gl_->draw_eye(eyes[i], look(), room(), vr_->width(), vr_->height()));
    vr_->end_frame();
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(win_, &w, &h);
    gl_->mirror(w, h);
    SDL_GL_SwapWindow(win_);
    return true;
  }

  void prepare_eyes(const PublishedFrame& pf, double ahead) {
    send_menu();
    const game::Snapshot now = pf.timeline.at(settings_.smooth, ahead);
    gl_->prepare(pf.frame, settings_.new_view && !pf.timeline.empty() ? &now : nullptr, look());
  }

  void prepare_eyes(double ahead) {
    capture_frame(m_, *scene_, scratch_frame_);
    send_menu();
    const game::Snapshot now = timeline_.at(settings_.smooth, ahead);
    gl_->prepare(scratch_frame_, settings_.new_view && !timeline_.empty() ? &now : nullptr, look());
  }

  gl::Window window(double ahead = 0) const {
    const Head::Direction d = head_.at(ahead);
    return {settings_.widescreen != 0, settings_.cockpit != 0, settings_.vr_mirrors != 0, d.yaw, d.pitch, float(settings_.fov)};
  }

  gl::Room room() const { return {float(settings_.vr_distance) / 100, settings_.vr_car != 0, settings_.vr_level != 0, settings_.vr_mirrors != 0}; }

  // Both eyes of a headset that is turned by some degrees, side by side.
  bool write_eyes(const PublishedFrame& pf, const std::string& path, float yaw, float pitch, float roll) {
    constexpr int SIZE = 800;
    prepare_eyes(pf, 0);
    std::vector<uint32_t> both(size_t(2 * SIZE * SIZE));
    for (int i = 0; i < 2; ++i) {
      const gl::Eye eye = gl::turned_eye(yaw * game::PI / 180, pitch * game::PI / 180, roll * game::PI / 180, (float(i) - 0.5f) * 0.064f);
      gl_->draw_eye(eye, look(), room(), SIZE, SIZE);
      const std::vector<uint32_t> one = gl_->read();
      for (int y = 0; y < SIZE; ++y) std::copy_n(&one[size_t(y * SIZE)], SIZE, &both[size_t((2 * y + i) * SIZE)]);
    }
    return write_ppm(path, both, 2 * SIZE, SIZE, 1);
  }

  bool write_eyes(const std::string& path, float yaw, float pitch, float roll) {
    constexpr int SIZE = 800;
    prepare_eyes(0);
    std::vector<uint32_t> both(size_t(2 * SIZE * SIZE));
    for (int i = 0; i < 2; ++i) {
      const gl::Eye eye = gl::turned_eye(yaw * game::PI / 180, pitch * game::PI / 180, roll * game::PI / 180, (float(i) - 0.5f) * 0.064f);
      gl_->draw_eye(eye, look(), room(), SIZE, SIZE);
      const std::vector<uint32_t> one = gl_->read();
      for (int y = 0; y < SIZE; ++y) std::copy_n(&one[size_t(y * SIZE)], SIZE, &both[size_t((2 * y + i) * SIZE)]);
    }
    return write_ppm(path, both, 2 * SIZE, SIZE, 1);
  }

  gl::Look look() const {
    return {settings_.haze, settings_.shadows != 0, settings_.lighting, settings_.mirrors != 0, settings_.mirror_car != 0};
  }

  // ---- menu ---------------------------------------------------------------

  void apply_settings() {
    head_.set_mode(Head::Mode(settings_.look));
    const int speed = settings_.cpu_speed;
    const float sens = float(settings_.steering) / 100;
    const bool linear = settings_.steer_response == int(pad::Response::Linear);
    want_cpu_speed_.store(speed);
    want_sens_.store(sens);
    want_linear_.store(linear);
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) {
      EmuCmd cmd;
      cmd.kind = EmuCmd::Kind::ApplySettings;
      cmd.a = speed;
      cmd.b = linear ? 1 : 0;
      cmd.sens = sens;
      push_emu_cmd(cmd);
      return;
    }
#endif
    m_.set_cpu_speed(speed);
    controls_.set_sensitivity(sens);
    controls_.set_linear(linear);
  }

  void save_settings() {
    if (settings_path_.empty()) return;
    if (!settings_.save(settings_path_)) menu_.message = "Cannot write " + settings_path_.string();
    else persist_files();
  }

  MenuItem choice(const char* text, int& value, std::vector<std::pair<int, const char*>> options) {
    auto index = [options, &value] {
      int best = -1;
      for (int i = 0; i < int(options.size()); ++i) {
        const int v = options[size_t(i)].first;
        if (v > value) continue;
        if (best < 0 || v >= options[size_t(best)].first) best = i;
      }
      return best < 0 ? 0 : best;
    };
    MenuItem item;
    item.text = text;
    item.value = [options, index] { return std::string(options[size_t(index())].second); };
    item.change = [this, options, index, &value](int step) {
      const int n = int(options.size());
      value = options[size_t((index() + step + n) % n)].first;
      apply_settings();
      save_settings();
    };
    return item;
  }

  // Left decreases and right increases, stopping at the ends. Select counts as right.
  MenuItem stepper(const char* text, int& value, int least, int most, const char* unit) {
    MenuItem item;
    item.text = text;
    item.value = [&value, unit] { return std::to_string(value) + " " + unit; };
    item.change = [this, &value, least, most](int step) {
      const int next = std::clamp(value + step, least, most);
      if (next == value) return;
      value = next;
      apply_settings();
      save_settings();
    };
    return item;
  }

  void toggle_fullscreen() {
    bool full = (SDL_GetWindowFlags(win_) & SDL_WINDOW_FULLSCREEN) != 0;
    SDL_SetWindowFullscreen(win_, !full);
  }

  void open_about() {
    MenuPage page{"ABOUT", {}};
    page.items.push_back({.text = "Version", .value = [] { return std::string(INDY89_VERSION); }});
    page.items.push_back({.text = "Back", .select = [this] { menu_.pop(); }});
    menu_.push(std::move(page));
  }

  void open_menu() {
#ifndef __EMSCRIPTEN__
    if (threaded_) {
      set_emu_paused(true);
      emu_was_paused_ = true;
      std::lock_guard lock(cmd_mutex_);
      emu_cmds_.clear();
      ctrl_dirty_.store(false);
    }
#endif
    if (!opt_.headless) {
      release_all();
      m_.joystick(false, false, false, false, false);
      controls_.set(0, 0, 0);
      controls_.hold(false);
      if (audio_) SDL_ClearAudioStream(audio_);
    }
    MenuPage page{"INDIANAPOLIS 500", {}};
    page.items.push_back({.text = "Continue", .select = [this] { menu_.close(); }});
    page.items.push_back({.text = "Load state", .select = [this] { open_slots(false); }});
    page.items.push_back({.text = "Save state", .select = [this] { open_slots(true); }});
    page.items.push_back({.text = "Graphics", .select = [this] { open_graphics(); }});
    page.items.push_back({.text = "Controls", .select = [this] { open_controls(); }});
    page.items.push_back(choice("Processor", settings_.cpu_speed,
                                {{1, "Amiga 500"}, {2, "2x"}, {4, "4x"}, {8, "8x"}, {16, "16x"}}));
    MenuItem skip = choice("Skip intro", settings_.skip_intro, {{0, "off"}, {1, "on"}});
    auto apply_skip = std::move(skip.change);
    skip.change = [this, apply_skip](int step) {
      apply_skip(step);
      note("From the next start");  // the running intro is already under way
    };
    page.items.push_back(std::move(skip));
    if (win_ && !opt_.headless) page.items.push_back({.text = "Full screen on / off", .select = [this] { toggle_fullscreen(); }});
    page.items.push_back({.text = "About", .select = [this] { open_about(); }});
    page.items.push_back({.text = "Quit", .select = [this] { quit_ = true; }});
    menu_.push(std::move(page));
  }

  // The first clause, short enough for the menu's footer. The full text goes to stderr.
  static std::string headset_note(std::string error) {
    if (error.size() > 60) {
      const size_t cut = error.find_first_of(";(");
      if (cut != std::string::npos && cut > 0)
        error.resize(error[cut] == '(' && error[cut - 1] == ' ' ? cut - 1 : cut);
    }
    if (!error.empty() && error[0] >= 'a' && error[0] <= 'z') error[0] = char(error[0] - 32);
    return error;
  }

  // Creates the session on the window's OpenGL context. Empty on success.
  // The caller's context may not be current (a menu action, a later start).
  std::string start_headset() {
    if (context_) SDL_GL_MakeCurrent(win_, context_);
    // Read on each joystick event, so this still applies to devices opened at startup.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    auto vr = std::make_unique<gl::Vr>();
    const std::string error = vr->init();
    if (!error.empty()) return error;
    vr_ = std::move(vr);
    return {};
  }

  // Graphics is already the open page. Rebuild it so the headset rows match
  // the session, and leave the footer message alone.
  void reopen_graphics() {
    if (!menu_.page() || menu_.page()->title != "GRAPHICS") return;
    const std::string keep = menu_.message;
    menu_.pop();
    open_graphics();
    menu_.focus("VR Headset");
    menu_.message = keep;
  }

  enum class HeadsetMode { Off, On, Auto };

  const char* headset_label() const {
    if (headset_ == HeadsetMode::On) return "on";
    if (headset_ == HeadsetMode::Auto) return "auto";
    return "off";
  }

  // Recentering belongs to the headset view. Auto leaves Ctrl+R and the
  // stick click alone while the window is showing.
  bool vr_controls() const { return vr_ && (headset_ != HeadsetMode::Auto || vr_->worn()); }

  // Switches it off when the runtime has quit. The game goes on in the window.
  bool headset_ended() {
    if (!vr_->ended()) return false;
    fprintf(stderr, "indy89: headset: the runtime has ended\n");
    set_headset(HeadsetMode::Off);
    menu_.message = "The headset has ended";
    return true;
  }

  void note_auto_view(bool in_headset) {
    if (headset_ != HeadsetMode::Auto || auto_in_headset_ == in_headset) return;
    auto_in_headset_ = in_headset;
    fprintf(stderr, "indy89: headset %s, %s\n", in_headset ? "on" : "off", in_headset ? "VR" : "window");
  }

  void cycle_headset(int step) {
    const HeadsetMode order[] = {HeadsetMode::Off, HeadsetMode::On, HeadsetMode::Auto};
    int at = headset_ == HeadsetMode::On ? 1 : headset_ == HeadsetMode::Auto ? 2 : 0;
    at = (at + (step < 0 ? 2 : 1)) % 3;
    set_headset(order[at]);
  }

  void set_headset(HeadsetMode mode) {
    if (headset_ == mode) return;
    const bool want = mode != HeadsetMode::Off;
    if (want && !vr_) {
      const std::string error = start_headset();
      if (!error.empty()) {
        fprintf(stderr, "indy89: headset: %s\n", error.c_str());
        menu_.message = headset_note(error);
        return;
      }
      fprintf(stderr, "indy89: headset: %s\n", vr_->description().c_str());
    } else if (!want && vr_) {
      if (context_) SDL_GL_MakeCurrent(win_, context_);
      vr_.reset();
    }
    headset_ = mode;
    if (mode == HeadsetMode::Auto) auto_in_headset_ = true;
    if (!want) menu_.message = "VR Headset off";
    else if (mode == HeadsetMode::Auto) menu_.message = "VR Headset auto";
    else menu_.message = vr_->description();
    reopen_graphics();
  }

  void open_graphics() {
    MenuPage page{"GRAPHICS", {}};
    if (gl_) {
      page.items.push_back(choice("3D view", settings_.new_view, {{0, "original"}, {1, "OpenGL"}}));
      page.items.push_back(choice("Motion", settings_.smooth, {{0, "15 pictures per second"}, {1, "smooth"}}));
      page.items.push_back(choice("Haze in the distance", settings_.haze, {{0, "off"}, {1, "light"}, {2, "strong"}}));
      page.items.push_back(choice("Shadows of cars", settings_.shadows, {{0, "off"}, {1, "on"}}));
      page.items.push_back(choice("Lighting", settings_.lighting, {{0, "original"}, {1, "flat"}, {2, "smooth"}}));
      page.items.push_back(choice("Mirrors", settings_.mirrors, {{0, "original"}, {1, "sharp"}}));
      page.items.push_back(choice("Wide windows", settings_.widescreen, {{0, "4:3 picture"}, {1, "filled"}}));
      if (headset_ != HeadsetMode::On) page.items.push_back(stepper("Field of view", settings_.fov, 60, 140, "degrees"));
      page.items.push_back(choice("Cockpit", settings_.cockpit, {{0, "original"}, {1, "3D"}}));
      page.items.push_back(choice("3D cockpit: mirrors", settings_.vr_mirrors, {{0, "wide picture"}, {1, "real reflection"}}));
      page.items.push_back(choice("Own car in reflections", settings_.mirror_car, {{0, "hidden"}, {1, "visible"}}));
#ifdef INDY89_OPENXR
      {
        MenuItem item;
        item.text = "VR Headset";
        item.value = [this] { return std::string(headset_label()); };
        item.change = [this](int step) { cycle_headset(step); };
        page.items.push_back(std::move(item));
      }
#endif
      if (vr_) {
        page.items.push_back(choice("Headset: cockpit", settings_.vr_car, {{0, "original, flat"}, {1, "3D"}}));
        page.items.push_back(choice("Headset: screen distance", settings_.vr_distance,
                                    {{40, "40 cm"}, {50, "50 cm"}, {70, "70 cm"}, {100, "1 m"}, {150, "1.5 m"}, {200, "2 m"}}));
        page.items.push_back(choice("Headset: horizon", settings_.vr_level, {{0, "tilts with the car"}, {1, "level"}}));
        page.items.push_back({.text = "Headset: recenter (Ctrl+R)", .select = [this] { vr_->recenter(); }});
      }
    } else {
      page.items.push_back({.text = "3D view", .value = [] { return std::string("original (no OpenGL)"); }});
    }
    menu_.push(std::move(page));
  }

  pad::Layout current_layout() const {
    return pad::layout_for(settings_.pad_layout, settings_.pad_binds);
  }

  void open_controls() {
    MenuPage page{"CONTROLS", {}};
    MenuItem layout = choice("Layout", settings_.pad_layout,
                             {{0, "default"}, {1, "gas and brake on the right stick"}, {2, "custom"}});
    auto apply_layout = std::move(layout.change);
    layout.change = [this, apply_layout](int step) {
      const int previous = settings_.pad_layout;
      apply_layout(step);
      if (previous != int(pad::LayoutKind::Custom) && settings_.pad_layout == int(pad::LayoutKind::Custom) &&
          pad::layout_blank(settings_.pad_binds)) {
        settings_.pad_binds = previous == int(pad::LayoutKind::StickPedals)
                                  ? pad::stick_pedal_layout()
                                  : pad::default_layout();
        save_settings();
      }
    };
    page.items.push_back(std::move(layout));
    page.items.push_back(choice("Steering response", settings_.steer_response,
                                {{0, "wheel linear, stick curved"}, {1, "linear"}, {2, "finer at center"}}));
    page.items.push_back(choice("Steering amount", settings_.steering,
                                {{40, "40%"}, {60, "60%"}, {80, "80%"}, {100, "100%"}, {130, "130%"}, {160, "160%"}, {200, "200%"}}));
    if (gl_ && headset_ != HeadsetMode::On) page.items.push_back(choice("Right stick: look around", settings_.look, {{0, "off"}, {1, "turn, click: ahead"}, {2, "point (360 degrees)"}}));
    page.items.push_back({.text = "Device", .value = [this] { return device_label(); }});
    page.items.push_back({.text = "Joystick mapping", .value = [this] { return joystick_map_label(); }, .select = [this] { open_joystick(); }});
    page.items.push_back({.text = "Customize", .select = [this] { open_custom(); }});
    menu_.push(std::move(page));
  }

  // Keep a failure from save_settings; otherwise show `text`.
  void note(const std::string& text) {
    if (menu_.message.compare(0, 6, "Cannot") != 0) menu_.message = text;
  }

  std::string joystick_map_label() const {
    if (joy_) return settings_.joymap(joy_guid_) ? "custom" : "automatic";
    if (pad_) return "gamepad layout";
    return "no joystick";
  }

  MenuGlyph button_glyph(int which) const {
    if (which >= pad::BTN_DPAD_UP && which <= pad::BTN_DPAD_RIGHT) return MenuGlyph::DPad;
    if (which < pad::BTN_SOUTH || which > pad::BTN_NORTH) return MenuGlyph::None;
    if (pad_) {
      switch (SDL_GetGamepadButtonLabel(pad_, SDL_GamepadButton(which))) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: return MenuGlyph::FaceA;
        case SDL_GAMEPAD_BUTTON_LABEL_B: return MenuGlyph::FaceB;
        case SDL_GAMEPAD_BUTTON_LABEL_X: return MenuGlyph::FaceX;
        case SDL_GAMEPAD_BUTTON_LABEL_Y: return MenuGlyph::FaceY;
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return MenuGlyph::Cross;
        case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return MenuGlyph::Circle;
        case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return MenuGlyph::Square;
        case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return MenuGlyph::Triangle;
        default: break;
      }
    }
    constexpr MenuGlyph FALLBACK[] = {MenuGlyph::FaceA, MenuGlyph::FaceB, MenuGlyph::FaceX, MenuGlyph::FaceY};
    return FALLBACK[which - pad::BTN_SOUTH];
  }

  const char* button_display_name(int which) const {
    if (pad_ && which >= pad::BTN_SOUTH && which <= pad::BTN_NORTH) {
      switch (SDL_GetGamepadButtonLabel(pad_, SDL_GamepadButton(which))) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
        case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
        case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
        case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "Cross";
        case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "Circle";
        case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "Square";
        case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
        default: break;
      }
    }
    return pad::button_name(which);
  }

  void send_menu() {
    const uint32_t* pixels = menu_.open() ? draw_menu().data() : nullptr;
    gl_->set_menu(pixels, Menu::W, Menu::H, menu_.revision());
  }

  const std::vector<uint32_t>& draw_menu() {
    menu_.hints.clear();
    const MenuPage* page = menu_.page();
    if (page && !capturing_ && (pad_ || joy_ || page->binding_page)) {
      const MenuItem* item = menu_.current();
      const bool can_clear = item && bool(item->clear);
      menu_.hints.push_back({MenuGlyph::DPad, "Move"});
      menu_.hints.push_back({button_glyph(pad::BTN_SOUTH), can_clear ? "Bind" : "Select"});
      if (can_clear) menu_.hints.push_back({button_glyph(pad::BTN_WEST), "Unbind"});
      menu_.hints.push_back({button_glyph(pad::BTN_EAST), "Back"});
    }
    return menu_.draw();
  }

  std::string joy_button_name(int which) const {
    if (which < 0 || which >= pad::BUTTON_COUNT) return "Button";
    const char* name = button_display_name(which);
    if (which == pad::BTN_START || which == pad::BTN_GUIDE) return std::string(name) + "  port menu";
    const pad::Act act = current_layout().button[which];
    if (act == pad::Act::None) return name;
    return std::string(name) + "  " + pad::act_name(act);
  }

  std::string button_label(int which) const {
    if (!joy_) return "not set";
    const bool hats = SDL_GetNumJoystickHats(joy_) > 0;
    pad::Control c = pad::resolve_button(settings_.joymap(joy_guid_), which, hats);
    c.invert = 0;
    return pad::control_label(c);
  }

  std::string pedal_label(const pad::Control& slot, int which) const {
    if (slot.source != pad::Source::None) return pad::control_label(slot);
    if (pedal_axis_[which] < 0) return "not set";
    const char* where = pedals_ ? "pedal board axis " : "axis ";
    return std::string(where) + std::to_string(pedal_axis_[which]);
  }

  void store_map(pad::DeviceMap map) {
    pad::normalize_map(map);
    if (pad::blank_map(map)) settings_.clear_joymap(joy_guid_);
    else settings_.set_joymap(joy_guid_, std::move(map));
    save_settings();
    ensure_pedals();
  }

  void toggle_steer_invert() {
    if (!joy_) return;
    pad::DeviceMap map;
    const pad::DeviceMap* cur = settings_.joymap(joy_guid_);
    if (cur) map = *cur;
    pad::Control steer = pad::resolve_steer(cur);
    steer.invert = steer.invert ? 0 : 1;
    pad::set_binding(map, -1, steer);
    store_map(std::move(map));
  }

  void open_joystick() {
    if (!joy_) {
      menu_.message = pad_ ? "A gamepad is set under Layout and Customize" : "No joystick is connected";
      return;
    }
    MenuPage page{"JOYSTICK", {}, 0, true};
    page.items.push_back({.text = "Device", .value = [this] {
                            if (!joy_) return std::string("not set");
                            const char* name = SDL_GetJoystickName(joy_);
                            std::string text = name && *name ? name : "joystick";
                            if (text.size() > 28) text.resize(28);
                            return text;
                          }});
    page.items.push_back({.text = "Steering", .value = [this] {
                            if (!joy_) return std::string("not set");
                            pad::Control c = pad::resolve_steer(settings_.joymap(joy_guid_));
                            c.invert = 0;
                            return pad::control_label(c);
                          },
                          .select = [this] { begin_capture(-1); },
                          .clear = [this] { clear_joy_slot(-1); }});
    page.items.push_back({.text = "Steering direction", .value = [this] {
                            const pad::Control c = pad::resolve_steer(joy_ ? settings_.joymap(joy_guid_) : nullptr);
                            return std::string(c.invert ? "reversed" : "normal");
                          },
                          .change = [this](int) { toggle_steer_invert(); }});
    page.items.push_back({.text = "Throttle", .value = [this] {
                            const pad::DeviceMap* map = settings_.joymap(joy_guid_);
                            return pedal_label(map ? map->throttle : pad::Control{}, 0);
                          },
                          .select = [this] { begin_capture(-2); },
                          .clear = [this] { clear_joy_slot(-2); }});
    page.items.push_back({.text = "Brake", .value = [this] {
                            const pad::DeviceMap* map = settings_.joymap(joy_guid_);
                            return pedal_label(map ? map->brake : pad::Control{}, 1);
                          },
                          .select = [this] { begin_capture(-3); },
                          .clear = [this] { clear_joy_slot(-3); }});
    page.items.push_back({.text = "Buttons", .select = [this] { open_joy_buttons(); }});
    page.items.push_back({.text = "Use automatic detection", .value = [this] { return joystick_map_label(); },
                          .select = [this] {
                            settings_.clear_joymap(joy_guid_);
                            save_settings();
                            ensure_pedals();
                            note("Using automatic detection");
                          }});
    menu_.push(std::move(page));
  }

  void open_joy_buttons() {
    if (!joy_) { menu_.message = "No joystick is connected"; return; }
    MenuPage page{"BUTTONS", {}, 0, true};
    for (int i = 0; i < pad::BUTTON_COUNT; ++i) {
      MenuItem item;
      item.text = joy_button_name(i);
      item.value = [this, i] { return button_label(i); };
      item.select = [this, i] { begin_capture(i); };
      item.clear = [this, i] { clear_joy_slot(i); };
      page.items.push_back(std::move(item));
    }
    menu_.push(std::move(page));
  }

  const char* capture_prompt() const {
    if (capture_slot_ == -1) return "Turn it. Escape cancels. Backspace clears.";
    if (capture_slot_ < 0) return "Move it or press it. Escape cancels. Backspace clears.";
    if (pad::dpad_bit(capture_slot_)) return "Press the direction. Escape cancels. Backspace clears.";
    return "Press the button. Escape cancels. Backspace clears.";
  }

  void begin_capture(int slot) {
    if (!joy_) { menu_.message = "No joystick is connected"; return; }
    capturing_ = true;
    capture_layout_ = false;
    capture_armed_ = false;
    capture_slot_ = slot;
    menu_.message = "Let go of every control. Escape cancels.";
  }

  void commit_binding(pad::Control control) {
    pad::DeviceMap map;
    if (const pad::DeviceMap* cur = settings_.joymap(joy_guid_)) map = *cur;
    if (capture_slot_ == -1) control.invert = map.steer.invert;
    pad::set_binding(map, capture_slot_, control);
    store_map(std::move(map));
    capturing_ = false;
    note("Set to " + pad::control_label(control));
  }

  void clear_joy_slot(int slot) {
    if (!joy_) { menu_.message = "No joystick is connected"; return; }
    pad::DeviceMap map;
    if (const pad::DeviceMap* cur = settings_.joymap(joy_guid_)) map = *cur;
    pad::set_binding(map, slot, {});
    store_map(std::move(map));
    capturing_ = false;
    note("Unbound");
  }

  void clear_capture_slot() {
    if (capture_layout_) { clear_layout_slot(); return; }
    clear_joy_slot(capture_slot_);
  }

  void store_layout(pad::Layout lay) {
    settings_.pad_binds = std::move(lay);
    settings_.pad_layout = int(pad::LayoutKind::Custom);
    save_settings();
  }

  void open_custom() {
    if (settings_.pad_layout != int(pad::LayoutKind::Custom)) {
      const int previous = settings_.pad_layout;
      settings_.pad_layout = int(pad::LayoutKind::Custom);
      if (pad::layout_blank(settings_.pad_binds))
        settings_.pad_binds = previous == int(pad::LayoutKind::StickPedals)
                                  ? pad::stick_pedal_layout()
                                  : pad::default_layout();
      save_settings();
    }
    MenuPage page{"CUSTOM", {}, 0, true};
    auto axis_row = [this, &page](const char* text, int slot) {
      MenuItem item;
      item.text = text;
      item.value = [this, slot] {
        const pad::AxisBind* b = pad::bind_slot(settings_.pad_binds, slot);
        return b ? pad::axis_label(*b) : std::string("not set");
      };
      item.select = [this, slot] { begin_layout_capture(slot); };
      item.clear = [this, slot] { clear_layout_func(slot); };
      page.items.push_back(std::move(item));
    };
    axis_row("Steering", pad::BIND_STEER);
    page.items.push_back({.text = "Steering direction", .value = [this] {
                            return std::string(settings_.pad_binds.steer.invert ? "reversed" : "normal");
                          },
                          .change = [this](int) {
                            pad::Layout lay = settings_.pad_binds;
                            lay.steer.invert = lay.steer.invert ? 0 : 1;
                            store_layout(std::move(lay));
                          }});
    axis_row("Throttle", pad::BIND_THROTTLE);
    axis_row("Brake", pad::BIND_BRAKE);
    axis_row("Look left and right", pad::BIND_LOOK_X);
    axis_row("Look up and down", pad::BIND_LOOK_Y);
    page.items.push_back({.text = "Buttons", .select = [this] { open_actions(); }});
    page.items.push_back({.text = "Reset to the default", .select = [this] {
                            store_layout(pad::default_layout());
                            note("Reset to the default");
                          }});
    menu_.push(std::move(page));
  }

  void open_actions() {
    MenuPage page{"ACTIONS", {}, 0, true};
    const pad::Act acts[] = {pad::Act::FullThrottle, pad::Act::FullBrake, pad::Act::Cruise, pad::Act::Confirm,
                             pad::Act::GameMenu, pad::Act::PrevScreen, pad::Act::NextScreen, pad::Act::Raise,
                             pad::Act::Lower, pad::Act::PrevItem, pad::Act::NextItem, pad::Act::LookClick};
    for (pad::Act act : acts) {
      MenuItem item;
      std::string text = pad::act_name(act);
      if (!text.empty()) text[0] = char(text[0] - 'a' + 'A');
      item.text = std::move(text);
      item.value = [this, act] {
        const int which = pad::button_for_act(settings_.pad_binds, act);
        if (which < 0) return std::string("not set");
        if (which == pad::BTN_DPAD_UP) return std::string("Up");
        if (which == pad::BTN_DPAD_DOWN) return std::string("Down");
        if (which == pad::BTN_DPAD_LEFT) return std::string("Left");
        if (which == pad::BTN_DPAD_RIGHT) return std::string("Right");
        return std::string(button_display_name(which));
      };
      item.value_glyph = [this, act] {
        const int which = pad::button_for_act(settings_.pad_binds, act);
        return which < 0 ? MenuGlyph::None : button_glyph(which);
      };
      item.select = [this, act] { begin_layout_capture(100 + int(act)); };
      item.clear = [this, act] { clear_layout_func(100 + int(act)); };
      page.items.push_back(std::move(item));
    }
    menu_.push(std::move(page));
  }

  const char* layout_prompt() const {
    if (capture_func_ >= 100) return "Press the button. Escape cancels. Backspace unbinds.";
    if (capture_func_ == pad::BIND_THROTTLE || capture_func_ == pad::BIND_BRAKE)
      return "Move the axis. Escape cancels. Backspace unbinds.";
    return "Move the stick. Escape cancels. Backspace unbinds.";
  }

  void begin_layout_capture(int func) {
    const bool axis = func < 5;
    if (axis && !pad_) {
      menu_.message = joy_ ? "A joystick's axes are under Joystick mapping" : "No gamepad is connected";
      return;
    }
    if (!axis && !pad_ && !joy_) { menu_.message = "No gamepad is connected"; return; }
    capturing_ = true;
    capture_layout_ = true;
    capture_armed_ = false;
    capture_func_ = func;
    menu_.message = "Let go of every control. Escape cancels.";
  }

  void clear_layout_func(int func) {
    pad::Layout lay = settings_.pad_binds;
    if (func < 5) pad::assign_axis(lay, func, {});
    else pad::clear_act(lay, pad::Act(func - 100));
    store_layout(std::move(lay));
    capturing_ = false;
    note("Unbound");
  }

  void clear_layout_slot() { clear_layout_func(capture_func_); }

  void commit_layout_axis(int axis, pad::AxisRead read) {
    pad::Layout lay = settings_.pad_binds;
    pad::AxisBind bind{int8_t(axis), read, 0};
    if (capture_func_ == pad::BIND_STEER) bind.invert = lay.steer.invert;
    pad::assign_axis(lay, capture_func_, bind);
    const pad::AxisBind stored = *pad::bind_slot(lay, capture_func_);
    store_layout(std::move(lay));
    capturing_ = false;
    note("Set to " + pad::axis_label(stored));
  }

  void commit_layout_button(int button) {
    if (button == pad::BTN_START || button == pad::BTN_GUIDE) {
      menu_.message = "Start opens this menu";
      return;
    }
    if (button < 0) {
      menu_.message = joy_ ? "Map that button under Joystick mapping" : "Press a button";
      return;
    }
    pad::Layout lay = settings_.pad_binds;
    pad::assign_act(lay, button, pad::Act(capture_func_ - 100));
    store_layout(std::move(lay));
    capturing_ = false;
    note(std::string("Set to ") + button_display_name(button));
  }

  // Read the gamepad, or a joystick's buttons, into the capture arrays.
  bool sample_layout(int* axis, int& naxis, uint8_t* btn, int& nbtn, int* hat, int& nhat) const {
    naxis = nbtn = nhat = 0;
    if (pad_) {
      naxis = pad::AXIS_COUNT;
      nbtn = pad::BUTTON_COUNT;
      for (int i = 0; i < naxis; ++i) axis[i] = SDL_GetGamepadAxis(pad_, SDL_GamepadAxis(i));
      for (int i = 0; i < nbtn; ++i) btn[i] = SDL_GetGamepadButton(pad_, SDL_GamepadButton(i)) ? 1 : 0;
      return true;
    }
    if (!joy_ || capture_func_ < 5) return false;
    nbtn = std::clamp(SDL_GetNumJoystickButtons(joy_), 0, 64);
    nhat = std::clamp(SDL_GetNumJoystickHats(joy_), 0, 4);
    for (int i = 0; i < nbtn; ++i) btn[i] = SDL_GetJoystickButton(joy_, i) ? 1 : 0;
    for (int i = 0; i < nhat; ++i) hat[i] = SDL_GetJoystickHat(joy_, i);
    return true;
  }

  void poll_layout_capture() {
    int now_axis[16] = {};
    uint8_t now_btn[64] = {};
    int now_hat[4] = {};
    int naxis = 0, nbtn = 0, nhat = 0;
    if (!sample_layout(now_axis, naxis, now_btn, nbtn, now_hat, nhat)) { capturing_ = false; return; }
    if (!capture_armed_) {
      for (int i = 0; i < nbtn; ++i)
        if (now_btn[i]) { menu_.message = "Let go of every control. Escape cancels."; return; }
      for (int i = 0; i < nhat; ++i)
        if (now_hat[i]) { menu_.message = "Center the hat. Escape cancels."; return; }
      for (int i = 0; i < naxis; ++i)
        if (std::abs(now_axis[i]) > pad::CAPTURE_AXIS) { menu_.message = "Let go of every control. Escape cancels."; return; }
      capture_axis_n_ = naxis;
      capture_btn_n_ = nbtn;
      capture_hat_n_ = nhat;
      std::copy_n(now_axis, naxis, capture_base_axis_);
      std::copy_n(now_btn, nbtn, capture_base_btn_);
      std::copy_n(now_hat, nhat, capture_base_hat_);
      capture_armed_ = true;
      menu_.message = layout_prompt();
      return;
    }
    const bool axis_target = capture_func_ < 5;
    if (!axis_target) {
      const pad::CaptureHit hit = pad::capture_pick(
          pad_ ? pad::CaptureWant::Button : pad::CaptureWant::ButtonOrHat, capture_base_axis_, now_axis,
          std::min(capture_axis_n_, naxis), capture_base_btn_, now_btn, std::min(capture_btn_n_, nbtn), capture_base_hat_,
          now_hat, std::min(capture_hat_n_, nhat));
      if (!hit.found) return;
      int logical = -1;
      if (hit.control.source == pad::Source::Button) {
        logical = pad_ ? hit.control.index : pad::button_for_raw(settings_.joymap(joy_guid_), hit.control.index);
      } else if (hit.control.source == pad::Source::Hat) {
        logical = pad::button_for_hat(settings_.joymap(joy_guid_), hit.control.index, hit.control.rest,
                                      SDL_GetNumJoystickHats(joy_) > 0);
      }
      if (logical == pad::BTN_START || logical == pad::BTN_GUIDE || logical < 0) {
        std::copy_n(now_btn, nbtn, capture_base_btn_);
        std::copy_n(now_hat, nhat, capture_base_hat_);
        menu_.message = logical < 0 ? "Map that button under Joystick mapping" : "Start opens this menu";
        return;
      }
      commit_layout_button(logical);
      return;
    }
    const pad::AxisMove move = pad::capture_axis(capture_base_axis_, now_axis, std::min(capture_axis_n_, naxis));
    if (move.found) commit_layout_axis(move.axis, pad::read_for_move(move.axis, move.delta));
  }

  pad::CaptureWant capture_want() const {
    if (capture_slot_ == -1) return pad::CaptureWant::Axis;
    if (capture_slot_ < 0) return pad::CaptureWant::AxisOrButton;
    if (pad::dpad_bit(capture_slot_)) return pad::CaptureWant::ButtonOrHat;
    return pad::CaptureWant::Button;
  }

  void poll_capture() {
    if (!joy_) { capturing_ = false; return; }
    const int naxis = std::clamp(SDL_GetNumJoystickAxes(joy_), 0, 16);
    const int nbtn = std::clamp(SDL_GetNumJoystickButtons(joy_), 0, 64);
    const int nhat = std::clamp(SDL_GetNumJoystickHats(joy_), 0, 4);
    int now_axis[16] = {};
    uint8_t now_btn[64] = {};
    int now_hat[4] = {};
    for (int i = 0; i < naxis; ++i) now_axis[i] = SDL_GetJoystickAxis(joy_, i);
    for (int i = 0; i < nbtn; ++i) now_btn[i] = SDL_GetJoystickButton(joy_, i) ? 1 : 0;
    for (int i = 0; i < nhat; ++i) now_hat[i] = SDL_GetJoystickHat(joy_, i);
    if (!capture_armed_) {
      for (int i = 0; i < nbtn; ++i)
        if (now_btn[i]) { menu_.message = "Let go of every control. Escape cancels."; return; }
      for (int i = 0; i < nhat; ++i)
        if (now_hat[i]) { menu_.message = "Center the hat. Escape cancels."; return; }
      capture_axis_n_ = naxis;
      capture_btn_n_ = nbtn;
      capture_hat_n_ = nhat;
      std::copy_n(now_axis, naxis, capture_base_axis_);
      std::copy_n(now_btn, nbtn, capture_base_btn_);
      std::copy_n(now_hat, nhat, capture_base_hat_);
      capture_armed_ = true;
      menu_.message = capture_prompt();
      return;
    }
    const pad::CaptureHit hit = pad::capture_pick(capture_want(), capture_base_axis_, now_axis, std::min(capture_axis_n_, naxis),
                                                   capture_base_btn_, now_btn, std::min(capture_btn_n_, nbtn), capture_base_hat_,
                                                   now_hat, std::min(capture_hat_n_, nhat));
    if (hit.found) commit_binding(hit.control);
  }

  static constexpr int SLOTS = 10;

  void open_slots(bool saving) {
    if (store_.state(1).empty()) { menu_.message = "No place for savestates: no home directory"; return; }
    MenuPage page{saving ? "SAVE STATE" : "LOAD STATE", {}, last_slot_ - 1};
    slots_.assign(SLOTS, {});
    for (int i = 1; i <= SLOTS; ++i) {
      StateHeader& h = slots_[size_t(i - 1)];
      std::ifstream in(store_.state(i), std::ios::binary);
      std::string when = "empty";
      const bool there = in && read_state_header(in, h);
      if (!there) h.time = 0;
      else if (const std::time_t t = std::time_t(h.time); const std::tm* tm = std::localtime(&t)) {
        char text[32];
        std::strftime(text, sizeof text, "%Y-%m-%d %H:%M:%S", tm);
        when = text;
      }
      MenuItem item;
      item.text = (i < 10 ? " " : "") + std::to_string(i) + "  " + when;
      item.picture = [this, i]() -> const uint32_t* { const StateHeader& s = slots_[size_t(i - 1)]; return s.time ? s.picture : nullptr; };
      item.select = [this, i, saving] { saving ? save_slot(i) : load_slot(i); };
      page.items.push_back(std::move(item));
    }
    overwrite_ = 0;
    menu_.push(std::move(page));
  }

  void save_slot(int i) {
    if (slots_[size_t(i - 1)].time && overwrite_ != i) {
      overwrite_ = i;
      menu_.message = "Slot " + std::to_string(i) + " is in use. Select again to replace it.";
      return;
    }
    const std::string error = write_state(store_.state(i), m_, store_.checksum());
    if (!error.empty()) { menu_.message = error; return; }
    last_slot_ = i;
    menu_.close();
    persist_files();
  }

  void load_slot(int i) {
    if (!slots_[size_t(i - 1)].time) { menu_.message = "This slot is empty."; return; }
    const std::string error = load_state(store_.state(i));
    if (!error.empty()) { menu_.message = error; return; }
    last_slot_ = i;
    menu_.close();
  }

  std::string load_state(const fs::path& path) {
    const std::string error = read_state(path, m_, store_.checksum());
    if (!error.empty()) return error;
    if (scene_) scene_->reset();
    timeline_.clear();
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) {
      clear_held_.store(true);
      publish_frame(false);
      return "";
    }
#endif
    head_.center();
    for (bool& held : held_) held = false;
#ifndef __EMSCRIPTEN__
    if (threaded_ && scene_) publish_frame(false);
#endif
    return "";
  }

  static bool menu_key(SDL_Scancode sc, Menu::Key& key) {
    switch (sc) {
      case SDL_SCANCODE_UP: case SDL_SCANCODE_KP_8: key = Menu::Key::Up; return true;
      case SDL_SCANCODE_DOWN: case SDL_SCANCODE_KP_2: key = Menu::Key::Down; return true;
      case SDL_SCANCODE_LEFT: case SDL_SCANCODE_KP_4: key = Menu::Key::Left; return true;
      case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_KP_6: key = Menu::Key::Right; return true;
      case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: key = Menu::Key::Select; return true;
      case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: key = Menu::Key::Back; return true;
      case SDL_SCANCODE_DELETE: key = Menu::Key::Clear; return true;
      default: return false;
    }
  }
  static bool sdl_error(const char* what) {
    fprintf(stderr, "indy89: %s: %s\n", what, SDL_GetError());
    return false;
  }

  // Follow the frame rate of the emulated machine by the host clock, nudged
  // so that the sound queue stays near 50 ms.
  void pace(const int16_t* audio, size_t n) {
    const double freq = double(SDL_GetPerformanceFrequency());
    double length = 1 / m_.frames_per_second();
    if (audio_) {
      double queued = SDL_GetAudioStreamQueued(audio_) / 4.0 / AUDIO_RATE;
      if (queued < 0.2) SDL_PutAudioStreamData(audio_, audio, int(n * 4));
      length *= 1 + std::clamp((queued - 0.05) * 0.2, -0.01, 0.01);
    }
    next_frame_ += Uint64(length * freq);
    Uint64 now = SDL_GetPerformanceCounter();
    if (now > next_frame_) ++stat_late_;
    if (now > next_frame_ + Uint64(freq * 0.1)) next_frame_ = now;  // too slow: do not catch up
#ifdef __EMSCRIPTEN__
    // The browser's frame callback is the wait. Sleeping here would need
    // Asyncify and would instrument the whole interpreter.
    return;
#else
    if (threaded_) {
      now = SDL_GetPerformanceCounter();
      const double wait = double(Sint64(next_frame_ - now)) / freq;
      if (wait > 0) {
        std::unique_lock lock(emu_mutex_);
        emu_cv_.wait_for(lock, std::chrono::nanoseconds(int64_t(wait * 1e9)),
                         [&] { return emu_paused_ || quit_.load(); });
      }
      return;
    }
#endif
    if (vr_ && vr_pace(length)) return;
    const int pictures = gl_ && settings_.smooth && settings_.new_view && !timeline_.empty() ? pictures_per_frame() : 1;
    const Uint64 due = next_frame_;
    for (int i = 1; i <= pictures; ++i) {
      const double left = length * (pictures - i) / pictures;
      now = SDL_GetPerformanceCounter();
      const double wait = double(Sint64(due - now)) / freq - left;
      if (wait > 0) SDL_Delay(Uint32(wait * 1000));
      if (i < pictures && wait > 0) present(length - left);  // none if it is late already
    }
  }

  // The headset has its own rate: as many pictures as fit until the next
  // frame, none when late. False if it is not in use.
  bool vr_pace(double length) {
    const double freq = double(SDL_GetPerformanceFrequency());
    for (Uint64 now; (now = SDL_GetPerformanceCounter()) < next_frame_;)
      if (!vr_picture(std::clamp(length - double(next_frame_ - now) / freq, 0.0, length))) {
        present();
        return false;
      }
    return true;
  }

  void set_grab(bool on) {
    grab_ = on;
    SDL_SetWindowRelativeMouseMode(win_, on);
    SDL_SetWindowTitle(win_, on ? (std::string(TITLE) + "  [F12: menu, releases the mouse]").c_str() : TITLE);
    if (!on) { send_mouse_button(0, false); send_mouse_button(1, false); }
  }

  bool poll_events() {
    // Ending capture latches the d-pad instead of treating a direction that
    // is still held (the one just assigned) as a new press.
    const bool was_capturing = capturing_;
    bool had_event = false;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      had_event = true;
      switch (e.type) {
        case SDL_EVENT_QUIT: quit_.store(true); break;
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
          bool down = e.key.down;
          SDL_Scancode sc = e.key.scancode;
          if (sc == SDL_SCANCODE_ESCAPE && !down) capture_escape_ = false;
          // The key that cancels a capture repeats; that repeat must not also leave the page.
          if (capture_escape_ && sc == SDL_SCANCODE_ESCAPE) break;
          if (capturing_ && down && !(e.key.mod & SDL_KMOD_ALT)) {
            if (sc == SDL_SCANCODE_ESCAPE) { capturing_ = false; capture_escape_ = true; menu_.message = "Cancelled"; break; }
            if (sc == SDL_SCANCODE_BACKSPACE || sc == SDL_SCANCODE_DELETE) { clear_capture_slot(); break; }
            if (sc == SDL_SCANCODE_F12) { capturing_ = false; toggle_menu(); break; }
            break;
          }
          if (menu_.open() && down && !(e.key.mod & SDL_KMOD_ALT) && sc == SDL_SCANCODE_BACKSPACE &&
              menu_.current() && menu_.current()->clear) {
            menu_.key(Menu::Key::Clear);
            break;
          }
          if (Menu::Key k; menu_.open() && down && !(e.key.mod & SDL_KMOD_ALT) && menu_key(sc, k)) { menu_.key(k); break; }
          if (e.key.repeat) break;
          if (down && (sc == SDL_SCANCODE_F11 || (sc == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
            toggle_fullscreen();
          } else if (down && gl_ && sc == SDL_SCANCODE_G && (e.key.mod & SDL_KMOD_ALT)) {
            settings_.new_view = !settings_.new_view;
          } else if (down && vr_controls() && sc == SDL_SCANCODE_R && (e.key.mod & SDL_KMOD_CTRL)) {
            vr_->recenter();
          } else if (sc == SDL_SCANCODE_F12) {
            if (down) toggle_menu();
          } else if (menu_.open()) {
            break;
          } else if (int code = amiga_rawkey(sc); code >= 0 && held_[sc] != down) {
            held_[sc] = down;
            send_key(uint8_t(code), down);
          }
          break;
        }
        case SDL_EVENT_WINDOW_FOCUS_LOST: release_all(); break;
        case SDL_EVENT_MOUSE_MOTION: if (grab_) move_mouse(e.motion.xrel, e.motion.yrel); break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: {
          if (menu_.open()) break;
          bool down = e.button.down;
          if (!grab_) { if (down && e.button.button == SDL_BUTTON_LEFT) set_grab(true); break; }
          if (e.button.button == SDL_BUTTON_LEFT) send_mouse_button(0, down);
          if (e.button.button == SDL_BUTTON_RIGHT) send_mouse_button(1, down);
          break;
        }
        case SDL_EVENT_GAMEPAD_ADDED: case SDL_EVENT_GAMEPAD_REMOVED:
        case SDL_EVENT_JOYSTICK_ADDED: case SDL_EVENT_JOYSTICK_REMOVED: device_event(e); break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP:
          // Capture reads the gamepad by polling, so a press is not also a key.
          if (!capturing_ && pad_ && e.gbutton.which == id_)
            pad_button(SDL_GamepadButton(e.gbutton.button), e.gbutton.down);
          break;
        case SDL_EVENT_JOYSTICK_BUTTON_DOWN: case SDL_EVENT_JOYSTICK_BUTTON_UP:
          // A gamepad already reports these as gamepad buttons. Capture reads them by polling.
          if (!pad_ && joy_ && e.jbutton.which == id_ && !capturing_)
            if (const int b = pad::button_for_raw(settings_.joymap(joy_guid_), e.jbutton.button); b >= 0)
              pad_button(SDL_GamepadButton(b), e.jbutton.down);
          break;
        case SDL_EVENT_JOYSTICK_HAT_MOTION:
          if (!pad_ && joy_ && e.jhat.which == id_ && !capturing_) apply_mapped_hat(e.jhat.hat, e.jhat.value);
          break;
        default: break;
      }
    }
    if (capturing_) {
      if (capture_layout_) poll_layout_capture();
      else poll_capture();
    }
    if (capturing_) return had_event;
    if (was_capturing) latch_dpad();
    else if (pad_ || joy_) poll_pad();
    return had_event;
  }

  void toggle_menu() {
    capturing_ = false;
    if (menu_.open()) menu_.close();
    else open_menu();
  }

  std::string device_label() const {
    if (!pad_ && !joy_) return "none";
    const char* raw = pad_ ? SDL_GetGamepadName(pad_) : SDL_GetJoystickName(joy_);
    std::string name = raw && *raw ? raw : "connected";
    const char* kind = wheel_ ? "wheel" : pad_ ? "gamepad" : "joystick";
    if (name.size() > 40) name.resize(40);
    return name + " (" + kind + ")";
  }

  static bool device_is_wheel(SDL_JoystickID id) {
    return SDL_GetJoystickTypeForID(id) == SDL_JOYSTICK_TYPE_WHEEL || pad::name_is_wheel(SDL_GetJoystickNameForID(id));
  }

  void release_pad_keys() {
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b) {
      const SDL_Scancode sc = pad_keys_[b];
      pad_keys_[b] = SDL_SCANCODE_UNKNOWN;
      if (sc == SDL_SCANCODE_UNKNOWN) continue;
      if (int code = amiga_rawkey(sc); code >= 0 && held_[sc]) {
        held_[sc] = false;
        send_key(uint8_t(code), false);
      }
    }
  }

  void close_pedals() {
    if (!pedals_) return;
    SDL_CloseJoystick(pedals_);
    pedals_ = nullptr;
    pedal_id_ = 0;
    pedal_axis_[0] = pedal_axis_[1] = -1;
  }

  void close_device() {
    release_pad_keys();
    close_pedals();
    if (pad_) SDL_CloseGamepad(pad_);
    if (joy_) SDL_CloseJoystick(joy_);
    pad_ = nullptr;
    joy_ = nullptr;
    id_ = 0;
    wheel_ = false;
    own_pedals_ = false;
    joy_guid_.clear();
    capturing_ = false;
    std::fill_n(hat_state_, 4, 0);
    dpad_ = pad::four_way(script_dpad_);
    pedal_axis_[0] = pedal_axis_[1] = -1;
    send_joystick(false, false, false, false, false);
    send_controls(0, 0, 0);
    send_hold(false);
    head_.stick(0, 0);
  }

  // `skip0`: axis 0 is the wheel or stick. `all_axes`: every later axis of a
  // wheel is a pedal, even when it rests in the middle.
  void bind_pedals(SDL_Joystick* joy, bool skip0, bool all_axes) {
    int idx[6], rest[6], n = 0;
    const int count = std::min(SDL_GetNumJoystickAxes(joy), 6);
    for (int a = skip0 ? 1 : 0; a < count && n < 6; ++a) {
      Sint16 initial = 0;
      if (!SDL_GetJoystickAxisInitialState(joy, a, &initial)) initial = 0;
      if (!all_axes && !pad::pedal_axis(initial)) continue;
      idx[n] = a;
      rest[n] = initial;
      ++n;
    }
    const pad::Pedals p = pad::assign_pedals(idx, n);
    auto rest_of = [&](int axis) {
      for (int i = 0; i < n; ++i)
        if (idx[i] == axis) return rest[i];
      return 0;
    };
    pedal_axis_[0] = p.throttle;
    pedal_axis_[1] = p.brake;
    pedal_rest_[0] = p.throttle >= 0 ? rest_of(p.throttle) : 0;
    pedal_rest_[1] = p.brake >= 0 ? rest_of(p.brake) : 0;
  }

  // A wheel with no pedal axes of its own can still have a separate board.
  void find_pedal_board() {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&count);
    if (!ids) return;
    for (int i = 0; i < count; ++i) {
      const SDL_JoystickID jid = ids[i];
      if (jid == id_ || SDL_IsGamepad(jid) || device_is_wheel(jid)) continue;
      SDL_Joystick* j = SDL_OpenJoystick(jid);
      if (!j) continue;
      bind_pedals(j, false, false);
      if (pedal_axis_[0] >= 0 || pedal_axis_[1] >= 0) {
        pedals_ = j;
        pedal_id_ = SDL_GetJoystickID(j);
        SDL_free(ids);
        return;
      }
      SDL_CloseJoystick(j);
    }
    SDL_free(ids);
  }

  void ensure_pedals() {
    const pad::DeviceMap* custom = joy_ ? settings_.joymap(joy_guid_) : nullptr;
    const bool both = custom && custom->throttle.source != pad::Source::None && custom->brake.source != pad::Source::None;
    // Both pedals saved on this joystick: a separate board is no longer read.
    // One saved pedal leaves the other on the board.
    if (pad_ || !joy_ || !wheel_ || own_pedals_ || both) {
      close_pedals();
      return;
    }
    if (!pedals_) find_pedal_board();
  }

  // A wheel wins over a gamepad, which wins over any other joystick. An open
  // device stays open, unless a joystick has since gained a gamepad mapping.
  void open_device() {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&count);
    if (!ids || count <= 0) {
      if (ids) SDL_free(ids);
      if (pad_ || joy_) close_device();
      return;
    }
    auto wheel = std::vector<uint8_t>(size_t(count));
    auto mapped = std::vector<uint8_t>(size_t(count));
    for (int i = 0; i < count; ++i) {
      wheel[size_t(i)] = device_is_wheel(ids[i]) ? 1 : 0;
      mapped[size_t(i)] = SDL_IsGamepad(ids[i]) ? 1 : 0;
    }
    const int chosen = pad::choose_device(wheel.data(), mapped.data(), count);
    const SDL_JoystickID id = chosen >= 0 ? ids[chosen] : 0;
    const bool is_wheel = chosen >= 0 && wheel[size_t(chosen)];
    const bool is_pad = chosen >= 0 && mapped[size_t(chosen)];
    SDL_free(ids);
    if (chosen < 0) {
      if (pad_ || joy_) close_device();
      return;
    }
    // Same device, already open the right way. A later gamepad mapping upgrades
    // a plain joystick instead of leaving it raw.
    if (id == id_ && ((pad_ && is_pad) || (joy_ && !is_pad))) {
      ensure_pedals();
      return;
    }
    if (pad_ || joy_) close_device();
    wheel_ = is_wheel;
    if (is_pad) {
      pad_ = SDL_OpenGamepad(id);
      if (!pad_) { wheel_ = false; return; }
      report_gamepad(pad_);
      id_ = SDL_GetJoystickID(SDL_GetGamepadJoystick(pad_));
    } else {
      joy_ = SDL_OpenJoystick(id);
      if (!joy_) { wheel_ = false; return; }
      id_ = SDL_GetJoystickID(joy_);
      char guid[33] = {};
      SDL_GUIDToString(SDL_GetJoystickGUID(joy_), guid, int(sizeof guid));
      joy_guid_ = guid;
      for (char& c : joy_guid_)
        if (c >= 'A' && c <= 'F') c = char(c - 'A' + 'a');
      bind_pedals(joy_, true, wheel_);
      own_pedals_ = pedal_axis_[0] >= 0 || pedal_axis_[1] >= 0;
    }
    ensure_pedals();
    latch_dpad();
  }

  void device_event(const SDL_Event& e) {
    const bool removed = e.type == SDL_EVENT_JOYSTICK_REMOVED || e.type == SDL_EVENT_GAMEPAD_REMOVED;
    const bool added = e.type == SDL_EVENT_JOYSTICK_ADDED || e.type == SDL_EVENT_GAMEPAD_ADDED;
    if (!removed && !added) return;
    if (removed) {
      const SDL_JoystickID which = e.type == SDL_EVENT_JOYSTICK_REMOVED ? e.jdevice.which : e.gdevice.which;
      if (pedals_ && which == pedal_id_) {
        close_pedals();
        find_pedal_board();
        return;
      }
      if (which == id_) close_device();
    }
    open_device();
  }

  void apply_mapped_hat(int hat, int value) {
    if (hat < 0 || hat >= 4) return;
    const int before = hat_state_[hat];
    hat_state_[hat] = value;
    const pad::DeviceMap* over = settings_.joymap(joy_guid_);
    const bool has_hat = SDL_GetNumJoystickHats(joy_) > 0;
    const int changed = (before ^ value) & 0xF;
    for (int bit = 1; bit <= 8; bit <<= 1) {
      if (!(changed & bit)) continue;
      const int b = pad::button_for_hat(over, hat, bit, has_hat);
      if (b >= 0) pad_button(SDL_GamepadButton(b), (value & bit) != 0);
    }
  }

  bool joy_pedal_axis(int axis) const {
    const pad::DeviceMap* over = settings_.joymap(joy_guid_);
    if (over) {
      if (over->throttle.source == pad::Source::Axis && over->throttle.index == axis) return true;
      if (over->brake.source == pad::Source::Axis && over->brake.index == axis) return true;
    }
    return !pedals_ && (pedal_axis_[0] == axis || pedal_axis_[1] == axis);
  }

  int steer_axis_raw() const {
    const pad::Control steer = pad::resolve_steer(settings_.joymap(joy_guid_));
    if (!joy_ || steer.index < 0 || steer.index >= SDL_GetNumJoystickAxes(joy_)) return 0;
    const int raw = SDL_GetJoystickAxis(joy_, steer.index);
    return steer.invert ? pad::invert_axis(raw) : raw;
  }

  int stick_y() const {
    if (pad_) return SDL_GetGamepadAxis(pad_, SDL_GAMEPAD_AXIS_LEFTY);
    if (!joy_ || SDL_GetNumJoystickAxes(joy_) < 2 || joy_pedal_axis(1)) return 0;
    if (pad::resolve_steer(settings_.joymap(joy_guid_)).index == 1) return 0;
    return SDL_GetJoystickAxis(joy_, 1);
  }

  bool joy_held(int which) const {
    if (!joy_) return false;
    const pad::Control c = pad::resolve_button(settings_.joymap(joy_guid_), which, SDL_GetNumJoystickHats(joy_) > 0);
    if (c.source == pad::Source::Button && c.index >= 0 && c.index < SDL_GetNumJoystickButtons(joy_))
      return SDL_GetJoystickButton(joy_, c.index);
    if (c.source == pad::Source::Hat && c.index >= 0 && c.index < SDL_GetNumJoystickHats(joy_))
      return (SDL_GetJoystickHat(joy_, c.index) & c.rest) != 0;
    return false;
  }

  float pedal_value(const pad::Control& control, SDL_Joystick* joy) const {
    if (!joy || control.source == pad::Source::None) return 0;
    if (control.source == pad::Source::Axis && control.index >= 0 && control.index < SDL_GetNumJoystickAxes(joy))
      return pad::pedal_from_rest(SDL_GetJoystickAxis(joy, control.index), control.rest);
    if (control.source == pad::Source::Button && control.index >= 0 && control.index < SDL_GetNumJoystickButtons(joy) &&
        SDL_GetJoystickButton(joy, control.index))
      return 1;
    return 0;
  }

  static bool dpad_button(SDL_GamepadButton b) {
    return b == SDL_GAMEPAD_BUTTON_DPAD_UP || b == SDL_GAMEPAD_BUTTON_DPAD_DOWN ||
           b == SDL_GAMEPAD_BUTTON_DPAD_LEFT || b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
  }

  // The device is sampled in poll_pad. A script holds its own directions and
  // combines them with the device before the gate.
  pad::DPad dpad_state() const {
    pad::DPad d = (pad_ || joy_) ? read_dpad() : pad::DPad{};
    d.up |= script_dpad_.up;
    d.down |= script_dpad_.down;
    d.left |= script_dpad_.left;
    d.right |= script_dpad_.right;
    return d;
  }

  pad::DPad read_dpad() const {
    return {
        pad_ ? SDL_GetGamepadButton(pad_, SDL_GAMEPAD_BUTTON_DPAD_UP) : joy_held(pad::BTN_DPAD_UP),
        pad_ ? SDL_GetGamepadButton(pad_, SDL_GAMEPAD_BUTTON_DPAD_DOWN) : joy_held(pad::BTN_DPAD_DOWN),
        pad_ ? SDL_GetGamepadButton(pad_, SDL_GAMEPAD_BUTTON_DPAD_LEFT) : joy_held(pad::BTN_DPAD_LEFT),
        pad_ ? SDL_GetGamepadButton(pad_, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) : joy_held(pad::BTN_DPAD_RIGHT),
    };
  }

  void latch_dpad() { dpad_ = pad::four_way(dpad_state()); }

  void apply_dpad(pad::DPad raw) {
    const pad::DPad next = pad::four_way(raw);
    const pad::DPad was = dpad_;
    dpad_ = next;
    if (next.up && !was.up) press_dpad(SDL_GAMEPAD_BUTTON_DPAD_UP);
    if (next.down && !was.down) press_dpad(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    if (next.left && !was.left) press_dpad(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    if (next.right && !was.right) press_dpad(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
  }

  void press_dpad(SDL_GamepadButton b) {
    if (menu_.open()) {
      if (b == SDL_GAMEPAD_BUTTON_DPAD_UP) menu_.key(Menu::Key::Up);
      else if (b == SDL_GAMEPAD_BUTTON_DPAD_DOWN) menu_.key(Menu::Key::Down);
      else if (b == SDL_GAMEPAD_BUTTON_DPAD_LEFT) menu_.key(Menu::Key::Left);
      else if (b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) menu_.key(Menu::Key::Right);
      if (!menu_.open()) pad_wait_ = true;
      return;
    }
    if (!is_driving()) return;
    const pad::Act act = current_layout().button[int(b)];
    if (!pad::is_tap(act)) return;
    if (pad::repeats(act)) pad_adjust_at_ = SDL_GetTicks() + 400;
    apply_tap(act);
  }

  void script_button(SDL_GamepadButton b, bool down) {
    if (!dpad_button(b)) { pad_button(b, down); return; }
    if (b == SDL_GAMEPAD_BUTTON_DPAD_UP) script_dpad_.up = down;
    else if (b == SDL_GAMEPAD_BUTTON_DPAD_DOWN) script_dpad_.down = down;
    else if (b == SDL_GAMEPAD_BUTTON_DPAD_LEFT) script_dpad_.left = down;
    else script_dpad_.right = down;
    apply_dpad(dpad_state());
  }

  void pad_button(SDL_GamepadButton b, bool down) {
    if (dpad_button(b)) return;  // poll_pad and script_button apply the 4-way gate
    if (b == SDL_GAMEPAD_BUTTON_START || b == SDL_GAMEPAD_BUTTON_GUIDE) {
      if (down && !capturing_) toggle_menu();
      return;
    }
    if (vr_controls() && b == SDL_GAMEPAD_BUTTON_RIGHT_STICK) {
      if (down) vr_->recenter();
      return;
    }
    if (menu_.open()) {
      if (!down) return;
      if (b == SDL_GAMEPAD_BUTTON_SOUTH) menu_.key(Menu::Key::Select);
      if (b == SDL_GAMEPAD_BUTTON_EAST) menu_.key(Menu::Key::Back);
      if (b == SDL_GAMEPAD_BUTTON_WEST) menu_.key(Menu::Key::Clear);
      if (!menu_.open()) pad_wait_ = true;
      return;
    }
    if (!down) {
      const SDL_Scancode sc = pad_keys_[b];
      pad_keys_[b] = SDL_SCANCODE_UNKNOWN;
      if (int code = amiga_rawkey(sc); code >= 0 && held_[sc]) {
        held_[sc] = false;
        send_key(uint8_t(code), false);
      }
      return;
    }
    const pad::Act act = current_layout().button[int(b)];
    const bool driving = is_driving();
    if (driving && pad::is_tap(act)) {
      if (pad::repeats(act)) pad_adjust_at_ = SDL_GetTicks() + 400;
      apply_tap(act);
      return;
    }
    if (act == pad::Act::LookClick) { head_.click(); return; }
    if (driving && (act == pad::Act::FullThrottle || act == pad::Act::FullBrake)) return;
    SDL_Scancode sc = SDL_SCANCODE_UNKNOWN;
    if (act == pad::Act::GameMenu) sc = SDL_SCANCODE_ESCAPE;
    else if (act == pad::Act::Confirm) sc = SDL_SCANCODE_RETURN;
    else if (act == pad::Act::Cruise) sc = driving ? SDL_SCANCODE_C : SDL_SCANCODE_SPACE;
    else return;
    pad_keys_[b] = sc;
    if (int code = amiga_rawkey(sc); code >= 0 && !held_[sc]) {
      held_[sc] = true;
      send_key(uint8_t(code), true);
    }
  }

  // Shoulders step through F1–F10 (and the pit crew in the pit box). Up and
  // down follow the picture. Left and right are Shift+Tab and Tab: the
  // previous and next item, which is the wheels or the front and the rear.
  //
  // The original has no up and down for these. `.` increases and `,`
  // decreases. On the standings, wings, rubber, shocks and cambers that
  // increase moves the marker down, or scrolls the list down the pole.
  static bool increase_moves_down(int screen) {
    return screen == 1 || screen == 3 || screen == 4 || screen == 7 || screen == 8;
  }

  void apply_tap(pad::Act act) {
    switch (act) {
      case pad::Act::PrevScreen:
      case pad::Act::NextScreen: {
        const int count = game::Controls::PIT_CREW + is_in_pit_box();
        const int step = act == pad::Act::PrevScreen ? count - 1 : 1;
        const int at = (std::max(current_screen(), 0) + step) % count;
        if (at == game::Controls::PIT_CREW) send_show_pit_crew();
        else tap(SDL_Scancode(SDL_SCANCODE_F1 + at));
        return;
      }
      case pad::Act::Raise:
      case pad::Act::Lower: {
        const bool increase = (act == pad::Act::Raise) != increase_moves_down(current_screen());
        tap(increase ? SDL_SCANCODE_PERIOD : SDL_SCANCODE_COMMA);
        return;
      }
      case pad::Act::PrevItem: tap_prev_item(); return;
      case pad::Act::NextItem: tap(SDL_SCANCODE_TAB); return;
      default: return;
    }
  }

  // Tab with Shift held moves to the previous item. Shift goes out first, and
  // stays down until after Tab, because the keyboard sends one code at a time.
  void tap_prev_item() {
    const bool shift_held = held_[SDL_SCANCODE_LSHIFT] || held_[SDL_SCANCODE_RSHIFT];
    const uint8_t shift = uint8_t(amiga_rawkey(SDL_SCANCODE_LSHIFT));
#ifndef __EMSCRIPTEN__
    const uint8_t tab = uint8_t(amiga_rawkey(SDL_SCANCODE_TAB));
    if (threaded_ && !emu_was_paused_) {
      push_emu_cmd({EmuCmd::Kind::TapPrevItem, shift_held ? 1 : 0, shift, tab});
      return;
    }
#endif
    if (!shift_held) {
      m_.key(shift, true);
      releases_.push_back({m_.frame_count() + 4, shift});
    }
    tap(SDL_SCANCODE_TAB);
  }

  void tap(SDL_Scancode sc, int frames = 3) {
    const uint8_t code = uint8_t(amiga_rawkey(sc));
#ifndef __EMSCRIPTEN__
    if (threaded_ && !emu_was_paused_) {
      push_emu_cmd({EmuCmd::Kind::Tap, code, frames});
      return;
    }
#endif
    m_.key(code, true);
    releases_.push_back({m_.frame_count() + uint64_t(frames), code});
  }

  bool logical_held(int which) const {
    switch (which) {
      case pad::BTN_DPAD_UP: return dpad_.up;
      case pad::BTN_DPAD_DOWN: return dpad_.down;
      case pad::BTN_DPAD_LEFT: return dpad_.left;
      case pad::BTN_DPAD_RIGHT: return dpad_.right;
      default: break;
    }
    if (pad_) return SDL_GetGamepadButton(pad_, SDL_GamepadButton(which));
    return joy_held(which);
  }

  bool act_held(const pad::Layout& lay, pad::Act act, bool skip_south, bool skip_east) const {
    for (int i = 0; i < pad::BUTTON_COUNT; ++i) {
      if (lay.button[i] != act) continue;
      if (skip_south && i == pad::BTN_SOUTH) continue;
      if (skip_east && i == pad::BTN_EAST) continue;
      if (logical_held(i)) return true;
    }
    return false;
  }

  int gamepad_raw(pad::AxisBind b) const {
    if (!pad_ || b.axis < 0 || b.axis >= pad::AXIS_COUNT || b.read == pad::AxisRead::None) return 0;
    const int raw = SDL_GetGamepadAxis(pad_, SDL_GamepadAxis(b.axis));
    return b.invert ? pad::invert_axis(raw) : raw;
  }

  // The half (up or down) is the binding, so this does not invert the raw value.
  float gamepad_pedal(pad::AxisBind b) const {
    if (!pad_ || b.axis < 0 || b.axis >= pad::AXIS_COUNT || b.read == pad::AxisRead::None) return 0;
    return pad::axis_pedal(SDL_GetGamepadAxis(pad_, SDL_GamepadAxis(b.axis)), b.read);
  }

  void poll_pad() {
    const bool linear = pad::linear_steering(pad::Response(settings_.steer_response), wheel_);
    const pad::Layout lay = current_layout();
    const bool driving = is_driving();
    send_linear(linear);
    send_hold(wheel_ && driving && !menu_.open());
    apply_dpad(dpad_state());

    // Menus keep the left stick, whatever steering was bound to.
    const int x = pad_ ? SDL_GetGamepadAxis(pad_, SDL_GAMEPAD_AXIS_LEFTX) : steer_axis_raw();
    const int y = stick_y();
    constexpr int DEAD = 12000;
    if (menu_.open()) {
      // The wheel's rim is not a menu stick. The hat and the buttons are.
      if (wheel_) { pad_dir_ = 0; return; }
      const int dir = y < -DEAD * 3 / 2 ? 1 : y > DEAD * 3 / 2 ? 2 : x < -DEAD * 3 / 2 ? 3 : x > DEAD * 3 / 2 ? 4 : 0;
      const Uint64 now = SDL_GetTicks();
      if (dir && (dir != pad_dir_ || now >= pad_repeat_)) {
        pad_repeat_ = now + (dir != pad_dir_ ? 400 : 120);
        constexpr Menu::Key KEYS[] = {Menu::Key::Up, Menu::Key::Down, Menu::Key::Left, Menu::Key::Right};
        menu_.key(KEYS[dir - 1]);
        menu_dirty_ = true;
      }
      pad_dir_ = dir;
      return;
    }
    if (pad_) head_.stick(float(gamepad_raw(lay.look_x)) / 32000, float(gamepad_raw(lay.look_y)) / 32000);
    // The button that closed the menu is not for the game.
    const bool fire = pad_ ? SDL_GetGamepadButton(pad_, SDL_GAMEPAD_BUTTON_SOUTH) : joy_held(pad::BTN_SOUTH);
    const bool second = pad_ ? SDL_GetGamepadButton(pad_, SDL_GAMEPAD_BUTTON_EAST) : joy_held(pad::BTN_EAST);
    bool use_fire = fire, use_second = second;
    if (pad_wait_) {
      if (fire || second) use_fire = use_second = false;
      else pad_wait_ = false;
    }
    if (driving) {
      float throttle = 0, brake = 0;
      if (pad_) {
        throttle = gamepad_pedal(lay.throttle);
        brake = gamepad_pedal(lay.brake);
      } else {
        const pad::DeviceMap* over = settings_.joymap(joy_guid_);
        SDL_Joystick* ped = pedals_ ? pedals_ : joy_;
        if (over && over->throttle.source != pad::Source::None) throttle = pedal_value(over->throttle, joy_);
        else if (pedal_axis_[0] >= 0) throttle = pad::pedal_from_rest(SDL_GetJoystickAxis(ped, pedal_axis_[0]), pedal_rest_[0]);
        if (over && over->brake.source != pad::Source::None) brake = pedal_value(over->brake, joy_);
        else if (pedal_axis_[1] >= 0) brake = pad::pedal_from_rest(SDL_GetJoystickAxis(ped, pedal_axis_[1]), pedal_rest_[1]);
      }
      const bool skip_south = fire && !use_fire, skip_east = second && !use_second;
      if (act_held(lay, pad::Act::FullThrottle, skip_south, skip_east)) throttle = 1;
      if (act_held(lay, pad::Act::FullBrake, skip_south, skip_east)) brake = 1;
      const int steer_raw = pad_ ? gamepad_raw(lay.steer) : x;
      const float steer = wheel_ ? pad::wheel_axis(steer_raw, !linear) : pad::gamepad_stick(steer_raw, !linear);
      send_controls(steer, throttle, brake);
      send_joystick(false, false, false, false, false);
      if (const Uint64 now = SDL_GetTicks(); now >= pad_adjust_at_) {
        for (int i = 0; i < pad::BUTTON_COUNT; ++i) {
          const pad::Act act = lay.button[i];
          if (!pad::repeats(act) || !logical_held(i)) continue;
          apply_tap(act);
          pad_adjust_at_ = now + 130;
          break;
        }
      }
      return;
    }
    send_controls(0, 0, 0);
    const int jx = wheel_ ? 0 : x, jy = wheel_ ? 0 : y;
    send_joystick(dpad_.up || jy < -DEAD, dpad_.down || jy > DEAD, dpad_.left || jx < -DEAD, dpad_.right || jx > DEAD,
                  use_fire || use_second);
  }

  // Window pixels to lores mouse counts, keeping the fraction.
  void move_mouse(float dx, float dy) {
    int w = 1, h = 1;
    SDL_GetWindowSize(win_, &w, &h);
    double f = 320.0 / std::max(1, std::min(w, h * 4 / 3));
    mouse_[0] += dx * f;
    mouse_[1] += dy * f;
    int x = int(mouse_[0]), y = int(mouse_[1]);
    mouse_[0] -= x;
    mouse_[1] -= y;
    send_mouse_move(x, y);
  }

  void release_all() {
    for (int sc = 0; sc < SDL_SCANCODE_COUNT; ++sc)
      if (held_[sc]) {
        held_[sc] = false;
        send_key(uint8_t(amiga_rawkey(SDL_Scancode(sc))), false);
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
        if (!write_ppm(arg(0), m_.framebuffer(), amiga::FB_W, amiga::FB_H, 2)) fprintf(stderr, "indy89: cannot write %s\n", arg(0).c_str());
      } else if (e.cmd == "glshot") {
        if (!gl_) { bad_script(e); return; }
        int w = 320 * opt_.scale, h = 240 * opt_.scale;
        bool smooth = false;
        for (size_t i = 1; i < e.args.size(); ++i)
          if (arg(i) == "smooth") smooth = true;
          else if (std::sscanf(arg(i).c_str(), "%dx%d", &w, &h) != 2 || std::min(w, h) < 4 || std::max(w, h) > 8192) { bad_script(e); return; }
#ifndef __EMSCRIPTEN__
        if (threaded_) {
          publish_frame();
          std::unique_lock lock(shot_mutex_);
          shot_req_ = {arg(0), w, h, smooth, false, 0, 0, 0, true};
          mailbox_.wake();
          shot_cv_.wait(lock, [&] { return !shot_req_.pending || quit_.load(); });
          continue;
        }
#endif
        capture_frame(m_, *scene_, scratch_frame_);
        send_menu();
        const game::Snapshot now = timeline_.at(smooth);
        if (!write_ppm(arg(0), gl_->picture(scratch_frame_, timeline_.empty() ? nullptr : &now, look(), window(), w, h), w, h, 1))
          fprintf(stderr, "indy89: cannot write %s\n", arg(0).c_str());
      } else if (e.cmd == "vrshot") {
        if (!gl_) { bad_script(e); return; }
        auto degrees = [&arg](size_t i) { return float(std::atof(arg(i).c_str())); };
#ifndef __EMSCRIPTEN__
        if (threaded_) {
          publish_frame();
          std::unique_lock lock(shot_mutex_);
          shot_req_ = {arg(0), 0, 0, false, true, degrees(1), degrees(2), degrees(3), true};
          mailbox_.wake();
          shot_cv_.wait(lock, [&] { return !shot_req_.pending || quit_.load(); });
          continue;
        }
#endif
        if (!write_eyes(arg(0), degrees(1), degrees(2), degrees(3))) fprintf(stderr, "indy89: cannot write %s\n", arg(0).c_str());
      } else if (e.cmd == "pad") {
        auto value = [&arg](size_t i) { return float(std::atof(arg(i).c_str())); };
        controls_.set(value(0), value(1), value(2));
      } else if (e.cmd == "look") {
        const float lx = float(std::atof(arg(0).c_str())), ly = float(std::atof(arg(1).c_str()));
#ifndef __EMSCRIPTEN__
        if (threaded_) {
          MainCmd cmd;
          cmd.kind = MainCmd::Kind::Look;
          cmd.x = lx;
          cmd.y = ly;
          push_main_cmd(std::move(cmd));
          continue;
        }
#endif
        head_.stick(lx, ly);
      } else if (e.cmd == "button") {
        const SDL_GamepadButton b = SDL_GetGamepadButtonFromString(arg(0).c_str());
        if (b == SDL_GAMEPAD_BUTTON_INVALID) { bad_script(e); return; }
#ifndef __EMSCRIPTEN__
        if (threaded_) {
          if (arg(1) != "up") {
            MainCmd cmd;
            cmd.kind = MainCmd::Kind::Button;
            cmd.a = int(b);
            cmd.b = true;
            push_main_cmd(std::move(cmd));
          }
          if (arg(1) != "down") {
            MainCmd cmd;
            cmd.kind = MainCmd::Kind::Button;
            cmd.a = int(b);
            cmd.b = false;
            push_main_cmd(std::move(cmd));
          }
          continue;
        }
#endif
        if (arg(1) != "up") script_button(b, true);
        if (arg(1) != "down") script_button(b, false);
      } else if (e.cmd == "save" || e.cmd == "load") {
        const std::string error = e.cmd == "save" ? write_state(arg(0), m_, store_.checksum()) : load_state(arg(0));
        if (!error.empty()) { fprintf(stderr, "indy89: %s\n", error.c_str()); bad_script(e); return; }
      } else if (e.cmd == "menu") {
        Menu::Key k;
        if (arg(0) == "toggle") {
#ifndef __EMSCRIPTEN__
          if (threaded_) {
            MainCmd cmd;
            cmd.kind = MainCmd::Kind::MenuToggle;
            push_main_cmd(std::move(cmd));
            continue;
          }
#endif
          toggle_menu();
        } else if (menu_key(SDL_GetScancodeFromName(arg(0).c_str()), k)) {
#ifndef __EMSCRIPTEN__
          if (threaded_) {
            MainCmd cmd;
            cmd.kind = MainCmd::Kind::MenuKey;
            cmd.a = int(k);
            push_main_cmd(std::move(cmd));
            continue;
          }
#endif
          menu_.key(k);
        } else { bad_script(e); return; }
      } else if (e.cmd == "set") {
        bool known = false;
        const std::string k = arg(0);
        const int raw_val = num(1);
#ifndef __EMSCRIPTEN__
        if (threaded_) {
          int clamped = raw_val;
          Settings probe;
          probe.each([&](const char* key, int&, int least, int most) {
            if (k == key) { clamped = std::clamp(raw_val, least, most); known = true; }
          });
          if (!known) { bad_script(e); return; }
          if (k == "cpu_speed") { want_cpu_speed_.store(clamped); m_.set_cpu_speed(clamped); }
          else if (k == "steering") { want_sens_.store(float(clamped) / 100); controls_.set_sensitivity(float(clamped) / 100); }
          else if (k == "steer_response") { want_linear_.store(clamped == int(pad::Response::Linear)); controls_.set_linear(want_linear_.load()); }
          MainCmd cmd;
          cmd.kind = MainCmd::Kind::Set;
          cmd.text = k;
          cmd.a = clamped;
          push_main_cmd(std::move(cmd));
          continue;
        }
#endif
        settings_.each([&](const char* key, int& value, int least, int most) {
          if (k != key) return;
          value = std::clamp(raw_val, least, most);
          known = true;
        });
        if (!known) { bad_script(e); return; }
        apply_settings();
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
        quit_.store(true);
      } else {
        bad_script(e);
      }
    }
  }

  void bad_script(const ScriptEvent& e) {
    fprintf(stderr, "indy89: bad script event: %s %s\n", e.cmd.c_str(), e.args.empty() ? "" : e.args[0].c_str());
    quit_.store(true);
  }

  const Options& opt_;
  amiga::Machine& m_;
  DiskStore& store_;
  game::Controls controls_;
  Head head_;
  Settings settings_;
  fs::path settings_path_;
  bool settings_loaded_ = false;
  Menu menu_;
  std::vector<StateHeader> slots_;
  int last_slot_ = 1, overwrite_ = 0;
  SDL_Window* win_ = nullptr;
  SDL_Renderer* ren_ = nullptr;
  SDL_Texture* tex_ = nullptr;
  SDL_Texture* menu_tex_ = nullptr;
  SDL_GLContext context_ = nullptr;
  std::unique_ptr<game::SceneCapture> scene_;
  std::unique_ptr<gl::Renderer> gl_;
  HeadsetMode headset_ = HeadsetMode::Off;
  bool auto_in_headset_ = true;  // so Auto logs the first time the headset comes off
  std::unique_ptr<gl::Vr> vr_;
  game::Timeline timeline_;
  gl::Frame scratch_frame_;
  std::atomic<bool> skipping_{false};
  bool threaded_ = false;
  bool menu_dirty_ = true;
  uint64_t stat_start_ = 0, stat_scene_ = 0, stat_publish_ = 0, stat_draw_ = 0, stat_swap_ = 0, stat_soft_ = 0, stat_pace_ = 0;
  uint64_t stat_render_frames_ = 0, stat_last_ns_ = 0, stat_late_ = 0;
  std::vector<float> stat_intervals_;  // between pictures of the 3D view, ms
  bool vsync_ = false;       // the swap waits for the display
  double picture_ns_ = 0;    // see picture_time()
  bool stat_size_ = false;
#ifndef __EMSCRIPTEN__
  bool emu_was_paused_ = false;
  FrameMailbox mailbox_;
  std::thread emu_thread_;
  std::mutex emu_mutex_;
  std::condition_variable emu_cv_;
  bool emu_paused_ = false, emu_parked_ = false, emu_done_ = false;
  std::mutex cmd_mutex_;
  std::deque<EmuCmd> emu_cmds_;
  std::mutex main_cmd_mutex_;
  std::deque<MainCmd> main_cmds_;
  std::mutex shot_mutex_;
  std::condition_variable shot_cv_;
  ShotRequest shot_req_;
#endif
  std::atomic<int> want_cpu_speed_{8};
  std::atomic<float> want_sens_{1.0f};
  std::atomic<bool> want_linear_{false};
  std::atomic<float> ctrl_steer_{0}, ctrl_throttle_{0}, ctrl_brake_{0};
  std::atomic<bool> ctrl_hold_{false}, ctrl_linear_{false}, ctrl_dirty_{false};
  std::atomic<bool> ctrl_driving_{false}, ctrl_in_pit_box_{false};
  std::atomic<int> ctrl_screen_{0};
  std::atomic<bool> clear_held_{false};
  Intro intro_;
  bool use_gl_ = false;
  SDL_AudioStream* audio_ = nullptr;
  SDL_Gamepad* pad_ = nullptr;    // set when the chosen device has a gamepad mapping
  SDL_Joystick* joy_ = nullptr;   // the same device when it has no mapping
  SDL_Joystick* pedals_ = nullptr;  // a separate pedal board for a wheel
  SDL_JoystickID id_ = 0, pedal_id_ = 0;
  bool wheel_ = false, own_pedals_ = false;
  std::string joy_guid_;
  int pedal_axis_[2] = {-1, -1};
  int pedal_rest_[2] = {};
  int hat_state_[4] = {};
  pad::DPad dpad_{};         // after the 4-way gate: one direction, or none
  pad::DPad script_dpad_{};  // directions held by a scripted button
  bool capturing_ = false, capture_armed_ = false, capture_escape_ = false, capture_layout_ = false;
  int capture_slot_ = 0, capture_func_ = 0;
  int capture_base_axis_[16] = {};
  uint8_t capture_base_btn_[64] = {};
  int capture_base_hat_[4] = {};
  int capture_axis_n_ = 0, capture_btn_n_ = 0, capture_hat_n_ = 0;
  SDL_Scancode pad_keys_[SDL_GAMEPAD_BUTTON_COUNT] = {};  // sent for buttons that are down
  int pad_dir_ = 0;
  Uint64 pad_repeat_ = 0, pad_adjust_at_ = 0;
  bool pad_wait_ = false;
  Uint64 next_frame_ = 0;
  std::atomic<bool> quit_{false};
  bool grab_ = false;
  bool held_[SDL_SCANCODE_COUNT] = {};
  double mouse_[2] = {};
  WavWriter wav_;
  std::vector<ScriptEvent> script_;
  size_t script_pos_ = 0;
  std::vector<std::pair<uint64_t, uint8_t>> releases_;
};

std::string lower_ascii(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// ADF images and ZIP files in dir, not in subfolders. An ADF comes before a
// ZIP, then the name, ignoring case.
std::vector<fs::path> disks_in(const fs::path& dir) {
  std::vector<fs::path> found;
  std::error_code ec;
  fs::directory_iterator it(dir, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    std::error_code fec;
    if (!it->is_regular_file(fec) || fec) continue;
    const std::string ext = lower_ascii(it->path().extension().string());
    if (ext == ".adf" || ext == ".zip") found.push_back(it->path());
  }
  std::sort(found.begin(), found.end(), [](const fs::path& a, const fs::path& b) {
    const std::string ea = lower_ascii(a.extension().string()), eb = lower_ascii(b.extension().string());
    if (ea != eb) return ea < eb;
    return lower_ascii(a.filename().string()) < lower_ascii(b.filename().string());
  });
  return found;
}

bool dismiss_notice(const SDL_Event& e) {
  switch (e.type) {
    case SDL_EVENT_QUIT: return true;
    case SDL_EVENT_KEY_DOWN: return !e.key.repeat;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: return true;
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN: return true;
    case SDL_EVENT_JOYSTICK_HAT_MOTION: return e.jhat.value != SDL_HAT_CENTERED;
    default: return false;
  }
}

// The folder has no ADF or ZIP. Say so on stderr, and in the window unless
// this is a headless run.
int missing_disk(const Options& opt) {
  std::error_code ec;
  const fs::path dir = fs::current_path(ec);
  const std::string where = (!ec && !dir.empty()) ? dir.string() : std::string();
  const char* place = where.empty() ? "the folder you started the program from" : where.c_str();
  fprintf(stderr,
          "indy89: no game disk in this folder.\n"
          "Put an ADF image, or a ZIP file with one inside, into\n"
          "%s\n"
          "and start again.\n",
          place);
  if (opt.headless) return 1;

  SDL_SetMainReady();
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
    fprintf(stderr, "indy89: SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  struct Window {
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    SDL_Texture* tex = nullptr;
    std::vector<SDL_Gamepad*> pads;
    std::vector<SDL_Joystick*> joys;
    ~Window() {
      for (SDL_Gamepad* p : pads) SDL_CloseGamepad(p);
      for (SDL_Joystick* j : joys) SDL_CloseJoystick(j);
      if (tex) SDL_DestroyTexture(tex);
      if (ren) SDL_DestroyRenderer(ren);
      if (win) SDL_DestroyWindow(win);
      SDL_Quit();
    }
  } w;
  const SDL_WindowFlags flags = opt.fullscreen ? SDL_WINDOW_FULLSCREEN : SDL_WindowFlags(0);
  w.win = SDL_CreateWindow(TITLE, 320 * opt.scale, 240 * opt.scale, flags);
  if (!w.win) { fprintf(stderr, "indy89: SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
  app_icon_set(w.win);
  w.ren = SDL_CreateRenderer(w.win, nullptr);
  if (!w.ren) { fprintf(stderr, "indy89: SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
  SDL_SetRenderLogicalPresentation(w.ren, Menu::W, Menu::H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
  w.tex = SDL_CreateTexture(w.ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, Menu::W, Menu::H);
  if (!w.tex) { fprintf(stderr, "indy89: SDL_CreateTexture: %s\n", SDL_GetError()); return 1; }

  Menu menu;
  const std::vector<NoticeText> lines = {
      {"Put an ADF image, or a ZIP file with one inside, into this folder and start again.", 0xFFC8D2E2},
      {},
      {where.empty() ? std::string("the folder you started the program from") : where, 0xFFFFD45A},
      {},
      {"A key or a button closes this.", 0xFF8898B2},
  };
  const std::vector<uint32_t>& pixels = menu.draw_notice("No game disk", lines);
  SDL_UpdateTexture(w.tex, nullptr, pixels.data(), Menu::W * 4);

  auto present = [&]() {
    SDL_SetRenderDrawColor(w.ren, 0x0D, 0x13, 0x1E, 255);
    SDL_RenderClear(w.ren);
    SDL_RenderTexture(w.ren, w.tex, nullptr, nullptr);
    SDL_RenderPresent(w.ren);
  };
  present();
  SDL_RaiseWindow(w.win);
  SDL_Event e;
  while (SDL_WaitEvent(&e)) {
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
      if (SDL_Gamepad* p = SDL_OpenGamepad(e.gdevice.which)) w.pads.push_back(p);
    } else if (e.type == SDL_EVENT_JOYSTICK_ADDED) {
      if (!SDL_IsGamepad(e.jdevice.which))
        if (SDL_Joystick* j = SDL_OpenJoystick(e.jdevice.which)) w.joys.push_back(j);
    } else if (e.type == SDL_EVENT_WINDOW_EXPOSED || e.type == SDL_EVENT_WINDOW_RESIZED) {
      present();
    } else if (dismiss_notice(e)) break;
  }
  return 1;
}

bool parse_args(int argc, char** argv, Options& opt) {
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto value = [&]() -> std::string {
      if (i + 1 < argc) return argv[++i];
      fprintf(stderr, "indy89: %s needs a value\n", a.c_str());
      std::exit(2);
    };
    auto number = [&]() {
      std::string v = value();
      char* end = nullptr;
      long n = std::strtol(v.c_str(), &end, 10);
      if (v.empty() || *end || n < 1 || n > 1000000000) {
        fprintf(stderr, "indy89: bad number for %s: %s\n", a.c_str(), v.c_str());
        std::exit(2);
      }
      return int(n);
    };
    if (a == "-h" || a == "--help") { usage(stdout); std::exit(0); }
    else if (a == "-v" || a == "--version") { std::printf("indy89 %s\n", INDY89_VERSION); std::exit(0); }
    else if (a == "--pal") opt.machine.video = amiga::Video::PAL;
    else if (a == "--cpu-speed") opt.cpu_speed = std::min(number(), amiga::MAX_CPU_SPEED);
    else if (a == "--disk-speed") opt.machine.disk_speed = number();
    else if (a == "--scale") opt.scale = std::min(number(), 16);
    else if (a == "--skip-intro") opt.skip_intro = true;
    else if (a == "-f" || a == "--fullscreen") opt.fullscreen = true;
    else if (a == "--original") opt.original = true;
    else if (a == "--vr") opt.vr = true;
    else if (a == "--opengl") opt.opengl = 1;
    else if (a == "--no-opengl") opt.opengl = 0;
    else if (a == "--msaa") opt.msaa = std::min(number(), 16);
    else if (a == "--config-dir" || a == "--state-dir") user_dirs_option(a.c_str(), value().c_str());
    else if (a == "--show-paths") opt.show_paths = true;
    else if (a == "--no-save") opt.save = false;
    else if (a == "--headless") opt.headless = true;
    else if (a == "--script") opt.script = value();
    else if (a == "--frames") opt.frames = number();
    else if (a == "--wav") opt.wav = value();
    else if (a == "--stats") opt.stats = true;
    else if (a == "--handheld") opt.handheld = true;
    else if (a == "--verbose") opt.machine.verbose = true;
    else if (a.size() > 1 && a[0] == '-') { fprintf(stderr, "indy89: unknown option %s\n", a.c_str()); return false; }
    else if (opt.disk.empty()) opt.disk = a;
    else return false;
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  // A side process. It must not open the game: OpenVR in this process is
  // the headset session, and a second init makes SteamVR drop the headset.
  if (argc > 1 && std::strcmp(argv[1], "--openvr-wear") == 0) return gl::openvr_wear_report();
  user_dirs_init("indy89");
  Options opt;
  if (!parse_args(argc, argv, opt)) {
    usage(stderr);
    return 2;
  }
  if (opt.show_paths) {
    user_dirs_show(stdout);
    return 0;
  }
  SDL_SetAppMetadata(TITLE, INDY89_VERSION, "indy89");
  if (opt.disk.empty()) {
    std::error_code ec;
    const fs::path dir = fs::current_path(ec);
    const std::vector<fs::path> found = (!ec && !dir.empty()) ? disks_in(dir) : std::vector<fs::path>{};
    if (found.empty()) return missing_disk(opt);
    if (found.size() > 1)
      fprintf(stderr, "indy89: %zu ADF or ZIP files in this folder; using %s\n",
              found.size(), found.front().string().c_str());
    opt.disk = found.front().string();
  }
  DiskStore store;
  std::vector<uint8_t> image;
  if (!store.open(opt, image)) return 1;
  auto machine = std::make_unique<amiga::Machine>(opt.machine);
  if (!machine->boot(std::move(image))) {
    fprintf(stderr, "indy89: %s is not a bootable Amiga disk\n", opt.disk.c_str());
    return 1;
  }
  Frontend frontend(opt, *machine, store);
  if (!frontend.init()) return 1;
  return frontend.run();
}
