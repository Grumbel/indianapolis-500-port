// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

// Binary serializer for savestates: the same code writes and reads.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <type_traits>
#include <vector>

namespace amiga {

class State {
public:
  State() = default;                                                      // writes
  explicit State(std::vector<uint8_t> data) : reading_(true), data_(std::move(data)) {}  // reads

  bool reading() const { return reading_; }
  // After reading: everything was there and nothing is left.
  bool complete() const { return ok_ && pos_ == data_.size(); }
  void fail() { ok_ = false; }
  bool ok() const { return ok_; }
  std::vector<uint8_t> take() { return std::move(data_); }

  void bytes(void* p, size_t n) {
    if (!reading_) {
      const auto* b = static_cast<const uint8_t*>(p);
      data_.insert(data_.end(), b, b + n);
    } else if (ok_ && n <= data_.size() - pos_) {
      std::memcpy(p, data_.data() + pos_, n);
      pos_ += n;
    } else {
      ok_ = false;
    }
  }

  template <class... T> void operator()(T&... v) { (value(v), ...); }

private:
  void value(bool& v) {
    uint8_t b = v;
    bytes(&b, 1);
    if (reading_) v = b != 0;
  }
  template <class T> void value(T& v) {
    static_assert(std::is_arithmetic_v<T>);
    bytes(&v, sizeof v);
  }
  template <class T, size_t N> void value(T (&v)[N]) { for (T& x : v) value(x); }
  template <class T, size_t N> void value(std::array<T, N>& v) { for (T& x : v) value(x); }
  template <class T> void value(std::vector<T>& v) { sequence(v); }
  template <class T> void value(std::deque<T>& v) { sequence(v); }
  template <class C> void sequence(C& v) {
    uint32_t n = uint32_t(v.size());
    value(n);
    if (reading_) {
      if (!ok_ || n > data_.size() - pos_) { ok_ = false; return; }
      v.assign(n, {});
    }
    for (auto& x : v) value(x);
  }

  bool reading_ = false, ok_ = true;
  std::vector<uint8_t> data_;
  size_t pos_ = 0;
};

}  // namespace amiga
