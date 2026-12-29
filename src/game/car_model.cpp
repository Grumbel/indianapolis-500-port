// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/car_model.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace game {

namespace {

// Model coordinates: x forward, y right, z up from the ground, in world units
// (2 inches). Colors 16 and 17 stand for the team's.
constexpr uint8_t BLACK = 0, GRAY = 8, SKY = 11, WHITE = 15, MAIN = 16, SECOND = 17;

struct Wheel { float x, inner, outer, radius, hub; };
constexpr Wheel WHEELS[] = {{25.6f, 13.8f, 19.3f, 6.1f, 0.72f}, {-28.8f, 11.9f, 19.4f, 6.6f, 0.65f}};

class Builder {
public:
  Mesh mesh;

  void face(std::initializer_list<Vec3> points, uint8_t color, uint8_t shade = 255) {
    Style s;
    s.color = color;
    s.shade = shade;
    mesh.polygon(points, s);
  }

  void tire_quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, float u0, float u1, float v0, float v1, uint8_t color, uint8_t shade = 255) {
    Style s;
    s.color = color;
    s.shade = shade;
    s.surface = Surface::Tire;
    const size_t first = mesh.vertices.size();
    mesh.polygon({a, b, c, d}, s);
    const std::array<std::array<float, 2>, 4> uv = {{{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}}};
    size_t v = first;
    for (size_t k : {size_t(0), size_t(1), size_t(2), size_t(0), size_t(2), size_t(3)}) {
      mesh.vertices[v].u = uv[k][0];
      mesh.vertices[v++].v = uv[k][1];
    }
  }

  static constexpr float CONSOLE_TOP = 6.4f;

  // The levers beside the instruments in the original picture. A metal
  // shaft in a slot, with a faceted knob and a light catching its top.
  void lever(float y, float height, uint8_t color) {
    constexpr float X = 14.65f;
    // Raised surround for the slot.
    auto slot = [y](float width, float z) {
      return std::array<Vec3, 4>{Vec3{13.4f, y - width, z}, {15, y - width, z},
                                 {15, y + width, z}, {13.4f, y + width, z}};
    };
    const auto base = slot(0.23f, CONSOLE_TOP), top = slot(0.16f, CONSOLE_TOP + 0.08f);
    for (size_t i = 0; i < 4; ++i) face({base[i], base[(i + 1) % 4], top[(i + 1) % 4], top[i]}, WHITE, 140);
    face({top[0], top[1], top[2], top[3]}, BLACK);

    auto ring = [y](float z, float r) {
      std::array<Vec3, 6> p;
      for (size_t i = 0; i < p.size(); ++i) {
        const float a = float(i) * PI / 3;
        p[i] = {X + r * std::cos(a), y + r * std::sin(a), z};
      }
      return p;
    };
    auto lower = ring(top[0].z, 0.12f);
    auto band = [&](float z, float r, uint8_t paint, uint8_t shade) {
      const auto upper = ring(z, r);
      for (size_t i = 0; i < lower.size(); ++i) {
        const size_t j = (i + 1) % lower.size();
        face({lower[i], lower[j], upper[j], upper[i]}, paint, shade);
      }
      lower = upper;
    };
    band(height - 0.39f, 0.1f, WHITE, 175);
    band(height - 0.15f, 0.245f, color, 150);
    band(height + 0.15f, 0.245f, color, 255);
    band(height + 0.25f, 0.14f, color, 255);
    face({lower[0], lower[1], lower[2], lower[3], lower[4], lower[5]}, WHITE);
  }

  void console(float s) {
    // A small console on either side, with the original's two blue
    // handles on the left and a single silver one on the right.
    const Vec3 rear{12.7f, s * 5.85f, CONSOLE_TOP}, front{15.3f, s * 6.2f, CONSOLE_TOP};
    const Vec3 rear_outer{12.7f, s * 7.5f, CONSOLE_TOP}, front_outer{15.3f, s * 8.2f, CONSOLE_TOP};
    const Vec3 down{0, 0, 2.1f};
    face({rear, front, front_outer, rear_outer}, GRAY);
    face({rear, front, front - down, rear - down}, GRAY, 115);
    face({rear, rear_outer, rear_outer - down, rear - down}, BLACK);
    face({front, front_outer, front_outer - down, front - down}, BLACK);
    face({rear - down, front - down, front_outer - down, rear_outer - down}, BLACK);
    if (s < 0) {
      lever(-7.28f, 9.25f, SKY);
      lever(-6.48f, 9.55f, SKY);
    } else {
      lever(6.8f, 9.25f, WHITE);
    }
  }

