// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gl/renderer.hpp"

#include "game/car_model.hpp"

#include <SDL3/SDL.h>
#ifdef INDY89_GLES
// ES 3.0, not the desktop headers: WebGL 2 and the R36S. ES 2.0's header
// lacks texture arrays, integer attributes and the sized formats used below.
#include <GLES3/gl3.h>
#else
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>
#endif

#include <algorithm>
#include <cstddef>
#include <iterator>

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
  X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) X(PFNGLGENBUFFERSPROC, GenBuffers) \
  X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) \
  X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog) \
  X(PFNGLGETPROGRAMIVPROC, GetProgramiv) X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) \
  X(PFNGLGETSHADERIVPROC, GetShaderiv) X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
  X(PFNGLLINKPROGRAMPROC, LinkProgram) X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, RenderbufferStorageMultisample) \
  X(PFNGLSHADERSOURCEPROC, ShaderSource) X(PFNGLUNIFORM1IPROC, Uniform1i) \
  X(PFNGLUNIFORM1FPROC, Uniform1f) X(PFNGLUNIFORM2FPROC, Uniform2f) X(PFNGLUNIFORM2UIPROC, Uniform2ui) X(PFNGLUNIFORMMATRIX3FVPROC, UniformMatrix3fv) X(PFNGLUNIFORM3FPROC, Uniform3f) X(PFNGLUNIFORM4FPROC, Uniform4f) \
  X(PFNGLTEXIMAGE3DPROC, TexImage3D) X(PFNGLGENERATEMIPMAPPROC, GenerateMipmap) X(PFNGLUSEPROGRAMPROC, UseProgram) \
  X(PFNGLVERTEXATTRIBIPOINTERPROC, VertexAttribIPointer) X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer)
#define GL_FUNCTIONS_1(X) \
  X(BindTexture) X(BlendFunc) X(Clear) X(ClearColor) X(GetFloatv) X(GetError) X(TexParameterf) X(ColorMask) X(DepthFunc) X(DepthMask) X(DeleteTextures) X(Disable) X(DrawArrays) X(Enable) \
  X(GenTextures) X(GetIntegerv) X(PixelStorei) X(ReadPixels) X(Scissor) X(StencilFunc) X(StencilOp) X(TexImage2D) X(TexParameteri) X(Viewport)

