// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/world.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace game {

// ---- mesh -----------------------------------------------------------------

namespace {
// Also right if some of the points are the same or on a line.
Vec3 face_normal(const std::vector<Vec3>& p) {
  Vec3 n;
  for (size_t i = 2; i < p.size(); ++i) n = n + cross(p[i - 1] - p[0], p[i] - p[0]);
  return length(n) > 1e-6f ? normalize(n) : Vec3{};
}
}  // namespace

void Mesh::smooth(float crease) {
  std::map<std::array<int, 3>, std::vector<Vec3>> faces;
  auto key = [](Vec3 p) { return std::array<int, 3>{int(std::lround(p.x * 16)), int(std::lround(p.y * 16)), int(std::lround(p.z * 16))}; };
  for (const Vertex& v : vertices) {
    std::vector<Vec3>& all = faces[key(v.at)];
    // Each plane counts once, however many triangles it has.
    if (std::none_of(all.begin(), all.end(), [&v](Vec3 n) { return std::abs(dot(n, v.normal)) > 0.999f; })) all.push_back(v.normal);
  }
  const float least = std::cos(crease);
  for (Vertex& v : vertices) {
    Vec3 sum = v.normal;
    for (Vec3 n : faces[key(v.at)])
      if (const float d = dot(n, v.normal); std::abs(d) > least && std::abs(d) <= 0.999f) sum = sum + n * (d < 0 ? -1.0f : 1.0f);
    v.smooth = length(sum) > 0 ? normalize(sum) : sum;
  }
}

void Mesh::rank_layers() {
  struct Triangle { Vec3 low, high, normal; float distance, layer; int rank; };
  std::vector<Triangle> all;
  all.reserve(vertices.size() / 3);
  for (size_t i = 0; i + 2 < vertices.size(); i += 3) {
    Triangle t{vertices[i].at, vertices[i].at, vertices[i].normal, 0, vertices[i].layer, 0};
    for (size_t k = 1; k < 3; ++k) {
      const Vec3 p = vertices[i + k].at;
      t.low = {std::min(t.low.x, p.x), std::min(t.low.y, p.y), std::min(t.low.z, p.z)};
      t.high = {std::max(t.high.x, p.x), std::max(t.high.y, p.y), std::max(t.high.z, p.z)};
    }
    t.distance = dot(t.normal, vertices[i].at);
    // Layers only grow, so whatever is below this one is there already.
    for (const Triangle& o : all) {
      if (o.layer >= t.layer || o.rank < t.rank) continue;
      if (o.low.x >= t.high.x + 1 || t.low.x >= o.high.x + 1 || o.low.y >= t.high.y + 1 || t.low.y >= o.high.y + 1 ||
          o.low.z >= t.high.z + 1 || t.low.z >= o.high.z + 1) continue;
      const float d = dot(o.normal, t.normal);
      if (std::abs(d) < 0.9995f || std::abs(o.distance * (d < 0 ? -1.0f : 1.0f) - t.distance) > 2) continue;
      t.rank = o.rank + 1;
    }
    for (size_t k = 0; k < 3; ++k) vertices[i + k].layer = float(t.rank);
    all.push_back(t);
  }
}

void Mesh::triangle(Vec3 a, Vec3 b, Vec3 c, Style style) {
  Vertex v;
  v.normal = v.smooth = face_normal({a, b, c});
  v.style = style;
  for (Vec3 p : {a, b, c}) { v.at = p; add(v); }
}

void Mesh::polygon(const std::vector<Vec3>& p, Style style, float w) {
  Vertex v;
  v.style = style;
  v.w = w;
  if (w != 0) v.normal = v.smooth = face_normal(p);
  for (size_t i = 2; i < p.size(); ++i)
    for (size_t k : {size_t(0), i - 1, i}) { v.at = p[k]; add(v); }
}

void Mesh::crowd(const std::vector<Vec3>& p, int pattern, uint8_t color, uint8_t from_session) {
  constexpr float TEXEL = 8;  // world units: a spectator is about one texel wide
  Vec3 n;
  for (size_t i = 2; i < p.size() && length(n) < 1; ++i) n = cross(p[i - 1] - p[0], p[i] - p[0]);
  n = normalize(n);
  Vec3 across = std::abs(n.z) > 0.999f ? Vec3{1, 0, 0} : normalize(Vec3{-n.y, n.x, 0}), up = cross(n, across);
  if (up.z < 0) up = up * -1;
  Vertex v;
  v.style.color = color;
  v.style.surface = Surface::Crowd;
  v.normal = v.smooth = n;
  v.pattern = uint8_t(pattern);
  v.crowd = from_session;
  for (size_t i = 2; i < p.size(); ++i)
    for (size_t k : {size_t(0), i - 1, i}) {
      v.at = p[k];
      v.u = dot(p[k], across) / TEXEL / CROWD_W;
      v.v = dot(p[k], up) / TEXEL / CROWD_H;
      add(v);
    }
}

