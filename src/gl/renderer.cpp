// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gl/renderer.hpp"

#include "game/car_model.hpp"
#include "game/tire.hpp"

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
#include <cstring>
#include <iterator>
#include <string_view>
#include <unordered_map>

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
  X(PFNGLTEXIMAGE3DPROC, TexImage3D) X(PFNGLTEXSUBIMAGE3DPROC, TexSubImage3D) X(PFNGLGENERATEMIPMAPPROC, GenerateMipmap) X(PFNGLUSEPROGRAMPROC, UseProgram) \
  X(PFNGLVERTEXATTRIBIPOINTERPROC, VertexAttribIPointer) X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer)
#define GL_FUNCTIONS_1(X) \
  X(BindTexture) X(BlendFunc) X(Clear) X(ClearColor) X(GetFloatv) X(GetError) X(TexParameterf) X(ColorMask) X(DepthFunc) X(DepthMask) X(DeleteTextures) X(Disable) X(DrawArrays) X(DrawElements) X(Enable) X(Flush) \
  X(GenTextures) X(GetIntegerv) X(PixelStorei) X(ReadPixels) X(Scissor) X(StencilFunc) X(StencilOp) X(TexImage2D) X(TexSubImage2D) X(TexParameteri) X(Viewport)

struct Functions {
#define X(type, name) type name = nullptr;
  GL_FUNCTIONS(X)
#undef X
#define X(name) decltype(&::gl##name) name = nullptr;
  GL_FUNCTIONS_1(X)
#undef X
  // Optional on desktop GL < 4.3; core in OpenGL ES 3.0.
  PFNGLINVALIDATEFRAMEBUFFERPROC InvalidateFramebuffer = nullptr;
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
    InvalidateFramebuffer = reinterpret_cast<PFNGLINVALIDATEFRAMEBUFFERPROC>(SDL_GL_GetProcAddress("glInvalidateFramebuffer"));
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
uniform vec3 light;         // direction to the sun
uniform float sun;          // its strength, relative to the light from everywhere
out vec3 v_view;
out vec3 v_normal;          // in the world, or 0
flat out vec3 v_face;
out vec2 v_uv;
flat out uvec4 v_style;
flat out uint v_pattern;
flat out uint v_crowd;
SHADE out float v_shade;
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
#ifdef FIXED_DEPTH
  bool lit = true;  // smooth light is only right in the corners, which is hard to see
#else
  bool lit = lighting == 1;
#endif
  if (lit && dot(v_face, v_face) > 0.0) {
    // The whole face has the same light, so it is worked out here instead of
    // for each pixel. As in the fragment shader otherwise.
    vec3 n = normalize(v_normal);
    if (dot(v_face, position.xyz - eye) > 0.0) n = -n;
    v_shade *= (1.0 + dot(n, light) * sun) / (1.0 + light.z * sun);
    v_face = vec3(0.0);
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
#ifdef FIXED_DEPTH
  // The depth is nearest / p.z in steps of 2^-24. Those steps grow with the
  // distance, so a layer is a number of them. Lines are nearer by a part, too.
  float closer = 2.0 * nearest * (kind.x == 1u ? 1.0001 : 1.0) + (kind.x == 1u ? 8.0 : 4.0 * layer) * 1.2e-7 * p.z;
  gl_Position = visible ? vec4(t, closer - p.z, p.z) : vec4(0.0, 0.0, -2.0, 1.0);
#else
  gl_Position = visible ? vec4(t, p.z - 2.0 * nearest, p.z) : vec4(0.0, 0.0, -2.0, 1.0);
#endif
})";

// Compiled once for each kind of thing, without what it does not need: a
// handheld's GPU spends most of its time here.
//   PANEL    the player's car: the game's picture on the instruments, mirrors
//   TIRE     and its wheels
//   CROWD    grandstands
//   SKY      infinitely far
//   BLENDED  lines, markings, trees, smoke: anything that can be transparent
//   LAYERS   surfaces in the same place
//   SHADE    flat, or empty if the light is worked out in the corners
//   FIXED_DEPTH  for handhelds: the depth is the hardware's. A shader that writes it has to
//            run even where something nearer is there already.
const char* const SCENE_FRAGMENT = R"(in vec3 v_view;
in vec3 v_normal;
flat in vec3 v_face;
in vec2 v_uv;
flat in uvec4 v_style;
flat in uint v_pattern;
flat in uint v_crowd;
uniform int session;        // 0 practice, 1 qualifying, 2 race
SHADE in float v_shade;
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
#ifdef TIRE
uniform sampler2DArray tires;   // game::TireTexture
uniform vec2 tire_motion;       // turns, level of the blur
#endif
uniform float sun;              // its strength, relative to the light from everywhere
uniform vec3 right, up, forward;
out vec4 color;

#ifdef PANEL
// Sharp pixels with soft edges, see PANEL_FRAGMENT: the texture unit mixes the
// four next to a corner. What is transparent is black, so nothing else bleeds
// through the edge of the instrument panel.
vec4 pixels(vec2 at, vec2 width) {
  vec2 corner = floor(at + 0.5), f = clamp((at - corner) / width + 0.5, 0.0, 1.0);
  return texture(screen, (corner - 0.5 + f) / vec2(textureSize(screen, 0)));
}
#endif

