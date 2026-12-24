// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gl/renderer.hpp"

#include <SDL.h>
#include <SDL_opengl.h>
#include <SDL_opengl_glext.h>

#include <algorithm>
#include <cstddef>

namespace gl {

namespace {

// All functions come from the driver at run time, so nothing links to libGL.
#define GL_FUNCTIONS(X) \
  X(PFNGLACTIVETEXTUREPROC, ActiveTexture) X(PFNGLATTACHSHADERPROC, AttachShader) \
  X(PFNGLBINDBUFFERPROC, BindBuffer) X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) \
  X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer) X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
  X(PFNGLBLITFRAMEBUFFERPROC, BlitFramebuffer) X(PFNGLBUFFERDATAPROC, BufferData) \
  X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) X(PFNGLCOMPILESHADERPROC, CompileShader) \
  X(PFNGLCREATEPROGRAMPROC, CreateProgram) X(PFNGLCREATESHADERPROC, CreateShader) \
  X(PFNGLDELETEBUFFERSPROC, DeleteBuffers) X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers) \
  X(PFNGLDELETEPROGRAMPROC, DeleteProgram) X(PFNGLDELETERENDERBUFFERSPROC, DeleteRenderbuffers) \
  X(PFNGLDELETESHADERPROC, DeleteShader) X(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays) \
  X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
  X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) X(PFNGLGENBUFFERSPROC, GenBuffers) \
  X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) \
  X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog) \
  X(PFNGLGETPROGRAMIVPROC, GetProgramiv) X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) \
  X(PFNGLGETSHADERIVPROC, GetShaderiv) X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
  X(PFNGLLINKPROGRAMPROC, LinkProgram) X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, RenderbufferStorageMultisample) \
  X(PFNGLSHADERSOURCEPROC, ShaderSource) X(PFNGLUNIFORM1IPROC, Uniform1i) X(PFNGLUSEPROGRAMPROC, UseProgram) \
  X(PFNGLVERTEXATTRIBIPOINTERPROC, VertexAttribIPointer) X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer)
#define GL_FUNCTIONS_1(X) \
  X(BindTexture) X(BlendFunc) X(Clear) X(ClearColor) X(DeleteTextures) X(Disable) X(DrawArrays) X(Enable) \
  X(GenTextures) X(GetIntegerv) X(PixelStorei) X(ReadPixels) X(Scissor) X(StencilFunc) X(StencilOp) X(TexImage2D) X(TexParameteri) X(Viewport)