void Mesh::line(Vec3 a, Vec3 b, Style style, float thickness, float w) {
  Vertex v;
  v.kind = 1;
  v.style = style;
  v.w = w;
  v.u = thickness / 2;
  // The far end sees the line the other way round: the sides are swapped.
  struct Corner { Vec3 at, other; float side; };
  const Corner c[4] = {{a, b, 1}, {a, b, -1}, {b, a, -1}, {b, a, 1}};
  for (int i : {0, 1, 2, 2, 1, 3}) {
    v.at = c[i].at;
    v.other = c[i].other;
    v.side = c[i].side;
    add(v);
  }
}

void Mesh::disc(Vec3 center, float radius, Style style) {
  Vertex v;
  v.kind = 2;
  v.style = style;
  v.style.surface = Surface::Disc;
  v.at = center;
  for (int i : {0, 1, 2, 2, 1, 3}) {
    v.u = i & 1 ? 1.0f : -1.0f;
    v.v = i & 2 ? 1.0f : -1.0f;
    v.other = {v.u * radius, v.v * radius, 0};
    add(v);
  }
}

// ---- the game's lists -----------------------------------------------------

namespace {

enum : uint32_t { LISTS = 0x9CA78, COORDINATES = 0x8471A };  // a4 and a5
// Handlers as offsets from LISTS: the first word of a command.
enum : uint16_t {
  LINES_TRACK = 0x02E, LINES_DIR = 0x28A, FENCE = 0x3B8, QUADS = 0x4F0, PIT_BOXES = 0x570,
  POLYGONS_TRACK = 0x710, POLYGONS_DIR = 0x800,
  CROWD_NEAR = 0x878,   // $9d2f0: the pattern, except in practice
  CROWD_PLAIN = 0x886,  // $9d2fe: the pattern only in a race
  DITHER = 0x90A,
  DEFERRED = 0x002, DEFERRED_LIST = 0x012,
};
// Tables with a list for each of the 20 track sections: { priority, run list }.
constexpr uint32_t SECTION_TABLES[] = {0x9E24A, 0x9E27C, 0x9E2AE, 0x9E2E0};
constexpr int SECTIONS = 20;
constexpr float X_TURN = 9900, Y_TURN = 1980;  // centers of the turns

// Two points for each post of the fence on the outer wall: on the wall's upper
// edge and above it. The original draws only the next five.
constexpr uint16_t FENCE_POSTS = 0x315A;
constexpr int POSTS = 120;
constexpr float WALL_HEIGHT = 15;
constexpr float THICKNESS = 2;  // of posts, wires and other lines: 4 inches

constexpr int GROUND = 7, SKY = 11, GRASS = 5;

// Commands for views from above, which have the most complete shapes.
constexpr uint16_t GRASS_OUTLINES[] = {0x2AA2, 0x2B18, 0x2B84, 0x2C06};
constexpr uint16_t FLAT[] = {
    0x2B0A, 0x4306,                                  // pit lane, grass next to it
    0x4B02, 0x4B10, 0x4B12, 0x4C80, 0x4C76,          // pit boxes, start line
    0x61C4, 0x61D2, 0x626C, 0x6284, 0x6292, 0x62A0,  // yellow lines
    0x62AE, 0x62B4, 0x62BA, 0x62C0, 0x62C6, 0x62CC, 0x62D2,
    0x4AF6, 0x4AFC, 0x2D1C, 0x2D22, 0x2E46, 0x2E4C, 0x2F7E, 0x2F84, 0x30B2, 0x30B8, 0x4B7A, 0x4BCE, 0x4C22,  // white
};
constexpr uint16_t WALLS[] = {
    0x3BF6, 0x3C44, 0x3C60, 0x3C88, 0x3CB0, 0x3CD8, 0x3D00, 0x3D28, 0x3D4E, 0x3D72, 0x3D96, 0x3DB0, 0x3DCA, 0x3DD8,
    0x3E0A, 0x3E26, 0x3E42, 0x3E6A, 0x3E92, 0x3EBA, 0x3EE2, 0x3F08, 0x3F2C, 0x3F50, 0x3F6A, 0x3F84, 0x3F92,
    0x3FC4, 0x3FE0, 0x3FFC, 0x4024, 0x404C, 0x4074, 0x409C, 0x40C2, 0x40E6, 0x410A, 0x4124, 0x413E, 0x414C,
    0x417E, 0x419A, 0x41B6, 0x41DE, 0x4206, 0x422E, 0x4256, 0x427C, 0x42A0, 0x42C4, 0x42DE, 0x42F8,
    0x3BAA, 0x3BB8, 0x3BC2, 0x3BD0, 0x3BDA, 0x3BEC, 0x3C0E, 0x3C20, 0x4B1C, 0x30E8,  // pit walls
    0x4CC6, 0x4CF6,  // scoring pylon
};

class Loader {
public:
  Loader(const amiga::Machine& m, uint32_t delta) : m_(m), delta_(delta), a4_(LISTS + delta), a5_(COORDINATES + delta) {}