void main() {
#ifdef PANEL
  vec2 scale = vec2(float(textureSize(screen, 0).x) / 320.0, 1.0);
  vec2 texel = v_uv * scale, texel_width = clamp(fwidth(texel), 1e-4, 1.0);
  vec4 p = pixels(texel, texel_width);
  if (v_style.z == 6u && sharp_mirrors) {
    // The left half of the texture is the left mirror; it is upside down.
    float x = v_uv.x < 160.0 ? v_uv.x / 80.0 : (v_uv.x - 240.0) / 80.0;
    p = vec4(texture(mirrors, vec2(x, (165.0 - v_uv.y) / 15.0)).rgb, 1.0);
  }
  if (p.a < 0.5) discard;
  color = vec4(p.rgb / p.a, 1.0);
#else
  int row = clamp(int(rows.y - gl_FragCoord.y * rows.x), 24, 147);  // the 3D view's, also around it
  mediump vec3 c = texelFetch(palette, ivec2(int(v_style.x), row), 0).rgb;
  uint surface = v_style.z;
#ifdef BLENDED
  float alpha = float(v_style.y) / 255.0 * (1.0 - v_uncovered * gl_FragCoord.w);
  if (surface == 4u && dot(v_uv, v_uv) > 1.0) discard;
  if (v_extra.y > 0.0) alpha *= smoothstep(v_extra.y, v_extra.y * 0.7, length(v_view));
  if (alpha <= 0.0) discard;
#else
  const float alpha = 1.0;
#endif
#ifdef CROWD
  // Practice leaves every stand plain. Qualifying keeps the nearer pattern.
  if (surface == 1u && int(v_crowd) <= session) c = texture(crowd, vec3(v_uv, float(v_pattern))).rgb;
#endif
#ifdef TIRE
  {
    const int BLURS = 7;
    bool mirrored = v_uv.y > 5.5;
    float across = mirrored ? v_uv.y - 4.0 : v_uv.y, turned = v_uv.x + tire_motion.x;
    float band = floor(across * 0.5 + 0.25), first = band * float(BLURS) + floor(tire_motion.y);
    vec3 at = vec3(mirrored ? -turned : turned, across - 2.0 * band, first);
    mediump vec2 paint = texture(tires, at).rg;
    if (fract(tire_motion.y) > 0.0) paint = mix(paint, texture(tires, at + vec3(0.0, 0.0, 1.0)).rg, fract(tire_motion.y));
    c = c * paint.r * 2.0 + texelFetch(palette, ivec2(15, row), 0).rgb * paint.g;
  }
#endif
  c *= v_shade;
#ifndef SKY
  if (dot(v_face, v_face) > 0.0) {
    // Seen from behind it is the other side of the wall. The sides away from
    // the sun still get light from the sky. What lies flat keeps its color.
    mediump vec3 n = normalize(v_normal);
    if (dot(v_face, right * v_view.x + up * v_view.y + forward * v_view.z) > 0.0) n = -n;
    c *= (1.0 + dot(n, light) * sun) / (1.0 + light.z * sun);
  }
#endif
  if (haze.a > 0.0) {
    float far = length(v_view), rise = dot(v_view, zenith) / far;
#ifdef SKY
    float mist = exp(-max(rise, 0.0) * 9.0);
#else
    float mist = surface == 2u
        ? 1.0 - exp(-max(eye_height, 1.0) / max(-rise, 1e-6) / haze_distance)
        : 1.0 - exp(-far / haze_distance);
#endif
    c = mix(c, haze.rgb, mist * haze.a);
  }
  color = vec4(c, alpha);
#endif
#ifndef FIXED_DEPTH
#ifdef LAYERS
  gl_FragDepth = min(gl_FragCoord.w * (1.0 + v_extra.x * 2e-6), 1.0);
#elif !defined(SKY)
  gl_FragDepth = gl_FragCoord.w;
#endif
#endif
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
  if (picture) { color = premultiplied ? texture(screen, uv) : vec4(texture(screen, uv).rgb, 1.0); return; }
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
void upload_rgba(int w, int h, const uint32_t* pixels, bool sub = false) {
#ifdef INDY89_GLES
  thread_local std::vector<uint32_t> rgba;
  const void* data = nullptr;
  if (pixels) {
    rgba.assign(pixels, pixels + size_t(w) * size_t(h));
    for (uint32_t& c : rgba) c = (c & 0xFF00FF00u) | ((c & 0x00FF0000u) >> 16) | ((c & 0x000000FFu) << 16);
    data = rgba.data();
  }
  if (sub) f.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, data);
  else f.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
#else
  if (sub) f.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
  else f.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
#endif
}

void upload_rgba_layers(int w, int h, int layers, const uint32_t* pixels, bool sub = false) {
#ifdef INDY89_GLES
  thread_local std::vector<uint32_t> rgba;
  rgba.assign(pixels, pixels + size_t(w) * size_t(h) * size_t(layers));
  for (uint32_t& c : rgba) c = (c & 0xFF00FF00u) | ((c & 0x00FF0000u) >> 16) | ((c & 0x000000FFu) << 16);
  if (sub) f.TexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, w, h, layers, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  else f.TexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, w, h, layers, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
#else
  if (sub) f.TexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, w, h, layers, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
  else f.TexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, w, h, layers, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
#endif
}

}  // namespace

unsigned Renderer::program(const char* vertex, const char* fragment, const char* defines) {
  unsigned p = f.CreateProgram();
  char text[4096];
  int good = 0;
  const std::string vertex_source = std::string(glsl_header(false)) + defines + vertex;
  const std::string fragment_source = std::string(glsl_header(true)) + defines + fragment;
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

Renderer::SceneUniforms Renderer::scene_uniforms(unsigned p) const {
  auto at = [p](const char* name) { return f.GetUniformLocation(p, name); };
  SceneUniforms u;
  u.lighting = at("lighting");
  u.eye = at("eye");
  u.right = at("right");
  u.up = at("up");
  u.forward = at("forward");
  u.edges = at("edges");
  u.pixel = at("pixel");
  u.device_pixel = at("device_pixel");
  u.nearest = at("nearest");
  u.car_axes = at("car_axes");
  u.car_origin = at("car_origin");
  u.car_color = at("car_color");
  u.car_shadow = at("car_shadow");
  u.session = at("session");
  u.rows = at("rows");
  u.zenith = at("zenith");
  u.eye_height = at("eye_height");
  u.haze = at("haze");
  u.haze_distance = at("haze_distance");
  u.light = at("light");
  u.sharp_mirrors = at("sharp_mirrors");
  u.sun = at("sun");
  u.tire_motion = at("tire_motion");
  return u;
}

Renderer::SceneProgram Renderer::scene_program(const char* defines) {
  SceneProgram p;
  p.id = program(SCENE_VERTEX, SCENE_FRAGMENT, (std::string(handheld_ ? "#define FIXED_DEPTH\n#define SHADE\n" : "#define SHADE flat\n") + defines).c_str());
  if (!ok()) return p;
  p.u = scene_uniforms(p.id);
  f.UseProgram(p.id);
  auto unit = [&p](const char* name, int i) { if (const int at = f.GetUniformLocation(p.id, name); at >= 0) f.Uniform1i(at, i); };
  unit("screen", 0);
  unit("palette", 1);
  unit("crowd", 2);
  unit("mirrors", 3);
  unit("tires", 4);
  return p;
}

void Renderer::upload_tex(Tex& tex, int w, int h, const uint32_t* pixels) {
  f.BindTexture(GL_TEXTURE_2D, tex.id);
  const bool sub = pixels && tex.w == w && tex.h == h;
  if (!sub) {
    tex.w = w;
    tex.h = h;
  }
  upload_rgba(w, h, pixels, sub);
}

Renderer::Renderer(int samples, bool handheld) : samples_(samples), handheld_(handheld) {
  if (const char* missing = f.load()) {
    error_ = std::string("no ") + missing;
    return;
  }
  int most = 1;
  f.GetIntegerv(GL_MAX_SAMPLES, &most);
  samples_ = std::clamp(samples, 1, std::max(most, 1));
  if (handheld_) {
    int depth = 0, stencil = 0, have = 0;
    to_window_ = SDL_GL_GetAttribute(SDL_GL_DEPTH_SIZE, &depth) && depth >= 24 &&
                 SDL_GL_GetAttribute(SDL_GL_STENCIL_SIZE, &stencil) && stencil >= 8 &&
                 SDL_GL_GetAttribute(SDL_GL_MULTISAMPLESAMPLES, &have) && std::max(have, 1) == samples_;
  }

  opaque_ = scene_program("");
  solid_program_ = scene_program("#define CROWD\n#define LAYERS\n");
  sky_program_ = scene_program("#define SKY\n#define BLENDED\n");
  blended_ = scene_program("#define BLENDED\n#define LAYERS\n");
  panel_surface_ = scene_program("#define PANEL\n");
  tire_ = scene_program("#define TIRE\n");
  screen_program_ = program(SCREEN_VERTEX, SCREEN_FRAGMENT);
  panel_program_ = program(PANEL_VERTEX, PANEL_FRAGMENT);
  if (!ok()) return;
  f.UseProgram(screen_program_);
  f.Uniform1i(f.GetUniformLocation(screen_program_, "screen"), 0);
  f.UseProgram(panel_program_);
  f.Uniform1i(f.GetUniformLocation(panel_program_, "screen"), 0);
  {
    auto at = [this](const char* name) { return f.GetUniformLocation(panel_program_, name); };
    panel_u_.eye = at("eye");
    panel_u_.right = at("right");
    panel_u_.up = at("up");
    panel_u_.forward = at("forward");
    panel_u_.edges = at("edges");
    panel_u_.panel = at("panel");
    panel_u_.panel_distance = at("panel_distance");
    panel_u_.part = at("part");
    panel_u_.picture = at("picture");
    panel_u_.premultiplied = at("premultiplied");
  }

  screen_tex_.id = texture();
  palette_tex_.id = texture();
  menu_tex_.id = texture();
  f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  for (Tex& t : side_tex_) t.id = texture();
  crowd_tex_ = texture(GL_TEXTURE_2D_ARRAY);
  f.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  f.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
  f.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
  // The stands are seen at flat angles. Slightly too sharp, to look like people.
  float anisotropy = 0;
  f.GetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY */, &anisotropy);
  f.GetError();  // not supported
  auto sharpen = [anisotropy] {
    if (anisotropy > 1) f.TexParameterf(GL_TEXTURE_2D_ARRAY, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY */, std::min(anisotropy, 16.0f));
    f.GetError();
  };
  sharpen();
#ifndef INDY89_GLES
  // Not in OpenGL ES. A little sharper than the mip chain on desktop.
  f.TexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_LOD_BIAS, -0.8f);
