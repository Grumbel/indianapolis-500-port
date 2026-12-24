// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/car_model.hpp"

#include <algorithm>
#include <cmath>

namespace game {

namespace {

// Model coordinates: x forward, y right, z up from the ground, in world units
// (2 inches). Color 16 and 17 stand for the team's.
constexpr uint8_t BLACK = 0, GRAY = 8, WHITE = 15, MAIN = 16, SECOND = 17;
constexpr float FRONT_AXLE = 32, REAR_AXLE = -25;

struct Face { Vec3 p[3]; Vec3 normal; uint8_t color; };

class Builder {
public:
  std::vector<Face> faces;

  // Counterclockwise or not does not matter: normals point away from `inside`.
  void polygon(const std::vector<Vec3>& p, Vec3 inside, uint8_t color) {
    for (size_t i = 2; i < p.size(); ++i) {
      Vec3 n = cross(p[i - 1] - p[0], p[i] - p[0]);
      if (length(n) < 1e-4f) continue;
      n = normalize(n);
      if (dot(n, p[0] - inside) < 0) n = n * -1;
      faces.push_back({{p[0], p[i - 1], p[i]}, n, color});
    }
  }

  // A body along the x axis through sections: rectangles with cut upper corners.
  struct Section { float x, y, half, bottom, top; };
  void loft(const std::vector<Section>& s, uint8_t side, uint8_t upper) {
    auto ring = [](const Section& c) {
      const float cut = std::min(c.half, c.top - c.bottom) * 0.45f;
      return std::vector<Vec3>{{c.x, c.y - c.half, c.bottom}, {c.x, c.y - c.half, c.top - cut}, {c.x, c.y - c.half + cut, c.top},
                               {c.x, c.y + c.half - cut, c.top}, {c.x, c.y + c.half, c.top - cut}, {c.x, c.y + c.half, c.bottom}};
    };
    for (size_t i = 0; i + 1 < s.size(); ++i) {
      const auto a = ring(s[i]), b = ring(s[i + 1]);
      const Vec3 inside = {(s[i].x + s[i + 1].x) / 2, s[i].y, (s[i].bottom + s[i].top) / 2};
      for (size_t k = 0; k < 6; ++k) {
        const size_t n = (k + 1) % 6;
        polygon({a[k], a[n], b[n], b[k]}, inside, k == 5 ? BLACK : k >= 1 && k <= 3 ? upper : side);
      }
    }
    for (const Section* c : {&s.front(), &s.back()})
      polygon(ring(*c), {(s.front().x + s.back().x) / 2, c->y, (c->bottom + c->top) / 2}, side);
  }

