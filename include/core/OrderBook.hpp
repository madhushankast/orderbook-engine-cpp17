#pragma once

#include "common/Constants.hpp"
#include "common/Types.hpp"
#include "core/Order.hpp"
#include "core/PriceLevel.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

namespace lob {

class OrderBook {
public:
    using BidMap = std::map<Price, PriceLevel, std::greater<Price>>;
    using AskMap = std::map<Price, PriceLevel, std::less<Price>>;
    using TradeCallback = std::function<void(const Trade&)>;

    explicit OrderBook(std::size_t reserve_capacity = kDefaultMaxOrders);
    ~OrderBook();

    OrderBook(const OrderBook&) = delete;
    OrderBook& operator=(const OrderBook&) = delete;
    OrderBook(OrderBook&&) = delete;
    OrderBook& operator=(OrderBook&&) = delete;

    // Optional callback invoked synchronously for every fill (zero-allocation once registered).
    void setTradeCallback(TradeCallback callback);

    // Submit a new Limit or Market order.
    OrderResult addOrder(OrderId order_id,
                         Side side,
                         OrderType order_type,
                         Price price,
                         Quantity quantity,
                         Timestamp timestamp = 0,
                         std::vector<Trade>* out_trades = nullptr);

    // Cancel an existing resting order in O(1) lookup + O(1) list unlink.
    OrderResult cancelOrder(OrderId order_id);

    // Modify (Cancel/Replace) an existing resting order.
    // Preserves FIFO priority iff new_price == old_price and new_quantity <= old_quantity.
    // Otherwise resets priority to tail of target level (matching aggressively if new_price crosses spread).
    OrderResult modifyOrder(OrderId order_id,
                            Price new_price,
                            Quantity new_quantity,
                            Timestamp timestamp = 0,
                            std::vector<Trade>* out_trades = nullptr);

    // Remove all orders and reset trade statistics.
    void clear() noexcept;

    // Inspection & snapshot helpers
    [[nodiscard]] std::optional<Price> bestBid() const noexcept;
    [[nodiscard]] std::optional<Price> bestAsk() const noexcept;
    [[nodiscard]] Volume bestBidQuantity() const noexcept;
    [[nodiscard]] Volume bestAskQuantity() const noexcept;

    [[nodiscard]] std::size_t orderCount() const noexcept { return order_index_.size(); }
    [[nodiscard]] std::size_t bidLevelCount() const noexcept { return bids_.size(); }
    [[nodiscard]] std::size_t askLevelCount() const noexcept { return asks_.size(); }
    [[nodiscard]] Volume totalTradedVolume() const noexcept { return total_traded_volume_; }
    [[nodiscard]] uint64_t tradeCount() const noexcept { return trade_count_; }

    [[nodiscard]] const Order* findOrder(OrderId order_id) const noexcept;
    [[nodiscard]] BookSnapshot snapshot(std::size_t depth = 10) const;

private:
    struct MatchOutcome {
        Quantity filled_qty{0};
        Quantity remaining_qty{0};
    };

    template <typename OppositeBook>
    MatchOutcome matchAgainstOpposite(OppositeBook& opposite_book,
                                      OrderId taker_order_id,
                                      Side taker_side,
                                      OrderType order_type,
                                      Price limit_price,
                                      Quantity quantity,
                                      Timestamp timestamp,
                                      std::vector<Trade>* out_trades);

    void restOrder(Order* order);
    void unlinkAndPruneLevel(Order* order);

    // Isolated allocation hooks so Phase 2 can swap in ObjectPool<Order> cleanly.
    Order* allocateOrder();
    void deallocateOrder(Order* order) noexcept;

    BidMap bids_;
    AskMap asks_;
    std::unordered_map<OrderId, Order*> order_index_;

    TradeCallback trade_callback_;
    Volume total_traded_volume_{0};
    uint64_t trade_count_{0};
};

} // namespace lob