  World load() {
    background();
    grass();
    outer_wall();
    target_ = &w_.markings;
    for (uint16_t c : FLAT) next(c);
    target_ = &w_.solid;
    for (uint16_t c : WALLS) next(c);
    std::set<uint16_t> objects;
    for (uint32_t table : SECTION_TABLES)
      for (uint32_t s = 0; s < SECTIONS; ++s) {
        const uint32_t list = at(word(table + delta_ + s * 2));
        const int n = int16_t(word(list)) + 1;
        for (int i = 0; i < n && i < 256; ++i)
          for (uint16_t c : run_list(word(list + 4 + uint32_t(i) * 4))) objects.insert(c);
      }
    for (uint16_t c : objects) next(c);
    crowd();
    w_.banking.smooth(0.5f);
    w_.solid.smooth(0.5f);
    return std::move(w_);
  }

private:
  uint16_t word(uint32_t a) const { return a + 1 < m_.ram_size ? uint16_t(m_.ram[a] << 8 | m_.ram[a + 1]) : uint16_t(0); }
  uint32_t at(uint16_t offset) const { return a4_ + offset; }
  // Coordinates have 15 bits.
  Vec3 track(uint16_t offset) const {
    float v[3];
    for (uint32_t i = 0; i < 3; ++i)
      v[i] = float(int16_t(word(a5_ + uint32_t(int32_t(int16_t(word(at(offset) + 2 + i * 2)))) ) << 1) >> 1);
    return {v[0], v[1], v[2]};
  }
  Vec3 direction(uint16_t offset) const {
    const uint32_t p = at(offset);
    return {float(int16_t(word(p + 2))), float(int16_t(word(p + 4))), float(int16_t(word(p + 6)))};
  }
  std::vector<uint16_t> run_list(uint16_t offset) const {
    std::vector<uint16_t> out;
    const uint32_t p = at(offset);
    for (uint32_t i = 0, n = word(p); i < n && n < 256; ++i) out.push_back(word(p + 2 + i * 2));
    return out;
  }

  // Of surfaces in the same place the later one is on top.
  void next(uint16_t c) {
    w_.solid.layer += 1;
    command(at(c));
  }

  void command(uint32_t p) {
    const uint16_t handler = word(p);
    p += 2;
    const uint8_t n = uint8_t(word(p) >> 8), color = uint8_t(word(p) & 15);
    switch (handler) {
      case LINES_TRACK: case LINES_DIR: lines(p + 2, n + 1, color, handler == LINES_DIR, 0); break;
      case FENCE: {
        // Lines along the track, drawn for a number of segments around the camera.
        const float range = float(word(p + 4)) / float(std::max<int>(word(p + 6), 1)) * 660;
        const uint32_t end = at(word(p + 2));
        w_.lines.range = range;
        lines(p + 12, 10000, uint8_t(word(p + 10) & 15), false, end);
        w_.lines.range = 0;
        break;
      }
      case QUADS: quads(at(word(p + 2)), n + 1, color); break;
      case PIT_BOXES: pit_boxes(); break;
      case POLYGONS_TRACK: case POLYGONS_DIR: case CROWD_NEAR: case CROWD_PLAIN: case DITHER:
        polygons(handler, p + 2, n + 1, color); break;
      case DEFERRED: command(p + 2); break;
      case DEFERRED_LIST:
        for (uint16_t c : run_list(word(p))) next(c);
        break;
      default: break;
    }
  }