struct Functions {
#define X(type, name) type name = nullptr;
  GL_FUNCTIONS(X)
#undef X
#define X(name) decltype(&::gl##name) name = nullptr;
  GL_FUNCTIONS_1(X)
#undef X
  // Desktop GL takes a double. ES only has glClearDepthf.
#ifdef INDY89_GLES
  void (*ClearDepthf)(float) = nullptr;
#else
  void (*ClearDepth)(double) = nullptr;
#endif
  void clear_depth(float z) const {
#ifdef INDY89_GLES
    ClearDepthf(z);
#else
    ClearDepth(z);
#endif
  }
  const char* load() {
#define X(type, name) \
    if (!(name = reinterpret_cast<type>(SDL_GL_GetProcAddress("gl" #name)))) return "gl" #name;
    GL_FUNCTIONS(X)
#undef X
#define X(name) \
    if (!(name = reinterpret_cast<decltype(name)>(SDL_GL_GetProcAddress("gl" #name)))) return "gl" #name;
    GL_FUNCTIONS_1(X)
#undef X
#ifdef INDY89_GLES
    if (!(ClearDepthf = reinterpret_cast<void (*)(float)>(SDL_GL_GetProcAddress("glClearDepthf")))) return "glClearDepthf";
#else
    if (!(ClearDepth = reinterpret_cast<void (*)(double)>(SDL_GL_GetProcAddress("glClearDepth")))) return "glClearDepth";
#endif
    return nullptr;
  }
} f;

// OpenGL ES 3.0 is this renderer's 3.3, with the version line and precision
// spelled out. ES 2.0 is not: the shaders use integer attributes, texture
// arrays, texelFetch and a fragment depth.
const char* glsl_header(bool fragment) {
#ifdef INDY89_GLES
  return fragment
             ? "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\nprecision highp sampler2DArray;\n"
             : "#version 300 es\nprecision highp float;\nprecision highp int;\n";
#else
  (void)fragment;
  return "#version 330 core\n";
#endif
}

// Reversed depth (1 at the near plane, 0 at infinity) in floating point keeps
// its precision over the whole track.
const char* const SCENE_VERTEX = R"(layout(location = 0) in vec4 at;
layout(location = 1) in vec4 other;  // w: side of a line
layout(location = 2) in vec4 extra;  // u, v, layer, range
layout(location = 3) in uvec4 style;  // color, alpha, surface, shade
layout(location = 4) in uvec4 kind;   // kind, pattern, crowd, unused
layout(location = 5) in vec3 face_normal;
layout(location = 6) in vec3 smooth_normal;
uniform int lighting;       // 0 = off, 1 = flat, 2 = smooth
uniform vec3 eye, right, up, forward;
uniform vec4 edges;  // tangents: left, right, bottom, top
uniform float pixel, device_pixel, nearest;
uniform mat3 car_axes;      // of the car drawn now
uniform vec3 car_origin;
uniform uvec2 car_color;
uniform bool car_shadow;
out vec3 v_view;
out vec3 v_normal;          // in the world, or 0
flat out vec3 v_face;
out vec2 v_uv;
flat out uvec4 v_style;
flat out uint v_pattern;
flat out uint v_crowd;
flat out float v_shade;
out float v_uncovered;
flat out vec2 v_extra;

vec3 view(vec3 p, float w) {
  if (w == 0.0) p = normalize(p) * 1e5; else p -= eye;
  return vec3(dot(p, right), dot(p, up), dot(p, forward));
}

void main() {
  vec4 position = at;
  uint color = style.x;
  v_shade = float(style.w) / 255.0;
  v_face = lighting == 0 ? vec3(0.0) : face_normal;
  v_normal = lighting == 2 ? smooth_normal : v_face;
  if (kind.x == 3u) {
    v_face = car_axes * v_face;
    v_normal = car_axes * v_normal;
    position.xyz = car_origin + car_axes * at.xyz;
    if (color >= 16u) color = color == 16u ? car_color.x : car_color.y;
    if (car_shadow) v_shade = 0.0;
  }
  vec3 p = view(position.xyz, at.w);
  float layer = extra.z;
  bool visible = true;
  v_uncovered = 0.0;
  if (kind.x == 1u) {
    vec3 q = view(other.xyz, at.w);
    if (p.z < nearest && q.z < nearest) visible = false;
    else if (p.z < nearest) p = mix(p, q, (nearest - p.z) / (q.z - p.z));
    else if (q.z < nearest) q = mix(q, p, (nearest - q.z) / (p.z - q.z));
    vec2 a = p.xy / p.z, b = q.xy / q.z, d = b - a;
    d = dot(d, d) > 1e-12 ? normalize(d) : vec2(1.0, 0.0);
    // Thinner than a pixel of the output: a pixel wide, but transparent.
    float half_width = at.w == 0.0 ? extra.x * pixel : extra.x / p.z, least = device_pixel * 0.5;
    // Keep coverage linear on screen by multiplying by clip W here and
    // its reciprocal below. With noperspective even solid triangles can
    // lose coverage when clipped at the viewport on Mesa.
    v_uncovered = (1.0 - min(half_width / least, 1.0)) * p.z;
    a += vec2(-d.y, d.x) * other.w * max(half_width, least);
    p.xy = a * p.z;
    layer += 50.0;
  } else if (kind.x == 2u) {
    p.xy += other.xy;
  }
  v_view = p;
  v_uv = extra.xy;
  v_style = uvec4(color, style.yzw);
  v_pattern = kind.y;
  v_crowd = kind.z;
  v_extra = vec2(layer, extra.w);
  vec2 t = vec2(2.0 * p.x - (edges.x + edges.y) * p.z, 2.0 * p.y - (edges.z + edges.w) * p.z) / vec2(edges.y - edges.x, edges.w - edges.z);
  gl_Position = visible ? vec4(t, p.z - 2.0 * nearest, p.z) : vec4(0.0, 0.0, -2.0, 1.0);
})";

const char* const SCENE_FRAGMENT = R"(in vec3 v_view;
in vec3 v_normal;
flat in vec3 v_face;
in vec2 v_uv;
flat in uvec4 v_style;
flat in uint v_pattern;
flat in uint v_crowd;
uniform int session;        // 0 practice, 1 qualifying, 2 race
flat in float v_shade;
in float v_uncovered;
flat in vec2 v_extra;
uniform sampler2D palette;      // a row per screen line: the copper can change it
uniform sampler2DArray crowd;
uniform vec2 rows;              // screen lines per pixel, first; or 0 and a fixed one
uniform vec3 zenith;            // the world's up direction in the view
uniform float eye_height;
uniform vec4 haze;              // color, amount far away
uniform float haze_distance;
uniform vec3 light;             // direction to the sun
uniform sampler2D screen, mirrors;  // the game's picture, and what is behind the driver
uniform bool sharp_mirrors;
uniform float sun;              // its strength, relative to the light from everywhere
uniform vec3 right, up, forward;
out vec4 color;

// Transparent texels still contain the original road. Premultiply before
// filtering so none of it bleeds through the edge of the instrument panel.
vec4 texel(ivec2 p) {
  vec4 c = texelFetch(screen, clamp(p, ivec2(0), textureSize(screen, 0) - 1), 0);
  return vec4(c.rgb * c.a, c.a);
}

// Sharp pixels with soft edges, see PANEL_FRAGMENT.
vec4 pixels(vec2 at, vec2 width) {
  vec2 corner = floor(at + 0.5), f = clamp((at - corner) / width + 0.5, 0.0, 1.0);
  ivec2 p = ivec2(corner);
  return mix(mix(texel(p - 1), texel(p + ivec2(0, -1)), f.x), mix(texel(p + ivec2(-1, 0)), texel(p), f.x), f.y);
}

void main() {
  vec2 scale = vec2(float(textureSize(screen, 0).x) / 320.0, 1.0);
  vec2 texel = v_uv * scale, texel_width = clamp(fwidth(texel), 1e-4, 1.0);
  if (v_style.z >= 5u) {
    gl_FragDepth = min(gl_FragCoord.w * (1.0 + v_extra.x * 2e-6), 1.0);
    vec4 p = pixels(texel, texel_width);
    if (v_style.z == 6u && sharp_mirrors) {
      // The left half of the texture is the left mirror; it is upside down.
      float x = v_uv.x < 160.0 ? v_uv.x / 80.0 : (v_uv.x - 240.0) / 80.0;
      p = vec4(texture(mirrors, vec2(x, (165.0 - v_uv.y) / 15.0)).rgb, 1.0);
    }
    if (p.a < 0.5) discard;
    color = vec4(p.rgb / p.a, 1.0);
    return;
  }
  int row = clamp(int(rows.y - gl_FragCoord.y * rows.x), 24, 147);  // the 3D view's, also around it
  vec3 c = texelFetch(palette, ivec2(int(v_style.x), row), 0).rgb;
  float alpha = float(v_style.y) / 255.0 * (1.0 - v_uncovered * gl_FragCoord.w);
  float far = length(v_view), rise = dot(v_view, zenith) / far;
  uint surface = v_style.z;
  float mist = 1.0 - exp(-far / haze_distance);
  if (surface == 1u) {
    // Practice leaves every stand plain. Qualifying keeps the nearer pattern.
    if (int(v_crowd) <= session) c = texture(crowd, vec3(v_uv, float(v_pattern))).rgb;
  } else if (surface == 2u) mist = 1.0 - exp(-max(eye_height, 1.0) / max(-rise, 1e-6) / haze_distance);
  else if (far > 5e4) mist = exp(-max(rise, 0.0) * 9.0);  // sky and clouds
  else if (surface == 4u && dot(v_uv, v_uv) > 1.0) discard;
  if (v_extra.y > 0.0) alpha *= smoothstep(v_extra.y, v_extra.y * 0.7, far);
  if (alpha <= 0.0) discard;
  c *= v_shade;
  if (dot(v_face, v_face) > 0.0) {
    // Seen from behind it is the other side of the wall. The sides away from
    // the sun still get light from the sky. What lies flat keeps its color.
    vec3 n = normalize(v_normal);
    if (dot(v_face, right * v_view.x + up * v_view.y + forward * v_view.z) > 0.0) n = -n;
    c *= (1.0 + dot(n, light) * sun) / (1.0 + light.z * sun);
  }
  color = vec4(mix(c, haze.rgb, mist * haze.a), alpha);
  gl_FragDepth = min(gl_FragCoord.w * (1.0 + v_extra.x * 2e-6), 1.0);
})";

// The emulated screen on top; its alpha is 0 where the scene shows.
const char* const SCREEN_VERTEX = R"(out vec2 uv;
void main() {
  uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
})";

// The same in front of a headset's eye.
const char* const PANEL_VERTEX = R"(uniform vec3 eye, right, up, forward;
uniform vec4 edges;   // tangents: left, right, bottom, top
uniform vec4 panel;   // left, right, top, bottom, in meters
uniform float panel_distance;  // `distance` is a built-in; Mali will not redeclare it
uniform vec4 part;    // of the texture: left, top, right, bottom
out vec2 uv;
void main() {
  vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  uv = mix(part.xy, part.zw, corner);
  vec3 a = vec3(mix(panel.xz, panel.yw, corner), panel_distance) - eye;
  vec3 p = vec3(dot(a, right), dot(a, up), dot(a, forward));
  vec2 t = vec2(2.0 * p.x - (edges.x + edges.y) * p.z, 2.0 * p.y - (edges.z + edges.w) * p.z) / vec2(edges.y - edges.x, edges.w - edges.z);
  gl_Position = vec4(t, 0.0, p.z);
})";

const char* const SCREEN_FRAGMENT = R"(in vec2 uv;
uniform sampler2D screen;
out vec4 color;
void main() { color = texture(screen, uv); })";

// Sharp pixels whose edges are as soft as a pixel of the output, so that they
// do not flicker when the head moves. Writes premultiplied colors.
const char* const PANEL_FRAGMENT = R"(in vec2 uv;
uniform sampler2D screen;
uniform bool premultiplied;
uniform bool picture;  // no pixels to be seen: just filter it
out vec4 color;
vec4 texel(ivec2 p) {
  vec4 c = texelFetch(screen, clamp(p, ivec2(0), textureSize(screen, 0) - 1), 0);
  return premultiplied ? c : vec4(c.rgb * c.a, c.a);
}
void main() {
  if (picture) { color = vec4(texture(screen, uv).rgb, 1.0); return; }
  vec2 at = uv * vec2(textureSize(screen, 0)), width = clamp(fwidth(at), 1e-4, 1.0);
  vec2 corner = floor(at + 0.5);
  vec2 f = clamp((at - corner) / width + 0.5, 0.0, 1.0);
  ivec2 p = ivec2(corner);
  color = mix(mix(texel(p - 1), texel(p + ivec2(0, -1)), f.x), mix(texel(p + ivec2(-1, 0)), texel(p), f.x), f.y);
})";

unsigned texture(GLenum kind = GL_TEXTURE_2D) {
  unsigned t = 0;
  f.GenTextures(1, &t);
  f.BindTexture(kind, t);
  f.TexParameteri(kind, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  f.TexParameteri(kind, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  f.TexParameteri(kind, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  f.TexParameteri(kind, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return t;
}

uint32_t rgb(uint16_t c) {
  return uint32_t((c >> 8) & 15) * 17 << 16 | uint32_t((c >> 4) & 15) * 17 << 8 | uint32_t(c & 15) * 17;
}

// Pictures are kept as 0xAARRGGBB. Desktop GL uploads that with BGRA; ES and
// WebGL only take RGBA bytes, so the red and blue bytes are exchanged.
void upload_rgba(int w, int h, const uint32_t* pixels) {
#ifdef INDY89_GLES
  std::vector<uint32_t> rgba;
  const void* data = nullptr;
  if (pixels) {
    rgba.assign(pixels, pixels + size_t(w) * size_t(h));
    for (uint32_t& c : rgba) c = (c & 0xFF00FF00u) | ((c & 0x00FF0000u) >> 16) | ((c & 0x000000FFu) << 16);
    data = rgba.data();
  }
  f.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
#else
  f.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
#endif
}

void upload_rgba_layers(int w, int h, int layers, const uint32_t* pixels) {
#ifdef INDY89_GLES
  std::vector<uint32_t> rgba(pixels, pixels + size_t(w) * size_t(h) * size_t(layers));
  for (uint32_t& c : rgba) c = (c & 0xFF00FF00u) | ((c & 0x00FF0000u) >> 16) | ((c & 0x000000FFu) << 16);
  f.TexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, w, h, layers, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
#else
  f.TexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, w, h, layers, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
#endif
}

}  // namespace

unsigned Renderer::program(const char* vertex, const char* fragment) {
  unsigned p = f.CreateProgram();
  char text[4096];
  int good = 0;
  const std::string vertex_source = std::string(glsl_header(false)) + vertex;
  const std::string fragment_source = std::string(glsl_header(true)) + fragment;
  const char* sources[] = {vertex_source.c_str(), fragment_source.c_str()};
  const GLenum types[] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
  for (int i = 0; i < 2; ++i) {
    unsigned s = f.CreateShader(types[i]);
    f.ShaderSource(s, 1, &sources[i], nullptr);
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
  panel_program_ = program(PANEL_VERTEX, PANEL_FRAGMENT);
  if (!ok()) return;
  f.UseProgram(scene_program_);
  f.Uniform1i(f.GetUniformLocation(scene_program_, "palette"), 1);
  f.Uniform1i(f.GetUniformLocation(scene_program_, "crowd"), 2);
  f.Uniform1i(f.GetUniformLocation(scene_program_, "screen"), 0);
  f.Uniform1i(f.GetUniformLocation(scene_program_, "mirrors"), 3);
  f.UseProgram(screen_program_);
  f.Uniform1i(f.GetUniformLocation(screen_program_, "screen"), 0);
  f.UseProgram(panel_program_);
  f.Uniform1i(f.GetUniformLocation(panel_program_, "screen"), 0);

  screen_tex_ = texture();
  palette_tex_ = texture();
  menu_tex_ = texture();
  for (unsigned& t : side_tex_) t = texture();
  crowd_tex_ = texture(GL_TEXTURE_2D_ARRAY);
  f.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  f.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
  f.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
  // The stands are seen at flat angles. Slightly too sharp, to look like people.
  float anisotropy = 0;
  f.GetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY */, &anisotropy);
  f.GetError();  // not supported
  if (anisotropy > 1) f.TexParameterf(GL_TEXTURE_2D_ARRAY, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY */, std::min(anisotropy, 16.0f));
  f.GetError();
#ifndef INDY89_GLES
  // Not in OpenGL ES. A little sharper than the mip chain on desktop.
  f.TexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_LOD_BIAS, -0.8f);
#endif
  f.GenVertexArrays(1, &empty_vao_);
  world_ = buffer();
  moving_ = buffer();
  car_ = buffer();
  const game::Mesh car = game::car_mesh();
  car_range_ = {0, int(car.vertices.size())};
  f.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(car.vertices.size() * sizeof(game::Vertex)), car.vertices.data(), GL_STATIC_DRAW);
  own_ = buffer();
  const game::OwnCar own = game::own_car();
  std::vector<game::Vertex> parts;
  auto add = [&parts](const game::Mesh& m) {
    const Range r{int(parts.size()), int(m.vertices.size())};
    parts.insert(parts.end(), m.vertices.begin(), m.vertices.end());
    return r;
  };
  own_body_ = add(own.body);
  for (int i = 0; i < 2; ++i) own_wheel_[i] = add(own.wheel[i]);
  for (int i = 0; i < 2; ++i) own_mirror_[i] = add(own.mirror[i]);
  f.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(parts.size() * sizeof(game::Vertex)), parts.data(), GL_STATIC_DRAW);
  f.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  f.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
}

Renderer::Buffer Renderer::buffer() {
  using game::Vertex;
  Buffer b;
  f.GenVertexArrays(1, &b.vao);
  f.GenBuffers(1, &b.vbo);
  f.BindVertexArray(b.vao);
  f.BindBuffer(GL_ARRAY_BUFFER, b.vbo);
  auto offset = [](size_t n) { return reinterpret_cast<const void*>(n); };
  for (unsigned i = 0; i < 7; ++i) f.EnableVertexAttribArray(i);
  f.VertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), offset(offsetof(Vertex, at)));
  f.VertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), offset(offsetof(Vertex, other)));
  f.VertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), offset(offsetof(Vertex, u)));
  f.VertexAttribIPointer(3, 4, GL_UNSIGNED_BYTE, sizeof(Vertex), offset(offsetof(Vertex, style)));
  f.VertexAttribIPointer(4, 4, GL_UNSIGNED_BYTE, sizeof(Vertex), offset(offsetof(Vertex, kind)));
  f.VertexAttribPointer(5, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), offset(offsetof(Vertex, normal)));
  f.VertexAttribPointer(6, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), offset(offsetof(Vertex, smooth)));
  return b;
}

