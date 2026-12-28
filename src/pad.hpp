// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Host steering for a wheel, gamepad or joystick. The numbers are the ones
// the front end used for a gamepad, so that path stays the same.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace pad {

enum class Response { Device = 0, Linear = 1, Curved = 2 };

// A wheel is linear unless the player asks for the stick's curve. A stick
// stays curved unless the player asks for linear.
inline bool linear_steering(Response response, bool wheel) {
  return response == Response::Linear || (response == Response::Device && wheel);
}

// -1..1 after a dead zone. `full` is the end of the travel.
inline float axis(int raw, int dead, int full) {
  const float traveled = (std::abs(float(raw)) - float(dead)) / float(full - dead);
  return std::copysign(std::clamp(traveled, 0.0f, 1.0f), float(raw));
}

// Finer around the center: half a deflection is about a third of the lock.
inline float curve(float x) {
  const float a = std::abs(x);
  return std::copysign(a * (0.35f + 0.65f * a), x);
}

inline float gamepad_stick(int raw, bool curved) {
  const float x = axis(raw, 3500, 32000);
  return curved ? curve(x) : x;
}

// A wheel rests more cleanly than a stick, so the dead zone is smaller and
// the ends of the axis are the ends of the travel.
inline float wheel_axis(int raw, bool curved) {
  const float x = axis(raw, 500, 32767);
  return curved ? curve(x) : x;
}

// A trigger rests at 0 and is pressed toward 32767.
inline float trigger(int raw) {
  return std::clamp((float(raw) - 1500.0f) / (32000.0f - 1500.0f), 0.0f, 1.0f);
}

// Pedals rest against one stop. A stick axis rests near the middle.
inline bool pedal_axis(int rest) { return std::abs(rest) >= 20000; }

// 0 at the pedal's rest, 1 at the opposite end. An axis that rests in the
// middle (some wheels do) is pressed by moving either way.
inline float pedal_from_rest(int raw, int rest) {
  if (std::abs(rest) >= 20000) {
    const float full = rest < 0 ? 32767.0f : -32768.0f;
    return std::clamp((float(raw) - float(rest)) / (full - float(rest)), 0.0f, 1.0f);
  }
  return std::clamp(std::abs(float(raw)) / 32767.0f, 0.0f, 1.0f);
}

struct Pedals {
  int throttle = -1;
  int brake = -1;
};

// One axis is a throttle. Two are throttle, then brake. Three or more skip
// the first (the clutch on a Logitech wheel) and use the next two.
inline Pedals assign_pedals(const int* axes, int n) {
  Pedals p;
  if (!axes || n <= 0) return p;
  if (n == 1) p.throttle = axes[0];
  else if (n == 2) { p.throttle = axes[0]; p.brake = axes[1]; }
  else { p.throttle = axes[1]; p.brake = axes[2]; }
  return p;
}

// Fraction of full lock for a deflection already in -1..1.
// Linear follows the deflection and clamps. Curved keeps the stick's speed
// limit: full lock at a standstill, less as speed rises, and a larger
// sensitivity only pushes that limit back out.
inline float lock_fraction(float steer, float sensitivity, float mph, bool linear) {
  const float amount = std::abs(steer);
  if (linear) return std::min(amount * sensitivity, 1.0f);
  const float limit = std::min(1.0f, sensitivity / (1.0f + std::pow(mph / 92.0f, 1.6f)));
  return std::min(amount * limit, 1.0f);
}

// Prefer a wheel, then a mapped gamepad, then whatever is plugged in.
// `wheel` and `mapped` are 0 or nonzero per device. -1 when there is none.
inline int choose_device(const uint8_t* wheel, const uint8_t* mapped, int n) {
  int mapped_i = -1;
  for (int i = 0; i < n; ++i) {
    if (wheel[i]) return i;
    if (mapped_i < 0 && mapped[i]) mapped_i = i;
  }
  if (mapped_i >= 0) return mapped_i;
  return n > 0 ? 0 : -1;
}