#endif
  tire_tex_ = texture(GL_TEXTURE_2D_ARRAY);
  f.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  f.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  f.TexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
  sharpen();
  {
    const game::TireTexture t = handheld_ ? game::tire_texture(512, 64) : game::tire_texture(1024, 128);
    f.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    f.TexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RG8, t.w, t.h, t.BANDS * t.BLURS, 0, GL_RG, GL_UNSIGNED_BYTE, t.pixels.data());
    f.GenerateMipmap(GL_TEXTURE_2D_ARRAY);
  }
  f.GenVertexArrays(1, &empty_vao_);
  world_ = buffer();
  moving_ = buffer();
  car_ = buffer();
  Batch cars;
  for (int i = 0; i < game::CAR_DETAILS; ++i) car_range_[i] = cars.add(game::car_mesh(i));
  fill(car_, cars);
  own_ = buffer();
  const game::OwnCar own = game::own_car(handheld_ ? 32 : 48);
  Batch parts;
  auto add = [&parts](const game::Mesh& m) {
    game::Mesh some[2];
    for (const game::Vertex& v : m.vertices) some[v.style.surface != game::Surface::Plain].vertices.push_back(v);
    return Part{parts.add(some[0]), parts.add(some[1])};
  };
  own_body_ = add(own.body);
  for (int i = 0; i < game::WHEEL_COUNT; ++i) own_wheel_[i] = add(own.wheel[i]);
  for (int i = 0; i < game::WHEEL_COUNT; ++i) own_damaged_wheel_[i] = add(own.damaged_wheel[i]);
  for (int i = 0; i < 2; ++i) own_mirror_[i] = add(own.mirror[i]);
  fill(own_, parts);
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
  f.GenBuffers(1, &b.ibo);
  f.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, b.ibo);
  return b;
}

void Renderer::fill(const Buffer& b, const Batch& batch) {
  f.BindVertexArray(b.vao);
  f.BindBuffer(GL_ARRAY_BUFFER, b.vbo);
  f.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(batch.vertices.size() * sizeof(game::Vertex)), batch.vertices.data(), GL_STATIC_DRAW);
  f.BufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(batch.indices.size() * sizeof(uint32_t)), batch.indices.data(), GL_STATIC_DRAW);
}

// Corners that are the same in every respect are kept once.
Renderer::Range Renderer::Batch::add(const game::Mesh& mesh) {
  static_assert(sizeof(game::Vertex) == 80, "compared as bytes: no gaps");
  const Range r{int(indices.size()), int(mesh.vertices.size())};
  std::unordered_map<std::string_view, uint32_t> known;
  known.reserve(mesh.vertices.size());
  for (const game::Vertex& v : mesh.vertices) {
    const std::string_view key(reinterpret_cast<const char*>(&v), sizeof v);
    const auto [at, added] = known.try_emplace(key, uint32_t(vertices.size()));
    if (added) vertices.push_back(v);
    indices.push_back(at->second);
  }
  return r;
}

// The order stays: what is painted later is on top.
Renderer::Pieces Renderer::pieces(const Batch& batch, Range all) {
  constexpr int MOST = 240, LEAST = 24;  // corners
  constexpr float SIZE = 3000;
  Pieces out;
  game::Vec3 low, high;
  auto finish = [&] {
    Piece& p = out.back();
    p.center = (low + high) * 0.5f;
    p.radius = length(high - low) * 0.5f;
  };
  for (int i = 0; i < all.count; i += 3) {
    game::Vec3 a{1e9f, 1e9f, 1e9f}, b{-1e9f, -1e9f, -1e9f};
    float range = 0;
    auto cover = [](game::Vec3& a, game::Vec3& b, game::Vec3 p) {
      a = {std::min(a.x, p.x), std::min(a.y, p.y), std::min(a.z, p.z)};
      b = {std::max(b.x, p.x), std::max(b.y, p.y), std::max(b.z, p.z)};
    };
    for (int k = 0; k < 3; ++k) {
      const game::Vertex& v = batch.vertices[batch.indices[size_t(all.first + i + k)]];
      const float wide = v.kind == 1 ? v.u : 0;
      for (game::Vec3 p : {v.at, v.kind == 1 ? v.other : v.at}) {
        cover(a, b, p - game::Vec3{wide, wide, wide});
        cover(a, b, p + game::Vec3{wide, wide, wide});
      }
      range = v.range;
    }
    game::Vec3 both_low = low, both_high = high;
    cover(both_low, both_high, a);
    cover(both_low, both_high, b);
    const bool fits = !out.empty() && out.back().seen_from == range && out.back().range.count < MOST &&
                      (out.back().range.count < LEAST || length(both_high - both_low) < SIZE);
    if (fits) {
      low = both_low;
      high = both_high;
      out.back().range.count += 3;
    } else {
      if (!out.empty()) finish();
      out.push_back({{all.first + i, 3}, {}, 0, range});
      low = a;
      high = b;
    }
  }
  if (!out.empty()) finish();
  return out;
}

void Renderer::draw_pieces(const View& view, const Pieces& pieces, float margin) {
  Range r;
  auto draw = [&r] {
    if (r.count) f.DrawElements(GL_TRIANGLES, r.count, GL_UNSIGNED_INT, reinterpret_cast<const void*>(size_t(r.first) * sizeof(uint32_t)));
  };
  for (const Piece& p : pieces) {
    if (p.seen_from > 0 && length(p.center - view.eye) - p.radius > p.seen_from) continue;
    if (!in_sight(view, p.center, p.radius, margin)) continue;
    if (p.range.first == r.first + r.count) { r.count += p.range.count; continue; }
    draw();
    r = p.range;
  }
  draw();
}

