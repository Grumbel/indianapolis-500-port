// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// The port's own menu, drawn over the game: a stack of pages with items.
#pragma once

#include "menu_font.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

enum class MenuGlyph : uint8_t {
  None,
  DPad,
  FaceA,
  FaceB,
  FaceX,
  FaceY,
  Cross,
  Circle,
  Square,
  Triangle,
};

struct MenuHint {
  MenuGlyph glyph = MenuGlyph::None;
  std::string label;
};

// One paragraph of a notice card. An empty string is a blank line.
struct NoticeText {
  std::string text;
  uint32_t color = 0xFFC8D2E2;
};

struct MenuItem {
  std::string text;
  std::function<std::string()> value = {};  // shown on the right
  std::function<MenuGlyph()> value_glyph = {};  // controller badge on the right
  std::function<void(int)> change = {};     // left (-1) or right (1); select counts as right
  std::function<void()> select = {};
  std::function<void()> clear = {};         // unbind/reset the selected binding
  std::function<const uint32_t*()> picture = {};  // shown while selected, Menu::PIC_W x PIC_H XRGB
};

struct MenuPage {
  std::string title;
  std::vector<MenuItem> items;
  int at = 0;
  bool binding_page = false;  // hints show bind/unbind even without a connected controller
};

class Menu {
public:
  static constexpr int W = 960, H = 720, PIC_W = 160, PIC_H = 100;
  static constexpr int GLYPH_SIZE = 24;
  enum class Key { Up, Down, Left, Right, Select, Back, Clear };

  bool open() const { return !stack_.empty(); }
  void push(MenuPage page) { stack_.push_back(std::move(page)); message.clear(); shown_.clear(); }
  void pop() { if (open()) stack_.pop_back(); shown_.clear(); }
  void close() { stack_.clear(); shown_.clear(); }
  // Selects the item with this text on the open page.
  void focus(const std::string& text) {
    if (!open()) return;
    MenuPage& p = stack_.back();
    for (int i = 0; i < int(p.items.size()); ++i)
      if (p.items[size_t(i)].text == text) {
        p.at = i;
        return;
      }
  }
  const MenuPage* page() const { return open() ? &stack_.back() : nullptr; }
  const MenuItem* current() const {
    if (!open() || stack_.back().items.empty()) return nullptr;
    return &stack_.back().items[size_t(stack_.back().at)];
  }
  std::string message;         // last line inside the card, until the next key
  std::vector<MenuHint> hints; // optional legend drawn in a pill below the card

  void key(Key k) {
    if (!open()) return;
    message.clear();
    MenuPage& p = stack_.back();
    const int n = int(p.items.size());
    switch (k) {
      case Key::Up: p.at = (p.at + n - 1) % n; return;
      case Key::Down: p.at = (p.at + 1) % n; return;
      case Key::Back: pop(); return;
      default: break;
    }
    // A copy: the action may close this page.
    const MenuItem item = p.items[size_t(p.at)];
    if (k == Key::Clear) { if (item.clear) item.clear(); return; }
    if (item.change) item.change(k == Key::Left ? -1 : 1);
    else if (item.select && k == Key::Select) item.select();
  }

  // Another number whenever draw() has made another picture. Never 0.
  unsigned revision() const { return revision_; }