  void lines(uint32_t p, int count, uint8_t color, bool dir, uint32_t end) {
    Style style;
    style.color = color;
    for (; count > 0 && (!end || p < end); --count) {
      const int n = word(p) + 2;
      if (n > 256) return;
      p += 2;
      for (int i = 0; i + 1 < n; ++i, p += 2) {
        if (dir) w_.sky.line(direction(word(p)), direction(word(p + 2)), style, 1, 0);
        else (target_ == &w_.solid ? w_.lines : *target_).line(track(word(p)), track(word(p + 2)), style, THICKNESS);
      }
      p += 2;
    }
  }

  void polygons(uint16_t handler, uint32_t p, int count, uint8_t color) {
    Style style;
    style.color = color;
    for (; count > 0; --count) {
      const int n = word(p) + 2;
      if (n > 256) return;
      p += 2;
      std::vector<Vec3> v;
      for (int i = 0; i < n; ++i, p += 2) v.push_back(handler == POLYGONS_DIR ? direction(word(p)) : track(word(p)));
      if (handler == POLYGONS_DIR) {
        w_.sky.polygon(v, style, 0);
      } else if (handler == DITHER) {
        style.alpha = 170;  // half of the pixels, but the gaps are smaller now
        w_.trees.polygon(v, style);
      } else if (handler == CROWD_NEAR || handler == CROWD_PLAIN) {
        const int pattern = color == 0 ? 0 : color == 8 ? 1 : 2;
        w_.solid.crowd(v, pattern, color, handler == CROWD_NEAR ? 1 : 2);
      } else {
        target_->polygon(v, style);
      }
    }
  }

  // A strip: each quadrilateral starts with the last two points of the one
  // before. They are the lines on the track, 4 units wide: a line in the
  // middle keeps them visible from far away.
  void quads(uint32_t p, int count, uint8_t color) {
    Style style;
    style.color = color;
    for (; count > 0; --count, p += 4) {
      const Vec3 v[4] = {track(word(p)), track(word(p + 2)), track(word(p + 4)), track(word(p + 6))};
      target_->polygon({v[0], v[1], v[2], v[3]}, style);
      // The corners go around: the short sides are across the line.
      const bool first = length(v[1] - v[0]) < length(v[2] - v[1]);
      const Vec3 a = first ? (v[0] + v[1]) * 0.5f : (v[1] + v[2]) * 0.5f, b = first ? (v[2] + v[3]) * 0.5f : (v[3] + v[0]) * 0.5f;
      target_->line(a, b, style, 0.8f);
    }
  }

  // $9cfe8 moves the four points along the pit lane in steps of $100.
  void pit_boxes() {
    float y[4];
    for (uint32_t i = 0; i < 4; ++i) y[i] = float(int16_t(word(at(uint16_t(0x9E4 + i * 14)) + 4)));
    Style style;
    style.color = uint8_t(m_.ram[0x9D495 + delta_] & 15);
    for (int x = -0x1000; x < 0x1F00; x += 0x100) {
      const float right = float(x + 0x100), left = float(x + 0x80);
      w_.markings.polygon({{right, y[0], 0}, {left, y[1], 0}, {left, y[2], 0}, {right, y[3], 0}}, style);
    }
  }

  void background() {
    Style sky, ground;
    sky.color = SKY;
    sky.surface = Surface::Sky;
    ground.color = GROUND;
    ground.surface = Surface::Ground;
    constexpr int N = 24;
    for (int i = 0; i < N; ++i) {
      auto rim = [](int k) { return Vec3{std::cos(float(k) * 2 * PI / N), std::sin(float(k) * 2 * PI / N), 0}; };
      w_.sky.polygon({{0, 0, 1}, rim(i), rim(i + 1)}, sky, 0);
      w_.ground.polygon({{0, 0, -1}, rim(i), rim(i + 1)}, ground, 0);
    }
  }