Renderer::~Renderer() {
  if (!f.DeleteProgram || !opaque_.id) return;
  resize(0, 0);
  resize_mirrors(0, 0);
  for (const SceneProgram* p : {&opaque_, &solid_program_, &sky_program_, &blended_, &panel_surface_, &tire_}) f.DeleteProgram(p->id);
  f.DeleteProgram(screen_program_);
  f.DeleteProgram(panel_program_);
  const unsigned textures[] = {screen_tex_.id, palette_tex_.id, crowd_tex_, menu_tex_.id, side_tex_[0].id, side_tex_[1].id, tire_tex_};
  const unsigned vaos[] = {empty_vao_, world_.vao, moving_.vao, car_.vao, own_.vao}, vbos[] = {world_.vbo, moving_.vbo, car_.vbo, own_.vbo, world_.ibo, moving_.ibo, car_.ibo, own_.ibo};
  f.DeleteTextures(7, textures);
  f.DeleteVertexArrays(5, vaos);
  f.DeleteBuffers(8, vbos);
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
  f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, handheld_ ? GL_LINEAR : GL_LINEAR_MIPMAP_LINEAR);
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
      f.RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, handheld_ ? GL_DEPTH24_STENCIL8 : GL_DEPTH32F_STENCIL8, w, h);
      f.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t->depth);
    }
    if (f.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) error_ = "incomplete framebuffer";
  }
}

// ---- scene ----------------------------------------------------------------

void Renderer::upload_world(const game::World& w, uint64_t serial) {
  if (serial == world_serial_) return;
  world_serial_ = serial;
  Batch all;
  auto add = [&all](const game::Mesh& m) { return all.add(m); };
  auto cut = [&all](const game::Mesh& m) { return pieces(all, all.add(m)); };
  sky_ = add(w.sky);
  ground_ = add(w.ground);
  banking_ = cut(w.banking);
  markings_ = cut(w.markings);
  if (handheld_) {
    game::Mesh solid = w.solid;
    solid.rank_layers();
    solid_ = cut(solid);
  } else {
    solid_ = cut(w.solid);
  }
  lines_ = cut(w.lines);
  trees_ = cut(w.trees);
  fill(world_, all);
  crowd_palette_.clear();
}

void Renderer::upload_palette(const std::array<amiga::LineInfo, amiga::FB_H>& lines, const game::World& world) {
  bool same = palettes_.size() == lines.size();
  for (size_t y = 0; same && y < lines.size(); ++y) same = palettes_[y] == lines[y].palette;
  if (same && !crowd_palette_.empty()) return;
  palettes_.resize(lines.size());
  for (size_t y = 0; y < lines.size(); ++y) palettes_[y] = lines[y].palette;
  palette_buf_.resize(size_t(32 * amiga::FB_H));
  for (size_t y = 0; y < size_t(amiga::FB_H); ++y)
    for (size_t i = 0; i < 32; ++i) palette_buf_[y * 32 + i] = rgb(lines[y].palette[i]);
  f.ActiveTexture(GL_TEXTURE1);
  upload_tex(palette_tex_, 32, amiga::FB_H, palette_buf_.data());

  const auto middle = palette_buf_.begin() + (game::VIEW_TOP + game::VIEW_H / 2) * 32;
  sky_color_ = middle[11];
  if (crowd_palette_.size() == 16 && std::equal(middle, middle + 16, crowd_palette_.begin())) return;
  crowd_palette_.assign(middle, middle + 16);
  crowd_pixels_buf_.clear();
  crowd_pixels_buf_.reserve(size_t(game::CROWD_W * game::CROWD_H * game::CROWDS));
  for (const auto& picture : world.crowd)
    for (uint8_t c : picture) crowd_pixels_buf_.push_back(crowd_palette_[c]);
  f.ActiveTexture(GL_TEXTURE2);
  f.BindTexture(GL_TEXTURE_2D_ARRAY, crowd_tex_);
  const bool sub = crowd_w_ == game::CROWD_W && crowd_h_ == game::CROWD_H && crowd_layers_ == game::CROWDS;
  if (!sub) {
    crowd_w_ = game::CROWD_W;
    crowd_h_ = game::CROWD_H;
    crowd_layers_ = game::CROWDS;
  }
  upload_rgba_layers(game::CROWD_W, game::CROWD_H, game::CROWDS, crowd_pixels_buf_.data(), sub);
  f.GenerateMipmap(GL_TEXTURE_2D_ARRAY);
}

void Renderer::upload_moving(const game::Snapshot& snapshot) {
  const game::Moving m = game::build_moving(snapshot);
  cars_ = snapshot.cars;
  moving_buf_.clear();
  auto add = [this](const game::Mesh& mesh) {
    const Range r{int(moving_buf_.size()), int(mesh.vertices.size())};
    moving_buf_.insert(moving_buf_.end(), mesh.vertices.begin(), mesh.vertices.end());
    return r;
  };
  moving_solid_ = add(m.solid);
  smoke_ = add(m.smoke);
  f.BindBuffer(GL_ARRAY_BUFFER, moving_.vbo);
  f.BufferData(GL_ARRAY_BUFFER, GLsizeiptr(moving_buf_.size() * sizeof(game::Vertex)), moving_buf_.data(), GL_STREAM_DRAW);
}

void Renderer::set_scene_uniforms(const SceneProgram& p, const View& v, Look look, int width, float rows_scale, float rows_bias) const {
  const SceneUniforms& u = p.u;
  f.UseProgram(p.id);
  auto vec = [](int loc, game::Vec3 a) { if (loc >= 0) f.Uniform3f(loc, a.x, a.y, a.z); };
  vec(u.eye, v.eye);
  vec(u.right, v.right);
  vec(u.up, v.up);
  vec(u.forward, v.forward);
  if (u.edges >= 0) f.Uniform4f(u.edges, v.left, v.right_edge, v.bottom, v.top);
  if (u.pixel >= 0) f.Uniform1f(u.pixel, v.pixel);
  if (u.nearest >= 0) f.Uniform1f(u.nearest, v.nearest);
  if (u.device_pixel >= 0) f.Uniform1f(u.device_pixel, (v.right_edge - v.left) / float(width));
  if (u.zenith >= 0) f.Uniform3f(u.zenith, v.right.z, v.up.z, v.forward.z);
  if (u.eye_height >= 0) f.Uniform1f(u.eye_height, v.eye.z);
  // Bluish white like the sky near the horizon.
  auto channel = [this](int shift) { return 0.75f * float(sky_color_ >> shift & 0xFF) / 255 + 0.25f; };
  constexpr float AMOUNT[] = {0, 0.65f, 0.85f}, DISTANCE[] = {1, 12000, 5000};
  if (u.haze >= 0) f.Uniform4f(u.haze, channel(16), channel(8), channel(0), AMOUNT[look.haze]);
  if (u.haze_distance >= 0) f.Uniform1f(u.haze_distance, DISTANCE[look.haze]);
  if (u.session >= 0) f.Uniform1i(u.session, session_);
  vec(u.light, game::LIGHT);
  if (u.rows >= 0) f.Uniform2f(u.rows, rows_scale, rows_bias);
  if (u.car_shadow >= 0) f.Uniform1i(u.car_shadow, 0);
  if (u.lighting >= 0) f.Uniform1i(u.lighting, 0);
}