  void box(Vec3 a, Vec3 b, uint8_t color) {
    const Vec3 c = (a + b) * 0.5f;
    polygon({{a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, b.y, a.z}, {a.x, b.y, a.z}}, c, color);
    polygon({{a.x, a.y, b.z}, {b.x, a.y, b.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}}, c, color);
    polygon({{a.x, a.y, a.z}, {b.x, a.y, a.z}, {b.x, a.y, b.z}, {a.x, a.y, b.z}}, c, color);
    polygon({{a.x, b.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {a.x, b.y, b.z}}, c, color);
    polygon({{a.x, a.y, a.z}, {a.x, b.y, a.z}, {a.x, b.y, b.z}, {a.x, a.y, b.z}}, c, color);
    polygon({{b.x, a.y, a.z}, {b.x, b.y, a.z}, {b.x, b.y, b.z}, {b.x, a.y, b.z}}, c, color);
  }

  void wheel(float x, float inner, float outer, float radius) {
    constexpr int N = 14;
    auto rim = [&](int i, float y, float r) {
      const float a = float(i) * 2 * PI / N;
      return Vec3{x + r * std::cos(a), y, radius + r * std::sin(a)};
    };
    const Vec3 c = {x, (inner + outer) / 2, radius};
    for (int i = 0; i < N; ++i) {
      polygon({rim(i, inner, radius), rim(i + 1, inner, radius), rim(i + 1, outer, radius), rim(i, outer, radius)}, c, BLACK);
      for (float y : {inner, outer}) {
        polygon({rim(i, y, radius), rim(i + 1, y, radius), rim(i + 1, y, radius * 0.55f), rim(i, y, radius * 0.55f)}, c, BLACK);
        polygon({{x, y, radius}, rim(i, y, radius * 0.55f), rim(i + 1, y, radius * 0.55f)}, c, GRAY);
      }
    }
  }

  void ball(Vec3 c, float r, uint8_t color) {
    constexpr int N = 8, M = 4;
    auto p = [&](int i, int k) {
      const float a = float(i) * 2 * PI / N, b = (float(k) / M - 0.5f) * PI;
      return c + Vec3{std::cos(a) * std::cos(b), std::sin(a) * std::cos(b), std::sin(b)} * r;
    };
    for (int i = 0; i < N; ++i)
      for (int k = 0; k < M; ++k) polygon({p(i, k), p(i + 1, k), p(i + 1, k + 1), p(i, k + 1)}, c, color);
  }
};

std::vector<Face> model() {
  Builder b;
  // nose, cockpit, engine cover
  b.loft({{49, 0, 2, 2.5f, 4.5f}, {36, 0, 3.2f, 2, 7}, {22, 0, 4.8f, 1, 9.5f}, {10, 0, 5.5f, 1, 11}, {2, 0, 5.5f, 1, 11}}, MAIN, MAIN);
  b.loft({{2, 0, 5.5f, 1, 9.5f}, {-8, 0, 5.5f, 1, 9.5f}}, MAIN, BLACK);
  b.loft({{-8, 0, 5, 1, 16.5f}, {-16, 0, 4.5f, 1, 14.5f}, {-28, 0, 3, 2, 10}, {-36, 0, 2, 3, 7}}, MAIN, MAIN);
  for (float s : {-1.0f, 1.0f}) {
    b.loft({{8, s * 10, 4.5f, 1, 7.5f}, {-8, s * 10, 5, 1, 8}, {-19, s * 8, 3.5f, 1, 6}}, SECOND, SECOND);
    b.box({7.9f, s * 10 - 3.5f, 2.5f}, {8.2f, s * 10 + 3.5f, 6.5f}, BLACK);  // radiator inlet
    // front wing with end plate, suspension, wheels
    b.box({44, s * 2, 2.5f}, {52, s * 14, 3.2f}, SECOND);
    b.box({43, s * 14, 1.5f}, {53, s * 14.5f, 6}, MAIN);
    b.box({FRONT_AXLE - 0.7f, s * 3, 5.5f}, {FRONT_AXLE + 0.7f, s * 15, 6.3f}, BLACK);
    b.box({REAR_AXLE - 1, s * 3, 5.5f}, {REAR_AXLE + 1, s * 13, 6.5f}, BLACK);
    b.wheel(FRONT_AXLE, s * 14.5f, s * 19.5f, 6.4f);
    b.wheel(REAR_AXLE, s * 12.2f, s * 19.2f, 6.8f);
    // rear wing
    b.box({-43, s * 10.5f, 8}, {-32, s * 11, 18}, MAIN);
  }
  b.box({-42, -10.5f, 15.5f}, {-34, 10.5f, 16.5f}, SECOND);
  b.box({-38, -1, 6}, {-34, 1, 15.5f}, BLACK);
  b.ball({-4.5f, 0, 12.5f}, 2.9f, WHITE);
  b.box({3, -3.5f, 10.5f}, {3.4f, 3.5f, 12.5f}, GRAY);  // windscreen
  return b.faces;
}

}  // namespace

Placement place(const Car& car) {
  const TrackPoint t = track_point(car.position, car.lateral);
  const float h = t.heading + car.heading;
  // Tilted to the banking: the track's right side is the outside.
  const Vec3 outside = {std::sin(t.heading), std::cos(t.heading), 0};
  Placement f;
  f.origin = t.ground;
  f.up = normalize({-t.slope * outside.x, -t.slope * outside.y, 1});
  const Vec3 level = {std::cos(h), -std::sin(h), 0};
  f.forward = normalize(level - f.up * dot(level, f.up));
  f.right = cross(f.forward, f.up) * -1;
  const Vec3 side = {std::sin(h), std::cos(h), 0};
  if (dot(f.right, side) < 0) f.right = f.right * -1;
  return f;
}

Mesh car_mesh() {
  Mesh mesh;
  for (const Face& face : model()) {
    Style s;
    s.color = face.color;
    mesh.triangle(face.p[0], face.p[1], face.p[2], s);
    for (size_t i = mesh.vertices.size() - 3; i < mesh.vertices.size(); ++i) {
      mesh.vertices[i].kind = 3;
      mesh.vertices[i].other = face.normal;
    }
  }
  return mesh;
}

static void add_car_shadow(Mesh& mesh, const Car& car) {
  const Placement f = place(car);
  Style s;
  s.surface = Surface::Shadow;
  s.alpha = 150;
  auto at = [&f](float x, float y) { return f.origin + f.forward * x + f.right * y; };
  mesh.quad({at(-48, -24), at(58, -24), at(-48, 24), at(58, 24)}, s);
}

Moving build_moving(const Snapshot& snapshot, bool shadows) {
  Moving m;
  if (shadows)
    for (const Car& c : snapshot.cars) add_car_shadow(m.shadows, c);
  std::vector<Vec3> points;
  for (const Effect& e : snapshot.effects) {
    points.clear();
    for (const Effect::Point& p : e.points) points.push_back(p.at);
    switch (e.kind) {
      case Effect::Kind::Polygon: m.solid.polygon(points, e.style); break;
      case Effect::Kind::Line:
        for (size_t i = 1; i < points.size(); ++i) m.solid.line(points[i - 1], points[i], e.style);
        break;
      case Effect::Kind::Disc: m.smoke.disc(points[0], e.radius, e.style); break;
    }
  }
  return m;
}

}  // namespace game