// Face buttons in the order Linux reports for an Xbox pad, as the values of
// SDL_GamepadButton. Anything else is not one of those buttons.
inline int raw_button(int index) {
  constexpr int map[] = {0, 1, 2, 3, 9, 10, 4, 6, 5, 7, 8};  // A B X Y LB RB Back Start Guide L3 R3
  if (index < 0 || index >= int(sizeof map / sizeof map[0])) return -1;
  return map[index];
}

inline bool name_is_wheel(const char* name) {
  if (!name) return false;
  auto lower = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c - 'A' + 'a') : c; };
  for (const char* p = name; *p; ++p) {
    const char* w = "wheel";
    const char* q = p;
    while (*w && lower(static_cast<unsigned char>(*q)) == static_cast<unsigned char>(*w)) { ++q; ++w; }
    if (!*w) return true;
  }
  return false;
}

// Hat bits are SDL's: up 1, right 2, down 4, left 8.
struct DPad {
  bool up = false, down = false, left = false, right = false;
};

inline DPad hat(int value) {
  return {bool(value & 1), bool(value & 4), bool(value & 8), bool(value & 2)};
}

// A 4-way gate. One direction passes through. A diagonal, or two opposite
// directions, is rejected.
inline DPad four_way(DPad d) {
  if ((d.up || d.down) && (d.left || d.right)) return {};
  if (d.up && d.down) return {};
  if (d.left && d.right) return {};
  return d;
}

// Gamepad button numbers, matching SDL_GamepadButton. A saved joystick map
// overrides automatic detection one control at a time. A slot left at None
// keeps the automatic control: axis 0 steers, pedals come from their rest
// position, and face buttons follow raw_button.
constexpr int BUTTON_COUNT = 15;
constexpr int BTN_SOUTH = 0, BTN_EAST = 1, BTN_WEST = 2, BTN_NORTH = 3;
constexpr int BTN_BACK = 4, BTN_GUIDE = 5, BTN_START = 6;
constexpr int BTN_LEFT_STICK = 7, BTN_RIGHT_STICK = 8;
constexpr int BTN_LEFT_SHOULDER = 9, BTN_RIGHT_SHOULDER = 10;
constexpr int BTN_DPAD_UP = 11, BTN_DPAD_DOWN = 12, BTN_DPAD_LEFT = 13, BTN_DPAD_RIGHT = 14;

enum class Source : uint8_t { None = 0, Axis = 1, Button = 2, Hat = 3 };

struct Control {
  Source source = Source::None;
  int16_t index = -1;
  int8_t invert = 0;
  int16_t rest = 0;  // axis value at rest, or one hat bit
};

struct DeviceMap {
  Control steer, throttle, brake;
  Control button[BUTTON_COUNT];
};

// set_binding slots: -1 steer, -2 throttle, -3 brake, 0 .. BUTTON_COUNT-1.
inline void set_binding(DeviceMap& map, int slot, Control c) {
  auto clash = [&](Control& o) {
    if (c.source == Source::None || o.source != c.source || o.index != c.index) return;
    if (c.source == Source::Hat && o.rest != c.rest) return;
    o = {};
  };
  clash(map.steer);
  clash(map.throttle);
  clash(map.brake);
  for (Control& b : map.button) clash(b);
  if (slot == -1) map.steer = c;
  else if (slot == -2) map.throttle = c;
  else if (slot == -3) map.brake = c;
  else if (slot >= 0 && slot < BUTTON_COUNT) map.button[slot] = c;
}

// Axis 0 with no reversal is the automatic steer, so it need not be stored.
inline void normalize_map(DeviceMap& map) {
  if (map.steer.source == Source::Axis && map.steer.index == 0 && !map.steer.invert) map.steer = {};
}

inline bool blank_map(const DeviceMap& map) {
  if (map.steer.source != Source::None || map.steer.invert) return false;
  if (map.throttle.source != Source::None || map.brake.source != Source::None) return false;
  for (const Control& c : map.button)
    if (c.source != Source::None) return false;
  return true;
}

inline int raw_for_button(int button) {
  for (int i = 0; i < 11; ++i)
    if (raw_button(i) == button) return i;
  return -1;
}

