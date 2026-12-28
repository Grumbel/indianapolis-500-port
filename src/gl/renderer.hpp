// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Draws the display with OpenGL 3.3, or OpenGL ES 3.0 when built with
// INDY89_GLES (WebGL 2, the R36S): the 3D view from the track model and a
// snapshot of what moves, everything else from the emulated screen.
#pragma once

#include "amiga/machine.hpp"
#include "game/car_model.hpp"
#include "game/scene.hpp"
#include "gl/view.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace gl {

struct Look {
  int haze = 1;  // 0 = off, 1 = light, 2 = strong
  bool shadows = true;
  int lighting = 2;     // 0 = off, 1 = flat, 2 = smooth
  bool mirrors = true;  // with the 3D scene instead of the original's picture
  bool mirror_car = true;  // show the player's car in real reflections
};

// How things are arranged around the driver in a headset.
struct Room {
  float distance = 0.7f;  // of the game's screen, meters
  bool car = true;        // the player's car in 3D instead of the original's picture of it
  bool level = false;     // the horizon stays level when the car tilts
  bool stereo_mirrors = true;  // of the car in 3D: flat glass, for each eye; otherwise a wide picture on it
};

// How the game is shown in a window. A headset does not use this.
struct Window {
  bool wide = true;           // the 3D view fills windows that are wider than 4:3
  bool car = false;           // the player's car in 3D instead of the original's picture of it
  bool real_mirrors = false;  // of the car in 3D: as Room::stereo_mirrors
  float yaw = 0, pitch = 0;   // where the driver looks, radians to the right and up; needs the car in 3D
  float fov = 90;             // degrees across the 4:3 picture; the original is 90
};

class Renderer {
public:
  // Needs a current OpenGL 3.3 core context, or OpenGL ES 3.0 (INDY89_GLES).
  // The same context has to stay current for every other call.
  explicit Renderer(int samples);
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  bool ok() const { return error_.empty(); }
  const std::string& error() const { return error_; }

  // Draws to the window of the given size. Without a snapshot the 3D view is
  // the original's, too, and the picture 4:3.
  void draw(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot, Look look,
            const Window& window, int w, int h);
  // The same as XRGB pixels.
  std::vector<uint32_t> picture(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot,
                                Look look, const Window& window, int w, int h);

  // For a headset: prepare() once per picture, then draw_eye() for each eye.
  // It returns the framebuffer with the w x h picture, valid until the next.
  void prepare(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot, Look look);
  unsigned draw_eye(const Eye& eye, Look look, const Room& room, int w, int h);
  // The middle of the last picture, to fill the window.
  void mirror(int w, int h);
  // The last picture as XRGB pixels.
  std::vector<uint32_t> read() const;

  // Drawn over everything: premultiplied ARGB, or null for nothing.
  void set_menu(const uint32_t* pixels, int w, int h);

private:
  struct Target { unsigned fbo = 0, color = 0, depth = 0; };
  struct Range { int first = 0, count = 0; };
  struct Buffer { unsigned vao = 0, vbo = 0; };

  unsigned program(const char* vertex, const char* fragment);
  Buffer buffer();
  void resize(int w, int h);
  // Renders to resolved_ at w_ x h_.
  void render(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot, Look look,
              const Window& window, int w, int h);
  // The glass of the car in 3D, before begin_picture(). `real`: flat mirrors, for this eye.
  void prepare_mirrors(const View& view, const View& seat, Look look, bool real);

  // Looks through the glass: are the mirrors on the screen?
  // `width`: how much of the glass has to be free, lores pixels from the edge.
  bool find_mirrors(const amiga::Machine& machine, const game::Scene& scene, int width) const;
  void draw_mirror(const View& view, Look look, int x, int y, int w, int h, const View* seat = nullptr);  // with the own car
  // Both into mirrors_tex_.
  void draw_mirrors(const std::array<View, 2>& views, Look look, const View* seat = nullptr);
  void resize_mirrors(int w, int h);
  void begin_picture(int w, int h);  // clears multisampled_
  void resolve();                    // copies it to resolved_ and goes on there
  void draw_panel(const Eye& eye, unsigned tex, float distance, float left, float right, float top, float bottom,
                  std::array<float, 4> part = {0, 0, 1, 1});  // of the texture: left, top, right, bottom
  // The original's cockpit, continued to both sides of its screen.
  void upload_sides();
  void upload_world(const game::SceneCapture& capture);
  void upload_palette(const amiga::Machine& machine, const game::World& world);
  void upload_moving(const game::Snapshot& snapshot);
  // Draws the scene to the current framebuffer, into the current viewport,
  // which is `width` pixels wide. With a seat, also draw the car's shadow.
  void draw_scene(const View& view, Look look, int width, const View* seat);
  // The player's car around `seat`, over everything. After draw_scene().
  void draw_own_car(const View& seat, Look look, bool aimed_mirrors);

  std::string error_;
  int samples_;
  int w_ = 0, h_ = 0;
  Target multisampled_, resolved_;
  Target mirrors_multisampled_, mirrors_resolved_;  // for headsets: both next to each other
  unsigned mirrors_tex_ = 0;
  int mirrors_w_ = 0, mirrors_h_ = 0;
  unsigned scene_program_ = 0, screen_program_ = 0, panel_program_ = 0, empty_vao_ = 0;
  Buffer world_, moving_, car_, own_;
  Range sky_, ground_, banking_, markings_, solid_, lines_, trees_;       // in world_
  Range moving_solid_, smoke_;               // in moving_
  Range car_range_;                          // in car_
  Range own_body_, own_wheel_[2], own_mirror_[2];  // in own_
  bool in_car_ = false;                      // since prepare(): the original shows its cockpit
  bool cockpit_beside_ = false;              // since prepare(): it reaches the edges, maybe with a menu in front
  float steering_ = 0;
  int session_ = 2;  // practice 0, qualifying 1, race 2; a race shows every stand
  uint8_t own_color_[2] = {};
  std::vector<game::Car> cars_;
  uint64_t world_serial_ = 0;
  unsigned side_tex_[2] = {};  // left, right
  unsigned screen_tex_ = 0, palette_tex_ = 0, crowd_tex_ = 0, menu_tex_ = 0;
  uint32_t sky_color_ = 0;
  std::vector<uint32_t> crowd_palette_;
  bool menu_ = false;
  bool in_mirrors_ = false, mirrors_ready_ = false;  // since prepare(): they are seen, and mirrors_tex_ is good for both eyes
  bool in_scene_ = false;  // since prepare(): there is a 3D view
  game::Camera camera_;
  std::vector<uint32_t> pixels_;
};

// The scene that belongs to the picture now on display, or null.
const game::Scene* displayed_scene(const amiga::Machine& machine, const game::SceneCapture& capture);

}  // namespace gl