  // The original's are cylinders with 12 or so corners and a white disc. These
  // have the same size and colors, but are round, with a rim.
  void wheel(const Wheel& w, float side) {
    constexpr int N = 28;
    constexpr uint8_t TREAD = 115;  // of gray: a little lighter than the sides
    const float in = side * w.inner, out = side * w.outer, hub = w.radius * w.hub, bevel = side * 0.7f;
    auto ring = [&](int i, float y, float r) {
      const float a = float(i) * 2 * PI / float(N);
      return Vec3{w.x + r * std::cos(a), y, w.radius + r * std::sin(a)};
    };
    for (int i = 0; i < N; ++i) {
      auto band = [&](float y0, float r0, float y1, float r1, uint8_t color, uint8_t shade = 255) {
        face({ring(i, y0, r0), ring(i + 1, y0, r0), ring(i + 1, y1, r1), ring(i, y1, r1)}, color, shade);
      };
      const float shoulder = w.radius - 0.5f;
      band(in + bevel, w.radius, out - bevel, w.radius, GRAY, TREAD);
      band(in, shoulder, in + bevel, w.radius, BLACK);
      band(out, shoulder, out - bevel, w.radius, BLACK);
      band(in, shoulder, in, 0, BLACK);
      band(out, shoulder, out, hub, BLACK);
      band(out, hub, out - bevel, hub * 0.86f, WHITE, 190);  // the rim's edge
      band(out - bevel, hub * 0.86f, out - bevel, hub * 0.22f, WHITE);
      band(out - bevel, hub * 0.22f, out - bevel * 0.4f, 0, GRAY);
    }
  }
  // The same from far away: fewer corners, and no parts that are smaller than
  // a pixel. `shoulders`: with the rounded edges of the tread.
  void far_wheel(const Wheel& w, float side, int corners, bool shoulders) {
    constexpr uint8_t TREAD = 115;
    const float in = side * w.inner, out = side * w.outer, hub = w.radius * w.hub, bevel = shoulders ? side * 0.7f : 0;
    const float edge = shoulders ? w.radius - 0.5f : w.radius;
    auto ring = [&](int i, float y, float r) {
      const float a = float(i) * 2 * PI / float(corners);
      return Vec3{w.x + r * std::cos(a), y, w.radius + r * std::sin(a)};
    };
    auto disc = [&](int i, float y, float r, uint8_t color) { face({ring(i, y, r), ring(i + 1, y, r), ring(i, y, 0)}, color); };
    for (int i = 0; i < corners; ++i) {
      auto band = [&](float y0, float r0, float y1, float r1, uint8_t color, uint8_t shade = 255) {
        face({ring(i, y0, r0), ring(i + 1, y0, r0), ring(i + 1, y1, r1), ring(i, y1, r1)}, color, shade);
      };
      band(in + bevel, w.radius, out - bevel, w.radius, GRAY, TREAD);
      if (shoulders) {
        band(in, edge, in + bevel, w.radius, BLACK);
        band(out, edge, out - bevel, w.radius, BLACK);
      }
      disc(i, in, edge, BLACK);
      band(out, edge, out, hub, BLACK);
      disc(i, out, hub, WHITE);
    }
  }