  // W x H pixels, ARGB with premultiplied alpha. Draws only if something on
  // the page is different from the last time: this is slow on a handheld.
  const std::vector<uint32_t>& draw() {
    std::string now = open() ? contents() : "closed";
    if (now == shown_) return pixels_;
    shown_ = std::move(now);
    ++revision_;
    if (!open()) {
      pixels_.assign(size_t(W * H), 0);
      return pixels_;
    }

    const MenuPage& p = stack_.back();
    const int n = int(p.items.size());
    constexpr int CARD_W = 780, X = (W - CARD_W) / 2, RADIUS = 16;
    constexpr int HEADER_H = 54, TOP_PAD = 14, FOOTER_H = 44;
    constexpr int HINT_GAP = 14, HINT_H = 42;
    const bool show_hints = !hints.empty();
    const int row_h = n >= 12 ? 34 : n >= 9 ? 36 : 38;
    const int card_h = HEADER_H + TOP_PAD + n * row_h + FOOTER_H;
    const int total_h = card_h + (show_hints ? HINT_GAP + HINT_H : 0);
    const int top = std::max(14, (H - total_h) / 2);

    // What stays the same while the selection moves is kept.
    if (card_.empty() || card_top_ != top || card_h_ != card_h) {
      // Subtle full-screen scrim so bright skies and gauges soften behind the card.
      pixels_.assign(size_t(W * H), premul(0x46060B14));
      // Card shadow and body.
      draw_shadow(X, top, CARD_W, card_h, RADIUS, 14, 6);
      draw_round_rect_vgrad(X, top, CARD_W, card_h, RADIUS, 0xEA141C2B, 0xEE0D131E);
      // Crimson racing header with rounded top corners and bottom accent stripe.
      draw_header(X, top, CARD_W, HEADER_H, RADIUS);
      draw_round_rect_border(X, top, CARD_W, card_h, RADIUS, 1.25f, 0x883A4C6A);
      card_ = pixels_;
      card_top_ = top;
      card_h_ = card_h;
    } else {
      pixels_ = card_;
    }

    print(X + 28, text_top(menu_font::title::FONT, top, HEADER_H, 18), menu_font::title::FONT, p.title, 0xFFFFFFFF);

    const bool pictures = std::any_of(p.items.begin(), p.items.end(), [](const MenuItem& m) { return bool(m.picture); });
    constexpr int VIEW_PIC_W = PIC_W * 2, VIEW_PIC_H = PIC_H * 2;
    const int list_top = top + HEADER_H + TOP_PAD;
    const int right_edge = X + CARD_W - 26 - (pictures ? VIEW_PIC_W + 24 : 0);

    for (int i = 0; i < n; ++i) {
      const MenuItem& item = p.items[size_t(i)];
      const int ry = list_top + i * row_h;
      const bool at = i == p.at;
      const bool has_pic = at && item.picture && item.picture();

      if (at) {
        const int pill_x = X + 14, pill_w = right_edge - pill_x + 12, pill_y = ry + 1, pill_h = row_h - 2;
        draw_round_rect_vgrad(pill_x, pill_y, pill_w, pill_h, 8, 0xFF2B528A, 0xFF1E3A64);
        draw_round_rect_border(pill_x, pill_y, pill_w, pill_h, 8, 1.0f, 0x448AB4F8);
        // Gold left accent bar on the active row.
        draw_round_rect(pill_x, pill_y + 4, 4, pill_h - 8, 2, 0xFFF5C042);
      } else if (i > 0 && i - 1 != p.at) {
        // Whisper-quiet divider between inactive rows.
        fill_blend(X + 28, ry, right_edge - (X + 28), 1, 0x18FFFFFF);
      }

      const int ty = text_top(menu_font::body::FONT, ry, row_h, 15);
      print(X + 28, ty, menu_font::body::FONT, item.text, at ? 0xFFFFFFFF : 0xFFC8D2E2);

      const MenuGlyph vg = item.value_glyph ? item.value_glyph() : MenuGlyph::None;
      const uint32_t val_col = at ? 0xFFFFD45A : 0xFFA2B2C8;
      if (vg != MenuGlyph::None && vg != MenuGlyph::DPad) {
        draw_glyph(right_edge - GLYPH_SIZE, ry + (row_h - GLYPH_SIZE) / 2, GLYPH_SIZE, vg);
      } else if (item.value) {
        const std::string v = item.value();
        const int vw = text_width(menu_font::body::FONT, v);
        if (item.change) {
          constexpr int CHEV_W = 8, CHEV_PAD = 10;
          const int vx = right_edge - CHEV_W - CHEV_PAD - vw;
          draw_chevron(right_edge - CHEV_W / 2.0f, ry + row_h / 2.0f, 4.5f, true, at ? 0xFFFFD45A : 0xFF7B8CA6);
          print(vx, ty, menu_font::body::FONT, v, val_col);
          draw_chevron(vx - CHEV_PAD - CHEV_W / 2.0f, ry + row_h / 2.0f, 4.5f, false, at ? 0xFFFFD45A : 0xFF7B8CA6);
        } else {
          const int tx = right_edge - vw;
          print(tx, ty, menu_font::body::FONT, v, val_col);
          if (vg == MenuGlyph::DPad)
            draw_glyph(tx - GLYPH_SIZE - 8, ry + (row_h - GLYPH_SIZE) / 2, GLYPH_SIZE, vg);
        }
      }

      if (has_pic) {
        const int px = X + CARD_W - 26 - VIEW_PIC_W;
        const int py = list_top + 4;
        draw_round_rect(px - 2, py - 2, VIEW_PIC_W + 4, VIEW_PIC_H + 4, 8, 0xFF3A4C6A);
        blit_picture(px, py, VIEW_PIC_W, VIEW_PIC_H, item.picture(), 6);
      }
    }

    // Subtle divider above footer message.
    const int footer_y = top + card_h - FOOTER_H;
    const std::string footer = message.empty() ? (show_hints ? "" : "Arrows to move   |   Enter to select   |   Esc to go back") : message;
    if (!footer.empty()) {
      fill_blend(X + 24, footer_y + 4, CARD_W - 48, 1, 0x24FFFFFF);
      print(X + 28, text_top(menu_font::body::FONT, footer_y + 5, FOOTER_H - 5, 15),
            menu_font::body::FONT, footer, message.empty() ? 0xFF8898B2 : 0xFFFFD45A);
    }

    if (show_hints) draw_hints(top + card_h + HINT_GAP, HINT_H, CARD_W);
    return pixels_;
  }