inline int dpad_bit(int button) {
  switch (button) {
    case BTN_DPAD_UP: return 1;
    case BTN_DPAD_RIGHT: return 2;
    case BTN_DPAD_DOWN: return 4;
    case BTN_DPAD_LEFT: return 8;
    default: return 0;
  }
}

inline Control resolve_steer(const DeviceMap* over) {
  if (over && over->steer.source == Source::Axis && over->steer.index >= 0) return over->steer;
  Control c{Source::Axis, 0, 0, 0};
  if (over) c.invert = over->steer.invert;
  return c;
}

inline bool pedal_uses_button(const DeviceMap* over, int raw) {
  if (!over || raw < 0) return false;
  const auto uses = [&](const Control& c) { return c.source == Source::Button && c.index == raw; };
  return uses(over->throttle) || uses(over->brake);
}

inline Control resolve_button(const DeviceMap* over, int which, bool has_hat) {
  if (which < 0 || which >= BUTTON_COUNT) return {};
  if (over && over->button[which].source != Source::None) return over->button[which];
  const int raw = raw_for_button(which);
  if (raw >= 0) {
    if (pedal_uses_button(over, raw)) return {};
    return {Source::Button, int16_t(raw), 0, 0};
  }
  const int bit = dpad_bit(which);
  if (!has_hat || !bit) return {};
  return {Source::Hat, 0, 0, int16_t(bit)};
}

// Which gamepad button a raw joystick button produces, or -1.
inline int button_for_raw(const DeviceMap* over, int raw) {
  if (raw < 0) return -1;
  if (over)
    for (int i = 0; i < BUTTON_COUNT; ++i)
      if (over->button[i].source == Source::Button && over->button[i].index == raw) return i;
  if (pedal_uses_button(over, raw)) return -1;
  const int def = raw_button(raw);
  if (def < 0) return -1;
  if (over && over->button[def].source != Source::None) return -1;
  return def;
}

inline int button_for_hat(const DeviceMap* over, int hat_index, int bit, bool has_hat) {
  if (over)
    for (int i = 0; i < BUTTON_COUNT; ++i)
      if (over->button[i].source == Source::Hat && over->button[i].index == hat_index && (over->button[i].rest & bit))
        return i;
  if (!has_hat || hat_index != 0) return -1;
  const int which = bit == 1 ? BTN_DPAD_UP : bit == 2 ? BTN_DPAD_RIGHT : bit == 4 ? BTN_DPAD_DOWN : bit == 8 ? BTN_DPAD_LEFT : -1;
  if (which < 0) return -1;
  if (over && over->button[which].source != Source::None) return -1;
  return which;
}

inline int invert_axis(int raw) {
  if (raw <= -32768) return 32767;
  if (raw >= 32767) return -32767;
  return -raw;
}

inline std::string control_label(const Control& c) {
  if (c.source == Source::None || (c.source != Source::Hat && c.index < 0)) return "not set";
  if (c.source == Source::Axis) {
    std::string text = "axis " + std::to_string(c.index);
    if (c.invert) text += ", reversed";
    return text;
  }
  if (c.source == Source::Button) return "button " + std::to_string(c.index);
  const char* dir = (c.rest & 1) ? "up" : (c.rest & 2) ? "right" : (c.rest & 4) ? "down" : (c.rest & 8) ? "left" : "moved";
  return "hat " + std::to_string(c.index) + " " + dir;
}

inline std::string format_control(const Control& c) {
  if (c.source == Source::None) return "-";
  return std::to_string(int(c.source)) + ":" + std::to_string(int(c.index)) + ":" + std::to_string(int(c.invert)) + ":" +
         std::to_string(int(c.rest));
}

inline std::string format_joymap(const std::string& guid, const DeviceMap& map) {
  std::string out = guid;
  out += "," + format_control(map.steer);
  out += "," + format_control(map.throttle);
  out += "," + format_control(map.brake);
  for (const Control& c : map.button) out += "," + format_control(c);
  return out;
}