  // Detailed wheel for the player's 3D cockpit: crowned slick tread, textured
  // sidewalls (with white racing markings in the shader), inner brake recess
  // and outer alloy rim with spokes.
  void own_wheel(const Wheel& w, float side, int N) {
    const float in = side * w.inner, out = side * w.outer, mid = (in + out) * 0.5f;
    const float hub = w.radius * w.hub, bevel = side * 0.7f, shoulder = w.radius - 0.5f;
    const float crown = w.radius + 0.06f;
    auto ring = [&](int i, float y, float r) {
      const float a = float(i) * 2 * PI / float(N);
      return Vec3{w.x + r * std::cos(a), y, w.radius + r * std::sin(a)};
    };
    // The lettering reads the right way round on both sides.
    const float inner = side < 0 ? 6.0f : 2.0f, outer = side < 0 ? 2.0f : 6.0f;
    for (int i = 0; i < N; ++i) {
      const float u0 = float(i) / float(N), u1 = float(i + 1) / float(N);
      auto band = [&](float y0, float r0, float y1, float r1, uint8_t color, uint8_t shade = 255) {
        face({ring(i, y0, r0), ring(i + 1, y0, r0), ring(i + 1, y1, r1), ring(i, y1, r1)}, color, shade);
      };
      auto tband = [&](float y0, float r0, float v0, float y1, float r1, float v1, uint8_t color, uint8_t shade = 255) {
        tire_quad(ring(i, y0, r0), ring(i + 1, y0, r0), ring(i + 1, y1, r1), ring(i, y1, r1), u0, u1, v0, v1, color, shade);
      };
      // Tread & shoulders (v in [0, 1]).
      tband(in, shoulder, 0.0f, in + bevel, w.radius, 0.14f, GRAY);
      tband(in + bevel, w.radius, 0.14f, mid, crown, 0.5f, GRAY);
      tband(mid, crown, 0.5f, out - bevel, w.radius, 0.86f, GRAY);
      tband(out - bevel, w.radius, 0.86f, out, shoulder, 1.0f, GRAY);
      // Inner sidewall (v in [2, 3]) and recessed inner rim & brake rotor.
      const float mid_r = (hub + shoulder) * 0.5f;
      tband(in + side * 0.12f, hub, inner, in, mid_r, inner + 0.5f, GRAY);
      tband(in, mid_r, inner + 0.5f, in, shoulder, inner + 1, GRAY);
      band(in + side * 0.12f, hub, in + side * 0.45f, hub * 0.90f, WHITE, 155);
      band(in + side * 0.45f, hub * 0.90f, in + side * 1.4f, hub * 0.86f, GRAY, 120);
      band(in + side * 1.4f, hub * 0.86f, in + side * 1.4f, hub * 0.35f, GRAY, 95);
      band(in + side * 1.4f, hub * 0.35f, in + side * 1.1f, 0, BLACK);
      // Outer sidewall (v in [2, 3]) and alloy rim with shader spokes (v in [4, 5]).
      tband(out - side * 0.12f, hub, outer, out, mid_r, outer + 0.5f, GRAY);
      tband(out, mid_r, outer + 0.5f, out, shoulder, outer + 1, GRAY);
      band(out - side * 0.12f, hub, out - bevel, hub * 0.86f, WHITE, 195);
      tband(out - bevel, hub * 0.22f, 4.0f, out - bevel, hub * 0.86f, 5.0f, WHITE);
      band(out - bevel, hub * 0.22f, out - bevel * 0.4f, 0, GRAY, 190);
    }
  }