Renderer::~Renderer() {
  if (!f.DeleteProgram || !scene_program_) return;
  resize(0, 0);
  resize_mirrors(0, 0);
  f.DeleteProgram(scene_program_);
  f.DeleteProgram(screen_program_);
  f.DeleteProgram(panel_program_);
  const unsigned textures[] = {screen_tex_, palette_tex_, crowd_tex_, menu_tex_};
  const unsigned vaos[] = {empty_vao_, world_.vao, moving_.vao, car_.vao, own_.vao}, vbos[] = {world_.vbo, moving_.vbo, car_.vbo, own_.vbo};
  f.DeleteTextures(4, textures);
  f.DeleteTextures(2, side_tex_);
  f.DeleteVertexArrays(5, vaos);
  f.DeleteBuffers(4, vbos);
}

void Renderer::resize_mirrors(int w, int h) {
  if (w == mirrors_w_ && h == mirrors_h_) return;
  mirrors_w_ = w;
  mirrors_h_ = h;
  std::swap(multisampled_, mirrors_multisampled_);
  std::swap(resolved_, mirrors_resolved_);
  const int main_w = w_, main_h = h_;
  w_ = h_ = -1;
  resize(w, h);
  w_ = main_w;
  h_ = main_h;
  std::swap(multisampled_, mirrors_multisampled_);
  std::swap(resolved_, mirrors_resolved_);
  if (mirrors_tex_) f.DeleteTextures(1, &mirrors_tex_);
  mirrors_tex_ = 0;
  if (!w || !h) return;
  f.ActiveTexture(GL_TEXTURE0);
  mirrors_tex_ = texture();
  f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  upload_rgba(w, h, nullptr);
  f.BindFramebuffer(GL_FRAMEBUFFER, mirrors_resolved_.fbo);
  f.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mirrors_tex_, 0);
}