void Renderer::draw_scene(const View& view, Look look, int width, const View* seat, float rows_scale, float rows_bias) {
  View v = view;
  // The exactness of a fixed depth far away depends on this. Nothing of the
  // world gets that close to the driver: 40 cm.
  if (handheld_) v.nearest = std::max(v.nearest, 8.0f);
  // White walls should stay white, more or less.
  constexpr float SUN = 0.75f, SUN_ON_WALLS = 0.25f;
  auto draw = [](Range r) {
    if (r.count) f.DrawElements(GL_TRIANGLES, r.count, GL_UNSIGNED_INT, reinterpret_cast<const void*>(size_t(r.first) * sizeof(uint32_t)));
  };
  auto draw_moving = [](Range r) { if (r.count) f.DrawArrays(GL_TRIANGLES, r.first, r.count); };
  const float device_pixel = (v.right_edge - v.left) / float(width);
  for (const SceneProgram* p : {&solid_program_, &sky_program_, &blended_, &opaque_}) set_scene_uniforms(*p, v, look, width, rows_scale, rows_bias);
  // Not where the player's car is. draw_own_car() leaves 0x80 there.
  f.Enable(GL_STENCIL_TEST);
  f.StencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
  f.StencilFunc(GL_GREATER, 1, 0xFF);

  f.UseProgram(sky_program_.id);
  f.Enable(GL_BLEND);
  f.Disable(GL_DEPTH_TEST);
  f.DepthFunc(GL_GREATER);
  f.BindVertexArray(world_.vao);
  draw(sky_);

  f.Disable(GL_BLEND);
  f.UseProgram(opaque_.id);
  draw(ground_);
  f.Enable(GL_DEPTH_TEST);
  f.Uniform1i(opaque_.u.lighting, look.lighting);
  f.Uniform1f(opaque_.u.sun, SUN);
  draw_pieces(v, banking_, 0);

  f.Disable(GL_DEPTH_TEST);
  f.Enable(GL_BLEND);
  f.UseProgram(blended_.id);
  f.Uniform1i(blended_.u.lighting, look.lighting);
  f.Uniform1f(blended_.u.sun, SUN);
  draw_pieces(v, markings_, device_pixel);

  // A car that is seen, with as much detail as there are pixels for it.
  auto draw_car = [&](const game::Placement& p, float reach, int least) {
    const game::Vec3 middle = p.origin + game::Vec3{0, 0, game::CAR_MIDDLE};
    if (!in_sight(v, middle, reach)) return;
    const float pixels = 1 / (std::max(length(middle - v.eye) - game::CAR_REACH, 1.0f) * device_pixel);  // of a world unit
    const int detail = std::max(pixels > 1 ? 0 : pixels > 0.5f ? 1 : pixels > 0.15f ? 2 : 3, least);
    const float m[9] = {p.forward.x, p.forward.y, p.forward.z, p.right.x, p.right.y, p.right.z, p.up.x, p.up.y, p.up.z};
    f.UniformMatrix3fv(opaque_.u.car_axes, 1, GL_FALSE, m);
    f.Uniform3f(opaque_.u.car_origin, p.origin.x, p.origin.y, p.origin.z);
    draw(car_range_[detail]);
  };
  if (look.shadows) {
    f.Disable(GL_BLEND);
    f.UseProgram(opaque_.id);
    f.BindVertexArray(car_.vao);
    f.Uniform1i(opaque_.u.car_shadow, 1);
    // Only the outline is to be seen, and it falls to the side.
    constexpr float REACH = game::CAR_REACH + 20;
    for (const game::Car& c : cars_) draw_car(game::shadow(game::place(c)), REACH, 1);
    if (seat) draw_car(game::shadow(own_place(*seat)), REACH, 1);
    f.Uniform1i(opaque_.u.car_shadow, 0);
  }
  f.Enable(GL_DEPTH_TEST);
  if (moving_solid_.count) {
    f.Enable(GL_BLEND);
    f.UseProgram(blended_.id);
    f.BindVertexArray(moving_.vao);
    draw_moving(moving_solid_);
  }
  f.Disable(GL_BLEND);
  f.UseProgram(opaque_.id);
  f.BindVertexArray(car_.vao);
  for (const game::Car& c : cars_) {
    f.Uniform2ui(opaque_.u.car_color, c.color[0], c.color[1]);
    draw_car(game::place(c), game::CAR_REACH, 0);
  }
  f.UseProgram(solid_program_.id);
  f.BindVertexArray(world_.vao);
  f.Uniform1i(solid_program_.u.lighting, look.lighting);
  f.Uniform1f(solid_program_.u.sun, SUN_ON_WALLS);
  draw_pieces(v, solid_, 0);
  // Overlapping leaves and puffs of smoke do not add up, as in the original,
  // where the dither patterns fall on the same pixels.
  f.Enable(GL_BLEND);
  f.DepthMask(GL_FALSE);
  f.UseProgram(blended_.id);
  f.Uniform1i(blended_.u.lighting, 0);
  draw_pieces(v, lines_, device_pixel);
  f.StencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
  draw_pieces(v, trees_, 0);
  f.StencilFunc(GL_GREATER, 2, 0xFF);
  f.BindVertexArray(moving_.vao);
  draw_moving(smoke_);
  f.Disable(GL_STENCIL_TEST);
  f.DepthMask(GL_TRUE);
  f.Disable(GL_DEPTH_TEST);
}

