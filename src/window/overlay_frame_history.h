#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace elixir {

struct OverlayFrameHistory {
  static constexpr unsigned interval_ms = 250;
  static constexpr unsigned capacity = 40;

  std::array<float, capacity> values{};
  unsigned count = 0;
  std::uint64_t sampled = 0;
  float low = 0;
  float high = 0;
  float average = 0;
  float current = 0;

  bool Push(double rate, std::uint64_t now) {
    if (!std::isfinite(rate) || rate < 0 || (count && now - sampled < interval_ms - 20)) return false;
    if (now - sampled > 1500) count = 0;
    sampled = now;
    count = std::min(count + 1, capacity);
    auto first = values.end() - count;
    std::move(first + 1, values.end(), first);
    values.back() = static_cast<float>(std::min(rate, 9999.0));
    low = high = values.back();
    float sum = 0;
    for (auto it = first; it != values.end(); ++it) {
      low = std::min(low, *it);
      high = std::max(high, *it);
      sum += *it;
    }
    average = sum / count;
    current = count >= 2 ? (values.back() + values[capacity - 2]) * .5f : values.back();
    return true;
  }
};

}