void Renderer::resize(int w, int h) {
  if (w == w_ && h == h_) return;
  w_ = w;
  h_ = h;
  for (Target* t : {&multisampled_, &resolved_}) {
    if (t->fbo) f.DeleteFramebuffers(1, &t->fbo);
    if (t->color) f.DeleteRenderbuffers(1, &t->color);
    if (t->depth) f.DeleteRenderbuffers(1, &t->depth);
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
      f.GenRenderbuffers(1, &t->depth);
      f.BindRenderbuffer(GL_RENDERBUFFER, t->depth);
      f.RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH32F_STENCIL8, w, h);
      f.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t->depth);
    }
    if (f.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) error_ = "incomplete framebuffer";
  }
}

// ---- scene ----------------------------------------------------------------

void Renderer::upload_world(const game::SceneCapture& capture) {
  if (capture.world_serial() == world_serial_) return;
  world_serial_ = capture.world_serial();
  const game::World& w = *capture.world();
  std::vector<game::Vertex> all;
  auto add = [&all](const game::Mesh& m) {
    const Range r{int(all.size()), int(m.vertices.size())};
    all.insert(all.end(), m.vertices.begin(), m.vertices.end());
    return r;
  };
  sky_ = add(w.sky);
  ground_ = add(w.ground);
  banking_ = add(w.banking);
  markings_ = add(w.markings);
  solid_ = add(w.solid);
  lines_ = add(w.lines);
  trees_ = add(w.trees);
  f.BindBuffer(GL_ARRAY_BUFFER, world_.vbo);
  f.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(all.size() * sizeof(game::Vertex)), all.data(), GL_STATIC_DRAW);
  crowd_palette_.clear();
}

void Renderer::upload_palette(const amiga::Machine& machine, const game::World& world) {
  const auto& lines = machine.lines();
  std::vector<uint32_t> palette(size_t(32 * amiga::FB_H));
  for (size_t y = 0; y < size_t(amiga::FB_H); ++y)
    for (size_t i = 0; i < 32; ++i) palette[y * 32 + i] = rgb(lines[y].palette[i]);
  f.ActiveTexture(GL_TEXTURE1);
  f.BindTexture(GL_TEXTURE_2D, palette_tex_);
  upload_rgba(32, amiga::FB_H, palette.data());

  const auto middle = palette.begin() + (game::VIEW_TOP + game::VIEW_H / 2) * 32;
  const std::vector<uint32_t> now(middle, middle + 16);
  sky_color_ = now[11];
  if (now == crowd_palette_) return;
  crowd_palette_ = now;
  std::vector<uint32_t> pixels;
  for (const auto& picture : world.crowd)
    for (uint8_t c : picture) pixels.push_back(now[c]);
  f.ActiveTexture(GL_TEXTURE2);
  f.BindTexture(GL_TEXTURE_2D_ARRAY, crowd_tex_);
  upload_rgba_layers(game::CROWD_W, game::CROWD_H, game::CROWDS, pixels.data());
  f.GenerateMipmap(GL_TEXTURE_2D_ARRAY);
}

void Renderer::upload_moving(const game::Snapshot& snapshot) {
  const game::Moving m = game::build_moving(snapshot);
  cars_ = snapshot.cars;
  std::vector<game::Vertex> all;
  auto add = [&all](const game::Mesh& mesh) {
    const Range r{int(all.size()), int(mesh.vertices.size())};
    all.insert(all.end(), mesh.vertices.begin(), mesh.vertices.end());
    return r;
  };
  moving_solid_ = add(m.solid);
  smoke_ = add(m.smoke);
  f.BindBuffer(GL_ARRAY_BUFFER, moving_.vbo);
  f.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(all.size() * sizeof(game::Vertex)), all.data(), GL_STREAM_DRAW);
}

