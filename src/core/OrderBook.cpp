#include "core/OrderBook.hpp"

#include <algorithm>
#include <cassert>

namespace lob {

OrderBook::OrderBook(std::size_t reserve_capacity) {
    order_index_.reserve(reserve_capacity);
}

OrderBook::~OrderBook() {
    clear();
}

void OrderBook::setTradeCallback(TradeCallback callback) {
    trade_callback_ = std::move(callback);
}

Order* OrderBook::allocateOrder() {
    return new Order{};
}

void OrderBook::deallocateOrder(Order* order) noexcept {
    delete order;
}

void OrderBook::clear() noexcept {
    for (auto& [id, order] : order_index_) {
        deallocateOrder(order);
    }
    order_index_.clear();
    bids_.clear();
    asks_.clear();
    total_traded_volume_ = 0;
    trade_count_ = 0;
}

template <typename OppositeBook>
OrderBook::MatchOutcome OrderBook::matchAgainstOpposite(OppositeBook& opposite_book,
                                                        OrderId taker_order_id,
                                                        Side taker_side,
                                                        OrderType order_type,
                                                        Price limit_price,
                                                        Quantity quantity,
                                                        Timestamp timestamp,
                                                        std::vector<Trade>* out_trades) {
    MatchOutcome outcome{0, quantity};

    while (outcome.remaining_qty > 0 && !opposite_book.empty()) {
        auto level_it = opposite_book.begin();
        PriceLevel& level = level_it->second;

        if (order_type == OrderType::Limit) {
            const bool crosses = (taker_side == Side::Buy)
                                     ? (level.price <= limit_price)
                                     : (level.price >= limit_price);
            if (!crosses) {
                break;
            }
        }

        while (outcome.remaining_qty > 0 && !level.empty()) {
            Order* maker = level.front();
            const Quantity fill_qty = std::min(outcome.remaining_qty, maker->quantity);

            const Trade trade{
                maker->order_id,
                taker_order_id,
                level.price, // Always execute at the resting maker's price
                fill_qty,
                taker_side,
                timestamp
            };

            total_traded_volume_ += fill_qty;
            ++trade_count_;

            if (out_trades != nullptr) {
                out_trades->push_back(trade);
            }
            if (trade_callback_) {
                trade_callback_(trade);
            }

            outcome.filled_qty += fill_qty;
            outcome.remaining_qty -= fill_qty;

            if (fill_qty == maker->quantity) {
                const OrderId maker_id = maker->order_id;
                level.remove(maker);
                order_index_.erase(maker_id);
                deallocateOrder(maker);
            } else {
                level.reduceOrderQuantity(maker, fill_qty);
            }
        }

        if (level.empty()) {
            opposite_book.erase(level_it);
        }
    }

    return outcome;
}

void OrderBook::restOrder(Order* order) {
    assert(order != nullptr);
    if (order->side == Side::Buy) {
        auto [it, inserted] = bids_.try_emplace(order->price, order->price);
        (void)inserted;
        it->second.pushBack(order);
    } else {
        auto [it, inserted] = asks_.try_emplace(order->price, order->price);
        (void)inserted;
        it->second.pushBack(order);
    }
}

void OrderBook::unlinkAndPruneLevel(Order* order) {
    assert(order != nullptr);
    PriceLevel* level = order->level;
    assert(level != nullptr);

    const Price price = order->price;
    const Side side = order->side;

    level->remove(order);
    if (level->empty()) {
        if (side == Side::Buy) {
            bids_.erase(price);
        } else {
            asks_.erase(price);
        }
    }
}

OrderResult OrderBook::addOrder(OrderId order_id,
                                Side side,
                                OrderType order_type,
                                Price price,
                                Quantity quantity,
                                Timestamp timestamp,
                                std::vector<Trade>* out_trades) {
    if (order_id == kInvalidOrderId) {
        return {order_id, OrderStatus::Rejected, RejectReason::InvalidOrderId, 0, 0};
    }
    if (!isValidSide(side)) {
        return {order_id, OrderStatus::Rejected, RejectReason::InvalidSide, 0, 0};
    }
    if (!isValidOrderType(order_type)) {
        return {order_id, OrderStatus::Rejected, RejectReason::InvalidOrderType, 0, 0};
    }
    if (quantity == 0) {
        return {order_id, OrderStatus::Rejected, RejectReason::InvalidQuantity, 0, 0};
    }
    if (order_type == OrderType::Limit && price <= 0) {
        return {order_id, OrderStatus::Rejected, RejectReason::InvalidPrice, 0, 0};
    }
    if (order_index_.find(order_id) != order_index_.end()) {
        return {order_id, OrderStatus::Rejected, RejectReason::DuplicateOrderId, 0, 0};
    }

    const MatchOutcome match = (side == Side::Buy)
                                   ? matchAgainstOpposite(asks_, order_id, side, order_type, price, quantity, timestamp, out_trades)
                                   : matchAgainstOpposite(bids_, order_id, side, order_type, price, quantity, timestamp, out_trades);

    if (match.remaining_qty == 0) {
        return {order_id, OrderStatus::Filled, RejectReason::None, match.filled_qty, 0};
    }

    if (order_type == OrderType::Market) {
        // Unfilled market order remainder is immediately canceled (never rests on book).
        return {order_id, OrderStatus::Canceled, RejectReason::None, match.filled_qty, match.remaining_qty};
    }

    Order* order = allocateOrder();
    if (order == nullptr) {
        return {order_id, OrderStatus::Rejected, RejectReason::PoolExhausted, match.filled_qty, match.remaining_qty};
    }

    order->order_id = order_id;
    order->price = price;
    order->timestamp = timestamp;
    order->prev = nullptr;
    order->next = nullptr;
    order->level = nullptr;
    order->quantity = match.remaining_qty;
    order->initial_quantity = quantity;
    order->side = side;
    order->order_type = order_type;

    restOrder(order);
    order_index_.emplace(order_id, order);

    return {order_id, OrderStatus::Accepted, RejectReason::None, match.filled_qty, match.remaining_qty};
}

OrderResult OrderBook::cancelOrder(OrderId order_id) {
    auto it = order_index_.find(order_id);
    if (it == order_index_.end()) {
        return {order_id, OrderStatus::Rejected, RejectReason::OrderNotFound, 0, 0};
    }

    Order* order = it->second;
    const Quantity remaining = order->quantity;

    unlinkAndPruneLevel(order);
    order_index_.erase(it);
    deallocateOrder(order);

    return {order_id, OrderStatus::Canceled, RejectReason::None, 0, remaining};
}

OrderResult OrderBook::modifyOrder(OrderId order_id,
                                   Price new_price,
                                   Quantity new_quantity,
                                   Timestamp timestamp,
                                   std::vector<Trade>* out_trades) {
    if (new_quantity == 0) {
        return {order_id, OrderStatus::Rejected, RejectReason::InvalidQuantity, 0, 0};
    }
    if (new_price <= 0) {
        return {order_id, OrderStatus::Rejected, RejectReason::InvalidPrice, 0, 0};
    }

    auto it = order_index_.find(order_id);
    if (it == order_index_.end()) {
        return {order_id, OrderStatus::Rejected, RejectReason::OrderNotFound, 0, 0};
    }

    Order* order = it->second;

    // Fast path: same price and same/smaller quantity preserves FIFO queue priority in-place.
    if (new_price == order->price && new_quantity <= order->quantity) {
        const Quantity delta = order->quantity - new_quantity;
        if (delta > 0) {
            order->level->reduceOrderQuantity(order, delta);
        }
        return {order_id, OrderStatus::Modified, RejectReason::None, 0, new_quantity};
    }

    // Same price but increased quantity: cannot cross opposite side, just move to tail of level.
    if (new_price == order->price) {
        PriceLevel* level = order->level;
        level->remove(order);
        order->quantity = new_quantity;
        order->timestamp = timestamp;
        level->pushBack(order);
        return {order_id, OrderStatus::Modified, RejectReason::None, 0, new_quantity};
    }

    // Price changed: unlink from old level, match aggressively if crossing opposite side, then rest remainder.
    const Side side = order->side;
    unlinkAndPruneLevel(order);

    const MatchOutcome match = (side == Side::Buy)
                                   ? matchAgainstOpposite(asks_, order_id, side, OrderType::Limit, new_price, new_quantity, timestamp, out_trades)
                                   : matchAgainstOpposite(bids_, order_id, side, OrderType::Limit, new_price, new_quantity, timestamp, out_trades);

    if (match.remaining_qty == 0) {
        order_index_.erase(order_id);
        deallocateOrder(order);
        return {order_id, OrderStatus::Filled, RejectReason::None, match.filled_qty, 0};
    }

    order->price = new_price;
    order->quantity = match.remaining_qty;
    order->timestamp = timestamp;
    restOrder(order);

    return {order_id, OrderStatus::Modified, RejectReason::None, match.filled_qty, match.remaining_qty};
}

std::optional<Price> OrderBook::bestBid() const noexcept {
    if (bids_.empty()) {
        return std::nullopt;
    }
    return bids_.begin()->first;
}

std::optional<Price> OrderBook::bestAsk() const noexcept {
    if (asks_.empty()) {
        return std::nullopt;
    }
    return asks_.begin()->first;
}

Volume OrderBook::bestBidQuantity() const noexcept {
    if (bids_.empty()) {
        return 0;
    }
    return bids_.begin()->second.total_quantity;
}

Volume OrderBook::bestAskQuantity() const noexcept {
    if (asks_.empty()) {
        return 0;
    }
    return asks_.begin()->second.total_quantity;
}

const Order* OrderBook::findOrder(OrderId order_id) const noexcept {
    auto it = order_index_.find(order_id);
    if (it == order_index_.end()) {
        return nullptr;
    }
    return it->second;
}

BookSnapshot OrderBook::snapshot(std::size_t depth) const {
    BookSnapshot snap;
    snap.bids.reserve(std::min(depth, bids_.size()));
    snap.asks.reserve(std::min(depth, asks_.size()));

    for (const auto& [price, level] : bids_) {
        if (snap.bids.size() >= depth) {
            break;
        }
        snap.bids.push_back({price, level.total_quantity, level.order_count});
    }

    for (const auto& [price, level] : asks_) {
        if (snap.asks.size() >= depth) {
            break;
        }
        snap.asks.push_back({price, level.total_quantity, level.order_count});
    }

    snap.total_traded_volume = total_traded_volume_;
    snap.trade_count = trade_count_;
    return snap;
}

} // namespace lob
