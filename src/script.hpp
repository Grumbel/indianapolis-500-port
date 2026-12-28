// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Scripted input for automated runs, one event per line:
//   <frame> <command> [args]      "+N" counts from the previous event
//   key <SDL scancode name, "_" for space> [down|up|tap]
//   joy <subset of udlrf, or ->   mouse <dx> <dy>   lmb|rmb <0|1>
//   shot <file.ppm>   glshot <file.ppm> [smooth] [<w>x<h>] (with OpenGL)   quit
//   vrshot <file.ppm> [yaw pitch roll] (degrees: right, up, clockwise; both
//     eyes of a headset side by side, with OpenGL)
//   save <file>   load <file> (savestates)
//   pad <steer -1..1> <throttle 0..1> <brake 0..1> (kept until changed;
//     curved and speed-limited, or linear with "set steer_response 1")
//   look <x> <y> (right stick, -1..1: right, down; kept until changed)
//   button <SDL gamepad button name> [down|up|tap] (what it does follows the Controls layout)
//   menu toggle|<key name> (the port's menu; headless, the game goes on)
//   set <setting> <number> (as in the settings file)
//   ram <file>   profile <file> (first use starts it, the second writes it)
#pragma once

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

struct ScriptEvent {
  uint64_t frame;
  std::string cmd;
  std::vector<std::string> args;
};

inline bool load_script(const std::string& path, std::vector<ScriptEvent>& events) {
  std::ifstream in(path);
  if (!in) return false;
  std::string line;
  uint64_t last = 0;
  while (std::getline(in, line)) {
    std::istringstream ss(line);
    std::string at, arg;
    if (!(ss >> at) || at[0] == '#') continue;
    ScriptEvent e;
    ss >> e.cmd;
    e.frame = at[0] == '+' ? last + std::strtoull(at.c_str() + 1, nullptr, 10)
                           : std::strtoull(at.c_str(), nullptr, 10);
    last = e.frame;
    while (ss >> arg) e.args.push_back(arg);
    events.push_back(e);
  }
  return true;
}