void Renderer::draw_own_car(View view, const View& seat, Look look, int width, bool aimed_mirrors, float rows_scale, float rows_bias) {
  auto put = [](const SceneProgram& s, const game::Placement& p) {
    f.UseProgram(s.id);
    const float m[9] = {p.forward.x, p.forward.y, p.forward.z, p.right.x, p.right.y, p.right.z, p.up.x, p.up.y, p.up.z};
    f.UniformMatrix3fv(s.u.car_axes, 1, GL_FALSE, m);
    f.Uniform3f(s.u.car_origin, p.origin.x, p.origin.y, p.origin.z);
  };
  auto draw = [&](const game::Placement& p, const Part& part, const SceneProgram& special) {
    for (const auto& [range, program] : std::array<std::pair<Range, const SceneProgram*>, 2>{{{part.plain, &opaque_}, {part.special, &special}}}) {
      if (!range.count) continue;
      put(*program, p);
      f.DrawElements(GL_TRIANGLES, range.count, GL_UNSIGNED_INT, reinterpret_cast<const void*>(size_t(range.first) * sizeof(uint32_t)));
    }
  };
  f.ActiveTexture(GL_TEXTURE0);
  f.BindTexture(GL_TEXTURE_2D, screen_tex_.id);
  auto filter = [](int how) {
    f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, how);
    f.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, how);
  };
  filter(GL_LINEAR);
  for (const SceneProgram* p : {&panel_surface_, &tire_, &opaque_}) {
    set_scene_uniforms(*p, view, look, width, rows_scale, rows_bias);
    if (p->u.lighting >= 0) f.Uniform1i(p->u.lighting, look.lighting);
    if (p->u.sun >= 0) f.Uniform1f(p->u.sun, 0.75f);
    if (p->u.car_color >= 0) f.Uniform2ui(p->u.car_color, own_color_[0], own_color_[1]);
  }
  f.UseProgram(panel_surface_.id);
  f.Uniform1i(panel_surface_.u.sharp_mirrors, in_mirrors_);
  if (in_mirrors_) {
    f.ActiveTexture(GL_TEXTURE3);
    f.BindTexture(GL_TEXTURE_2D, mirrors_tex_);
    f.ActiveTexture(GL_TEXTURE0);
  }
  f.ActiveTexture(GL_TEXTURE4);
  f.BindTexture(GL_TEXTURE_2D_ARRAY, tire_tex_);
  f.ActiveTexture(GL_TEXTURE0);
  // Nothing of the world can be inside of the car, or in front of it.
  f.Enable(GL_STENCIL_TEST);
  f.StencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
  f.StencilFunc(GL_ALWAYS, 0x80, 0xFF);
  f.Enable(GL_DEPTH_TEST);
  f.DepthFunc(GL_GREATER);
  f.BindVertexArray(own_.vao);
  const game::Placement body = own_place(seat);
  draw(body, own_body_, panel_surface_);
  for (int i = 0; i < 2; ++i) draw(mirror_place(body, i, aimed_mirrors), own_mirror_[i], panel_surface_);
  filter(GL_NEAREST);
  const float cs = std::cos(steering_), ss = std::sin(steering_);
  auto hub_at = [&body](game::Vec3 hub) { return body.origin + body.forward * hub.x + body.right * hub.y + body.up * hub.z; };
  auto wrap01 = [](double v) {
    const double f = v - std::floor(v);
    return float(f);
  };
  for (int i = 0; i < game::WHEEL_COUNT; ++i) {
    const game::Vec3 hub = game::wheel_center(i);
    const bool front = i < 2;
    if (!in_sight(view, hub_at(hub), game::wheel_radius(i) * 1.6f)) continue;
    const bool damaged = (damaged_wheels_ & (1u << i)) != 0;
    // As a camera sees it that keeps its shutter open for half of a 60th of a second.
    const float blur = game::tire_blur(wheel_speed_[size_t(i)] / 120);

    game::Placement w = body;
    w.origin = hub_at(hub);
    if (front) {
      w.forward = body.forward * cs - body.right * ss;
      w.right = body.right * cs + body.forward * ss;
    }
    if (damaged) {
      // Spin the shredded 3D wheel mesh physically around its axle, with a subtle
      // mechanical wobble so the blown rim visibly limps and flaps as it rolls.
      const float spin = wrap01(wheel_turns_[size_t(i)]) * 2.0f * game::PI;
      const float wobble = 0.06f * std::sin(spin);
      const float cw = std::cos(wobble), sw = std::sin(wobble);
      const game::Vec3 right_w = w.right * cw + w.up * sw;
      const game::Vec3 up_w = w.up * cw - w.right * sw;
      const float ca = std::cos(spin), sa = std::sin(spin);
      const game::Vec3 fwd = w.forward;
      w.right = right_w;
      w.forward = fwd * ca - up_w * sa;
      w.up = up_w * ca + fwd * sa;
      // The mesh itself already rotates by `spin`, so keep shader spoke angle at 0.
      f.UseProgram(tire_.id);
      f.Uniform2f(tire_.u.tire_motion, 0.0f, blur);
      draw(w, own_damaged_wheel_[i], tire_);
    } else {
      f.UseProgram(tire_.id);
      f.Uniform2f(tire_.u.tire_motion, wrap01(wheel_turns_[size_t(i)]), blur);
      draw(w, own_wheel_[i], tire_);
    }
  }
  f.Enable(GL_BLEND);
  f.Disable(GL_DEPTH_TEST);
  f.Disable(GL_STENCIL_TEST);
}

const game::Scene* displayed_scene(const amiga::Machine& machine, const game::SceneCapture& capture) {
  const amiga::LineInfo& first = machine.lines()[game::VIEW_TOP];
  return first.planes == 4 ? capture.scene(first.plane0 - uint32_t(game::VIEW_TOP * game::ROW_BYTES)) : nullptr;
}

void capture_frame(const amiga::Machine& machine, const game::SceneCapture& capture, Frame& out) {
  static uint64_t serial = 0;  // only the thread of the machine gets here
  out.serial = ++serial;
  out.framebuffer = machine.framebuffer();
  out.lines = machine.lines();
  const game::Scene* scene = displayed_scene(machine, capture);
  if (scene && capture.world()) {
    out.has_scene = true;
    out.scene_buffer = scene->buffer;
    out.overlay = scene->overlay;
    if (out.world_serial != capture.world_serial()) {
      out.world = capture.world_ptr();
      out.world_serial = capture.world_serial();
    }
  } else {
    out.has_scene = false;
    out.scene_buffer = 0;
    out.world.reset();
    out.world_serial = 0;
  }
}

// Above the picture of the cockpit there are the lap information and messages.
constexpr int HUD_LINES = 116;
// So much wider are the mirrors next to its picture.
constexpr int GLASS_BEYOND = 14;

// ---- picture --------------------------------------------------------------

bool Renderer::find_mirrors(const Frame& frame, int width) const {
  // Above the cars' heads the original has plain sky in both; messages or
  // another cockpit do not.
  for (int y = GLASS_TOP; y < GLASS_TOP + GLASS_H; ++y) {
    const amiga::LineInfo& line = frame.lines[size_t(y)];
    if (line.planes != 4 || line.plane0 != frame.scene_buffer + uint32_t(y * game::ROW_BYTES)) return false;
    if (y >= GLASS_TOP + 4) continue;
    const uint32_t sky = rgb(line.palette[11]);
    const uint32_t* row = &frame.framebuffer[size_t(y) * amiga::FB_W];
    for (int x = 0; x < 2 * width; ++x)
      if ((row[x] & 0xFFFFFF) != sky || (row[amiga::FB_W - 1 - x] & 0xFFFFFF) != sky) return false;
  }
  return true;
}