void Renderer::draw_scene(const View& v, Look look, int width, const View* seat) {
  f.UseProgram(scene_program_);
  auto at = [this](const char* name) { return f.GetUniformLocation(scene_program_, name); };
  auto vec = [&at](const char* name, game::Vec3 a) { f.Uniform3f(at(name), a.x, a.y, a.z); };
  vec("eye", v.eye);
  vec("right", v.right);
  vec("up", v.up);
  vec("forward", v.forward);
  f.Uniform4f(at("edges"), v.left, v.right_edge, v.bottom, v.top);
  f.Uniform1f(at("pixel"), v.pixel);
  f.Uniform1f(at("nearest"), v.nearest);
  f.Uniform1f(at("device_pixel"), (v.right_edge - v.left) / float(width));
  f.Uniform3f(at("zenith"), v.right.z, v.up.z, v.forward.z);
  f.Uniform1f(at("eye_height"), v.eye.z);
  // Bluish white like the sky near the horizon.
  auto channel = [this](int shift) { return 0.75f * float(sky_color_ >> shift & 0xFF) / 255 + 0.25f; };
  constexpr float AMOUNT[] = {0, 0.65f, 0.85f}, DISTANCE[] = {1, 12000, 5000};
  f.Uniform4f(at("haze"), channel(16), channel(8), channel(0), AMOUNT[look.haze]);
  f.Uniform1f(at("haze_distance"), DISTANCE[look.haze]);
  f.Uniform1i(at("session"), session_);

  vec("light", game::LIGHT);
  // White walls should stay white, more or less.
  const int lighting = at("lighting"), sun = at("sun");
  constexpr float SUN = 0.75f, SUN_ON_WALLS = 0.25f;

  f.Uniform1i(lighting, 0);
  f.Enable(GL_BLEND);
  f.Disable(GL_DEPTH_TEST);
  f.DepthFunc(GL_GREATER);
  auto draw = [](Range r) { if (r.count) f.DrawArrays(GL_TRIANGLES, r.first, r.count); };
  f.BindVertexArray(world_.vao);
  draw(sky_);
  draw(ground_);
  f.Enable(GL_DEPTH_TEST);
  f.Uniform1i(lighting, look.lighting);
  f.Uniform1f(sun, SUN);
  draw(banking_);
  f.Disable(GL_DEPTH_TEST);
  draw(markings_);
  const int axes = at("car_axes"), origin = at("car_origin"), color = at("car_color"), in_shadow = at("car_shadow");
  auto draw_car = [&](const game::Placement& p) {
    const float m[9] = {p.forward.x, p.forward.y, p.forward.z, p.right.x, p.right.y, p.right.z, p.up.x, p.up.y, p.up.z};
    f.UniformMatrix3fv(axes, 1, GL_FALSE, m);
    f.Uniform3f(origin, p.origin.x, p.origin.y, p.origin.z);
    draw(car_range_);
  };
  if (look.shadows) {
    f.BindVertexArray(car_.vao);
    f.Uniform1i(in_shadow, 1);
    for (const game::Car& c : cars_) draw_car(game::shadow(game::place(c)));
    if (seat) draw_car(game::shadow(own_place(*seat)));
    f.Uniform1i(in_shadow, 0);
  }
  f.BindVertexArray(moving_.vao);
  f.Enable(GL_DEPTH_TEST);
  draw(moving_solid_);
  f.BindVertexArray(car_.vao);
  for (const game::Car& c : cars_) {
    f.Uniform2ui(color, c.color[0], c.color[1]);
    draw_car(game::place(c));
  }
  f.BindVertexArray(world_.vao);
  f.Uniform1f(sun, SUN_ON_WALLS);
  draw(solid_);
  // Overlapping leaves and puffs of smoke do not add up, as in the original,
  // where the dither patterns fall on the same pixels.
  f.DepthMask(GL_FALSE);
  f.Uniform1i(lighting, 0);
  draw(lines_);
  f.Enable(GL_STENCIL_TEST);
  f.StencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
  f.StencilFunc(GL_NOTEQUAL, 1, 0xFF);
  draw(trees_);
  f.StencilFunc(GL_NOTEQUAL, 2, 0xFF);
  f.BindVertexArray(moving_.vao);
  draw(smoke_);
  f.Disable(GL_STENCIL_TEST);
  f.DepthMask(GL_TRUE);
  f.Disable(GL_DEPTH_TEST);
}

void Renderer::draw_own_car(const View& seat, Look look, bool aimed_mirrors) {
  f.UseProgram(scene_program_);
  auto at = [this](const char* name) { return f.GetUniformLocation(scene_program_, name); };
  auto put = [&](const game::Placement& p) {
    const float m[9] = {p.forward.x, p.forward.y, p.forward.z, p.right.x, p.right.y, p.right.z, p.up.x, p.up.y, p.up.z};
    f.UniformMatrix3fv(at("car_axes"), 1, GL_FALSE, m);
    f.Uniform3f(at("car_origin"), p.origin.x, p.origin.y, p.origin.z);
  };
  auto draw = [](Range r) { f.DrawArrays(GL_TRIANGLES, r.first, r.count); };
  f.ActiveTexture(GL_TEXTURE0);
  f.BindTexture(GL_TEXTURE_2D, screen_tex_);
  f.Uniform1i(at("sharp_mirrors"), in_mirrors_);
  if (in_mirrors_) {
    f.ActiveTexture(GL_TEXTURE3);
    f.BindTexture(GL_TEXTURE_2D, mirrors_tex_);
    f.ActiveTexture(GL_TEXTURE0);
  }
  f.Uniform1i(at("lighting"), look.lighting);
  f.Uniform1f(at("sun"), 0.75f);
  f.Uniform2ui(at("car_color"), own_color_[0], own_color_[1]);
  // Nothing of the world can be inside of the car.
  f.Clear(GL_DEPTH_BUFFER_BIT);
  f.Enable(GL_DEPTH_TEST);
  f.BindVertexArray(own_.vao);
  const game::Placement body = own_place(seat);
  put(body);
  draw(own_body_);
  const float c = std::cos(steering_), s = std::sin(steering_);
  for (int i = 0; i < 2; ++i) {
    const game::Vec3 hub = game::front_wheel(i);
    game::Placement w = body;
    w.origin = body.origin + body.forward * hub.x + body.right * hub.y + body.up * hub.z;
    w.forward = body.forward * c - body.right * s;
    w.right = body.right * c + body.forward * s;
    put(w);
    draw(own_wheel_[i]);
    put(mirror_place(body, i, aimed_mirrors));
    draw(own_mirror_[i]);
  }
  f.Disable(GL_DEPTH_TEST);
}