inline bool parse_joymap(const std::string& body, std::string& guid, DeviceMap& map) {
  if (body.size() < 33 || body[32] != ',') return false;
  for (int i = 0; i < 32; ++i) {
    const char ch = body[size_t(i)];
    const bool hex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
    if (!hex) return false;
  }
  guid = body.substr(0, 32);
  for (char& ch : guid)
    if (ch >= 'A' && ch <= 'F') ch = char(ch - 'A' + 'a');
  const char* p = body.c_str() + 33;
  map = {};
  Control* slots[3 + BUTTON_COUNT] = {&map.steer, &map.throttle, &map.brake};
  for (int i = 0; i < BUTTON_COUNT; ++i) slots[3 + i] = &map.button[i];
  for (int n = 0; n < 3 + BUTTON_COUNT; ++n) {
    Control c;
    if (*p == '-') {
      ++p;
    } else {
      char* end = nullptr;
      auto field = [&](int& out) {
        const long value = std::strtol(p, &end, 10);
        if (end == p) return false;
        out = int(value);
        p = end;
        return true;
      };
      int kind = 0, index = 0, invert = 0, rest = 0;
      if (!field(kind) || *p++ != ':' || !field(index) || *p++ != ':' || !field(invert) || *p++ != ':' || !field(rest))
        return false;
      if (kind < 1 || kind > 3 || index < 0 || index > 127 || rest < -32768 || rest > 32767) return false;
      c.source = Source(kind);
      c.index = int16_t(index);
      c.invert = invert ? 1 : 0;
      c.rest = int16_t(rest);
    }
    *slots[n] = c;
    if (n + 1 < 3 + BUTTON_COUNT) {
      if (*p != ',') return false;
      ++p;
    }
  }
  return *p == '\0';
}

// Gamepad axes in SDL's order. A layout binds these, then the front end
// reads them with SDL_GetGamepadAxis. A plain joystick keeps its own axes.
constexpr int AXIS_LEFTX = 0, AXIS_LEFTY = 1, AXIS_RIGHTX = 2, AXIS_RIGHTY = 3;
constexpr int AXIS_LT = 4, AXIS_RT = 5, AXIS_COUNT = 6;
constexpr int BIND_STEER = 0, BIND_THROTTLE = 1, BIND_BRAKE = 2, BIND_LOOK_X = 3, BIND_LOOK_Y = 4;

// What a button does while driving. Start and Guide always open the port's
// menu, so they are not actions. The numbers are the ones stored in settings.
enum class Act : uint8_t {
  None = 0,
  FullThrottle = 1,
  FullBrake = 2,
  Cruise = 3,
  Confirm = 4,
  GameMenu = 5,
  PrevScreen = 6,
  NextScreen = 7,
  Raise = 8,
  Lower = 9,
  PrevItem = 10,
  NextItem = 11,
  LookClick = 12,
};

enum class LayoutKind : uint8_t { Default = 0, StickPedals = 1, Custom = 2 };

// How far along an axis counts. A stick used as a pedal is one direction:
// up is the negative half, down is the positive half. The other half stays
// free, so gas and brake can share the right stick.
enum class AxisRead : uint8_t { None = 0, Stick = 1, Trigger = 2, StickUp = 3, StickDown = 4 };

struct AxisBind {
  int8_t axis = -1;
  AxisRead read = AxisRead::None;
  int8_t invert = 0;
};

struct Layout {
  AxisBind steer, throttle, brake, look_x, look_y;
  Act button[BUTTON_COUNT]{};
};

inline bool is_tap(Act a) {
  return a == Act::PrevScreen || a == Act::NextScreen || a == Act::Raise || a == Act::Lower || a == Act::PrevItem ||
         a == Act::NextItem;
}

// The value keys repeat while held. A screen or an item changes once per press.
inline bool repeats(Act a) { return a == Act::Raise || a == Act::Lower; }

// 0 at rest, 1 at full. `up` is the negative half of a stick.
inline float stick_half(int raw, bool up) {
  const float x = axis(raw, 3500, 32000);
  if (up) return x < 0 ? -x : 0;
  return x > 0 ? x : 0;
}

