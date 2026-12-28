// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Gets the game from the start to its main menu (--skip-intro, or "Skip intro"
// in the menu): clicks the title and credits away and types an answer to the
// question about the pictured car. The screens are recognized by what they look
// like.
#pragma once

#include "amiga/machine.hpp"

#include <cstdint>

class Intro {
public:
  // Call before each frame. False once the menu is there, or if the game does
  // not get there: some dumps want the right answer, which is up to the player.
  bool step(amiga::Machine& m) {
    enum : uint8_t { KEY_1 = 0x01, KEY_RETURN = 0x44 };
    constexpr int ANSWER_TIME = 600, TIMEOUT = 8000;
    ++frames_;
    const Screen screen = look(m);
    if (screen == Screen::Menu || frames_ > TIMEOUT) {
      m.mouse_button(false, false);
      return false;
    }
    if (question_ == 0) {
      m.mouse_button(false, screen == Screen::Other && frames_ % 40 < 6);
      if (screen == Screen::Question && cursor(m)) question_ = frames_;
      return true;
    }
    switch (frames_ - question_) {
      case 10: m.key(KEY_1, true); break;
      case 16: m.key(KEY_1, false); break;
      case 40: m.key(KEY_RETURN, true); break;
      case 46: m.key(KEY_RETURN, false); break;
      case ANSWER_TIME: return false;
      default: break;
    }
    return true;
  }

private:
  // Below the question, when the game waits for the answer.
  static bool cursor(const amiga::Machine& m) {
    for (int y = CURSOR_Y - 4; y <= CURSOR_Y + 4; ++y)
      if (m.framebuffer()[size_t(y * amiga::FB_W + CURSOR_X)] & 0x808080) return true;
    return false;
  }

  enum class Screen { Other, Blank, Question, Menu };

  static Screen look(const amiga::Machine& m) {
    const auto& fb = m.framebuffer();
    auto at = [&fb](int x, int y) { return fb[size_t(y * amiga::FB_W + x)] & 0xFFFFFF; };
    // The menu has a white frame.
    const uint32_t white = at(64, 32);
    auto framed = [&] {
      if ((white & 0xFF) < 0xC0 || at(0, 0) == white || at(70, 40) == white) return false;
      for (int x = 64; x < 576; x += 8)
        if (at(x, 32) != white || at(x, 168) != white) return false;
      for (int y = 32; y < 168; y += 4)
        if (at(64, y) != white || at(575, y) != white) return false;
      return true;
    };
    if (framed()) return Screen::Menu;
    // The question has a gray photograph on black.
    int black = 0, all = 0;
    for (int y = 0; y < amiga::FB_H; y += 2)
      for (int x = 0; x < amiga::FB_W; x += 4) {
        const uint32_t c = at(x, y);
        if ((c & 0xFF) != (c >> 8 & 0xFF) || (c & 0xFF) != c >> 16) return Screen::Other;
        ++all;
        black += c == 0;
      }
    return black == all ? Screen::Blank : black > all / 2 && black < all * 9 / 10 ? Screen::Question : Screen::Other;
  }

  static constexpr int CURSOR_X = 86, CURSOR_Y = 173;

  int frames_ = 0, question_ = 0;
};
