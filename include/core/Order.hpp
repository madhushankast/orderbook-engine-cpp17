#pragma once

#include "common/Types.hpp"

namespace lob {

struct PriceLevel;

// Intrusive doubly-linked list node representing a resting limit order.
// Ordered largest-to-smallest fields so the entire struct fits in a single 64-byte cache line.
struct Order {
    OrderId order_id{0};
    Price price{0};
    Timestamp timestamp{0};
    Order* prev{nullptr};
    Order* next{nullptr};
    PriceLevel* level{nullptr};
    Quantity quantity{0};
    Quantity initial_quantity{0};
    Side side{Side::Buy};
    OrderType order_type{OrderType::Limit};
};

static_assert(sizeof(Order) == kCacheLineSize, "Order should fit in a single 64-byte cache line");

} // namespace lob
