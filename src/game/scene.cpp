// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/scene.hpp"

#include <algorithm>
#include <cmath>

namespace game {

namespace {

// Addresses of the game's routines when loaded by the emulated machine with
// 1 MB of chip RAM. The code is relocatable: all are used relative to where
// the point transform is found. The first word of each is checked.
enum : uint32_t {
  POINT_TRANSFORM = 0x9362C,
  VIEW_SETUP      = 0x9334C,  // camera position and angles in d0-d5
  BACKGROUND      = 0x94CC6,
  POLYLINES_TRACK = 0x9CAA6,
  POLYLINES_WORLD = 0x9CBD4,
  POLYLINES_DIR   = 0x9CD02,
  TRACK_COLOR     = 0x9CE74,  // d0 = color of the track lines that follow
  TRACK_LINES     = 0x9CE8C,  // a2 = list, d2 = count - 1
  SEGMENTS        = 0x9CE96,
  QUADS           = 0x9CF68,
  POLYGONS_TRACK  = 0x9D188,
  POLYGONS_WORLD  = 0x9D200,
  POLYGONS_DIR    = 0x9D278,
  POLYGONS_CROWD  = 0x9D30A,
  POLYGONS_DITHER = 0x9D382,
  CIRCLE          = 0x9D3FA,
  CAR             = 0x94FE2,
};
struct Hook { uint32_t addr; uint16_t opcode; };
constexpr Hook HOOKS[] = {
    {VIEW_SETUP, 0x33C0}, {BACKGROUND, 0xD040}, {POLYLINES_TRACK, 0x7000}, {POLYLINES_WORLD, 0x7000},
    {POLYLINES_DIR, 0x7000}, {TRACK_COLOR, 0x4EB9}, {TRACK_LINES, 0x6000}, {SEGMENTS, 0x4EB9},
    {QUADS, 0x7000}, {POLYGONS_TRACK, 0x7000}, {POLYGONS_WORLD, 0x7000}, {POLYGONS_DIR, 0x7000},
    {POLYGONS_CROWD, 0x7000}, {POLYGONS_DITHER, 0x7000}, {CIRCLE, 0x7000}, {CAR, 0x48E7},
};

// Instructions whose operand is the address of a variable or table.
enum : uint32_t {
  REF_BUFFER = 0x944BC,        // pointer to the screen being drawn
  REF_CAMERA = 0x93546,        // position, 3 words
  REF_MATRIX = 0x9354E,        // 3x3 words
  REF_GRID_LIST = 0x9D0E2,     // polygon list whose points are generated
  REF_PATTERN_SHIFT = 0x94906,
  REF_CAR_SCALE = 0xA959A,     // pointers to scaling tables; the first is 1:1
};
struct CarPictures {
  uint32_t table, depths;  // instructions, as above
  uint32_t stride, levels;
  float tolerance;         // larger: stay closer to the original's choice
};
constexpr CarPictures CARS_NEAR = {0xA95A4, 0xA9558, 64, 21, 500};    // seen from the track
constexpr CarPictures CARS_HIGH = {0xA9760, 0xA9714, 128, 11, 3000};  // seen from above
constexpr uint32_t REF_PATTERNS[PATTERNS] = {0x94474, 0x94486, 0x94492};

constexpr int CODE_BYTES = 86;
constexpr uint64_t CODE_HASH = 0xFAEA72B15287ED3Eull;

constexpr int SKY = 11, GROUND = 7;
// The original rounds towards the center at line 62: half a line on average.
// Pixels per unit of x/z and y/z, and the center of the view.
constexpr float SCALE_X = 160, SCALE_Y = 62, CENTER_X = 160, CENTER_Y = 62.5f;
// The up axis of the view is stretched for the projection.
constexpr float STRETCH_Y = 17617.0f / 8192;
constexpr float NEAR = 0.5f;
constexpr float MIN_THICKNESS = 0.8f;  // of polygons, in lores pixels

uint64_t fnv(const uint8_t* p, int n) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (int i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}

uint8_t opacity(int pattern) {
  // Solid and the dither patterns with 1/2, 1/4 and 1/8 of the pixels set.
  constexpr uint8_t A[4] = {255, 128, 64, 32};
  return A[pattern & 3];
}

}  // namespace

SceneCapture::SceneCapture(amiga::Machine& machine) : m_(machine) {
  m_.set_observer(this);
}

bool SceneCapture::find_code() {
  const uint8_t* ram = m_.ram;
  for (uint32_t a = 0; a + CODE_BYTES < m_.ram_size; a += 2) {
    if (ram[a] != 0xD8 || ram[a + 1] != 0x59 || ram[a + 2] != 0xDA || ram[a + 3] != 0x59) continue;
    if (fnv(ram + a, CODE_BYTES) != CODE_HASH) continue;
    delta_ = a - POINT_TRANSFORM;
    for (const Hook& h : HOOKS)
      if (m_.read16(code(h.addr)) != h.opcode) return false;
    return true;
  }
  return false;
}

void SceneCapture::detach() {
  attached_ = drawing_ = false;
  current_ = nullptr;
  scenes_[0] = scenes_[1] = Scene{};
  m_.clear_hooks();
  m_.watch_size = 0;
}

void SceneCapture::update() {
  if (attached_) {
    if (fnv(m_.ram + code(POINT_TRANSFORM), CODE_BYTES) != CODE_HASH) detach();
  } else if (m_.frame_count() % 30 == 0 && find_code()) {
    attached_ = true;
    for (const Hook& h : HOOKS) m_.hook(code(h.addr));
  }
}

const Scene* SceneCapture::scene(uint32_t buffer) const {
  for (const Scene& s : scenes_)
    if (s.serial && s.buffer == buffer) return &s;
  return nullptr;
}

// ---- following the game ---------------------------------------------------

void SceneCapture::begin_scene() {
  uint32_t buffer = m_.read32(operand(REF_BUFFER)) & 0xFFFFFF;
  current_ = nullptr;
  if (buffer + BUFFER_BYTES > m_.ram_size) return;
  for (Scene& s : scenes_)
    if (s.serial && s.buffer == buffer) current_ = &s;
  if (!current_) {
    current_ = scenes_[0].serial <= scenes_[1].serial ? &scenes_[0] : &scenes_[1];
    current_->buffer = buffer;
    current_->overlay.fill(0xFF);
  }
  current_->serial = ++serial_;
  current_->triangles.clear();
  current_->pattern_used.fill(false);

  uint32_t lo = ~0u, hi = 0;
  for (const Scene& s : scenes_)
    if (s.serial) { lo = std::min(lo, s.buffer); hi = std::max(hi, s.buffer + BUFFER_BYTES); }
  m_.watch_start = lo;
  m_.watch_size = hi - lo;
}

// Until the routine just entered returns, everything drawn belongs to the scene.
void SceneCapture::enter_drawing() {
  drawing_ = true;
  return_sp_ = m_.cpu.a[7] + 4;
  return_pc_ = m_.read32(m_.cpu.a[7]) & 0xFFFFFF;
  m_.hook(return_pc_);
}

void SceneCapture::memory_write(uint32_t addr, uint16_t opaque) {
  for (Scene& s : scenes_) {
    uint32_t offset = addr - s.buffer;
    if (!s.serial || offset >= uint32_t(BUFFER_BYTES)) continue;
    uint8_t* mask = &s.overlay[offset % PLANE_BYTES];
    if (drawing_) {
      mask[0] &= uint8_t(~(opaque >> 8));
      mask[1] &= uint8_t(~opaque);
    } else {
      mask[0] |= uint8_t(opaque >> 8);
      mask[1] |= uint8_t(opaque);
    }
  }
}

void SceneCapture::execute(amiga::Machine&, uint32_t pc) {
  const m68k::Cpu& c = m_.cpu;
  if (drawing_ && pc == return_pc_ && c.a[7] == return_sp_) drawing_ = false;
  const uint32_t at = pc - delta_;
  if (at == VIEW_SETUP) { begin_scene(); return; }
  if (!current_) return;
  if (at == TRACK_COLOR) { track_color_ = int(c.d[0] & 15); return; }
  if (drawing_) return;  // a routine that uses another one
  if (std::none_of(std::begin(HOOKS), std::end(HOOKS), [at](const Hook& h) { return h.addr == at; })) return;
  enter_drawing();
  load_camera();

  const uint32_t list = c.a[2];
  const int count = m_.read8(list) + 1, color = m_.read8(list + 1) & 15;
  switch (at) {
    case BACKGROUND: background(); break;
    case POLYLINES_TRACK: polylines(list + 2, count, color, Points::Track); break;
    case POLYLINES_WORLD: polylines(list + 2, count, color, Points::World); break;
    case POLYLINES_DIR: polylines(list + 2, count, color, Points::Direction); break;
    case TRACK_LINES: polylines(list, int(c.d[2] & 0xFFFF) + 1, track_color_, Points::Track); break;
    case SEGMENTS: segments(list, int(c.d[2] & 0xFFFF) + 1, int(c.d[0] & 15)); break;
    case QUADS: quads(list); break;
    case POLYGONS_TRACK: polygons(list, Points::Track, 255, false); break;
    case POLYGONS_WORLD: polygons(list, Points::World, 255, false); break;
    case POLYGONS_DIR: polygons(list, Points::Direction, 255, false); break;
    case POLYGONS_CROWD: polygons(list, Points::Track, 255, true); break;
    case POLYGONS_DITHER: polygons(list, Points::Track, opacity(1), false); break;
    case CIRCLE: circle(list); break;
    case CAR: car(); break;
  }
}

// ---- points ---------------------------------------------------------------

void SceneCapture::load_camera() {
  uint32_t cam = operand(REF_CAMERA), mat = operand(REF_MATRIX);
  for (uint32_t i = 0; i < 3; ++i) {
    camera_[i] = word(cam + i * 2);
    // Stored as forward, right, up; 2.14 fixed point, up has one bit less.
    matrix_[i][2] = float(word(mat + i * 6)) / 16384;
    matrix_[i][0] = float(word(mat + i * 6 + 2)) / 16384;
    matrix_[i][1] = float(word(mat + i * 6 + 4)) / 8192;
  }
}

// For steep views the game halves the matrix to avoid overflows.
bool SceneCapture::halved() const { return m_.read8(operand(REF_MATRIX) - 18) & 1; }

SceneCapture::Vec SceneCapture::transform(const int d[3]) const {
  auto axis = [&](int k) {
    return float(d[0]) * matrix_[0][k] + float(d[1]) * matrix_[1][k] + float(d[2]) * matrix_[2][k];
  };
  return {axis(0), axis(1), axis(2)};
}

SceneCapture::Vec SceneCapture::record(uint32_t rec) const {
  return {float(word(rec + 4)), float(word(rec + 6)), float(word(rec + 2))};
}

SceneCapture::Vec SceneCapture::point(Points kind, uint16_t offset) const {
  const uint32_t p = m_.cpu.a[4] + offset;
  int d[3];
  for (uint32_t i = 0; i < 3; ++i) {
    int v = word(p + 2 + i * 2);
    // Track points share a table of 15 bit coordinates.
    if (kind == Points::Track) v = int16_t(m_.read16(m_.cpu.a[5] + uint32_t(v)) << 1) >> 1;
    d[i] = kind == Points::Direction ? v : int16_t(v - camera_[i]);
  }
  return transform(d);
}

// ---- drawing routines -----------------------------------------------------

// Sky and ground, divided by the horizon.
void SceneCapture::background() {
  Vertex sky{0, 0, SKY, 255, 0}, ground{0, 0, GROUND, 255, 0};
  std::vector<Vertex> v(4, sky);
  v[1].x = v[2].x = VIEW_W;
  v[0].y = v[1].y = -2;  // leave no smoothed edge inside the view
  v[2].y = v[3].y = VIEW_H + 2;
  fan(v);
  // World "up" as seen along the line of sight through a pixel.
  auto height = [this](const Vertex& p) {
    return matrix_[2][2] + matrix_[2][0] * (p.x - CENTER_X) / SCALE_X
         + matrix_[2][1] * (CENTER_Y - p.y) / (SCALE_Y * STRETCH_Y * STRETCH_Y);
  };
  std::vector<Vertex> out;
  for (size_t i = 0; i < 4; ++i) {
    Vertex a = v[i], b = v[(i + 1) % 4];
    a.color = b.color = GROUND;
    float ha = height(a), hb = height(b);
    if (ha <= 0) out.push_back(a);
    if ((ha <= 0) != (hb <= 0)) {
      float t = ha / (ha - hb);
      ground.x = a.x + (b.x - a.x) * t;
      ground.y = a.y + (b.y - a.y) * t;
      out.push_back(ground);
    }
  }
  fan(out);
}

// Lists of { count - 2, first point, ... }.
void SceneCapture::polylines(uint32_t p, int count, int color, Points kind) {
  while (count-- > 0) {
    int n = m_.read16(p) + 1;
    if (n > 256) return;
    Vec last = point(kind, m_.read16(p + 2));
    p += 4;
    for (; n > 0; --n, p += 2) {
      Vec next = point(kind, m_.read16(p));
      line(last, next, color);
      last = next;
    }
  }
}

void SceneCapture::segments(uint32_t p, int count, int color) {
  for (; count > 0; --count, p += 4) line(point(Points::Track, m_.read16(p)), point(Points::Track, m_.read16(p + 2)), color);
}

void SceneCapture::polygons(uint32_t p, Points kind, int alpha, bool crowd) {
  int count = m_.read8(p) + 1, color = m_.read8(p + 1);
  Vertex style{0, 0, uint8_t(color & 15), uint8_t(alpha), 0};
  if (crowd) {
    int n = color == 0 ? 0 : color == 8 ? 1 : 2;
    load_pattern(n);
    style.pattern = uint8_t(n + 1);
  }
  // The points of this list were computed by its caller.
  const bool generated = p == operand(REF_GRID_LIST);
  p += 2;
  std::vector<Vec> points;
  while (count-- > 0) {
    int n = m_.read16(p) + 2;
    if (n > 256) return;
    p += 2;
    points.clear();
    for (; n > 0; --n, p += 2) {
      uint16_t offset = m_.read16(p);
      points.push_back(generated ? record(m_.cpu.a[3] + m_.read16(m_.cpu.a[4] + offset)) : point(kind, offset));
    }
    polygon(points, style);
  }
}

// A strip: each quadrilateral starts with the last two points of the one before.
void SceneCapture::quads(uint32_t list) {
  int count = m_.read8(list) + 1;
  Vertex style{0, 0, uint8_t(m_.read8(list + 1) & 15), 255, 0};
  uint32_t p = m_.cpu.a[4] + m_.read16(list + 2);
  for (; count > 0; --count, p += 4) {
    std::vector<Vec> points;
    for (uint32_t i = 0; i < 4; ++i) points.push_back(point(Points::Track, m_.read16(p + i * 2)));
    polygon(points, style);
  }
}

// Smoke and dust.
void SceneCapture::circle(uint32_t p) {
  Vertex style{0, 0, uint8_t(m_.read8(p + 1) & 15), opacity(m_.read8(p)), 0};
  Vec c = point(Points::World, m_.read16(p + 2));
  if (c.z < 4) return;
  float r = float(m_.read16(p + 4)) * (halved() ? 0.5f : 1.0f) * SCALE_X / c.z;
  Vertex center = project(c, style);
  if (r > 4096 || std::abs(center.x) > 8192 || std::abs(center.y) > 8192) return;
  r = std::max(r, 0.5f);
  int n = std::clamp(int(r * 4), 12, 96);
  std::vector<Vertex> v;
  for (int i = 0; i < n; ++i) {
    float a = float(i) * 6.2831853f / float(n);
    Vertex q = center;
    q.x += std::cos(a) * r;
    q.y += std::sin(a) * r;
    v.push_back(q);
  }
  fan(v);
}

// Cars are pictures made of horizontal spans, kept for several distances and
// directions. A picture for a shorter distance has more detail but also more
// perspective, so one that is only somewhat closer is used.
void SceneCapture::car() {
  const m68k::Cpu& c = m_.cpu;
  const uint32_t picture = c.a[0], direction = c.d[2] & 0x7C;
  Vec at = record(c.a[3] + (c.d[6] & 0xFFFF));
  const float distance = at.z;  // already doubled again if halved
  if (halved()) at.z /= 2;
  if (at.z < 1) return;

  uint32_t shape = 0;
  float depth = 0;
  for (const CarPictures& t : {CARS_NEAR, CARS_HIGH}) {
    const uint32_t table = operand(t.table), depths = operand(t.depths);
    auto entry = [&](uint32_t level) { return m_.read32(table + level * t.stride + direction); };
    uint32_t level = 0;
    while (level < t.levels && entry(level) != picture) ++level;
    if (level == t.levels) continue;
    const float closer = 1 / (1 / distance + 1 / t.tolerance);
    while (level + 1 < t.levels && float(word(depths + level * 2)) > closer) ++level;
    shape = entry(level);
    depth = float(word(depths + level * 2));
    break;
  }
  if (!shape) return;
  const float cx = CENTER_X + SCALE_X * at.x / at.z, cy = CENTER_Y - SCALE_Y * at.y / at.z;
  const float scale = std::min(1.0f, depth / distance);
  const bool mirrored = c.d[7] & 0x8000;
  const uint32_t columns = m_.read32(operand(REF_CAR_SCALE));

  auto column = [&](uint32_t addr) { return float(word(columns + m_.read8(addr) * 2u)) / 2; };
  uint32_t p = shape;
  int parts = m_.read8(p++);
  for (; parts > 0; --parts) {
    int color = m_.read8(p), top = m_.read8(p + 1), rows = m_.read8(p + 2);
    p += 3;
    if (color == 12) color = int(c.d[3] >> 8 & 15);  // the team's colors
    else if (color == 9) color = int(c.d[3] & 15);
    auto vertex = [&](float x, float y) {
      // Pictures are centered on column 0 and row 62.
      return Vertex{cx + (mirrored ? -x : x) * scale, cy + (y - 62) * scale, uint8_t(color & 15), 255, 0};
    };
    // Edges run through the middles of the spans, except where they jump.
    struct Span { float l, r; };
    auto span = [&](int i) { return Span{column(p + uint32_t(i) * 2), column(p + uint32_t(i) * 2 + 1) + 1}; };
    auto between = [](float own, float other) { return std::abs(own - other) > 6 ? own : (own + other) / 2; };
    for (int i = 0; i < rows; ++i) {
      const Span s = span(i), above = span(std::max(i - 1, 0)), below = span(std::min(i + 1, rows - 1));
      const float y = float(top + i);
      fan({vertex(between(s.l, above.l), y), vertex(between(s.r, above.r), y), vertex(s.r, y + 0.5f), vertex(s.l, y + 0.5f)});
      fan({vertex(s.l, y + 0.5f), vertex(s.r, y + 0.5f), vertex(between(s.r, below.r), y + 1), vertex(between(s.l, below.l), y + 1)});
    }
    p += uint32_t(rows) * 2;
  }
}

// The blitter reads the pattern with an address made from the screen
// position, which scrambles it into noise. This repeats that.
void SceneCapture::load_pattern(int n) {
  Scene& s = *current_;
  if (s.pattern_used[size_t(n)]) return;
  s.pattern_used[size_t(n)] = true;
  auto& out = s.pattern[size_t(n)];
  out.assign(size_t(VIEW_W * VIEW_H), 0);
  const uint32_t base = operand(REF_PATTERNS[n]);
  const int shift = word(operand(REF_PATTERN_SHIFT));
  for (int y = 0; y < VIEW_H; ++y) {
    int row = int((s.buffer + uint32_t((VIEW_TOP + y) * ROW_BYTES)) & 0xFF) + shift;
    for (int x = 0; x < VIEW_W; ++x) {
      int color = 0;
      for (int plane = 0; plane < 4; ++plane)
        color |= (m_.read8(base + uint32_t(row + x / 8 + plane * 1080)) >> (7 - x % 8) & 1) << plane;
      out[size_t(y * VIEW_W + x)] = uint8_t(color);
    }
  }
}

// ---- triangles ------------------------------------------------------------

Vertex SceneCapture::project(const Vec& p, Vertex style) {
  style.x = CENTER_X + SCALE_X * p.x / p.z;
  style.y = CENTER_Y - SCALE_Y * p.y / p.z;
  return style;
}

void SceneCapture::fan(const std::vector<Vertex>& v) {
  auto& out = current_->triangles;
  for (size_t i = 2; i < v.size(); ++i) {
    out.push_back(v[0]);
    out.push_back(v[i - 1]);
    out.push_back(v[i]);
  }
}

namespace {

// Distance to the clipping planes: near, and twice the view on each side.
template <class V>
float side(const V& p, int plane) {
  switch (plane) {
    case 0: return p.z - NEAR;
    case 1: return 2 * p.z - p.x;
    case 2: return 2 * p.z + p.x;
    case 3: return 2 * p.z - p.y;
    default: return 2 * p.z + p.y;
  }
}

template <class V>
V mix(const V& a, const V& b, float t) {
  return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

}  // namespace

void SceneCapture::polygon(const std::vector<Vec>& points, Vertex style) {
  std::vector<Vec> in = points, out;
  for (int plane = 0; plane < 5; ++plane) {
    out.clear();
    for (size_t i = 0; i < in.size(); ++i) {
      const Vec &a = in[i], &b = in[(i + 1) % in.size()];
      float da = side(a, plane), db = side(b, plane);
      if (da >= 0) out.push_back(a);
      if ((da >= 0) != (db >= 0)) out.push_back(mix(a, b, da / (da - db)));
    }
    in.swap(out);
  }
  std::vector<Vertex> v;
  for (const Vec& p : in) v.push_back(project(p, style));
  fan(v);
  // The original fills every pixel an edge touches, so that polygons seen from
  // the side (lines on the road) never vanish. Widen thin ones to match.
  if (style.alpha < 255 || v.size() < 3) return;
  float area = 0, around = 0;
  for (size_t i = 0; i < v.size(); ++i) {
    const Vertex &a = v[i], &b = v[(i + 1) % v.size()];
    area += a.x * b.y - b.x * a.y;
    around += std::hypot(b.x - a.x, b.y - a.y);
  }
  const float missing = MIN_THICKNESS - (around > 0 ? std::abs(area) / around : 0);
  if (missing <= 0) return;
  for (size_t i = 0; i < v.size(); ++i) stroke(v[i], v[(i + 1) % v.size()], missing);
}

// Lines are one lores pixel wide.
void SceneCapture::line(const Vec& from, const Vec& to, int color) {
  Vec a = from, b = to;
  for (int plane = 0; plane < 5; ++plane) {
    float da = side(a, plane), db = side(b, plane);
    if (da < 0 && db < 0) return;
    if (da < 0) a = mix(a, b, da / (da - db));
    else if (db < 0) b = mix(a, b, da / (da - db));
  }
  Vertex style{0, 0, uint8_t(color & 15), 255, 0};
  stroke(project(a, style), project(b, style), 1);
}

void SceneCapture::stroke(const Vertex& p, const Vertex& q, float width) {
  float dx = q.x - p.x, dy = q.y - p.y, len = std::hypot(dx, dy);
  if (len < 1e-3f) { dx = 1; dy = 0; len = 1; }
  dx *= width / 2 / len;
  dy *= width / 2 / len;
  auto corner = [](Vertex v, float x, float y) { v.x += x; v.y += y; return v; };
  fan({corner(p, -dx + dy, -dy - dx), corner(q, dx + dy, dy - dx), corner(q, dx - dy, dy + dx), corner(p, -dx - dy, -dy + dx)});
}

}  // namespace game