  // Blown/shredded tire: exposed bare alloy rim barrel with raised bead flanges
  // and irregular torn rubber strips and frayed cords clinging around the rim.
  void damaged_wheel(const Wheel& w, float side, int seed) {
    constexpr int N = 32;
    const float in = side * w.inner, out = side * w.outer;
    const float hub = w.radius * w.hub, bevel = side * 0.7f;
    const float rim_lip = hub * 1.04f, barrel = hub * 0.91f;
    auto ring = [&](int i, float y, float r) {
      const float a = float(i) * 2 * PI / float(N);
      return Vec3{w.x + r * std::cos(a), y, w.radius + r * std::sin(a)};
    };
    auto hash = [seed](int i, int salt) {
      uint32_t x = uint32_t((i + 17) * 73856093u ^ (seed + 3) * 19349663u ^ salt * 83492791u);
      x ^= x >> 13;
      x *= 0x5BD1E995u;
      x ^= x >> 15;
      return float(x & 0xFFFFu) / 65535.0f;
    };
    // Precompute ragged sidewall cuff radii (wrap cleanly at i == N).
    float cuff_in[N + 1], cuff_out[N + 1];
    for (int i = 0; i < N; ++i) {
      cuff_in[i] = rim_lip + 0.15f + 0.65f * hash(i, 1);
      cuff_out[i] = rim_lip + 0.15f + 0.65f * hash(i, 2);
    }
    cuff_in[N] = cuff_in[0];
    cuff_out[N] = cuff_out[0];

    for (int i = 0; i < N; ++i) {
      const float u0 = float(i) / float(N), u1 = float(i + 1) / float(N);
      auto band = [&](float y0, float r0, float y1, float r1, uint8_t color, uint8_t shade = 255) {
        face({ring(i, y0, r0), ring(i + 1, y0, r0), ring(i + 1, y1, r1), ring(i, y1, r1)}, color, shade);
      };
      // Exposed metallic rim barrel with raised bead flanges.
      band(in + side * 0.12f, rim_lip, in + side * 0.55f, rim_lip, WHITE, 165);
      band(in + side * 0.55f, rim_lip, in + side * 1.05f, barrel, GRAY, 210);
      band(in + side * 1.05f, barrel, out - side * 1.05f, barrel, GRAY, 175);
      band(out - side * 1.05f, barrel, out - side * 0.55f, rim_lip, GRAY, 210);
      band(out - side * 0.55f, rim_lip, out - side * 0.12f, rim_lip, WHITE, 175);
      // Inner brake recess (scuffed dark rim on a blown tire).
      band(in + side * 0.12f, rim_lip, in + side * 0.45f, hub * 0.90f, GRAY, 170);
      band(in + side * 0.45f, hub * 0.90f, in + side * 1.4f, hub * 0.86f, GRAY, 115);
      band(in + side * 1.4f, hub * 0.86f, in + side * 1.4f, hub * 0.35f, GRAY, 95);
      band(in + side * 1.4f, hub * 0.35f, in + side * 1.1f, 0, BLACK);
      // Outer alloy rim face (slightly scuffed).
      band(out - side * 0.12f, rim_lip, out - bevel, hub * 0.86f, WHITE, 180);
      tire_quad(ring(i, out - bevel, hub * 0.22f), ring(i + 1, out - bevel, hub * 0.22f),
                ring(i + 1, out - bevel, hub * 0.86f), ring(i, out - bevel, hub * 0.86f), u0, u1, 4.0f, 5.0f, WHITE, 225);
      band(out - bevel, hub * 0.22f, out - bevel * 0.4f, 0, GRAY, 180);

      // Torn rubber sidewall cuffs clinging to the inner and outer rim beads.
      const uint8_t cuff_shade = uint8_t(75 + int(hash(i, 3) * 45));
      face({ring(i, in + side * 0.12f, hub * 0.98f), ring(i + 1, in + side * 0.12f, hub * 0.98f),
            ring(i + 1, in + side * 0.05f, cuff_in[i + 1]), ring(i, in + side * 0.05f, cuff_in[i])}, GRAY, cuff_shade);
      face({ring(i, out - side * 0.12f, hub * 0.98f), ring(i + 1, out - side * 0.12f, hub * 0.98f),
            ring(i + 1, out - side * 0.05f, cuff_out[i + 1]), ring(i, out - side * 0.05f, cuff_out[i])}, GRAY, cuff_shade);

      // Irregular shredded rubber flaps & frayed steel-cord strips across the rim.
      // Leave roughly a quarter of the rim bare metal so the blowout reads clearly.
      const float r_pick = hash(i, 4);
      if (r_pick > 0.26f) {
        const float span0 = hash(i, 5) * 0.45f;
        const float span1 = 0.55f + hash(i, 6) * 0.45f;
        const float y0 = in + (out - in) * span0;
        const float y1 = in + (out - in) * span1;
        const float y_tip = y0 + (y1 - y0) * (0.25f + 0.5f * hash(i, 7));
        const float peak = rim_lip + (w.radius - rim_lip) * (0.40f + 0.50f * hash(i, 8));
        const float a0 = (float(i) + 0.05f) * 2 * PI / N;
        const float a1 = (float(i) + 0.95f) * 2 * PI / N;
        const float a_tip = (float(i) + 0.2f + 0.6f * hash(i, 9)) * 2 * PI / N;
        const Vec3 b0{w.x + rim_lip * std::cos(a0), y0, w.radius + rim_lip * std::sin(a0)};
        const Vec3 b1{w.x + rim_lip * std::cos(a0), y1, w.radius + rim_lip * std::sin(a0)};
        const Vec3 b2{w.x + rim_lip * std::cos(a1), y1, w.radius + rim_lip * std::sin(a1)};
        const Vec3 b3{w.x + rim_lip * std::cos(a1), y0, w.radius + rim_lip * std::sin(a1)};
        const Vec3 tip0{w.x + peak * std::cos(a_tip), y0 + (y_tip - y0) * 0.4f, w.radius + peak * std::sin(a_tip)};
        const Vec3 tip1{w.x + peak * std::cos(a_tip), y1 + (y_tip - y1) * 0.4f, w.radius + peak * std::sin(a_tip)};
        const uint8_t rubber = r_pick > 0.65f ? GRAY : BLACK;
        const uint8_t shade = uint8_t(85 + int(hash(i, 10) * 60));
        face({b0, b1, tip1, tip0}, rubber, shade);
        face({b3, b2, tip1, tip0}, BLACK);
        face({b0, b3, tip0}, GRAY, shade);
        face({b1, b2, tip1}, GRAY, shade);
        // Frayed light-gray cord/belt edge on taller shreds, echoing the original's tattered look.
        if (peak > rim_lip + (w.radius - rim_lip) * 0.56f) {
          const Vec3 cord{w.x + (peak + 0.26f) * std::cos(a_tip), y_tip, w.radius + (peak + 0.26f) * std::sin(a_tip)};
          face({tip0, tip1, cord}, WHITE, 190);
        }
      }
    }
  }
};

}  // namespace

