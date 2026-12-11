#pragma once

// Fixed-point prices (scale 1e-6) and the ASX tick table.
// Header-only: everything is constexpr, so it must be visible in every TU.

#include <cstdint>

#include "etf/protocol.hpp"  // kPriceScale (or move kPriceScale here and include price.hpp from protocol.hpp)

namespace etf::price {

using proto::kPriceScale;

// double -> fixed point, round to nearest (half away from zero).
// Tests/printing only: never on the hot path.
constexpr std::int64_t to_fixed(double px) noexcept {
    const double scaled = px * static_cast<double>(kPriceScale);

    return scaled >= 0.0 ? static_cast<std::int64_t>(scaled + 0.5)
                         : static_cast<std::int64_t>(scaled - 0.5);
}

constexpr double to_double(std::int64_t px) noexcept {
    return static_cast<double>(px) / static_cast<double>(kPriceScale);
}

// ASX equity tick size for a fixed-point price:
//   < $0.10 -> 0.001,  < $2.00 -> 0.005,  else 0.01
constexpr std::int64_t asx_tick_size(std::int64_t px) noexcept {
    return (px < kPriceScale / 10) ? kPriceScale / 1000
         : (px < kPriceScale * 2)  ? kPriceScale / 1000 * 5
         : kPriceScale / 100;
}

static_assert(to_fixed(45.12) == 45'120'000);
static_assert(to_fixed(-1.5)  == -1'500'000);
static_assert(to_double(45'120'000) == 45.12);
static_assert(asx_tick_size(to_fixed(45.12)) == 10'000);
static_assert(asx_tick_size(to_fixed(2.00))  == 10'000);  // boundary: $2.00 is in the 0.01 band
static_assert(asx_tick_size(to_fixed(1.995)) ==  5'000);
static_assert(asx_tick_size(to_fixed(0.10))  ==  5'000);  // boundary: $0.10 is in the 0.005 band
static_assert(asx_tick_size(to_fixed(0.099)) ==  1'000);

}  // namespace etf::price