  // The infield is one convex polygon, but no list has all of its corners.
  void grass() {
    std::vector<Vec3> p;
    for (uint16_t c : GRASS_OUTLINES) {
      uint32_t a = at(c) + 4;
      for (int n = word(a) + 2; n > 0 && n < 256; --n) p.push_back(track(word(a += 2)));
    }
    std::sort(p.begin(), p.end(), [](Vec3 a, Vec3 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<Vec3> hull;
    for (int pass = 0; pass < 2; ++pass) {
      const size_t start = hull.size();
      for (Vec3 q : p) {
        q.z = 0;
        while (hull.size() >= start + 2 && cross(hull.back() - hull[hull.size() - 2], q - hull.back()).z <= 0) hull.pop_back();
        hull.push_back(q);
      }
      hull.pop_back();
      std::reverse(p.begin(), p.end());
    }
    Style style;
    style.color = GRASS;
    w_.ground.polygon(hull, style);
  }

  // In the turns the track rises towards the outer wall. The original has only
  // a triangle fan from the wall's edge to a point far below the ground, which
  // looks the same because the ground has a single color.
  void outer_wall() {
    std::vector<Vec3> edge, top;
    for (uint32_t i = 0; i < uint32_t(POSTS); ++i) {
      const uint32_t p = at(FENCE_POSTS) + i * 4;
      edge.push_back(track(word(p)));
      top.push_back(track(word(p + 2)));
    }
    Style post, ground;
    ground.color = GROUND;
    for (size_t i = 0; i < edge.size(); ++i) {
      const Vec3 a = edge[i], b = edge[(i + 1) % edge.size()];
      w_.lines.line(a, top[i], post, THICKNESS);
      const bool straight = std::abs(a.x) <= X_TURN && std::abs(b.x) <= X_TURN;
      if (straight || (std::abs(a.y) <= Y_TURN && std::abs(b.y) <= Y_TURN)) continue;
      const Vec3 down = {0, 0, WALL_HEIGHT};
      w_.solid.polygon({a - down, b - down, {b.x, b.y, 0}, {a.x, a.y, 0}}, ground);
      banking(a, b);
    }
  }

  void banking(Vec3 a, Vec3 b) {
    constexpr int ALONG = 4, ACROSS = 6;
    const Vec3 center = {std::copysign(X_TURN, a.x + b.x), std::copysign(Y_TURN, a.y + b.y), 0};
    // Turns start on the x or y axis through the center, 660 positions of 3960 are eased.
    auto point = [&](int i, int k, uint8_t& shade) {
      Vec3 out = a + (b - a) * (float(i) / ALONG) - center;
      out.z = 0;
      const float edge = length(out), angle = std::atan2(std::abs(out.y), std::abs(out.x)) / (PI / 2);
      const float slope = 0.15953f * std::clamp(std::min(angle, 1 - angle) * 6, 0.0f, 1.0f);
      const float inner = 4742 + 252, r = inner + (edge - inner) * float(k) / ACROSS;
      shade = uint8_t(255 - 14 * slope / 0.16f * std::min(float(k), 1.0f));
      Vec3 p = center + out * (r / edge);
      p.z = (r - inner) * slope;
      return p;
    };
    for (int i = 0; i < ALONG; ++i)
      for (int k = 0; k < ACROSS; ++k) {
        Style s;
        s.color = GROUND;
        uint8_t shade[4];
        const Vec3 p[4] = {point(i, k, shade[0]), point(i + 1, k, shade[1]), point(i + 1, k + 1, shade[2]), point(i, k + 1, shade[3])};
        s.shade = uint8_t((shade[0] + shade[1] + shade[2] + shade[3]) / 4);
        w_.banking.polygon({p[0], p[1], p[2], p[3]}, s);
      }
  }

  // One picture of 320x27 pixels; the brightest rows are on top.
  void crowd() {
    constexpr uint32_t REFS[CROWDS] = {0x94474, 0x94486, 0x94492};  // instructions with the addresses
    for (size_t n = 0; n < size_t(CROWDS); ++n) {
      const uint32_t p = REFS[n] + delta_ + 2;
      const uint32_t base = uint32_t(word(p)) << 16 | word(p + 2);
      for (uint32_t i = 0; i < uint32_t(CROWD_W * CROWD_H); ++i) {
        int color = 0;
        for (uint32_t plane = 0; plane < 4; ++plane)
          color |= (word((base + plane * 1080 + i / 8) & ~1u) >> (15 - (i % 16)) & 1) << plane;
        w_.crowd[n][i] = uint8_t(color);
      }
    }
  }

  const amiga::Machine& m_;
  uint32_t delta_, a4_, a5_;
  World w_;
  Mesh* target_ = nullptr;
};

}  // namespace

World load_world(const amiga::Machine& machine, uint32_t delta) { return Loader(machine, delta).load(); }

}  // namespace game