// The game has only pictures of cars, drawn from 16 directions. They show a
// simple 3D model that is not on the disk; these are its corners, found by
// fitting them to all of the pictures (docs/graphics.md).
Mesh car_mesh(int detail) {
  Builder b;
  for (float s : {-1.0f, 1.0f}) {
    const Vec3 nose{44.1f, 0, 0.5f}, cockpit_front{22.8f, s * 2.6f, 11.4f}, cockpit_rear{2.8f, s * 2.5f, 14.3f};
    const Vec3 top_front{1.3f, s * 0.7f, 17.1f}, top_rear{-12.7f, s * 0.2f, 15.9f}, tail{-37.5f, 0, 5};
    const Vec3 shoulder{18.4f, s * 8, 6.3f}, belly{17.3f, s * 8.5f, 0.6f}, hip{-22.2f, s * 6.4f, 8.4f};
    const Vec3 pod_front{17.1f, s * 16, 6.3f}, pod_front_low{18, s * 15.6f, 0};
    const Vec3 pod_rear{-18.9f, s * 14, 8.9f}, pod_rear_low{-19.6f, s * 16, 1};
    auto other = [](Vec3 v) { return Vec3{v.x, -v.y, v.z}; };

    b.face({nose, cockpit_front, shoulder}, MAIN);
    b.face({nose, shoulder, belly}, MAIN);
    b.face({nose, cockpit_front, other(cockpit_front)}, MAIN);
    b.face({cockpit_front, cockpit_rear, shoulder}, MAIN);
    b.face({cockpit_rear, top_front, shoulder}, MAIN);
    b.face({top_front, hip, shoulder}, MAIN);
    b.face({top_front, top_rear, hip}, MAIN);
    b.face({top_rear, tail, hip}, MAIN);
    b.face({top_front, top_rear, other(top_rear), other(top_front)}, MAIN);
    b.face({top_rear, other(top_rear), tail}, MAIN);
    b.face({top_front, cockpit_rear, other(cockpit_rear), other(top_front)}, MAIN);
    b.face({cockpit_front, cockpit_rear, other(cockpit_rear), other(cockpit_front)}, GRAY);

    b.face({pod_front, pod_front_low, pod_rear_low, pod_rear}, SECOND);
    b.face({pod_front, pod_rear, hip, shoulder}, SECOND);
    b.face({pod_front, pod_front_low, belly, shoulder}, GRAY);
    b.face({pod_rear, pod_rear_low, tail}, GRAY);
    b.face({pod_rear, tail, hip}, GRAY);

    // The driver's helmet: a blunt pyramid.
    const Vec3 chin{9.5f, s * 1.9f, 13.2f}, brow{8, s * 1.2f, 16.6f}, crown{4.7f, s * 1.2f, 17.4f}, neck{2, s * 1.7f, 14.3f};
    b.face({chin, brow, crown, neck}, SECOND);
    b.face({chin, brow, other(brow), other(chin)}, SECOND);
    b.face({brow, crown, other(crown), other(brow)}, SECOND);

    const Vec3 wing_front{-29.4f, s * 10.9f, 16.4f}, wing_rear{-43.7f, s * 11, 15.4f}, wing_low{-43.7f, s * 11, 11.2f};
    b.face({wing_front, wing_rear, other(wing_rear), other(wing_front)}, SECOND);
    b.face({wing_front, wing_rear, wing_low}, SECOND);
    b.face({{41.2f, s * 1.9f, 1.9f}, {39.6f, s * 1.5f, 4}, {36.9f, s * 14.8f, 2.9f}, {41, s * 15.7f, 1.8f}}, SECOND);

    for (const Wheel& w : WHEELS) {
      if (detail <= 0) b.wheel(w, s);
      else b.far_wheel(w, s, detail == 1 ? 16 : detail == 2 ? 10 : 6, detail == 1);
    }
  }
  b.face({{-36.6f, 0, 15.7f}, {-41, 0, 16}, {-37.6f, 0, 4.9f}, {-33.4f, 0, 6.6f}}, SECOND);  // the wing's support
  for (Vertex& v : b.mesh.vertices) v.kind = 3;
  b.mesh.smooth(0.9f);
  return b.mesh;
}

