// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// What the menu can change, and the file it is kept in ("key=value" lines).
#pragma once

#include "pad.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

struct Settings {
  int new_view = 1;     // draw the 3D view with OpenGL
  int smooth = 1;       // motion between the game's pictures
  int haze = 1;         // 0 = off, 1 = light, 2 = strong
  int shadows = 1;
  int lighting = 2;     // 0 = none, as the original, 1 = flat, 2 = smooth
  int mirrors = 1;      // draw them with OpenGL, too
  int widescreen = 1;   // the 3D view fills wide windows
  int fov = 90;         // degrees across the 4:3 picture, outside a headset
  int cockpit = 0;      // in the window: 0 = the original's picture, 1 = 3D
  int cpu_speed = 8;
  int swap_triggers = 1;  // default layout: 0 left trigger throttle, 1 right trigger throttle
  int pad_layout = 0;     // pad::LayoutKind: default, gas and brake on the right stick, custom
  pad::Layout pad_binds;  // the custom layout; the other two are built in
  int steering = 100;     // percent of full lock
  int steer_response = 0; // 0 = wheel linear and stick curved, 1 = linear, 2 = finer at the center
  int look = 1;           // right stick: 0 = unused, 1 = turns the head, 2 = points where to look
  int vr_distance = 70;   // of the game's screen, centimeters
  int vr_car = 1;         // the player's car in 3D
  int vr_level = 0;       // 1: the horizon does not tilt with the car
  int vr_mirrors = 1;     // of the 3D car, also in the window: 0 = a wide picture on the glass, 1 = stereo
  int mirror_car = 1;    // show the player's car in real reflections
  int skip_intro = 0;    // 1: the next start goes straight to the game's menu

  // One assignment per joystick GUID. Absent means automatic detection.
  std::vector<std::pair<std::string, pad::DeviceMap>> joymaps;

  const pad::DeviceMap* joymap(const std::string& guid) const {
    for (const auto& entry : joymaps)
      if (entry.first == guid) return &entry.second;
    return nullptr;
  }
  void set_joymap(const std::string& guid, pad::DeviceMap map) {
    if (guid.size() != 32) return;
    for (auto& entry : joymaps)
      if (entry.first == guid) {
        entry.second = std::move(map);
        return;
      }
    joymaps.emplace_back(guid, std::move(map));
  }
  void clear_joymap(const std::string& guid) {
    std::erase_if(joymaps, [&](const auto& entry) { return entry.first == guid; });
  }

  // Calls f(key, value, least, most) for each.
  template <class F> void each(F f) {
    f("new_view", new_view, 0, 1);
    f("smooth", smooth, 0, 1);
    f("haze", haze, 0, 2);
    f("shadows", shadows, 0, 1);
    f("lighting", lighting, 0, 2);
    f("mirrors", mirrors, 0, 1);
    f("widescreen", widescreen, 0, 1);
    f("fov", fov, 60, 140);
    f("cockpit", cockpit, 0, 1);
    f("cpu_speed", cpu_speed, 1, 16);
    f("swap_triggers", swap_triggers, 0, 1);
    f("pad_layout", pad_layout, 0, 2);
    f("steering", steering, 40, 200);
    f("steer_response", steer_response, 0, 2);
    f("look", look, 0, 2);
    f("vr_distance", vr_distance, 40, 200);
    f("vr_car", vr_car, 0, 1);
    f("vr_level", vr_level, 0, 1);
    f("vr_mirrors", vr_mirrors, 0, 1);
    f("mirror_car", mirror_car, 0, 1);
    f("skip_intro", skip_intro, 0, 1);
  }

  void load(const std::filesystem::path& path) {
    std::ifstream in(path);
    joymaps.clear();
    pad_binds = {};
    bool had_binds = false;
    for (std::string line; std::getline(in, line);) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      const size_t eq = line.find('=');
      if (eq == std::string::npos) continue;
      if (line.compare(0, eq, "joymap") == 0) {
        std::string guid;
        pad::DeviceMap map;
        if (pad::parse_joymap(line.substr(eq + 1), guid, map)) {
          pad::normalize_map(map);
          if (!pad::blank_map(map)) set_joymap(guid, std::move(map));
        }
        continue;
      }
      if (line.compare(0, eq, "pad_binds") == 0) {
        pad::Layout lay;
        if (pad::parse_layout(line.substr(eq + 1), lay)) {
          pad_binds = lay;
          had_binds = true;
        }
        continue;
      }
      each([&](const char* key, int& value, int least, int most) {
        if (line.compare(0, eq, key) == 0) value = std::clamp(std::atoi(line.c_str() + eq + 1), least, most);
      });
    }
    // A custom layout with no saved row starts as the default, so the page
    // has something to edit.
    if (pad_layout == int(pad::LayoutKind::Custom) && !had_binds)
      pad_binds = pad::default_layout(swap_triggers != 0);
  }
  bool save(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path);
    each([&](const char* key, int& value, int, int) { out << key << "=" << value << "\n"; });
    if (pad_layout == int(pad::LayoutKind::Custom) || !pad::layout_blank(pad_binds))
      out << "pad_binds=" << pad::format_layout(pad_binds) << "\n";
    for (const auto& entry : joymaps)
      out << "joymap=" << pad::format_joymap(entry.first, entry.second) << "\n";
    return bool(out.flush());
  }
};

// $XDG_<name>_HOME/indy89, or below the home directory; empty if unknown.
// On Windows the two XDG names map to %APPDATA% and %LOCALAPPDATA%.
inline std::filesystem::path user_dir(const char* variable, const char* fallback) {
  if (const char* xdg = std::getenv(variable); xdg && *xdg)
    return std::filesystem::path(xdg) / "indy89";
#ifdef _WIN32
  (void)fallback;
  const bool config = std::string(variable) == "XDG_CONFIG_HOME";
  const char* win = std::getenv(config ? "APPDATA" : "LOCALAPPDATA");
  if (!win || !*win) win = std::getenv("APPDATA");
  if (!win || !*win) win = std::getenv("USERPROFILE");
  if (win && *win) return std::filesystem::path(win) / "indy89";
#else
  if (const char* home = std::getenv("HOME"); home && *home)
    return std::filesystem::path(home) / fallback / "indy89";
#endif
  return {};
}