struct Functions {
#define X(type, name) type name = nullptr;
  GL_FUNCTIONS(X)
#undef X
#define X(name) decltype(&::gl##name) name = nullptr;
  GL_FUNCTIONS_1(X)
#undef X
  const char* load() {
#define X(type, name) \
    if (!(name = reinterpret_cast<type>(SDL_GL_GetProcAddress("gl" #name)))) return "gl" #name;
    GL_FUNCTIONS(X)
#undef X
#define X(name) \
    if (!(name = reinterpret_cast<decltype(name)>(SDL_GL_GetProcAddress("gl" #name)))) return "gl" #name;
    GL_FUNCTIONS_1(X)
#undef X
    return nullptr;
  }
} f;

// The scene: palette colors, looked up per screen line because the copper can
// change them on the way down.
const char* const SCENE_VERTEX = R"(#version 330 core
layout(location = 0) in vec2 position;
layout(location = 1) in uvec4 style;
flat out uvec4 v_style;
out vec2 v_position;
void main() {
  v_style = style;
  v_position = position;
  gl_Position = vec4(position.x / 160.0 - 1.0, 1.0 - (position.y + 24.0) / 100.0, 0.0, 1.0);
})";

const char* const SCENE_FRAGMENT = R"(#version 330 core
flat in uvec4 v_style;
in vec2 v_position;
uniform sampler2D palette;
uniform sampler2D patterns;
out vec4 color;
void main() {
  ivec2 p = clamp(ivec2(floor(v_position)), ivec2(0), ivec2(319, 123));
  int index = int(v_style.x);
  if (v_style.z > 0u)
    index = int(texelFetch(patterns, ivec2(p.x, p.y + 124 * (int(v_style.z) - 1)), 0).r * 255.0 + 0.5);
  color = vec4(texelFetch(palette, ivec2(index, p.y + 24), 0).rgb, float(v_style.y) / 255.0);
})";

// The emulated screen on top; its alpha is 0 where the scene shows.
const char* const SCREEN_VERTEX = R"(#version 330 core
out vec2 uv;
void main() {
  uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
})";

const char* const SCREEN_FRAGMENT = R"(#version 330 core
in vec2 uv;
uniform sampler2D screen;
out vec4 color;
void main() { color = texture(screen, uv); })";

unsigned texture() {
  unsigned t = 0;
  f.GenTextures(1, &t);
  f.BindTexture(GL_TEXTURE_2D, t);
  f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return t;
}

uint32_t rgb(uint16_t c) {
  return uint32_t((c >> 8) & 15) * 17 << 16 | uint32_t((c >> 4) & 15) * 17 << 8 | uint32_t(c & 15) * 17;
}

}  // namespace

unsigned Renderer::program(const char* vertex, const char* fragment) {
  unsigned p = f.CreateProgram();
  char text[1024];
  int good = 0;
  for (auto [type, source] : {std::pair<GLenum, const char*>{GL_VERTEX_SHADER, vertex}, {GL_FRAGMENT_SHADER, fragment}}) {
    unsigned s = f.CreateShader(type);
    f.ShaderSource(s, 1, &source, nullptr);
    f.CompileShader(s);
    f.GetShaderiv(s, GL_COMPILE_STATUS, &good);
    if (!good) { f.GetShaderInfoLog(s, sizeof text, nullptr, text); error_ = text; }
    f.AttachShader(p, s);
    f.DeleteShader(s);
  }
  f.LinkProgram(p);
  f.GetProgramiv(p, GL_LINK_STATUS, &good);
  if (!good && error_.empty()) { f.GetProgramInfoLog(p, sizeof text, nullptr, text); error_ = text; }
  return p;
}

Renderer::Renderer(int samples) : samples_(samples) {
  if (const char* missing = f.load()) {
    error_ = std::string("no ") + missing;
    return;
  }
  int most = 1;
  f.GetIntegerv(GL_MAX_SAMPLES, &most);
  samples_ = std::clamp(samples, 1, std::max(most, 1));

  scene_program_ = program(SCENE_VERTEX, SCENE_FRAGMENT);
  screen_program_ = program(SCREEN_VERTEX, SCREEN_FRAGMENT);
  if (!ok()) return;
  f.UseProgram(scene_program_);
  f.Uniform1i(f.GetUniformLocation(scene_program_, "palette"), 1);
  f.Uniform1i(f.GetUniformLocation(scene_program_, "patterns"), 2);
  f.UseProgram(screen_program_);
  f.Uniform1i(f.GetUniformLocation(screen_program_, "screen"), 0);

  screen_tex_ = texture();
  palette_tex_ = texture();
  pattern_tex_ = texture();
  menu_tex_ = texture();
  f.GenVertexArrays(1, &empty_vao_);
  f.GenVertexArrays(1, &vao_);
  f.GenBuffers(1, &vbo_);
  f.BindVertexArray(vao_);
  f.BindBuffer(GL_ARRAY_BUFFER, vbo_);
  f.EnableVertexAttribArray(0);
  f.VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(game::Vertex), nullptr);
  f.EnableVertexAttribArray(1);
  f.VertexAttribIPointer(1, 4, GL_UNSIGNED_BYTE, sizeof(game::Vertex),
                         reinterpret_cast<const void*>(offsetof(game::Vertex, color)));
  f.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  f.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
}

Renderer::~Renderer() {
  if (!f.DeleteProgram || !scene_program_) return;
  resize(0, 0);
  f.DeleteProgram(scene_program_);
  f.DeleteProgram(screen_program_);
  const unsigned textures[] = {screen_tex_, palette_tex_, pattern_tex_, menu_tex_}, vaos[] = {vao_, empty_vao_};
  f.DeleteTextures(4, textures);
  f.DeleteVertexArrays(2, vaos);
  f.DeleteBuffers(1, &vbo_);
}

void Renderer::resize(int w, int h) {
  if (w == w_ && h == h_) return;
  w_ = w;
  h_ = h;
  for (Target* t : {&multisampled_, &resolved_}) {
    if (t->fbo) f.DeleteFramebuffers(1, &t->fbo);
    if (t->color) f.DeleteRenderbuffers(1, &t->color);
    if (t->stencil) f.DeleteRenderbuffers(1, &t->stencil);
    *t = Target{};
    if (!w || !h) continue;
    f.GenFramebuffers(1, &t->fbo);
    f.GenRenderbuffers(1, &t->color);
    const int samples = t == &multisampled_ && samples_ > 1 ? samples_ : 0;
    f.BindRenderbuffer(GL_RENDERBUFFER, t->color);
    f.RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, w, h);
    f.BindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    f.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t->color);
    if (t == &multisampled_) {
      f.GenRenderbuffers(1, &t->stencil);
      f.BindRenderbuffer(GL_RENDERBUFFER, t->stencil);
      f.RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, w, h);
      f.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t->stencil);
    }
    if (f.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) error_ = "incomplete framebuffer";
  }
}