const game::Scene* displayed_scene(const amiga::Machine& machine, const game::SceneCapture& capture) {
  const amiga::LineInfo& first = machine.lines()[game::VIEW_TOP];
  return first.planes == 4 ? capture.scene(first.plane0 - uint32_t(game::VIEW_TOP * game::ROW_BYTES)) : nullptr;
}

// Above the picture of the cockpit there are the lap information and messages.
constexpr int HUD_LINES = 116;
// So much wider are the mirrors next to its picture.
constexpr int GLASS_BEYOND = 14;

// ---- picture --------------------------------------------------------------

bool Renderer::find_mirrors(const amiga::Machine& machine, const game::Scene& scene, int width) const {
  // Above the cars' heads the original has plain sky in both; messages or
  // another cockpit do not.
  for (int y = GLASS_TOP; y < GLASS_TOP + GLASS_H; ++y) {
    const amiga::LineInfo& line = machine.lines()[size_t(y)];
    if (line.planes != 4 || line.plane0 != scene.buffer + uint32_t(y * game::ROW_BYTES)) return false;
    if (y >= GLASS_TOP + 4) continue;
    const uint32_t sky = rgb(line.palette[11]);
    const uint32_t* row = &machine.framebuffer()[size_t(y) * amiga::FB_W];
    for (int x = 0; x < 2 * width; ++x)
      if ((row[x] & 0xFFFFFF) != sky || (row[amiga::FB_W - 1 - x] & 0xFFFFFF) != sky) return false;
  }
  return true;
}

void Renderer::prepare(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot, Look look) {
  using namespace game;
  const Scene* scene = snapshot && capture.world() ? displayed_scene(machine, capture) : nullptr;
  const auto& lines = machine.lines();
  in_car_ = scene && snapshot->cockpit && find_mirrors(machine, *scene, GLASS_W);
  cockpit_beside_ = in_car_ || (scene && snapshot->cockpit && find_mirrors(machine, *scene, GLASS_BEYOND));
  in_mirrors_ = in_car_ && look.mirrors;
  pixels_ = machine.framebuffer();
  for (int y = 0; y < amiga::FB_H; ++y) {
    uint32_t* row = &pixels_[size_t(y) * amiga::FB_W];
    const amiga::LineInfo& line = lines[size_t(y)];
    const bool in_view = scene && y >= VIEW_TOP && y < VIEW_TOP + VIEW_H && line.planes == 4 &&
                         line.plane0 == scene->buffer + uint32_t(y * ROW_BYTES);
    const uint8_t* mask = in_view ? &scene->overlay[size_t(y * ROW_BYTES)] : nullptr;
    for (int x = 0; x < amiga::FB_W; ++x)
      if (!mask || (mask[x >> 4] & (0x80 >> ((x >> 1) & 7)))) row[x] |= 0xFF000000;
    if (in_mirrors_ && y >= GLASS_TOP && y < GLASS_TOP + GLASS_H)
      for (int x = 0; x < 2 * GLASS_W; ++x) row[x] = row[amiga::FB_W - 1 - x] = 0;
  }
  f.ActiveTexture(GL_TEXTURE0);
  f.BindTexture(GL_TEXTURE_2D, screen_tex_);
  upload_rgba(amiga::FB_W, amiga::FB_H, pixels_.data());
  in_scene_ = scene != nullptr;
  mirrors_ready_ = false;
  if (!scene) return;
  camera_ = snapshot->camera;
  steering_ = snapshot->steering;
  session_ = snapshot->session;
  std::copy_n(snapshot->color, 2, own_color_);
  upload_world(capture);
  upload_palette(machine, *capture.world());
  upload_moving(*snapshot);
}

// The original's cockpit ends at the edge of its screen, in the middle of the
// wheels and mirrors. This continues them with the colors and patterns found
// there: the tire's tread, the mirror's outer end, the side of the body.
constexpr int SIDE_W = 80;

void Renderer::upload_sides() {
  constexpr int TIRE_TOP = 126, FRAME_TOP = GLASS_TOP - 2, FRAME_BOTTOM = GLASS_TOP + GLASS_H + 2;
  constexpr int BODY = 171;  // where the line on the body leaves the screen
  // As round as the other end, which is hidden behind the game's menu.
  constexpr int TIRE[] = {126, 126, 126, 126, 127, 127, 127, 127, 128, 128, 128, 128, 129,
                          129, 130, 130, 130, 131, 133, 133, 133, 135, 135, 136, 139, 143};
  std::vector<uint32_t> out(size_t(SIDE_W * amiga::FB_H));
  for (int side = 0; side < 2; ++side) {
    // x: pixels from the edge, to the inside.
    auto from = [&](int x, int y) {
      const int lores = side ? 319 - x : x;
      return pixels_[size_t(y * amiga::FB_W + lores * amiga::FB_W / 320)];
    };
    // Back and forth over the first `n` pixels at the edge.
    auto fold = [](int x, int n) { x %= 2 * n; return x < n ? x : 2 * n - 1 - x; };
    // The windscreen's edge is a bright line across the tire.
    auto tread = [&](int x, int y) {
      while (y > TIRE_TOP && (from(x, y) & 0xFF) >= 0xC0) --y;
      return from(x, y);
    };
    const uint32_t black = from(0, BODY + 4), blue = from(0, FRAME_TOP);
    for (int d = 0; d < SIDE_W; ++d) {
      // Bent like the edge of a round body, below the screen in the end.
      const int body = BODY + (d + 1) / 5 + d * d / 200;
      const int tire = d < int(std::size(TIRE)) ? TIRE[d] : amiga::FB_H;
      for (int y = TIRE_TOP; y < amiga::FB_H; ++y) {
        uint32_t c = 0;
        if (y >= tire) c = y < FRAME_TOP ? tread(fold(d, 10), y) : black;
        if (d <= GLASS_BEYOND + 1 && y >= FRAME_TOP && y < FRAME_BOTTOM) {
          const bool glass = y >= GLASS_TOP && y < GLASS_TOP + GLASS_H;
          c = d > GLASS_BEYOND ? blue : glass && d == GLASS_BEYOND ? black : from(glass ? d : 0, y);
        }
        if (y >= body) c = y < body + 5 ? from(0, BODY + y - body) : from(28 + fold(d, 14), y);  // next to the levers
        out[size_t(y * SIDE_W + (side ? d : SIDE_W - 1 - d))] = c;
      }
    }
    f.ActiveTexture(GL_TEXTURE0);
    f.BindTexture(GL_TEXTURE_2D, side_tex_[side]);
    upload_rgba(SIDE_W, amiga::FB_H, out.data());
  }
}

