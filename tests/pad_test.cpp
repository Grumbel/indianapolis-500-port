// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Steering math shared by a wheel, a gamepad and a plain joystick.
#include "pad.hpp"

#include <cmath>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char* what) {
  if (ok) return;
  fprintf(stderr, "FAIL: %s\n", what);
  ++failures;
}

static bool near(float a, float b) { return std::abs(a - b) < 1e-5f; }

int main() {
  auto old_stick = [](int v) {
    const float x = std::clamp((std::abs(float(v)) - 3500.0f) / (32000.0f - 3500.0f), 0.0f, 1.0f);
    return std::copysign(x * (0.35f + 0.65f * x), float(v));
  };
  for (int v : {0, 3499, 3500, 3600, 17750, 32000, 32767, -3500, -17750, -32000})
    check(near(pad::gamepad_stick(v, true), old_stick(v)), "curved stick matches the old gamepad");
  check(pad::gamepad_stick(0, false) == 0 && pad::gamepad_stick(3500, false) == 0, "stick dead zone");
  check(near(pad::gamepad_stick(17750, false), 0.5f), "linear stick is halfway");
  check(pad::gamepad_stick(32000, false) == 1 && pad::gamepad_stick(-32000, false) == -1, "linear stick ends");
  check(pad::gamepad_stick(500, false) == 0, "a stick ignores a wheel's small movement");

  check(pad::wheel_axis(0, false) == 0 && pad::wheel_axis(500, false) == 0, "wheel dead zone");
  check(pad::wheel_axis(501, false) > 0, "wheel moves just outside the dead zone");
  check(pad::wheel_axis(32767, false) == 1 && pad::wheel_axis(-32768, false) == -1, "wheel ends");
  check(near(pad::wheel_axis(32767, true), 1.0f), "curved wheel still reaches full lock");

  check(near(pad::trigger(0), 0) && near(pad::trigger(1500), 0), "trigger dead zone");
  check(near(pad::trigger(32000), 1) && near(pad::trigger(40000), 1), "trigger full");

  check(pad::pedal_axis(20000) && pad::pedal_axis(-20000) && !pad::pedal_axis(19999), "pedal rest");
  check(near(pad::pedal_from_rest(-32768, -32768), 0) && near(pad::pedal_from_rest(32767, -32768), 1), "pedal from the low stop");
  check(near(pad::pedal_from_rest(32767, 32767), 0) && near(pad::pedal_from_rest(-32768, 32767), 1), "pedal from the high stop");
  check(near(pad::pedal_from_rest(0, 0), 0) && near(pad::pedal_from_rest(-32767, 0), 1), "pedal that rests in the middle");

  const int one[] = {4};
  const int two[] = {2, 3};
  const int three[] = {1, 2, 3, 5};
  const pad::Pedals a = pad::assign_pedals(one, 1), b = pad::assign_pedals(two, 2), c = pad::assign_pedals(three, 4);
  check(a.throttle == 4 && a.brake < 0, "one pedal is the throttle");
  check(b.throttle == 2 && b.brake == 3, "two pedals");
  check(c.throttle == 2 && c.brake == 3, "three pedals skip the clutch");
  check(pad::assign_pedals(nullptr, 0).throttle < 0, "no pedals");

  check(near(pad::lock_fraction(1, 1, 0, false), 1), "curved full lock at a standstill");
  check(near(pad::lock_fraction(1, 0.4f, 0, true), 0.4f), "linear amount scales the lock");
  check(near(pad::lock_fraction(0.6f, 2, 0, true), 1), "linear amount clamps at full lock");
  check(near(pad::lock_fraction(-0.5f, 1, 0, true), 0.5f), "the fraction is the size of the deflection");
  const float at_speed = 1.0f / (1.0f + std::pow(187.0f / 92.0f, 1.6f));
  check(at_speed > 0.15f && at_speed < 0.30f, "high speed leaves a fraction of the lock");
  check(near(pad::lock_fraction(1, 1, 187, false), at_speed), "curved uses the speed limit");
  check(near(pad::lock_fraction(1, 1, 187, true), 1), "linear keeps full lock at speed");
  check(near(pad::lock_fraction(1, 2, 187, false), std::min(1.0f, 2 * at_speed)), "sensitivity counters the speed limit");

  const uint8_t wheels[] = {0, 0, 1};
  const uint8_t mapped[] = {1, 0, 0};
  check(pad::choose_device(wheels, mapped, 3) == 2, "a wheel wins over a gamepad");
  const uint8_t no_wheel[] = {0, 0};
  const uint8_t second_mapped[] = {0, 1};
  check(pad::choose_device(no_wheel, second_mapped, 2) == 1, "a gamepad wins over a plain joystick");
  const uint8_t neither[] = {0, 0};
  check(pad::choose_device(neither, neither, 2) == 0, "otherwise the first joystick");
  check(pad::choose_device(nullptr, nullptr, 0) == -1, "nothing plugged in");

  check(pad::raw_button(0) == 0 && pad::raw_button(4) == 9 && pad::raw_button(10) == 8, "raw buttons");
  check(pad::raw_button(-1) < 0 && pad::raw_button(11) < 0, "other raw buttons are left out");

  check(pad::name_is_wheel("Logitech G29 Driving Force Racing Wheel"), "wheel in the name");
  check(pad::name_is_wheel("WHEEL") && !pad::name_is_wheel("Xbox 360") && !pad::name_is_wheel(nullptr), "wheel name");

  const pad::DPad up = pad::hat(1), right = pad::hat(2), down = pad::hat(4), left = pad::hat(8), idle = pad::hat(0);
  check(up.up && !up.down && !up.left && !up.right, "hat up");
  check(right.right && down.down && left.left && !idle.up && !idle.left, "hat directions");
  const pad::DPad both = pad::hat(1 | 2);
  check(both.up && both.right && !both.down, "hat diagonal");

  auto clear = [](pad::DPad d) { return !d.up && !d.down && !d.left && !d.right; };
  const pad::DPad gated_up = pad::four_way(up), gated_right = pad::four_way(right);
  check(gated_up.up && !gated_up.down && !gated_up.left && !gated_up.right, "4-way keeps up");
  check(gated_right.right && !gated_right.up && pad::four_way(down).down && pad::four_way(left).left, "4-way keeps the other directions");
  check(clear(pad::four_way(pad::hat(1 | 2))) && clear(pad::four_way(pad::hat(1 | 8))), "4-way rejects a diagonal");
  check(clear(pad::four_way(pad::hat(4 | 2))) && clear(pad::four_way(pad::hat(4 | 8))), "4-way rejects the other diagonals");
  check(clear(pad::four_way(pad::hat(1 | 4))) && clear(pad::four_way(pad::hat(2 | 8))), "4-way rejects opposite directions");
  check(clear(pad::four_way(pad::hat(0))) && clear(pad::four_way(pad::hat(15))), "4-way center and every direction");

  check(pad::linear_steering(pad::Response::Device, true) && !pad::linear_steering(pad::Response::Device, false), "by the device");
  check(pad::linear_steering(pad::Response::Linear, false) && !pad::linear_steering(pad::Response::Curved, true), "forced response");

  check(pad::invert_axis(100) == -100 && pad::invert_axis(-32768) == 32767 && pad::invert_axis(32767) == -32767, "invert an axis");
  const pad::Control steer0 = pad::resolve_steer(nullptr);
  check(steer0.source == pad::Source::Axis && steer0.index == 0 && !steer0.invert, "automatic steer is axis 0");
  const pad::Control south = pad::resolve_button(nullptr, pad::BTN_SOUTH, true);
  const pad::Control pov = pad::resolve_button(nullptr, pad::BTN_DPAD_UP, true);
  check(south.source == pad::Source::Button && south.index == 0, "automatic A is the first button");
  check(pov.source == pad::Source::Hat && pov.index == 0 && pov.rest == 1, "automatic d-pad is hat 0");
  check(pad::button_for_raw(nullptr, 0) == pad::BTN_SOUTH && pad::button_for_raw(nullptr, 4) == pad::BTN_LEFT_SHOULDER,
        "automatic raw buttons");
  check(pad::button_for_hat(nullptr, 0, 8, true) == pad::BTN_DPAD_LEFT && pad::button_for_hat(nullptr, 1, 1, true) < 0,
        "automatic hat");

  pad::DeviceMap map;
  pad::set_binding(map, -1, {pad::Source::Axis, 3, 1, 0});
  pad::set_binding(map, -2, {pad::Source::Axis, 2, 0, -32768});
  pad::set_binding(map, pad::BTN_SOUTH, {pad::Source::Button, 5, 0, 0});
  check(pad::resolve_steer(&map).index == 3 && pad::resolve_steer(&map).invert == 1, "saved steer");
  check(pad::button_for_raw(&map, 5) == pad::BTN_SOUTH && pad::button_for_raw(&map, 0) < 0, "A moved off button 0");
  check(pad::button_for_raw(&map, 1) == pad::BTN_EAST, "an untouched button stays automatic");
  pad::set_binding(map, -3, {pad::Source::Button, 0, 0, 0});
  check(pad::button_for_raw(&map, 0) < 0, "a pedal button is not also a face button");
  check(pad::resolve_button(&map, pad::BTN_SOUTH, false).index == 5, "A stays on its saved button");
  pad::DeviceMap brake_button;
  pad::set_binding(brake_button, -3, {pad::Source::Button, 0, 0, 0});
  check(pad::resolve_button(&brake_button, pad::BTN_SOUTH, false).source == pad::Source::None, "brake on button 0 hides A");
  pad::set_binding(map, -1, {pad::Source::Axis, 2, 0, 0});
  check(map.throttle.source == pad::Source::None && map.steer.index == 2, "the latest binding keeps the axis");

  const std::string guid(32, 'a');
  pad::DeviceMap saved;
  pad::set_binding(saved, -2, {pad::Source::Axis, 2, 0, -32768});
  pad::set_binding(saved, pad::BTN_DPAD_UP, {pad::Source::Hat, 0, 0, 1});
  std::string round_guid;
  pad::DeviceMap round;
  check(pad::parse_joymap(pad::format_joymap(guid, saved), round_guid, round), "a map survives the settings line");
  check(round_guid == guid && round.throttle.index == 2 && round.throttle.rest == -32768, "pedal rest is kept");
  check(round.button[pad::BTN_DPAD_UP].source == pad::Source::Hat && round.button[pad::BTN_DPAD_UP].rest == 1, "hat binding is kept");
  check(!pad::parse_joymap("abcd", round_guid, round), "a short line is ignored");
  pad::normalize_map(saved);
  saved.throttle = {};
  saved.button[pad::BTN_DPAD_UP] = {};
  check(pad::blank_map(saved), "axis 0 and empty slots are automatic");

  int base_axis[] = {-32768, 0};
  int now_axis[] = {-32768, 8000};
  uint8_t base_btn[] = {0, 0};
  uint8_t now_btn[] = {0, 0};
  int base_hat[] = {0};
  int now_hat[] = {0};
  check(!pad::capture_pick(pad::CaptureWant::Axis, base_axis, now_axis, 2, base_btn, now_btn, 2, base_hat, now_hat, 1).found,
        "a small axis movement is ignored");
  now_axis[1] = 8001;
  const pad::CaptureHit axis = pad::capture_pick(pad::CaptureWant::Axis, base_axis, now_axis, 2, base_btn, now_btn, 2, base_hat, now_hat, 1);
  check(axis.found && axis.control.source == pad::Source::Axis && axis.control.index == 1 && axis.control.rest == 0,
        "the axis that moved, and where it rested");
  now_btn[0] = 1;
  now_hat[0] = 1;
  const pad::CaptureHit button = pad::capture_pick(pad::CaptureWant::AxisOrButton, base_axis, now_axis, 2, base_btn, now_btn, 2, base_hat, now_hat, 1);
  check(button.found && button.control.source == pad::Source::Button && button.control.index == 0, "a button wins over an axis");
  now_btn[0] = 0;
  const pad::CaptureHit hat = pad::capture_pick(pad::CaptureWant::ButtonOrHat, base_axis, now_axis, 2, base_btn, now_btn, 2, base_hat, now_hat, 1);
  check(hat.found && hat.control.source == pad::Source::Hat && hat.control.rest == 1, "a hat direction");
  const pad::CaptureHit steer = pad::capture_pick(pad::CaptureWant::Axis, base_axis, now_axis, 2, base_btn, now_btn, 2, base_hat, now_hat, 1);
  check(steer.found && steer.control.source == pad::Source::Axis && steer.control.rest == 0, "steering keeps the axis");

  check(near(pad::stick_half(0, true), 0) && near(pad::stick_half(-3500, true), 0), "stick half rests");
  check(near(pad::stick_half(-32000, true), 1) && near(pad::stick_half(-32000, false), 0), "up is the negative half");
  check(near(pad::stick_half(32000, false), 1) && near(pad::stick_half(17750, false), 0.5f), "down is the positive half");
  check(near(pad::axis_pedal(32000, pad::AxisRead::Trigger), 1), "a trigger pedal reaches full");
  check(pad::read_for_move(pad::AXIS_RT, 9000) == pad::AxisRead::Trigger, "a trigger is the whole axis");
  check(pad::read_for_move(pad::AXIS_RIGHTY, -9000) == pad::AxisRead::StickUp, "stick up");
  check(pad::read_for_move(pad::AXIS_RIGHTY, 9000) == pad::AxisRead::StickDown, "stick down");

  const pad::Layout def = pad::default_layout(true);
  check(def.steer.axis == pad::AXIS_LEFTX && def.throttle.axis == pad::AXIS_RT && def.brake.axis == pad::AXIS_LT,
        "default pedals are the triggers, right one first");
  check(def.look_x.axis == pad::AXIS_RIGHTX && def.look_y.axis == pad::AXIS_RIGHTY, "default look is the right stick");
  check(def.button[pad::BTN_LEFT_SHOULDER] == pad::Act::PrevScreen && def.button[pad::BTN_RIGHT_SHOULDER] == pad::Act::NextScreen,
        "shoulders change the screen");
  check(def.button[pad::BTN_DPAD_UP] == pad::Act::Raise && def.button[pad::BTN_DPAD_DOWN] == pad::Act::Lower, "up and down adjust");
  check(def.button[pad::BTN_DPAD_LEFT] == pad::Act::PrevItem && def.button[pad::BTN_DPAD_RIGHT] == pad::Act::NextItem,
        "left and right change the item");
  check(def.button[pad::BTN_SOUTH] == pad::Act::FullThrottle && def.button[pad::BTN_RIGHT_STICK] == pad::Act::LookClick,
        "A is full throttle and the stick click looks ahead");
  const pad::Layout swapped = pad::default_layout(false);
  check(swapped.throttle.axis == pad::AXIS_LT && swapped.brake.axis == pad::AXIS_RT, "the trigger swap");

  const pad::Layout stick = pad::stick_pedal_layout();
  check(stick.throttle.axis == pad::AXIS_RIGHTY && stick.throttle.read == pad::AxisRead::StickUp, "gas is stick up");
  check(stick.brake.axis == pad::AXIS_RIGHTY && stick.brake.read == pad::AxisRead::StickDown, "brake is stick down");
  check(stick.look_x.axis < 0 && stick.look_y.axis < 0 && stick.steer.axis == pad::AXIS_LEFTX, "that stick is not also look");
  check(stick.button[pad::BTN_LEFT_SHOULDER] == pad::Act::PrevScreen, "the stick layout keeps the shoulders");
  check(!pad::axis_conflicts(stick.throttle, stick.brake), "the two halves of one stick do not clash");
  check(pad::axis_conflicts(def.look_y, stick.throttle), "a whole stick clashes with one half");

  pad::Layout edited = def;
  pad::assign_axis(edited, pad::BIND_THROTTLE, {pad::AXIS_RIGHTY, pad::AxisRead::StickUp, 0});
  check(edited.look_y.axis < 0 && edited.throttle.read == pad::AxisRead::StickUp, "gas on the look stick clears look");
  pad::assign_axis(edited, pad::BIND_BRAKE, {pad::AXIS_RIGHTY, pad::AxisRead::StickDown, 0});
  check(edited.throttle.read == pad::AxisRead::StickUp && edited.brake.read == pad::AxisRead::StickDown,
        "brake down keeps gas up");
  pad::assign_axis(edited, pad::BIND_STEER, {pad::AXIS_RIGHTX, pad::AxisRead::StickUp, 0});
  check(edited.steer.read == pad::AxisRead::Stick && edited.look_x.axis < 0, "steering takes the whole axis");
  pad::assign_act(edited, pad::BTN_LEFT_SHOULDER, pad::Act::FullThrottle);
  check(edited.button[pad::BTN_SOUTH] == pad::Act::None && edited.button[pad::BTN_LEFT_SHOULDER] == pad::Act::FullThrottle,
        "an action moves to the new button");
  pad::assign_act(edited, pad::BTN_START, pad::Act::GameMenu);
  check(edited.button[pad::BTN_BACK] == pad::Act::GameMenu && edited.button[pad::BTN_START] == pad::Act::None,
        "Start is not reassigned");
  check(pad::button_for_act(edited, pad::Act::FullThrottle) == pad::BTN_LEFT_SHOULDER, "the button for an action");

  pad::Layout lay_round;
  check(pad::parse_layout(pad::format_layout(stick), lay_round), "a layout survives the settings line");
  check(lay_round.throttle.axis == stick.throttle.axis && lay_round.throttle.read == stick.throttle.read &&
            lay_round.brake.read == pad::AxisRead::StickDown && lay_round.button[pad::BTN_DPAD_LEFT] == pad::Act::PrevItem,
        "the stick layout comes back");
  check(!pad::parse_layout("nope", lay_round) && !pad::layout_blank(def) && pad::layout_blank(pad::Layout{}),
        "a bad line is refused and an empty layout is blank");
  check(pad::layout_for(int(pad::LayoutKind::StickPedals), true, def).brake.read == pad::AxisRead::StickDown,
        "the stick kind ignores a saved custom layout");
  check(pad::layout_for(int(pad::LayoutKind::Default), false, stick).throttle.axis == pad::AXIS_LT,
        "the default kind follows the trigger swap");

  if (!failures) printf("ok\n");
  return failures != 0;
}
