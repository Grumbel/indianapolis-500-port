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
#include <memory>
#include <string>
#include <vector>

namespace gl {

// Everything the renderer reads from one emulated frame, safe to pass across threads.
struct Frame {
  std::vector<uint32_t> framebuffer;  // amiga::FB_W * amiga::FB_H
  std::array<amiga::LineInfo, amiga::FB_H> lines{};
  bool has_scene = false;
  uint32_t scene_buffer = 0;
  std::array<uint8_t, game::PLANE_BYTES> overlay{};
  std::shared_ptr<const game::World> world;
  uint64_t world_serial = 0;
  uint64_t serial = 0;  // another one for each picture; 0: always taken as new
};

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
  // `handheld`: for GPUs that draw in tiles, with slow memory. Draws right into
  // the window if that has multisampling of its own, and leaves the depth to
  // the hardware. Far away it is less exact; elsewhere the picture is the same.
  explicit Renderer(int samples, bool handheld = false);
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;

  bool ok() const { return error_.empty(); }
  const std::string& error() const { return error_; }

  // Draws to the window of the given size. Without a snapshot the 3D view is
  // the original's, too, and the picture 4:3.
  void draw(const Frame& frame, const game::Snapshot* snapshot, Look look, const Window& window, int w, int h);
  // The same as XRGB pixels.
  std::vector<uint32_t> picture(const Frame& frame, const game::Snapshot* snapshot, Look look, const Window& window, int w, int h);

  // For a headset: prepare() once per picture, then draw_eye() for each eye.
  // It returns the framebuffer with the w x h picture, valid until the next.
  void prepare(const Frame& frame, const game::Snapshot* snapshot, Look look);
  unsigned draw_eye(const Eye& eye, Look look, const Room& room, int w, int h);
  // The middle of the last picture, to fill the window.
  void mirror(int w, int h);
  // The last picture as XRGB pixels.
  std::vector<uint32_t> read() const;

  // Drawn over everything: premultiplied ARGB, or null for nothing.
  void set_menu(const uint32_t* pixels, int w, int h, unsigned revision);

private:
  struct Target { unsigned fbo = 0, color = 0, depth = 0; };
  struct Range { int first = 0, count = 0; };
  // Some triangles that follow each other, and the sphere around them.
  struct Piece {
    Range range;
    game::Vec3 center;
    float radius = 0;
    float seen_from = 0;  // not drawn from farther away, if not 0
  };
  using Pieces = std::vector<Piece>;
  struct Buffer { unsigned vao = 0, vbo = 0, ibo = 0; };
  // Vertices and indices of several meshes for one buffer.
  struct Batch {
    std::vector<game::Vertex> vertices;
    std::vector<uint32_t> indices;
    Range add(const game::Mesh& mesh);  // of indices
  };
  struct Tex {
    unsigned id = 0;
    int w = 0, h = 0;
  };
  struct SceneUniforms {
    int lighting = -1, eye = -1, right = -1, up = -1, forward = -1;
    int edges = -1, pixel = -1, device_pixel = -1, nearest = -1;
    int car_axes = -1, car_origin = -1, car_color = -1, car_shadow = -1;
    int session = -1, rows = -1, zenith = -1, eye_height = -1;
    int haze = -1, haze_distance = -1, light = -1, sharp_mirrors = -1, sun = -1;
    int tire_motion = -1;
  };
  struct PanelUniforms {
    int eye = -1, right = -1, up = -1, forward = -1;
    int edges = -1, panel = -1, panel_distance = -1, part = -1;
    int picture = -1, premultiplied = -1;
  };

  struct SceneProgram { unsigned id = 0; SceneUniforms u; };

  unsigned program(const char* vertex, const char* fragment, const char* defines = "");
  SceneProgram scene_program(const char* defines);
  SceneUniforms scene_uniforms(unsigned p) const;
  Buffer buffer();
  static void fill(const Buffer& b, const Batch& batch);
  static Pieces pieces(const Batch& batch, Range all);
  static void draw_pieces(const View& view, const Pieces& pieces, float margin);
  void resize(int w, int h);
  // Renders to resolved_ (or directly to framebuffer 0 when `to_screen` is true) at w_ x h_.
  void render(const Frame& frame, const game::Snapshot* snapshot, Look look, const Window& window, int w, int h, bool to_screen);
  // The glass of the car in 3D, before begin_picture(). `real`: flat mirrors, for this eye.
  void prepare_mirrors(const View& view, const View& seat, Look look, bool real);