  // Full-screen card for a message with no game behind it. W x H, ARGB.
  const std::vector<uint32_t>& draw_notice(const std::string& title, const std::vector<NoticeText>& paragraphs) {
    shown_.clear();
    ++revision_;
    pixels_.assign(size_t(W * H), 0xFF0D131E);
    constexpr int CARD_W = 780, X = (W - CARD_W) / 2, RADIUS = 16;
    constexpr int HEADER_H = 54, PAD_X = 28, PAD_Y = 22;
    constexpr int MAX_W = CARD_W - PAD_X * 2;
    const int line_h = menu_font::body::HEIGHT;

    struct Row { std::string text; uint32_t color; bool blank; };
    std::vector<Row> rows;
    for (const NoticeText& p : paragraphs) {
      if (p.text.empty()) { rows.push_back({"", 0, true}); continue; }
      for (const std::string& line : wrap_text(menu_font::body::FONT, p.text, MAX_W))
        rows.push_back({line, p.color, false});
    }

    int body_h = 0;
    for (const Row& r : rows) body_h += r.blank ? line_h / 2 : line_h;
    const int card_h = HEADER_H + PAD_Y + body_h + PAD_Y;
    const int top = std::max(14, (H - card_h) / 2);

    draw_shadow(X, top, CARD_W, card_h, RADIUS, 14, 6);
    draw_round_rect_vgrad(X, top, CARD_W, card_h, RADIUS, 0xEA141C2B, 0xEE0D131E);
    draw_header(X, top, CARD_W, HEADER_H, RADIUS);
    draw_round_rect_border(X, top, CARD_W, card_h, RADIUS, 1.25f, 0x883A4C6A);
    print(X + PAD_X, text_top(menu_font::title::FONT, top, HEADER_H, 18), menu_font::title::FONT, title, 0xFFFFFFFF);

    int y = top + HEADER_H + PAD_Y;
    for (const Row& r : rows) {
      if (!r.blank)
        print(X + PAD_X, text_top(menu_font::body::FONT, y, line_h, 15), menu_font::body::FONT, r.text, r.color);
      y += r.blank ? line_h / 2 : line_h;
    }
    return pixels_;
  }

private:
  // Everything draw() shows, to notice a change. The pictures belong to the
  // page: they do not change while it is open.
  std::string contents() const {
    const MenuPage& p = stack_.back();
    std::string s = p.title + '\0' + message + '\0' + std::to_string(p.at) + '\0';
    for (const MenuItem& item : p.items) {
      s += item.text + '\0';
      if (item.value) s += item.value();
      s += '\0';
      s += item.value_glyph ? char(item.value_glyph()) : '\0';
    }
    for (const MenuHint& hint : hints) {
      s += char(hint.glyph);
      s += hint.label + '\0';
    }
    return s;
  }

  static uint32_t premul(uint32_t argb) {
    const uint32_t a = argb >> 24;
    const uint32_t r = ((argb >> 16) & 0xFF) * a / 255;
    const uint32_t g = ((argb >> 8) & 0xFF) * a / 255;
    const uint32_t b = (argb & 0xFF) * a / 255;
    return (a << 24) | (r << 16) | (g << 8) | b;
  }

  static uint32_t scale_alpha(uint32_t argb, float k) {
    const uint32_t a = uint32_t(std::clamp(float(argb >> 24) * k, 0.0f, 255.0f));
    return (a << 24) | (argb & 0x00FFFFFF);
  }