void Renderer::render(const amiga::Machine& machine, const game::SceneCapture& capture, int w, int h, bool replace_view) {
  using namespace game;
  resize(w, h);
  f.Viewport(0, 0, w, h);
  f.Disable(GL_SCISSOR_TEST);
  f.Disable(GL_BLEND);

  // The scene in the buffer that was on display, if there was one.
  const auto& lines = machine.lines();
  const amiga::LineInfo& first = lines[VIEW_TOP];
  const Scene* scene = nullptr;
  if (replace_view && first.planes == 4) scene = capture.scene(first.plane0 - uint32_t(VIEW_TOP * ROW_BYTES));

  pixels_ = machine.framebuffer();
  for (int y = 0; y < amiga::FB_H; ++y) {
    uint32_t* row = &pixels_[size_t(y) * amiga::FB_W];
    const amiga::LineInfo& line = lines[size_t(y)];
    const bool in_view = scene && y >= VIEW_TOP && y < VIEW_TOP + VIEW_H && line.planes == 4 &&
                         line.plane0 == scene->buffer + uint32_t(y * ROW_BYTES);
    const uint8_t* mask = in_view ? &scene->overlay[size_t(y * ROW_BYTES)] : nullptr;
    for (int x = 0; x < amiga::FB_W; ++x)
      if (!mask || (mask[x >> 4] & (0x80 >> ((x >> 1) & 7)))) row[x] |= 0xFF000000;
  }
  f.ActiveTexture(GL_TEXTURE0);
  f.BindTexture(GL_TEXTURE_2D, screen_tex_);
  f.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, amiga::FB_W, amiga::FB_H, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels_.data());

  f.BindFramebuffer(GL_FRAMEBUFFER, multisampled_.fbo);
  f.ClearColor(0, 0, 0, 1);
  f.Clear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  if (scene) {
    std::vector<uint32_t> palette(size_t(32 * amiga::FB_H));
    for (size_t y = 0; y < size_t(amiga::FB_H); ++y)
      for (size_t i = 0; i < 32; ++i) palette[y * 32 + i] = rgb(lines[y].palette[i]);
    f.ActiveTexture(GL_TEXTURE1);
    f.BindTexture(GL_TEXTURE_2D, palette_tex_);
    f.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 32, amiga::FB_H, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, palette.data());

    f.ActiveTexture(GL_TEXTURE2);
    f.BindTexture(GL_TEXTURE_2D, pattern_tex_);
    std::vector<uint8_t> patterns(size_t(VIEW_W * VIEW_H * PATTERNS));
    for (size_t i = 0; i < size_t(PATTERNS); ++i)
      if (scene->pattern_used[i])
        std::copy(scene->pattern[i].begin(), scene->pattern[i].end(), patterns.begin() + std::ptrdiff_t(i * VIEW_W * VIEW_H));
    f.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, VIEW_W, VIEW_H * PATTERNS, 0, GL_RED, GL_UNSIGNED_BYTE, patterns.data());

    // OpenGL counts from the bottom; round outwards, the screen covers the rest.
    const int bottom = h * (amiga::FB_H - VIEW_TOP - VIEW_H) / amiga::FB_H;
    const int top = (h * (amiga::FB_H - VIEW_TOP) + amiga::FB_H - 1) / amiga::FB_H;
    f.Enable(GL_SCISSOR_TEST);
    f.Scissor(0, bottom, w, top - bottom);
    f.Enable(GL_BLEND);
    f.UseProgram(scene_program_);
    f.BindVertexArray(vao_);
    f.BindBuffer(GL_ARRAY_BUFFER, vbo_);
    f.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(scene->triangles.size() * sizeof(Vertex)), scene->triangles.data(), GL_STREAM_DRAW);
    // Overlapping puffs of smoke do not add up: the original's dither patterns
    // fall on the same pixels. Each run of them touches a pixel only once.
    const auto& v = scene->triangles;
    f.StencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    int run = 0;
    for (size_t i = 0, end; i < v.size(); i = end) {
      const bool translucent = v[i].alpha < 255;
      for (end = i + 1; end < v.size() && (v[end].alpha < 255) == translucent;) ++end;
      if (translucent) {
        run = run % 255 + 1;
        f.Enable(GL_STENCIL_TEST);
        f.StencilFunc(GL_NOTEQUAL, run, 0xFF);
      }
      f.DrawArrays(GL_TRIANGLES, GLint(i), GLsizei(end - i));
      if (translucent) f.Disable(GL_STENCIL_TEST);
    }
    f.Disable(GL_SCISSOR_TEST);
  }
  f.BindFramebuffer(GL_READ_FRAMEBUFFER, multisampled_.fbo);
  f.BindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved_.fbo);
  f.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);

  f.BindFramebuffer(GL_FRAMEBUFFER, resolved_.fbo);
  f.Enable(GL_BLEND);
  f.UseProgram(screen_program_);
  f.BindVertexArray(empty_vao_);
  f.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  if (menu_) {
    f.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    f.ActiveTexture(GL_TEXTURE0);
    f.BindTexture(GL_TEXTURE_2D, menu_tex_);
    f.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    f.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  }
}