inline float axis_pedal(int raw, AxisRead read) {
  switch (read) {
    case AxisRead::Trigger: return trigger(raw);
    case AxisRead::StickUp: return stick_half(raw, true);
    case AxisRead::StickDown: return stick_half(raw, false);
    case AxisRead::Stick: return std::abs(gamepad_stick(raw, false));
    default: return 0;
  }
}

inline const char* act_name(Act a) {
  switch (a) {
    case Act::FullThrottle: return "full throttle";
    case Act::FullBrake: return "full brake";
    case Act::Cruise: return "cruise";
    case Act::Confirm: return "confirm";
    case Act::GameMenu: return "game menu";
    case Act::PrevScreen: return "previous screen";
    case Act::NextScreen: return "next screen";
    case Act::Raise: return "raise";
    case Act::Lower: return "lower";
    case Act::PrevItem: return "previous item";
    case Act::NextItem: return "next item";
    case Act::LookClick: return "look ahead";
    default: return "unused";
  }
}

inline const char* button_name(int which) {
  static constexpr const char* names[] = {
      "A", "B", "X", "Y", "Back", "Guide", "Start", "Left stick click", "Right stick click",
      "Left shoulder", "Right shoulder", "D-pad up", "D-pad down", "D-pad left", "D-pad right"};
  if (which < 0 || which >= BUTTON_COUNT) return "Button";
  return names[which];
}

inline const char* axis_name(int axis) {
  switch (axis) {
    case AXIS_LEFTX: return "left stick X";
    case AXIS_LEFTY: return "left stick Y";
    case AXIS_RIGHTX: return "right stick X";
    case AXIS_RIGHTY: return "right stick Y";
    case AXIS_LT: return "left trigger";
    case AXIS_RT: return "right trigger";
    default: return "axis";
  }
}

inline std::string axis_label(AxisBind b) {
  if (b.axis < 0 || b.read == AxisRead::None) return "not set";
  std::string text = axis_name(b.axis);
  if (b.read == AxisRead::StickUp) text += " up";
  else if (b.read == AxisRead::StickDown) text += " down";
  if (b.invert) text += ", reversed";
  return text;
}

inline int button_for_act(const Layout& lay, Act act) {
  if (act == Act::None) return -1;
  for (int i = 0; i < BUTTON_COUNT; ++i)
    if (lay.button[i] == act) return i;
  return -1;
}

inline Layout default_layout(bool right_trigger_throttle) {
  Layout lay;
  lay.steer = {AXIS_LEFTX, AxisRead::Stick, 0};
  lay.throttle = {int8_t(right_trigger_throttle ? AXIS_RT : AXIS_LT), AxisRead::Trigger, 0};
  lay.brake = {int8_t(right_trigger_throttle ? AXIS_LT : AXIS_RT), AxisRead::Trigger, 0};
  lay.look_x = {AXIS_RIGHTX, AxisRead::Stick, 0};
  lay.look_y = {AXIS_RIGHTY, AxisRead::Stick, 0};
  lay.button[BTN_SOUTH] = Act::FullThrottle;
  lay.button[BTN_EAST] = Act::FullBrake;
  lay.button[BTN_WEST] = Act::Cruise;
  lay.button[BTN_NORTH] = Act::Confirm;
  lay.button[BTN_BACK] = Act::GameMenu;
  lay.button[BTN_LEFT_SHOULDER] = Act::PrevScreen;
  lay.button[BTN_RIGHT_SHOULDER] = Act::NextScreen;
  lay.button[BTN_DPAD_UP] = Act::Raise;
  lay.button[BTN_DPAD_DOWN] = Act::Lower;
  lay.button[BTN_DPAD_LEFT] = Act::PrevItem;
  lay.button[BTN_DPAD_RIGHT] = Act::NextItem;
  lay.button[BTN_RIGHT_STICK] = Act::LookClick;
  return lay;
}

// Up is gas, down is brake. The right stick no longer looks around, and the
// triggers are not read. The buttons stay as in the default.
inline Layout stick_pedal_layout() {
  Layout lay = default_layout(true);
  lay.throttle = {AXIS_RIGHTY, AxisRead::StickUp, 0};
  lay.brake = {AXIS_RIGHTY, AxisRead::StickDown, 0};
  lay.look_x = {};
  lay.look_y = {};
  return lay;
}