  static uint32_t lerp_color(uint32_t c0, uint32_t c1, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    auto ch = [&](int s) {
      const float a = float((c0 >> s) & 0xFF), b = float((c1 >> s) & 0xFF);
      return uint32_t(std::lround(a + (b - a) * t));
    };
    return (ch(24) << 24) | (ch(16) << 16) | (ch(8) << 8) | ch(0);
  }

  // Porter-Duff source-over onto premultiplied ARGB destination.
  void blend_pixel(int x, int y, uint32_t src_argb) {
    if (x < 0 || x >= W || y < 0 || y >= H) return;
    const uint32_t sa = src_argb >> 24;
    if (sa == 0) return;
    uint32_t& dst = pixels_[size_t(y * W + x)];
    if (sa == 255) { dst = src_argb; return; }
    const uint32_t sr = ((src_argb >> 16) & 0xFF) * sa / 255;
    const uint32_t sg = ((src_argb >> 8) & 0xFF) * sa / 255;
    const uint32_t sb = (src_argb & 0xFF) * sa / 255;
    const uint32_t inv = 255 - sa;
    const uint32_t da = sa + ((dst >> 24) * inv + 127) / 255;
    const uint32_t dr = std::min(255u, sr + (((dst >> 16) & 0xFF) * inv + 127) / 255);
    const uint32_t dg = std::min(255u, sg + (((dst >> 8) & 0xFF) * inv + 127) / 255);
    const uint32_t db = std::min(255u, sb + ((dst & 0xFF) * inv + 127) / 255);
    dst = (da << 24) | (dr << 16) | (dg << 8) | db;
  }

  void fill_blend(int x, int y, int w, int h, uint32_t argb) {
    const int x0 = std::max(x, 0), x1 = std::min(x + w, W);
    const int y0 = std::max(y, 0), y1 = std::min(y + h, H);
    for (int j = y0; j < y1; ++j)
      for (int i = x0; i < x1; ++i) blend_pixel(i, j, argb);
  }

  static float sdf_round_rect(float px, float py, float cx, float cy, float hw, float hh, float r) {
    const float dx = std::abs(px - cx) - (hw - r);
    const float dy = std::abs(py - cy) - (hh - r);
    const float ox = std::max(dx, 0.0f), oy = std::max(dy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.0f) - r;
  }