void Renderer::prepare(const Frame& frame, const game::Snapshot* snapshot, Look look) {
  using namespace game;
  if (frame.framebuffer.size() < size_t(amiga::FB_W * amiga::FB_H)) return;
  const bool in_scene = snapshot && frame.has_scene && frame.world;
  const auto& lines = frame.lines;
  in_car_ = in_scene && snapshot->cockpit && find_mirrors(frame, GLASS_W);
  cockpit_beside_ = in_car_ || (in_scene && snapshot->cockpit && find_mirrors(frame, GLASS_BEYOND));
  in_mirrors_ = in_car_ && look.mirrors;
  // Between two pictures of the game only the scene moves on.
  if (!frame.serial || frame.serial != prepared_ || in_scene != prepared_in_scene_ || in_mirrors_ != prepared_mirrors_) {
    prepared_ = frame.serial;
    prepared_in_scene_ = in_scene;
    prepared_mirrors_ = in_mirrors_;
    const bool all = pixels_.size() != frame.framebuffer.size();
    pixels_.resize(frame.framebuffer.size());
    f.ActiveTexture(GL_TEXTURE0);
    f.BindTexture(GL_TEXTURE_2D, screen_tex_.id);
    if (all) f.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA4, amiga::FB_W, amiga::FB_H, 0, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, nullptr);
    std::array<uint32_t, amiga::FB_W> row;
    int first = 0;  // of the changed lines that are not in the texture yet
    screen_buf_.clear();
    auto send = [&](int end) {
      if (!screen_buf_.empty())
        f.TexSubImage2D(GL_TEXTURE_2D, 0, 0, first, amiga::FB_W, end - first, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, screen_buf_.data());
      screen_buf_.clear();
      first = end + 1;
    };
    for (int y = 0; y < amiga::FB_H; ++y) {
      const uint32_t* from = &frame.framebuffer[size_t(y) * amiga::FB_W];
      const amiga::LineInfo& line = lines[size_t(y)];
      const bool in_view = in_scene && y >= VIEW_TOP && y < VIEW_TOP + VIEW_H && line.planes == 4 &&
                           line.plane0 == frame.scene_buffer + uint32_t(y * ROW_BYTES);
      if (in_view) {
        // A bit of the mask for two pixels. The others are of the original's
        // scene: left out, so that most lines stay the same.
        const uint8_t* mask = &frame.overlay[size_t(y * ROW_BYTES)];
        for (int x = 0; x < amiga::FB_W; x += 16, ++mask) {
          if (!*mask) { std::fill_n(&row[size_t(x)], 16, 0u); continue; }
          for (int i = 0; i < 16; ++i) row[size_t(x + i)] = *mask & (0x80 >> (i >> 1)) ? from[x + i] | 0xFF000000 : 0;
        }
      } else {
        for (int x = 0; x < amiga::FB_W; ++x) row[size_t(x)] = from[x] | 0xFF000000;
      }
      if (in_mirrors_ && y >= GLASS_TOP && y < GLASS_TOP + GLASS_H)
        for (int x = 0; x < 2 * GLASS_W; ++x) row[size_t(x)] = row[size_t(amiga::FB_W - 1 - x)] = 0;
      uint32_t* old = &pixels_[size_t(y) * amiga::FB_W];
      if (!all && std::memcmp(old, row.data(), sizeof row) == 0) { send(y); continue; }
      std::memcpy(old, row.data(), sizeof row);
      // The Amiga has 4 bits for each color, so nothing is lost.
      const size_t at = screen_buf_.size();
      screen_buf_.resize(at + row.size());
      uint16_t* to = &screen_buf_[at];
      for (size_t x = 0; x < row.size(); ++x)
        to[x] = uint16_t((row[x] >> 8 & 0xF000) | (row[x] >> 4 & 0x0F00) | (row[x] & 0x00F0) | row[x] >> 28);
    }
    send(amiga::FB_H);
    if (in_scene) upload_world(*frame.world, frame.world_serial), upload_palette(frame.lines, *frame.world);
  }
  in_scene_ = in_scene;
  mirrors_ready_ = false;
  if (!in_scene) return;
  camera_ = snapshot->camera;
  steering_ = snapshot->steering;
  damaged_wheels_ = snapshot->damaged_wheels;
  wheel_turns_ = snapshot->wheel_turns;
  wheel_speed_ = snapshot->wheel_speed;
  session_ = snapshot->session;
  std::copy_n(snapshot->color, 2, own_color_);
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
  side_buf_.resize(size_t(SIDE_W * amiga::FB_H));
  for (int side = 0; side < 2; ++side) {
    std::fill(side_buf_.begin(), side_buf_.end(), 0u);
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
        side_buf_[size_t(y * SIDE_W + (side ? d : SIDE_W - 1 - d))] = c;
      }
    }
    f.ActiveTexture(GL_TEXTURE0);
    upload_tex(side_tex_[side], SIDE_W, amiga::FB_H, side_buf_.data());
  }
}

// Into the given part of the current framebuffer.
void Renderer::draw_mirror(const View& view, Look look, int x, int y, int w, int h, const View* seat) {
  f.Viewport(x, y, w, h);
  f.Enable(GL_SCISSOR_TEST);
  f.Scissor(x, y, w, h);
  f.Clear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  constexpr float ROW = float(game::VIEW_TOP + game::VIEW_H / 2);
  if (seat) draw_own_car(view, *seat, look, w, true, 0, ROW);
  draw_scene(view, look, w, seat, 0, ROW);
  f.Disable(GL_SCISSOR_TEST);
}