Vec3 wheel_center(int wheel) {
  const Wheel& w = WHEELS[wheel / 2];
  return {w.x, (wheel & 1 ? 1.0f : -1.0f) * (w.inner + w.outer) / 2, w.radius};
}

float wheel_radius(int wheel) { return WHEELS[wheel / 2].radius; }

Vec3 mirror_center(int side) {
  return {18.4f, side ? 12.1f : -12.1f, 9.9f + GLASS_HALF_H};
}

OwnCar own_car(int wheel_corners) {
  Builder b;
  OwnCar own;
  // What the original draws at a pixel of the screen, `depth` in front of the eyes.
  auto textured = [](Builder& b, const std::vector<Vec3>& points, const std::vector<std::array<float, 2>>& pixels, Surface surface) {
    Style style;
    style.surface = surface;
    const size_t first = b.mesh.vertices.size();
    b.mesh.polygon(points, style);
    size_t v = first;
    for (size_t i = 2; i < points.size(); ++i)
      for (size_t k : {size_t(0), i - 1, i}) {
        b.mesh.vertices[v].u = pixels[k][0];
        b.mesh.vertices[v++].v = pixels[k][1];
      }
  };
  // The outline of the instrument panel in the original's picture. Its
  // proportions fit the car: put where the cockpit ends, it is as wide as that.
  constexpr float DEPTH = 12;
  const std::vector<std::array<float, 2>> outline = {{160, 200}, {47, 200}, {41, 152}, {46, 148}, {60, 145}, {80, 139}, {110, 133.5f}, {140, 131},
                                                     {180, 131}, {210, 133.5f}, {240, 139}, {260, 145}, {274, 148}, {279, 152}, {273, 200}};
  std::vector<Vec3> panel;
  for (auto [x, y] : outline)
    panel.push_back({DRIVER.x + DEPTH, (x - 160) / 160 * DEPTH, DRIVER.z + (float(24) + 62.5f - y) * 0.0075f * DEPTH});
  textured(b, panel, outline, Surface::Screen);

  for (float s : {-1.0f, 1.0f}) {
    const Vec3 nose{44.1f, 0, 0.5f}, cowl{22.8f, s * 2.6f, 11.4f}, belly{19.4f, s * 9, 0.6f}, shoulder{19.4f, s * 9.7f, 6.3f};
    const Vec3 lip{19.2f, s * 3.5f, 11.2f}, bend{19.2f, s * 6.5f, 10.4f}, rim_front{19.2f, s * 9.3f, 9.1f}, rim{10, s * 7, 10}, rim_rear{1, s * 4.5f, 12.5f};
    const Vec3 top_front{0.5f, s * 1.6f, 17.1f}, top_rear{-12.7f, s * 0.2f, 15.9f}, tail{-37.5f, 0, 5}, hip{-22.2f, s * 6.4f, 8.4f};
    const Vec3 pod_front{17.1f, s * 16, 6.3f}, pod_front_low{18, s * 15.6f, 0};
    const Vec3 pod_rear{-18.9f, s * 14, 8.9f}, pod_rear_low{-19.6f, s * 16, 1};
    auto other = [](Vec3 v) { return Vec3{v.x, -v.y, v.z}; };

    b.face({nose, cowl, shoulder}, MAIN);
    b.face({nose, shoulder, belly}, MAIN);
    b.face({nose, cowl, other(cowl)}, MAIN);
    if (s > 0) b.face({cowl, lip, other(lip), other(cowl)}, MAIN);
    b.face({cowl, lip, bend}, MAIN);
    b.face({cowl, bend, rim_front, shoulder}, MAIN);
    b.face({rim_front, rim, shoulder}, MAIN);
    b.face({rim, hip, shoulder}, MAIN);
    b.face({rim, rim_rear, hip}, MAIN);
    b.face({rim_rear, top_front, hip}, MAIN);
    b.face({top_front, top_rear, hip}, MAIN);
    b.face({top_rear, tail, hip}, MAIN);
    b.face({top_front, top_rear, other(top_rear), other(top_front)}, MAIN);
    b.face({top_rear, other(top_rear), tail}, MAIN);
    b.face({pod_front, pod_front_low, pod_rear_low, pod_rear}, SECOND);
    b.face({pod_front, pod_rear, hip, shoulder}, SECOND);
    b.face({pod_front, pod_front_low, belly, shoulder}, GRAY);
    b.face({pod_rear, pod_rear_low, tail}, GRAY);
    b.face({pod_rear, tail, hip}, GRAY);

    // Keep the walls outside the panel down to its bottom corners. Only
    // below the instruments does the footwell narrow towards the floor.
    const Vec3 trim_front{19.2f, s * 9.15f, 8.7f}, trim{10, s * 6.7f, 9.6f};
    const Vec3 sill_front{19.2f, s * 8.95f, 4.35f}, sill{10, s * 6.6f, 4.35f};
    const Vec3 floor_front{19.2f, s * 6, 1.5f}, floor{10, s * 5.5f, 1.5f}, floor_rear{2.5f, s * 4, 3};
    b.face({rim_front, rim, trim, trim_front}, MAIN);
    b.face({rim, rim_rear, trim}, MAIN);
    b.face({trim_front, trim, sill, sill_front}, GRAY, 150);
    b.face({sill_front, sill, floor, floor_front}, GRAY, 100);
    b.face({trim, rim_rear, floor_rear, sill}, GRAY, 150);
    b.face({sill, floor_rear, floor}, GRAY, 100);
    if (s > 0) b.face({floor_front, floor, other(floor), other(floor_front)}, GRAY, 90);
    b.face({floor, floor_rear, other(floor_rear), other(floor)}, GRAY, 130);
    b.face({rim_rear, floor_rear, other(floor_rear), other(rim_rear)}, GRAY, 130);
    b.face({top_front, rim_rear, other(rim_rear), other(top_front)}, GRAY);
    // Close the front wall against the cowl. The top of the instrument
    // texture is partly transparent, so the body color shows through.
    if (s > 0) {
      b.face({rim_front, bend, lip, other(lip), other(bend), other(rim_front)}, MAIN);
      b.face({rim_front, trim_front, other(trim_front), other(rim_front)}, BLACK);
      b.face({trim_front, sill_front, floor_front, other(floor_front), other(sill_front), other(trim_front)}, BLACK);
    }

    b.console(s);

    const Vec3 wing_front{-29.4f, s * 10.9f, 16.4f}, wing_rear{-43.7f, s * 11, 15.4f}, wing_low{-43.7f, s * 11, 11.2f};
    b.face({wing_front, wing_rear, other(wing_rear), other(wing_front)}, SECOND);
    b.face({wing_front, wing_rear, wing_low}, SECOND);
    b.face({{41.2f, s * 1.9f, 1.9f}, {39.6f, s * 1.5f, 4}, {36.9f, s * 14.8f, 2.9f}, {41, s * 15.7f, 1.8f}}, SECOND);
    // Front suspension: two flat arms.
    const Vec3 hub = wheel_center(s > 0 ? 1 : 0);
    b.face({{29, s * 3, 6.5f}, {27.8f, s * 3.5f, 6.8f}, {25.3f, hub.y, 7.2f}, {26, hub.y, 7.2f}}, BLACK);
    b.face({{23, s * 6, 7}, {22, s * 6.5f, 7}, {25, hub.y, 7.2f}, {25.7f, hub.y, 7.2f}}, BLACK);

    // Mirrors on short arms, with the shape of the original's glass.
    const int side = s > 0;
    const Vec3 center = mirror_center(side);
    const float x = center.x, z0 = center.z - GLASS_HALF_H;
    b.face({{x + 0.5f, s * 9, 9}, {x + 1.5f, s * 9, 9}, {x + 1.5f, s * 11, z0}, {x + 0.5f, s * 11, z0}}, BLACK);
    Builder m;
    auto box = [s](float x0, float grow) {
      const float w = s * (GLASS_HALF_W + grow), h = GLASS_HALF_H + grow;
      return std::array<Vec3, 4>{Vec3{x0, -w, -h}, {x0, w, -h}, {x0, w, h}, {x0, -w, h}};
    };
    const auto back = box(1.6f, 0), front = box(0, 0.35f), glass = box(GLASS_X, 0);
    m.face({back[0], back[1], back[2], back[3]}, MAIN);
    for (size_t i = 0; i < 4; ++i) m.face({front[i], front[(i + 1) % 4], back[(i + 1) % 4], back[i]}, MAIN);
    m.face({front[0], front[1], front[2], front[3]}, BLACK);
    const float in = s < 0 ? 40 : 280, out = s < 0 ? 0 : 320;
    textured(m, {glass[0], glass[1], glass[2], glass[3]}, {{in, 165}, {out, 165}, {out, 150}, {in, 150}}, Surface::Glass);
    own.mirror[side] = std::move(m.mesh);
  }
  b.face({{-36.6f, 0, 15.7f}, {-41, 0, 16}, {-37.6f, 0, 4.9f}, {-33.4f, 0, 6.6f}}, SECOND);

  own.body = std::move(b.mesh);
  for (int i = 0; i < WHEEL_COUNT; ++i) {
    const Wheel& spec = WHEELS[i / 2];
    const float side = (i & 1) ? 1.0f : -1.0f;
    const Vec3 center = wheel_center(i);
    Builder intact, damaged;
    intact.own_wheel(spec, side, wheel_corners);
    for (Vertex& v : intact.mesh.vertices) v.at = v.at - center;
    own.wheel[i] = std::move(intact.mesh);

    damaged.damaged_wheel(spec, side, i + 1);
    for (Vertex& v : damaged.mesh.vertices) v.at = v.at - center;
    own.damaged_wheel[i] = std::move(damaged.mesh);
  }
  auto finish = [](Mesh& m, float crease) {
    for (Vertex& v : m.vertices) v.kind = 3;
    m.smooth(crease);
  };
  finish(own.body, 0.9f);
  for (int i = 0; i < 2; ++i) finish(own.mirror[i], 0.9f);
  for (int i = 0; i < WHEEL_COUNT; ++i) {
    finish(own.wheel[i], 0.9f);
    // Keep torn rubber edges crisp on damaged tires.
    finish(own.damaged_wheel[i], 0.45f);
  }
  return own;
}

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

Placement shadow(const Placement& p) {
  const float z = dot(LIGHT, p.up);
  Placement s = p;
  s.up = p.forward * (-dot(LIGHT, p.forward) / z) + p.right * (-dot(LIGHT, p.right) / z);
  return s;
}

Moving build_moving(const Snapshot& snapshot) {
  Moving m;
  std::vector<Vec3> points;
  for (const Effect& e : snapshot.effects) {
    points.clear();
    for (const Effect::Point& p : e.points) points.push_back(p.at);
    switch (e.kind) {
      case Effect::Kind::Polygon: m.solid.polygon(points, e.style); break;
      case Effect::Kind::Line:
        for (size_t i = 1; i < points.size(); ++i) m.solid.line(points[i - 1], points[i], e.style, 1.5f);
        break;
      case Effect::Kind::Disc: m.smoke.disc(points[0], e.radius, e.style); break;
    }
  }
  return m;
}

}  // namespace game