inline Layout layout_for(int kind, bool right_trigger_throttle, const Layout& custom) {
  if (kind == int(LayoutKind::StickPedals)) return stick_pedal_layout();
  if (kind == int(LayoutKind::Custom)) return custom;
  return default_layout(right_trigger_throttle);
}

inline bool layout_blank(const Layout& lay) {
  const AxisBind* axes[] = {&lay.steer, &lay.throttle, &lay.brake, &lay.look_x, &lay.look_y};
  for (const AxisBind* a : axes)
    if (a->axis >= 0 && a->read != AxisRead::None) return false;
  for (Act a : lay.button)
    if (a != Act::None) return false;
  return true;
}

// A whole stick, or a trigger, occupies the axis. The two halves do not.
inline bool axis_conflicts(AxisBind a, AxisBind b) {
  if (a.axis < 0 || b.axis < 0 || a.axis != b.axis) return false;
  if (a.read == AxisRead::None || b.read == AxisRead::None) return false;
  if (a.read == AxisRead::Stick || b.read == AxisRead::Stick) return true;
  if (a.read == AxisRead::Trigger || b.read == AxisRead::Trigger) return true;
  return a.read == b.read;
}

inline AxisBind* bind_slot(Layout& lay, int slot) {
  switch (slot) {
    case BIND_STEER: return &lay.steer;
    case BIND_THROTTLE: return &lay.throttle;
    case BIND_BRAKE: return &lay.brake;
    case BIND_LOOK_X: return &lay.look_x;
    case BIND_LOOK_Y: return &lay.look_y;
    default: return nullptr;
  }
}

// Steering and looking use the whole axis. The latest binding keeps it when
// two ask for the same movement.
inline void assign_axis(Layout& lay, int slot, AxisBind bind) {
  AxisBind* mine = bind_slot(lay, slot);
  if (!mine) return;
  if (bind.axis < 0 || bind.read == AxisRead::None) {
    *mine = {};
    return;
  }
  if (slot == BIND_STEER || slot == BIND_LOOK_X || slot == BIND_LOOK_Y) bind.read = AxisRead::Stick;
  for (int i = 0; i < 5; ++i) {
    AxisBind* other = bind_slot(lay, i);
    if (other != mine && axis_conflicts(*other, bind)) *other = {};
  }
  *mine = bind;
}

// One button owns the action. Start and Guide are not assigned: they open
// the port's menu.
inline void assign_act(Layout& lay, int button, Act act) {
  if (button < 0 || button >= BUTTON_COUNT || button == BTN_START || button == BTN_GUIDE) return;
  if (act != Act::None)
    for (Act& have : lay.button)
      if (have == act) have = Act::None;
  lay.button[button] = act;
}

inline void clear_act(Layout& lay, Act act) {
  if (act == Act::None) return;
  for (Act& have : lay.button)
    if (have == act) have = Act::None;
}

inline std::string format_axis_bind(AxisBind b) {
  if (b.axis < 0 || b.read == AxisRead::None) return "-";
  return std::to_string(int(b.axis)) + ":" + std::to_string(int(b.read)) + ":" + std::to_string(b.invert ? 1 : 0);
}

inline std::string format_layout(const Layout& lay) {
  std::string out = format_axis_bind(lay.steer);
  out += "," + format_axis_bind(lay.throttle);
  out += "," + format_axis_bind(lay.brake);
  out += "," + format_axis_bind(lay.look_x);
  out += "," + format_axis_bind(lay.look_y);
  for (Act a : lay.button) out += "," + std::to_string(int(a));
  return out;
}