// Into the given part of the current framebuffer.
void Renderer::draw_mirror(const View& view, Look look, int x, int y, int w, int h, const View* seat) {
  f.UseProgram(scene_program_);
  f.Uniform2f(f.GetUniformLocation(scene_program_, "rows"), 0, float(game::VIEW_TOP + game::VIEW_H / 2));
  f.Viewport(x, y, w, h);
  f.Enable(GL_SCISSOR_TEST);
  f.Scissor(x, y, w, h);
  f.Clear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  draw_scene(view, look, w, seat);
  if (seat) draw_own_car(*seat, look, true);
  f.Disable(GL_SCISSOR_TEST);
}

void Renderer::begin_picture(int w, int h) {
  resize(w, h);
  f.Viewport(0, 0, w, h);
  f.Disable(GL_SCISSOR_TEST);
  f.Disable(GL_BLEND);
  f.BindFramebuffer(GL_FRAMEBUFFER, multisampled_.fbo);
  f.ClearColor(0, 0, 0, 1);
  f.clear_depth(0);
  f.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

void Renderer::resolve() {
  f.BindFramebuffer(GL_READ_FRAMEBUFFER, multisampled_.fbo);
  f.BindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved_.fbo);
  f.BlitFramebuffer(0, 0, w_, h_, 0, 0, w_, h_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  f.BindFramebuffer(GL_FRAMEBUFFER, resolved_.fbo);
  f.Enable(GL_BLEND);
  f.BindVertexArray(empty_vao_);
  f.ActiveTexture(GL_TEXTURE0);
}

void Renderer::render(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot, Look look,
                      const Window& window, int w, int h) {
  using namespace game;
  prepare(machine, capture, snapshot, look);
  // The original's picture is 4:3, in the middle. OpenGL counts from the bottom.
  const int bw = std::max(std::min(w, h * 4 / 3), 1), bh = std::max(std::min(h, w * 3 / 4), 1), bx = (w - bw) / 2, by = (h - bh) / 2;
  // Up to 143 degrees wide at the original field of view.
  const int sw = in_scene_ && window.wide ? std::min(w, 4 * bh) : bw, sx = (w - sw) / 2;
  const bool turned = window.yaw != 0 || window.pitch != 0, in_car = in_car_ && (window.car || turned);
  // Lines of the original's screen, rounded outwards.
  auto above = [&](int line) { return by + (bh * (amiga::FB_H - line) + amiga::FB_H - 1) / amiga::FB_H; };
  auto below = [&](int line) { return by + bh * (amiga::FB_H - line) / amiga::FB_H; };

  const View seat = eye_view(camera_, Eye{}, false);
  View view = seat;
  if (in_car) view = eye_view(camera_, turned_eye(window.yaw, window.pitch, 0, 0), false);
  const float scale = in_scene_ ? fov_scale(window.fov) : 1.f;
  const View screen = screen_view(camera_, scale);
  // 90 degrees keeps the original expression, so the picture does not move.
  view.left = scale == 1.f ? -float(sw) / float(bw) : -float(sw) / float(bw) * scale;
  view.right_edge = -view.left;
  view.top = screen.top;
  view.bottom = screen.bottom;
  view.pixel = screen.pixel;
  const bool sides = cockpit_beside_ && !in_car && sx < bx;  // next to the picture of the cockpit
  if (in_car) prepare_mirrors(view, seat, look, window.real_mirrors);

  begin_picture(w, h);
  if (in_scene_) {
    f.Viewport(sx, by, sw, bh);
    f.Enable(GL_SCISSOR_TEST);
    f.Scissor(sx, by, sw, bh);
    f.UseProgram(scene_program_);
    const float lines = float(amiga::FB_H) / float(bh);
    f.Uniform2f(f.GetUniformLocation(scene_program_, "rows"), lines, float(amiga::FB_H) + float(by) * lines);
    draw_scene(view, look, sw, in_car ? &seat : nullptr);
    if (in_car) draw_own_car(seat, look, window.real_mirrors);
    f.Disable(GL_SCISSOR_TEST);
  }
  if (in_mirrors_ && !in_car) {
    const int gw = (bw * GLASS_W + 319) / 320, low = below(GLASS_TOP + GLASS_H), high = above(GLASS_TOP);
    const int wider = sides ? GLASS_BEYOND : 0, more = bw * wider / 320;
    draw_mirror(mirror_view(camera_, false, wider), look, bx - more, low, gw + more, high - low);
    draw_mirror(mirror_view(camera_, true, wider), look, bx + bw - gw, low, gw + more, high - low);
  }
  resolve();
  f.Enable(GL_SCISSOR_TEST);
  if (sx < bx) {
    // The bar with the lap information goes on to both sides.
    const uint32_t c = pixels_[0];
    f.ClearColor(float(c >> 16 & 0xFF) / 255, float(c >> 8 & 0xFF) / 255, float(c & 0xFF) / 255, 1);
    f.Scissor(sx, below(VIEW_TOP), sw, by + bh - below(VIEW_TOP));
    f.Clear(GL_COLOR_BUFFER_BIT);
  }
  if (sides) {
    upload_sides();
    const int width = bw * SIDE_W / 320;
    f.UseProgram(screen_program_);
    f.Scissor(sx, by, sw, bh);
    for (int i = 0; i < 2; ++i) {
      f.Viewport(i ? bx + bw : bx - width, by, width, bh);
      f.BindTexture(GL_TEXTURE_2D, side_tex_[i]);
      f.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
  }
  f.Viewport(bx, by, bw, bh);
  // With the car in 3D only what is above the picture of the cockpit.
  const int bottom = in_car ? below(HUD_LINES) : by;
  f.Scissor(bx, bottom, bw, by + bh - bottom);
  f.UseProgram(screen_program_);
  f.BindTexture(GL_TEXTURE_2D, screen_tex_);
  f.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  f.Disable(GL_SCISSOR_TEST);
  if (menu_) {
    f.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    f.BindTexture(GL_TEXTURE_2D, menu_tex_);
    f.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    f.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  }
}

// ---- headset --------------------------------------------------------------

void Renderer::draw_mirrors(const std::array<View, 2>& views, Look look, const View* seat) {
  constexpr int GW = 640, GH = 288;
  resize_mirrors(2 * GW, GH);
  f.BindFramebuffer(GL_FRAMEBUFFER, mirrors_multisampled_.fbo);
  f.Disable(GL_SCISSOR_TEST);
  f.ClearColor(0, 0, 0, 1);
  f.clear_depth(0);
  f.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  for (int i = 0; i < 2; ++i) draw_mirror(views[size_t(i)], look, i * GW, 0, GW, GH, seat);
  f.BindFramebuffer(GL_READ_FRAMEBUFFER, mirrors_multisampled_.fbo);
  f.BindFramebuffer(GL_DRAW_FRAMEBUFFER, mirrors_resolved_.fbo);
  f.BlitFramebuffer(0, 0, 2 * GW, GH, 0, 0, 2 * GW, GH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  f.ActiveTexture(GL_TEXTURE0);
  f.BindTexture(GL_TEXTURE_2D, mirrors_tex_);
  f.GenerateMipmap(GL_TEXTURE_2D);
}

void Renderer::prepare_mirrors(const View& view, const View& seat, Look look, bool real) {
  if (!in_mirrors_) return;
  if (real) {
    const game::Placement body = own_place(seat);
    draw_mirrors({reflection(view.eye, mirror_place(body, 0, true)), reflection(view.eye, mirror_place(body, 1, true))},
                 look, look.mirror_car ? &seat : nullptr);
    mirrors_ready_ = false;
  } else if (!mirrors_ready_) {
    draw_mirrors({mirror_view(camera_, false), mirror_view(camera_, true)}, look);
    mirrors_ready_ = true;
  }
}

unsigned Renderer::draw_eye(const Eye& eye, Look look, const Room& room, int w, int h) {
  const bool in_car = in_car_ && room.car, stereo = in_mirrors_ && in_car && room.stereo_mirrors;
  const View seat = eye_view(camera_, Eye{}, room.level), view = eye_view(camera_, eye, room.level);
  prepare_mirrors(view, seat, look, stereo);
  begin_picture(w, h);
  if (in_scene_) {
    f.UseProgram(scene_program_);
    f.Uniform2f(f.GetUniformLocation(scene_program_, "rows"), 0, float(game::VIEW_TOP + game::VIEW_H / 2));
    draw_scene(view, look, w, in_car ? &seat : nullptr);
    if (in_car) draw_own_car(seat, look, stereo);
  }
  resolve();
  // In the 3D view the screen's pixels are where the original has them: the
  // cockpit fits the road. Menus are seen from further away.
  const View screen = screen_view({});
  f.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  if (in_scene_) {
    const float d = room.distance;
    if (in_car) {
      const float bottom = screen.top - HUD_LINES * (screen.top - screen.bottom) / 200;
      draw_panel(eye, screen_tex_, d, screen.left * d, screen.right_edge * d, screen.top * d, bottom * d, {0, 0, 1, HUD_LINES / 200.0f});
    } else if (in_mirrors_) {
      const float line = (screen.top - screen.bottom) / 200, top = screen.top - GLASS_TOP * line, bottom = top - GLASS_H * line;
      const float width = GLASS_W / 160.0f;
      // The picture is upside down, and has a half for each side.
      draw_panel(eye, mirrors_tex_, d, screen.left * d, (screen.left + width) * d, top * d, bottom * d, {0, 1, 0.5f, 0});
      draw_panel(eye, mirrors_tex_, d, (screen.right_edge - width) * d, screen.right_edge * d, top * d, bottom * d, {0.5f, 1, 1, 0});
    }
    if (!in_car) draw_panel(eye, screen_tex_, d, screen.left * d, screen.right_edge * d, screen.top * d, screen.bottom * d);
  } else {
    draw_panel(eye, screen_tex_, 2, -1.2f, 1.2f, 0.9f, -0.9f);
  }
  if (menu_) {
    const float d = room.distance * 0.9f;
    draw_panel(eye, menu_tex_, d, -0.6f * d, 0.6f * d, 0.45f * d, -0.45f * d);
  }
  f.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  return resolved_.fbo;
}

void Renderer::draw_panel(const Eye& e, unsigned tex, float distance, float left, float right, float top, float bottom,
                          std::array<float, 4> part) {
  f.UseProgram(panel_program_);
  auto at = [this](const char* name) { return f.GetUniformLocation(panel_program_, name); };
  auto vec = [&at](const char* name, game::Vec3 a) { f.Uniform3f(at(name), a.x, a.y, a.z); };
  vec("eye", e.at);
  vec("right", e.right);
  vec("up", e.up);
  vec("forward", e.forward);
  f.Uniform4f(at("edges"), e.left, e.right_edge, e.bottom, e.top);
  f.Uniform4f(at("panel"), left, right, top, bottom);
  f.Uniform1f(at("panel_distance"), distance);
  f.Uniform4f(at("part"), part[0], part[1], part[2], part[3]);
  f.Uniform1i(at("picture"), tex == mirrors_tex_);
  f.Uniform1i(at("premultiplied"), tex == menu_tex_);
  f.BindTexture(GL_TEXTURE_2D, tex);
  f.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void Renderer::mirror(int w, int h) {
  if (w < 1 || h < 1) return;
  const float scale = std::max(float(w) / float(w_), float(h) / float(h_));
  const int pw = std::min(w_, int(float(w) / scale)), ph = std::min(h_, int(float(h) / scale));
  const int x = (w_ - pw) / 2, y = (h_ - ph) / 2;
  f.BindFramebuffer(GL_READ_FRAMEBUFFER, resolved_.fbo);
  f.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  f.BlitFramebuffer(x, y, x + pw, y + ph, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
}

void Renderer::set_menu(const uint32_t* pixels, int w, int h) {
  menu_ = pixels != nullptr;
  if (!menu_) return;
  f.ActiveTexture(GL_TEXTURE0);
  f.BindTexture(GL_TEXTURE_2D, menu_tex_);
  upload_rgba(w, h, pixels);
}

void Renderer::draw(const amiga::Machine& machine, const game::SceneCapture& capture, const game::Snapshot* snapshot, Look look,
                    const Window& window, int w, int h) {
  if (w < 4 || h < 3) return;
  render(machine, capture, snapshot, look, window, w, h);
  f.BindFramebuffer(GL_READ_FRAMEBUFFER, resolved_.fbo);
  f.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
  f.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

std::vector<uint32_t> Renderer::picture(const amiga::Machine& machine, const game::SceneCapture& capture,
                                        const game::Snapshot* snapshot, Look look, const Window& window, int w, int h) {
  render(machine, capture, snapshot, look, window, w, h);
  return read();
}

std::vector<uint32_t> Renderer::read() const {
  const int w = w_, h = h_;
  std::vector<uint32_t> flipped(size_t(w) * size_t(h)), out(flipped.size());
  f.BindFramebuffer(GL_FRAMEBUFFER, resolved_.fbo);
#ifdef INDY89_GLES
  f.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, flipped.data());
  for (uint32_t& c : flipped) c = (c & 0xFF00FF00u) | ((c & 0x00FF0000u) >> 16) | ((c & 0x000000FFu) << 16);
#else
  f.ReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, flipped.data());
#endif
  for (int y = 0; y < h; ++y)
    std::copy_n(flipped.begin() + std::ptrdiff_t(h - 1 - y) * w, w, out.begin() + std::ptrdiff_t(y) * w);
  return out;
}

}  // namespace gl