void Renderer::begin_picture(int w, int h, bool to_window) {
  if (!to_window) resize(w, h);
  f.Viewport(0, 0, w, h);
  f.Disable(GL_SCISSOR_TEST);
  f.Disable(GL_BLEND);
  f.BindFramebuffer(GL_FRAMEBUFFER, to_window ? 0u : multisampled_.fbo);
  f.ClearColor(0, 0, 0, 1);
  f.clear_depth(0);
  f.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

void Renderer::invalidate_depth(unsigned fbo) {
  if (!f.InvalidateFramebuffer) return;
  f.BindFramebuffer(GL_FRAMEBUFFER, fbo);
  const GLenum att[] = {GL_DEPTH_STENCIL_ATTACHMENT};
  f.InvalidateFramebuffer(GL_FRAMEBUFFER, 1, att);
}

void Renderer::resolve(unsigned target_fbo) {
  invalidate_depth(multisampled_.fbo);
  f.BindFramebuffer(GL_READ_FRAMEBUFFER, multisampled_.fbo);
  f.BindFramebuffer(GL_DRAW_FRAMEBUFFER, target_fbo);
  f.BlitFramebuffer(0, 0, w_, h_, 0, 0, w_, h_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  f.BindFramebuffer(GL_FRAMEBUFFER, target_fbo);
  f.Enable(GL_BLEND);
  f.BindVertexArray(empty_vao_);
  f.ActiveTexture(GL_TEXTURE0);
}

void Renderer::render(const Frame& frame, const game::Snapshot* snapshot, Look look, const Window& window, int w, int h, bool to_screen) {
  using namespace game;
  prepare(frame, snapshot, look);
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

  const bool to_window = to_screen && to_window_;
  begin_picture(w, h, to_window);
  if (in_scene_) {
    f.Viewport(sx, by, sw, bh);
    f.Enable(GL_SCISSOR_TEST);
    // The original's picture hides what is above its view, and below unless
    // something else is there.
    const int low = in_car || sx < bx ? by : below(VIEW_TOP + VIEW_H), high = above(VIEW_TOP);
    f.Scissor(sx, low, sw, high - low);
    const float lines = float(amiga::FB_H) / float(bh);
    const float first = float(amiga::FB_H) + float(by) * lines;
    if (in_car) draw_own_car(view, seat, look, sw, window.real_mirrors, lines, first);
    draw_scene(view, look, sw, in_car ? &seat : nullptr, lines, first);
    f.Disable(GL_SCISSOR_TEST);
  }
  if (in_mirrors_ && !in_car) {
    const int gw = (bw * GLASS_W + 319) / 320, low = below(GLASS_TOP + GLASS_H), high = above(GLASS_TOP);
    const int wider = sides ? GLASS_BEYOND : 0, more = bw * wider / 320;
    draw_mirror(mirror_view(camera_, false, wider), look, bx - more, low, gw + more, high - low);
    draw_mirror(mirror_view(camera_, true, wider), look, bx + bw - gw, low, gw + more, high - low);
  }
  if (to_window) {
    f.Enable(GL_BLEND);
    f.BindVertexArray(empty_vao_);
    f.ActiveTexture(GL_TEXTURE0);
  } else {
    resolve(to_screen ? 0u : resolved_.fbo);
  }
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
      f.BindTexture(GL_TEXTURE_2D, side_tex_[i].id);
      f.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
  }
  f.Viewport(bx, by, bw, bh);
  // With the car in 3D only what is above the picture of the cockpit.
  const int bottom = in_car ? below(HUD_LINES) : by;
  f.Scissor(bx, bottom, bw, by + bh - bottom);
  f.UseProgram(screen_program_);
  f.BindTexture(GL_TEXTURE_2D, screen_tex_.id);
  f.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  f.Disable(GL_SCISSOR_TEST);
  if (menu_) {
    f.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    f.BindTexture(GL_TEXTURE_2D, menu_tex_.id);
    f.DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    f.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  }
}

// ---- headset --------------------------------------------------------------

void Renderer::draw_mirrors(const std::array<View, 2>& views, Look look, const View* seat) {
  // On a handheld's small screen each is some 100 pixels wide.
  const int GW = handheld_ ? 256 : 640, GH = handheld_ ? 116 : 288;
  // One after the other there, except for the first time.
  const bool both = !handheld_ || mirrors_w_ != 2 * GW;
  resize_mirrors(2 * GW, GH);
  next_mirror_ = !next_mirror_;
  const int first = both ? 0 : int(next_mirror_), last = both ? 1 : first;
  f.BindFramebuffer(GL_FRAMEBUFFER, mirrors_multisampled_.fbo);
  f.Disable(GL_SCISSOR_TEST);
  f.ClearColor(0, 0, 0, 1);
  f.clear_depth(0);
  f.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  for (int i = first; i <= last; ++i) draw_mirror(views[size_t(i)], look, i * GW, 0, GW, GH, seat);
  invalidate_depth(mirrors_multisampled_.fbo);
  f.BindFramebuffer(GL_READ_FRAMEBUFFER, mirrors_multisampled_.fbo);
  f.BindFramebuffer(GL_DRAW_FRAMEBUFFER, mirrors_resolved_.fbo);
  // In a rectangle of its own each: a multisampled one has to be the same on both sides.
  for (int i = first; i <= last; ++i) f.BlitFramebuffer(i * GW, 0, (i + 1) * GW, GH, i * GW, 0, (i + 1) * GW, GH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  f.ActiveTexture(GL_TEXTURE0);
  f.BindTexture(GL_TEXTURE_2D, mirrors_tex_);
  if (!handheld_) f.GenerateMipmap(GL_TEXTURE_2D);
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
    constexpr float ROW = float(game::VIEW_TOP + game::VIEW_H / 2);
    if (in_car) draw_own_car(view, seat, look, w, stereo, 0, ROW);
    draw_scene(view, look, w, in_car ? &seat : nullptr, 0, ROW);
  }
  resolve(resolved_.fbo);
  // In the 3D view the screen's pixels are where the original has them: the
  // cockpit fits the road. Menus are seen from further away.
  const View screen = screen_view({});
  f.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  if (in_scene_) {
    const float d = room.distance;
    if (in_car) {
      const float bottom = screen.top - HUD_LINES * (screen.top - screen.bottom) / 200;
      draw_panel(eye, screen_tex_.id, d, screen.left * d, screen.right_edge * d, screen.top * d, bottom * d, {0, 0, 1, HUD_LINES / 200.0f});
    } else if (in_mirrors_) {
      const float line = (screen.top - screen.bottom) / 200, top = screen.top - GLASS_TOP * line, bottom = top - GLASS_H * line;
      const float width = GLASS_W / 160.0f;
      // The picture is upside down, and has a half for each side.
      draw_panel(eye, mirrors_tex_, d, screen.left * d, (screen.left + width) * d, top * d, bottom * d, {0, 1, 0.5f, 0});
      draw_panel(eye, mirrors_tex_, d, (screen.right_edge - width) * d, screen.right_edge * d, top * d, bottom * d, {0.5f, 1, 1, 0});
    }
    if (!in_car) draw_panel(eye, screen_tex_.id, d, screen.left * d, screen.right_edge * d, screen.top * d, screen.bottom * d);
  } else {
    draw_panel(eye, screen_tex_.id, 2, -1.2f, 1.2f, 0.9f, -0.9f);
  }
  if (menu_) {
    const float d = room.distance * 0.9f;
    draw_panel(eye, menu_tex_.id, d, -0.6f * d, 0.6f * d, 0.45f * d, -0.45f * d);
  }
  f.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  return resolved_.fbo;
}

void Renderer::draw_panel(const Eye& e, unsigned tex, float distance, float left, float right, float top, float bottom,
                          std::array<float, 4> part) {
  f.UseProgram(panel_program_);
  auto vec = [](int loc, game::Vec3 a) { f.Uniform3f(loc, a.x, a.y, a.z); };
  vec(panel_u_.eye, e.at);
  vec(panel_u_.right, e.right);
  vec(panel_u_.up, e.up);
  vec(panel_u_.forward, e.forward);
  f.Uniform4f(panel_u_.edges, e.left, e.right_edge, e.bottom, e.top);
  f.Uniform4f(panel_u_.panel, left, right, top, bottom);
  f.Uniform1f(panel_u_.panel_distance, distance);
  f.Uniform4f(panel_u_.part, part[0], part[1], part[2], part[3]);
  f.Uniform1i(panel_u_.picture, tex == mirrors_tex_ || tex == menu_tex_.id);
  f.Uniform1i(panel_u_.premultiplied, tex == menu_tex_.id);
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

void Renderer::set_menu(const uint32_t* pixels, int w, int h, unsigned revision) {
  menu_ = pixels != nullptr;
  if (!menu_ || revision == menu_revision_) return;
  menu_revision_ = revision;
  f.ActiveTexture(GL_TEXTURE0);
  upload_tex(menu_tex_, w, h, pixels);
}

void Renderer::draw(const Frame& frame, const game::Snapshot* snapshot, Look look, const Window& window, int w, int h) {
  if (w < 4 || h < 3 || frame.framebuffer.size() < size_t(amiga::FB_W * amiga::FB_H)) return;
  render(frame, snapshot, look, window, w, h, true);
  // The swap may first wait for the display. The GPU can start before that.
  if (handheld_) f.Flush();
}

std::vector<uint32_t> Renderer::picture(const Frame& frame, const game::Snapshot* snapshot, Look look, const Window& window, int w, int h) {
  render(frame, snapshot, look, window, w, h, false);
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