  // Looks through the glass: are the mirrors on the screen?
  // `width`: how much of the glass has to be free, lores pixels from the edge.
  bool find_mirrors(const Frame& frame, int width) const;
  void draw_mirror(const View& view, Look look, int x, int y, int w, int h, const View* seat = nullptr);  // with the own car
  // Both into mirrors_tex_.
  void draw_mirrors(const std::array<View, 2>& views, Look look, const View* seat = nullptr);
  void resize_mirrors(int w, int h);
  void begin_picture(int w, int h, bool to_window = false);  // clears multisampled_, or the window
  void resolve(unsigned target_fbo); // copies it to target_fbo and goes on there
  void invalidate_depth(unsigned fbo);
  void upload_tex(Tex& tex, int w, int h, const uint32_t* pixels);
  void draw_panel(const Eye& eye, unsigned tex, float distance, float left, float right, float top, float bottom,
                  std::array<float, 4> part = {0, 0, 1, 1});  // of the texture: left, top, right, bottom
  // The original's cockpit, continued to both sides of its screen.
  void upload_sides();
  void upload_world(const game::World& world, uint64_t serial);
  void upload_palette(const std::array<amiga::LineInfo, amiga::FB_H>& lines, const game::World& world);
  void upload_moving(const game::Snapshot& snapshot);
  // Draws the scene to the current framebuffer, into the current viewport,
  // which is `width` pixels wide. With a seat, also draw the car's shadow.
  void set_scene_uniforms(const SceneProgram& p, const View& view, Look look, int width, float rows_scale, float rows_bias) const;
  void draw_scene(const View& view, Look look, int width, const View* seat, float rows_scale, float rows_bias);
  // The player's car around `seat`, seen from `view`. Before draw_scene(), which
  // then leaves out what is behind it.
  void draw_own_car(View view, const View& seat, Look look, int width, bool aimed_mirrors, float rows_scale, float rows_bias);

  std::string error_;
  int samples_;
  bool handheld_ = false, to_window_ = false;  // to_window_: the window can take the 3D view
  int w_ = 0, h_ = 0;
  Target multisampled_, resolved_;
  Target mirrors_multisampled_, mirrors_resolved_;  // for headsets: both next to each other
  unsigned mirrors_tex_ = 0;
  int mirrors_w_ = 0, mirrors_h_ = 0;
  bool next_mirror_ = false;  // on a handheld, which only draws one for each picture
  // Of the same shader: only what each part of the scene needs.
  SceneProgram opaque_, solid_program_, sky_program_, blended_, panel_surface_, tire_;
  unsigned screen_program_ = 0, panel_program_ = 0, empty_vao_ = 0;
  PanelUniforms panel_u_;
  Buffer world_, moving_, car_, own_;
  Range sky_, ground_;                       // in world_
  Pieces banking_, markings_, solid_, lines_, trees_;  // the same
  Range moving_solid_, smoke_;               // in moving_
  Range car_range_[game::CAR_DETAILS];       // in car_
  // In own_. What shows the game's picture and the tires have shaders of their own.
  struct Part { Range plain, special; };
  Part own_body_, own_wheel_[game::WHEEL_COUNT], own_damaged_wheel_[game::WHEEL_COUNT], own_mirror_[2];
  bool in_car_ = false;                      // since prepare(): the original shows its cockpit
  bool cockpit_beside_ = false;              // since prepare(): it reaches the edges, maybe with a menu in front
  float steering_ = 0;
  uint8_t damaged_wheels_ = 0;
  std::array<double, game::WHEEL_COUNT> wheel_turns_{};
  std::array<float, game::WHEEL_COUNT> wheel_speed_{};
  int session_ = 2;  // practice 0, qualifying 1, race 2; a race shows every stand
  uint8_t own_color_[2] = {};
  std::vector<game::Car> cars_;
  uint64_t world_serial_ = 0;
  uint64_t prepared_ = 0;                    // Frame::serial of what is in the textures
  bool prepared_in_scene_ = false, prepared_mirrors_ = false;
  Tex side_tex_[2];  // left, right
  Tex screen_tex_, palette_tex_, menu_tex_;
  unsigned crowd_tex_ = 0, tire_tex_ = 0;
  int crowd_w_ = 0, crowd_h_ = 0, crowd_layers_ = 0;
  uint32_t sky_color_ = 0;
  std::vector<uint32_t> crowd_palette_;
  std::vector<decltype(amiga::LineInfo::palette)> palettes_;  // that palette_tex_ was made of
  std::vector<uint32_t> palette_buf_, crowd_pixels_buf_, side_buf_;
  std::vector<game::Vertex> moving_buf_;
  bool menu_ = false;
  unsigned menu_revision_ = 0;               // of the picture in menu_tex_
  bool in_mirrors_ = false, mirrors_ready_ = false;  // since prepare(): they are seen, and mirrors_tex_ is good for both eyes
  bool in_scene_ = false;  // since prepare(): there is a 3D view
  game::Camera camera_;
  std::vector<uint32_t> pixels_;  // what is in screen_tex_
  std::vector<uint16_t> screen_buf_;
};

// The scene that belongs to the picture now on display, or null.
const game::Scene* displayed_scene(const amiga::Machine& machine, const game::SceneCapture& capture);
// Copies what Renderer needs from the current emulated frame into `out`.
void capture_frame(const amiga::Machine& machine, const game::SceneCapture& capture, Frame& out);

}  // namespace gl