void Renderer::set_menu(const uint32_t* pixels, int w, int h) {
  menu_ = pixels != nullptr;
  if (!menu_) return;
  f.ActiveTexture(GL_TEXTURE0);
  f.BindTexture(GL_TEXTURE_2D, menu_tex_);
  f.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
}

void Renderer::draw(const amiga::Machine& machine, const game::SceneCapture& capture, int w, int h, bool replace_view) {
  if (w < 4 || h < 3) return;
  const int pw = std::min(w, h * 4 / 3), ph = std::min(h, w * 3 / 4);
  render(machine, capture, pw, ph, replace_view);
  f.BindFramebuffer(GL_READ_FRAMEBUFFER, resolved_.fbo);
  f.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  f.ClearColor(0, 0, 0, 1);
  f.Clear(GL_COLOR_BUFFER_BIT);
  const int x = (w - pw) / 2, y = (h - ph) / 2;
  f.BlitFramebuffer(0, 0, pw, ph, x, y, x + pw, y + ph, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

std::vector<uint32_t> Renderer::picture(const amiga::Machine& machine, const game::SceneCapture& capture, int w, int h) {
  render(machine, capture, w, h, true);
  std::vector<uint32_t> flipped(size_t(w) * size_t(h)), out(flipped.size());
  f.BindFramebuffer(GL_FRAMEBUFFER, resolved_.fbo);
  f.ReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, flipped.data());
  for (int y = 0; y < h; ++y)
    std::copy_n(flipped.begin() + std::ptrdiff_t(h - 1 - y) * w, w, out.begin() + std::ptrdiff_t(y) * w);
  return out;
}

}  // namespace gl