inline bool parse_layout(const std::string& body, Layout& lay) {
  Layout next;
  const char* p = body.c_str();
  auto field = [&](int& out) {
    char* end = nullptr;
    const long value = std::strtol(p, &end, 10);
    if (end == p) return false;
    out = int(value);
    p = end;
    return true;
  };
  AxisBind* axes[] = {&next.steer, &next.throttle, &next.brake, &next.look_x, &next.look_y};
  for (int n = 0; n < 5; ++n) {
    AxisBind b;
    if (*p == '-') {
      ++p;
    } else {
      int axis = 0, read = 0, invert = 0;
      if (!field(axis) || *p++ != ':' || !field(read) || *p++ != ':' || !field(invert)) return false;
      if (axis < 0 || axis > 15 || read < 1 || read > 4) return false;
      b.axis = int8_t(axis);
      b.read = AxisRead(read);
      b.invert = invert ? 1 : 0;
    }
    *axes[n] = b;
    if (*p++ != ',') return false;
  }
  for (int n = 0; n < BUTTON_COUNT; ++n) {
    int act = 0;
    if (!field(act) || act < 0 || act > int(Act::LookClick)) return false;
    next.button[n] = Act(act);
    if (n + 1 < BUTTON_COUNT) {
      if (*p++ != ',') return false;
    }
  }
  if (*p != '\0') return false;
  lay = next;
  return true;
}

// How far an axis must move before a mapping dialog accepts it.
constexpr int CAPTURE_AXIS = 8000;

// The direction a capture saw. A trigger is the whole axis. A stick is the
// half that moved, so gas can be up and brake down.
inline AxisRead read_for_move(int axis, int delta) {
  if (axis == AXIS_LT || axis == AXIS_RT) return AxisRead::Trigger;
  return delta < 0 ? AxisRead::StickUp : AxisRead::StickDown;
}

struct AxisMove {
  bool found = false;
  int axis = -1;
  int delta = 0;
};

inline AxisMove capture_axis(const int* base, const int* now, int n) {
  AxisMove move;
  int best = -1, mag = CAPTURE_AXIS;
  if (!base || !now) return move;
  for (int i = 0; i < n; ++i) {
    const int d = now[i] - base[i];
    if (std::abs(d) > mag) {
      mag = std::abs(d);
      best = i;
    }
  }
  if (best >= 0) {
    move.found = true;
    move.axis = best;
    move.delta = now[best] - base[best];
  }
  return move;
}

enum class CaptureWant { Axis, Button, AxisOrButton, ButtonOrHat };

struct CaptureHit {
  bool found = false;
  Control control{};
};

// The first new button wins, then a hat direction, then the axis that moved
// the most. The axis rest is the value before it moved.
inline CaptureHit capture_pick(CaptureWant want, const int* base_axis, const int* now_axis, int naxis,
                               const uint8_t* base_btn, const uint8_t* now_btn, int nbtn, const int* base_hat,
                               const int* now_hat, int nhat) {
  CaptureHit hit;
  const bool axes = want == CaptureWant::Axis || want == CaptureWant::AxisOrButton;
  const bool buttons = want != CaptureWant::Axis;
  const bool hats = want == CaptureWant::ButtonOrHat;
  if (buttons && base_btn && now_btn)
    for (int i = 0; i < nbtn; ++i)
      if (now_btn[i] && !base_btn[i]) {
        hit.found = true;
        hit.control = {Source::Button, int16_t(i), 0, 0};
        return hit;
      }
  if (hats && base_hat && now_hat)
    for (int i = 0; i < nhat; ++i) {
      const int newly = now_hat[i] & ~base_hat[i] & 0xF;
      if (!newly) continue;
      const int bit = (newly & 1) ? 1 : (newly & 2) ? 2 : (newly & 4) ? 4 : 8;
      hit.found = true;
      hit.control = {Source::Hat, int16_t(i), 0, int16_t(bit)};
      return hit;
    }
  if (axes && base_axis && now_axis) {
    int best = -1, delta = CAPTURE_AXIS;
    for (int i = 0; i < naxis; ++i) {
      const int moved = std::abs(now_axis[i] - base_axis[i]);
      if (moved > delta) {
        delta = moved;
        best = i;
      }
    }
    if (best >= 0) {
      hit.found = true;
      hit.control = {Source::Axis, int16_t(best), 0, int16_t(std::clamp(base_axis[best], -32768, 32767))};
    }
  }
  return hit;
}

}  // namespace pad