  static float sdf_segment(float px, float py, float ax, float ay, float bx, float by) {
    const float pax = px - ax, pay = py - ay;
    const float bax = bx - ax, bay = by - ay;
    const float h = std::clamp((pax * bax + pay * bay) / std::max(bax * bax + bay * bay, 1e-6f), 0.0f, 1.0f);
    const float dx = pax - bax * h, dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy);
  }

  // Pixels x0 to x1 of a row in one colour. Neighbours are mostly alike.
  void blend_run(int x0, int x1, int y, uint32_t argb) {
    if (x0 >= x1 || (argb >> 24) == 0) return;
    uint32_t* const row = &pixels_[size_t(y * W)];
    if ((argb >> 24) == 255) { std::fill(row + x0, row + x1, argb); return; }
    uint32_t before = row[x0];
    blend_pixel(x0, y, argb);
    uint32_t after = row[x0];
    for (int i = x0 + 1; i < x1; ++i) {
      if (row[i] != before) {
        before = row[i];
        blend_pixel(i, y, argb);
        after = row[i];
      }
      row[i] = after;
    }
  }

  // One row of a shape made of a rounded rectangle. `color(d)` is the colour at
  // the distance d from its edge, and has to be the same everywhere deeper
  // inside than 3 pixels. Only the left and right ends are done pixel by pixel.
  template <typename Color>
  void shade_row(int j, int x0, int x1, float cx, float cy, float hw, float hh, float r, Color color) {
    const float py = j + 0.5f;
    const bool rounded = std::abs(py - cy) > hh - r - 4;  // here the distance depends on the row
    const float inset = rounded ? r + 1 : 4.0f;
    const int a = std::clamp(int(std::ceil(cx - hw + inset)), x0, x1);
    const int b = std::clamp(int(std::floor(cx + hw - inset)), a, x1);
    auto at = [&](int i) { return color(sdf_round_rect(i + 0.5f, py, cx, cy, hw, hh, r)); };
    for (int i = x0; i < a; ++i) blend_pixel(i, j, at(i));
    if (a < b) blend_run(a, b, j, at((a + b) / 2));
    for (int i = b; i < x1; ++i) blend_pixel(i, j, at(i));
  }

  static uint32_t cover(uint32_t argb, float d) {
    const float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
    return cov > 0.0f ? scale_alpha(argb, cov) : 0;
  }

  void draw_shadow(int x, int y, int w, int h, float r, int spread, int y_off) {
    const float cx = x + w * 0.5f, cy = y + y_off + h * 0.5f;
    const float hw = w * 0.5f, hh = h * 0.5f;
    const int x0 = std::max(0, x - spread), x1 = std::min(W, x + w + spread);
    const int y0 = std::max(0, y + y_off - spread), y1 = std::min(H, y + y_off + h + spread);
    for (int j = y0; j < y1; ++j)
      shade_row(j, x0, x1, cx, cy, hw, hh, r, [&](float d) -> uint32_t {
        if (d >= float(spread)) return 0;
        const float t = d <= 0.0f ? 1.0f : 1.0f - d / float(spread);
        return scale_alpha(0x70000000, t * t);
      });
  }

  void draw_round_rect(int x, int y, int w, int h, float r, uint32_t argb) {
    draw_round_rect_vgrad(x, y, w, h, r, argb, argb);
  }

  void draw_round_rect_vgrad(int x, int y, int w, int h, float r, uint32_t top_col, uint32_t bot_col) {
    const float cx = x + w * 0.5f, cy = y + h * 0.5f;
    const float hw = w * 0.5f, hh = h * 0.5f;
    const int x0 = std::max(0, x - 1), x1 = std::min(W, x + w + 1);
    const int y0 = std::max(0, y - 1), y1 = std::min(H, y + h + 1);
    for (int j = y0; j < y1; ++j) {
      const float py = j + 0.5f;
      const uint32_t col = top_col == bot_col ? top_col : lerp_color(top_col, bot_col, (py - y) / std::max(float(h), 1.0f));
      shade_row(j, x0, x1, cx, cy, hw, hh, r, [&](float d) { return cover(col, d); });
    }
  }

  void draw_round_rect_border(int x, int y, int w, int h, float r, float thickness, uint32_t argb) {
    const float cx = x + w * 0.5f, cy = y + h * 0.5f;
    const float hw = w * 0.5f, hh = h * 0.5f;
    const int x0 = std::max(0, x - 2), x1 = std::min(W, x + w + 2);
    const int y0 = std::max(0, y - 2), y1 = std::min(H, y + h + 2);
    for (int j = y0; j < y1; ++j)
      shade_row(j, x0, x1, cx, cy, hw, hh, r, [&](float d) {
        return cover(argb, std::abs(d + thickness * 0.5f) - thickness * 0.5f);
      });
  }

  void draw_header(int x, int y, int w, int h, float r) {
    const float cx = x + w * 0.5f, cy = y + (h + r) * 0.5f;
    const float hw = w * 0.5f, hh = (h + r) * 0.5f;
    const int x0 = std::max(0, x - 1), x1 = std::min(W, x + w + 1);
    const int y0 = std::max(0, y - 1), y1 = std::min(H, y + h);
    for (int j = y0; j < y1; ++j) {
      const float py = j + 0.5f;
      const float t = (py - y) / std::max(float(h), 1.0f);
      uint32_t col = j >= y + h - 2 ? 0xFFF04A42u : lerp_color(0xFFC02428, 0xFF821418, t);
      if (j == y + 1) col = lerp_color(col, 0xFFFFFFFF, 0.14f);
      shade_row(j, x0, x1, cx, cy, hw, hh, r, [&](float d) { return cover(col, d); });
    }
  }

  void draw_chevron(float cx, float cy, float size, bool right, uint32_t argb) {
    const float dir = right ? 1.0f : -1.0f;
    const float ax = cx - dir * size * 0.45f, ay = cy - size;
    const float bx = cx + dir * size * 0.55f, by = cy;
    const float cx2 = ax, cy2 = cy + size;
    const int x0 = int(std::floor(cx - size - 2)), x1 = int(std::ceil(cx + size + 2));
    const int y0 = int(std::floor(cy - size - 2)), y1 = int(std::ceil(cy + size + 2));
    for (int j = y0; j <= y1; ++j) {
      const float py = j + 0.5f;
      for (int i = x0; i <= x1; ++i) {
        const float px = i + 0.5f;
        const float d = std::min(sdf_segment(px, py, ax, ay, bx, by), sdf_segment(px, py, bx, by, cx2, cy2)) - 1.15f;
        const float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
        if (cov > 0.0f) blend_pixel(i, j, scale_alpha(argb, cov));
      }
    }
  }

  // Between two colours, t of 256.
  static uint32_t mix(uint32_t c0, uint32_t c1, uint32_t t) {
    const uint32_t rb = ((c0 & 0xFF00FF) * (256 - t) + (c1 & 0xFF00FF) * t + 0x800080) >> 8;
    const uint32_t g = ((c0 & 0x00FF00) * (256 - t) + (c1 & 0x00FF00) * t + 0x008000) >> 8;
    return 0xFF000000 | (rb & 0xFF00FF) | (g & 0x00FF00);
  }

  void blit_picture(int x, int y, int w, int h, const uint32_t* from, float r) {
    const float cx = x + w * 0.5f, cy = y + h * 0.5f;
    const float hw = w * 0.5f, hh = h * 0.5f;
    for (int j = 0; j < h; ++j) {
      const float sy = (j + 0.5f) * float(PIC_H) / float(h) - 0.5f;
      const int y0 = std::clamp(int(std::floor(sy)), 0, PIC_H - 1), y1 = std::min(y0 + 1, PIC_H - 1);
      const float fy = std::clamp(sy - y0, 0.0f, 1.0f);
      for (int i = 0; i < w; ++i) {
        const float d = sdf_round_rect(x + i + 0.5f, y + j + 0.5f, cx, cy, hw, hh, r);
        const float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
        if (cov <= 0.0f) continue;
        const float sx = (i + 0.5f) * float(PIC_W) / float(w) - 0.5f;
        const int x0 = std::clamp(int(std::floor(sx)), 0, PIC_W - 1), x1 = std::min(x0 + 1, PIC_W - 1);
        const float fx = std::clamp(sx - x0, 0.0f, 1.0f);
        const uint32_t c00 = from[y0 * PIC_W + x0], c10 = from[y0 * PIC_W + x1];
        const uint32_t c01 = from[y1 * PIC_W + x0], c11 = from[y1 * PIC_W + x1];
        const uint32_t tx = uint32_t(fx * 256), ty = uint32_t(fy * 256);
        blend_pixel(x + i, y + j, scale_alpha(mix(mix(c00, c10, tx), mix(c01, c11, tx), ty), cov));
      }
    }
  }

  static int text_top(const menu_font::Font& font, int box_y, int box_h, int cap_h) {
    const int baseline = box_y + (box_h + cap_h) / 2;
    return baseline - font.ascent;
  }

  // Breaks on spaces. A word wider than max_w is split so a long path still fits.
  static std::vector<std::string> wrap_text(const menu_font::Font& font, const std::string& text, int max_w) {
    std::vector<std::string> lines;
    std::string line, word;
    auto take = [&]() {
      if (word.empty()) return;
      while (text_width(font, word) > max_w && word.size() > 1) {
        std::string cut;
        for (unsigned char ch : word) {
          const std::string next = cut + char(ch);
          if (!cut.empty() && text_width(font, next) > max_w) break;
          cut.push_back(char(ch));
        }
        if (!line.empty()) { lines.push_back(std::move(line)); line.clear(); }
        lines.push_back(cut);
        word.erase(0, cut.size());
      }
      if (word.empty()) return;
      if (line.empty()) line = word;
      else {
        const std::string trial = line + " " + word;
        if (text_width(font, trial) <= max_w) line = trial;
        else { lines.push_back(line); line = word; }
      }
      word.clear();
    };
    for (unsigned char ch : text) {
      if (ch == '\n') { take(); lines.push_back(std::move(line)); line.clear(); }
      else if (ch == ' ' || ch == '\t') take();
      else word.push_back(char(ch));
    }
    take();
    if (!line.empty()) lines.push_back(std::move(line));
    return lines;
  }

  static int text_width(const menu_font::Font& font, const std::string& text) {
    int w = 0;
    for (unsigned char ch : text) {
      const int idx = (ch >= 32 && ch < 127) ? int(ch) - 32 : int('?') - 32;
      w += font.glyphs[idx].advance;
    }
    return w;
  }

  void print(int x, int y, const menu_font::Font& font, const std::string& text, uint32_t argb) {
    for (unsigned char ch : text) {
      const int idx = (ch >= 32 && ch < 127) ? int(ch) - 32 : int('?') - 32;
      const menu_font::Glyph& g = font.glyphs[idx];
      const uint8_t* bm = font.bitmap + g.offset;
      for (int r = 0; r < g.h; ++r) {
        for (int c = 0; c < g.w; ++c) {
          const uint8_t a = bm[r * g.w + c];
          if (a) blend_pixel(x + g.x_off + c, y + g.y_off + r, scale_alpha(argb, float(a) / 255.0f));
        }
      }
      x += g.advance;
    }
  }

  void draw_badge_letter(int cx, int cy, int glyph_idx, uint32_t argb) {
    const menu_font::Glyph& g = menu_font::badge::GLYPHS[glyph_idx];
    const uint8_t* bm = menu_font::badge::BITMAP + g.offset;
    const int ox = cx - g.w / 2;
    const int oy = cy - g.h / 2;
    for (int r = 0; r < g.h; ++r) {
      for (int c = 0; c < g.w; ++c) {
        const uint8_t a = bm[r * g.w + c];
        if (a) blend_pixel(ox + c, oy + r, scale_alpha(argb, float(a) / 255.0f));
      }
    }
  }

  void draw_glyph(int x, int y, int size, MenuGlyph g) {
    if (g == MenuGlyph::None) return;
    const float cx = x + size * 0.5f, cy = y + size * 0.5f;
    const float r = size * 0.5f - 0.5f;

    if (g == MenuGlyph::DPad) {
      // Smooth beveled cross with recessed center hub.
      const float arm_w = size * 0.17f, arm_l = size * 0.45f;
      for (int j = y - 1; j <= y + size; ++j) {
        const float py = j + 0.5f;
        for (int i = x - 1; i <= x + size; ++i) {
          const float px = i + 0.5f;
          const float dv = sdf_round_rect(px, py, cx, cy, arm_w, arm_l, 2.5f);
          const float dh = sdf_round_rect(px, py, cx, cy, arm_l, arm_w, 2.5f);
          const float d = std::min(dv, dh);
          const float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
          if (cov <= 0.0f) continue;
          const float t = (py - y) / float(size);
          uint32_t col = d > -1.2f ? 0xFF5D6E8A : lerp_color(0xFFE6EDF6, 0xFFB8C4D6, t);
          const float hub = std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
          if (hub < size * 0.13f) col = 0xFF283244;
          else if (hub < size * 0.17f) col = 0xFF7B8CA4;
          blend_pixel(i, j, scale_alpha(col, cov));
        }
      }
      return;
    }

    uint32_t top_col = 0xFF394458, bot_col = 0xFF202836, rim_col = 0xFF6B7C98, fg_col = 0xFFFFFFFF;
    int badge_idx = -1;
    switch (g) {
      case MenuGlyph::FaceA: top_col = 0xFF3CC25C; bot_col = 0xFF23863B; rim_col = 0xFF175525; badge_idx = 0; break;
      case MenuGlyph::FaceB: top_col = 0xFFEA4E4E; bot_col = 0xFFB62828; rim_col = 0xFF6C1818; badge_idx = 1; break;
      case MenuGlyph::FaceX: top_col = 0xFF4C92EE; bot_col = 0xFF2662B8; rim_col = 0xFF183B70; badge_idx = 2; break;
      case MenuGlyph::FaceY: top_col = 0xFFF2BC2E; bot_col = 0xFFC28C10; rim_col = 0xFF725008; badge_idx = 3; break;
      case MenuGlyph::Cross: fg_col = 0xFF74BEFF; break;
      case MenuGlyph::Circle: fg_col = 0xFFFF6E7A; break;
      case MenuGlyph::Square: fg_col = 0xFFF684CC; break;
      case MenuGlyph::Triangle: fg_col = 0xFF52E2A0; break;
      default: return;
    }

    // Soft SDF circle with gradient, subtle top specular sheen, and crisp rim.
    for (int j = y - 1; j <= y + size; ++j) {
      const float py = j + 0.5f;
      const float t = std::clamp((py - y) / float(size), 0.0f, 1.0f);
      for (int i = x - 1; i <= x + size; ++i) {
        const float px = i + 0.5f;
        const float dx = px - cx, dy = py - cy;
        const float dist = std::sqrt(dx * dx + dy * dy) - r;
        const float cov = std::clamp(0.5f - dist, 0.0f, 1.0f);
        if (cov <= 0.0f) continue;
        uint32_t col = dist > -1.3f ? rim_col : lerp_color(top_col, bot_col, t);
        if (dist <= -1.3f && py < cy) {
          const float sheen = std::clamp(1.0f - std::abs(py - (y + size * 0.28f)) / (size * 0.28f), 0.0f, 1.0f);
          col = lerp_color(col, 0xFFFFFFFF, sheen * 0.16f);
        }
        blend_pixel(i, j, scale_alpha(col, cov));
      }
    }

    if (badge_idx >= 0) {
      // Subtle shadow behind the letter for crisp pop.
      draw_badge_letter(int(std::lround(cx)), int(std::lround(cy)) + 1, badge_idx, 0x44000000);
      draw_badge_letter(int(std::lround(cx)), int(std::lround(cy)), badge_idx, fg_col);
      return;
    }

    // Crisp anti-aliased PlayStation symbols.
    const float sr = size * 0.23f;
    const float sw = 1.25f;
    for (int j = y; j < y + size; ++j) {
      const float py = j + 0.5f;
      for (int i = x; i < x + size; ++i) {
        const float px = i + 0.5f;
        float d = 100.0f;
        if (g == MenuGlyph::Cross) {
          d = std::min(sdf_segment(px, py, cx - sr, cy - sr, cx + sr, cy + sr),
                       sdf_segment(px, py, cx + sr, cy - sr, cx - sr, cy + sr)) - sw;
        } else if (g == MenuGlyph::Circle) {
          d = std::abs(std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy)) - sr * 1.12f) - sw;
        } else if (g == MenuGlyph::Square) {
          d = std::abs(sdf_round_rect(px, py, cx, cy, sr, sr, 0.5f)) - sw;
        } else if (g == MenuGlyph::Triangle) {
          const float ax = cx, ay = cy - sr * 1.12f;
          const float bx = cx + sr * 1.15f, by = cy + sr * 0.90f;
          const float cx2 = cx - sr * 1.15f, cy2 = by;
          d = std::min({sdf_segment(px, py, ax, ay, bx, by),
                        sdf_segment(px, py, bx, by, cx2, cy2),
                        sdf_segment(px, py, cx2, cy2, ax, ay)}) - sw;
        }
        const float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
        if (cov > 0.0f) blend_pixel(i, j, scale_alpha(fg_col, cov));
      }
    }
  }

  void draw_hints(int y, int h, int max_w) {
    constexpr int GAP = 8, SEP = 28, PAD = 24;
    int total = 0;
    for (size_t i = 0; i < hints.size(); ++i) {
      if (i) total += SEP;
      if (hints[i].glyph != MenuGlyph::None) total += GLYPH_SIZE + (hints[i].label.empty() ? 0 : GAP);
      total += text_width(menu_font::body::FONT, hints[i].label);
    }
    const int bar_w = std::min(max_w, total + 2 * PAD);
    const int bar_x = (W - bar_w) / 2;
    const float r = h * 0.5f;
    draw_shadow(bar_x, y, bar_w, h, r, 10, 4);
    draw_round_rect(bar_x, y, bar_w, h, r, 0xF00F1522);
    draw_round_rect_border(bar_x, y, bar_w, h, r, 1.0f, 0x883A4C6A);
    int cx = bar_x + std::max(PAD, (bar_w - total) / 2);
    const int gy = y + (h - GLYPH_SIZE) / 2;
    const int ty = text_top(menu_font::body::FONT, y, h, 15);
    for (size_t i = 0; i < hints.size(); ++i) {
      if (i) cx += SEP;
      if (hints[i].glyph != MenuGlyph::None) {
        draw_glyph(cx, gy, GLYPH_SIZE, hints[i].glyph);
        cx += GLYPH_SIZE + (hints[i].label.empty() ? 0 : GAP);
      }
      if (!hints[i].label.empty()) {
        print(cx, ty, menu_font::body::FONT, hints[i].label, 0xFFE2E8F2);
        cx += text_width(menu_font::body::FONT, hints[i].label);
      }
    }
  }

  std::vector<MenuPage> stack_;
  std::vector<uint32_t> pixels_;
  std::string shown_;            // contents() of pixels_, empty if they have to be drawn
  unsigned revision_ = 0;
  std::vector<uint32_t> card_;   // the empty card, for a page of this size
  int card_top_ = 0, card_h_ = 0;
};
