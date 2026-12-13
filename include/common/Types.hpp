#pragma once

#include "common/Constants.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lob {

enum class Side : uint8_t {
    Buy = 0,
    Sell = 1
};

enum class OrderType : uint8_t {
    Limit = 0,
    Market = 1
};

enum class OrderStatus : uint8_t {
    Accepted = 0,
    Filled = 1,
    Canceled = 2,
    Modified = 3,
    Rejected = 4
};

enum class RejectReason : uint8_t {
    None = 0,
    InvalidOrderId = 1,
    InvalidPrice = 2,
    InvalidQuantity = 3,
    InvalidSide = 4,
    InvalidOrderType = 5,
    DuplicateOrderId = 6,
    OrderNotFound = 7,
    PoolExhausted = 8
};

struct Trade {
    OrderId maker_order_id{0};
    OrderId taker_order_id{0};
    Price price{0};
    Quantity quantity{0};
    Side taker_side{Side::Buy};
    Timestamp timestamp{0};

    bool operator==(const Trade& other) const noexcept {
        return maker_order_id == other.maker_order_id &&
               taker_order_id == other.taker_order_id &&
               price == other.price &&
               quantity == other.quantity &&
               taker_side == other.taker_side &&
               timestamp == other.timestamp;
    }
};

struct OrderResult {
    OrderId order_id{0};
    OrderStatus status{OrderStatus::Rejected};
    RejectReason reject_reason{RejectReason::None};
    Quantity filled_qty{0};
    Quantity remaining_qty{0};
};

struct LevelSnapshot {
    Price price{0};
    Volume total_quantity{0};
    std::size_t order_count{0};

    bool operator==(const LevelSnapshot& other) const noexcept {
        return price == other.price &&
               total_quantity == other.total_quantity &&
               order_count == other.order_count;
    }
};

struct BookSnapshot {
    std::vector<LevelSnapshot> bids;
    std::vector<LevelSnapshot> asks;
    Volume total_traded_volume{0};
    uint64_t trade_count{0};

    bool operator==(const BookSnapshot& other) const noexcept {
        return bids == other.bids &&
               asks == other.asks &&
               total_traded_volume == other.total_traded_volume &&
               trade_count == other.trade_count;
    }
};

constexpr bool isValidSide(Side side) noexcept {
    return side == Side::Buy || side == Side::Sell;
}

constexpr bool isValidOrderType(OrderType type) noexcept {
    return type == OrderType::Limit || type == OrderType::Market;
}

constexpr Price priceFromDollars(int64_t whole_dollars, int64_t ten_thousandths = 0) noexcept {
    return whole_dollars * kPriceScale + ten_thousandths;
}

} // namespace lob
