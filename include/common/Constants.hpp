#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace lob {

using OrderId = uint64_t;
using Price = int64_t;      // Fixed-point integer scaled by kPriceScale (10^4)
using Quantity = uint32_t;
using Volume = uint64_t;    // Aggregate quantity across orders/trades (prevents uint32 overflow)
using Timestamp = uint64_t; // Nanoseconds or calibrated TSC ticks

constexpr std::size_t kCacheLineSize = 64;
constexpr int64_t kPriceScale = 10'000;
constexpr std::size_t kDefaultMaxOrders = 1'000'000;
constexpr std::size_t kDefaultQueueCapacity = 65'536; // Must be a power of 2
constexpr uint8_t kProtocolVersion = 1;

constexpr OrderId kInvalidOrderId = 0;
constexpr Price kInvalidPrice = std::numeric_limits<Price>::min();

} // namespace lob
