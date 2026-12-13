#include "core/OrderBook.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <vector>

namespace lob {
namespace {

class OrderBookTest : public ::testing::Test {
protected:
    OrderBook book_{1024};
    std::vector<Trade> trades_;

    void assertNoCrossedBook() const {
        if (book_.bestBid().has_value() && book_.bestAsk().has_value()) {
            EXPECT_LT(*book_.bestBid(), *book_.bestAsk())
                << "Book is crossed: bestBid=" << *book_.bestBid()
                << " bestAsk=" << *book_.bestAsk();
        }
    }
};

TEST_F(OrderBookTest, EmptyBookInvariants) {
    EXPECT_FALSE(book_.bestBid().has_value());
    EXPECT_FALSE(book_.bestAsk().has_value());
    EXPECT_EQ(book_.bestBidQuantity(), 0u);
    EXPECT_EQ(book_.bestAskQuantity(), 0u);
    EXPECT_EQ(book_.orderCount(), 0u);
    EXPECT_EQ(book_.bidLevelCount(), 0u);
    EXPECT_EQ(book_.askLevelCount(), 0u);
    EXPECT_EQ(book_.totalTradedVolume(), 0u);
    EXPECT_EQ(book_.tradeCount(), 0u);

    const BookSnapshot snap = book_.snapshot();
    EXPECT_TRUE(snap.bids.empty());
    EXPECT_TRUE(snap.asks.empty());
}

TEST_F(OrderBookTest, PassiveLimitOrderingBidsDescendingAsksAscending) {
    const Price p99 = priceFromDollars(99);
    const Price p100 = priceFromDollars(100);
    const Price p101 = priceFromDollars(101);
    const Price p102 = priceFromDollars(102);

    EXPECT_EQ(book_.addOrder(1, Side::Buy, OrderType::Limit, p99, 50, 1, &trades_).status, OrderStatus::Accepted);
    EXPECT_EQ(book_.addOrder(2, Side::Buy, OrderType::Limit, p100, 30, 2, &trades_).status, OrderStatus::Accepted);
    EXPECT_EQ(book_.addOrder(3, Side::Sell, OrderType::Limit, p102, 40, 3, &trades_).status, OrderStatus::Accepted);
    EXPECT_EQ(book_.addOrder(4, Side::Sell, OrderType::Limit, p101, 20, 4, &trades_).status, OrderStatus::Accepted);

    EXPECT_TRUE(trades_.empty());
    ASSERT_TRUE(book_.bestBid().has_value());
    ASSERT_TRUE(book_.bestAsk().has_value());
    EXPECT_EQ(*book_.bestBid(), p100);
    EXPECT_EQ(book_.bestBidQuantity(), 30u);
    EXPECT_EQ(*book_.bestAsk(), p101);
    EXPECT_EQ(book_.bestAskQuantity(), 20u);
    EXPECT_EQ(book_.orderCount(), 4u);

    const BookSnapshot snap = book_.snapshot(10);
    ASSERT_EQ(snap.bids.size(), 2u);
    EXPECT_EQ(snap.bids[0].price, p100);
    EXPECT_EQ(snap.bids[1].price, p99);
    ASSERT_EQ(snap.asks.size(), 2u);
    EXPECT_EQ(snap.asks[0].price, p101);
    EXPECT_EQ(snap.asks[1].price, p102);
    assertNoCrossedBook();
}

TEST_F(OrderBookTest, ExactFillBuyCrossesAskAtMakerPrice) {
    const Price p100 = priceFromDollars(100);
    const Price p105 = priceFromDollars(105);

    auto r1 = book_.addOrder(1, Side::Sell, OrderType::Limit, p100, 100, 10, &trades_);
    EXPECT_EQ(r1.status, OrderStatus::Accepted);

    // Aggressive buy priced above ask must execute at maker's price (100).
    auto r2 = book_.addOrder(2, Side::Buy, OrderType::Limit, p105, 100, 20, &trades_);
    EXPECT_EQ(r2.status, OrderStatus::Filled);
    EXPECT_EQ(r2.filled_qty, 100u);
    EXPECT_EQ(r2.remaining_qty, 0u);

    ASSERT_EQ(trades_.size(), 1u);
    EXPECT_EQ(trades_[0].maker_order_id, 1u);
    EXPECT_EQ(trades_[0].taker_order_id, 2u);
    EXPECT_EQ(trades_[0].price, p100);
    EXPECT_EQ(trades_[0].quantity, 100u);
    EXPECT_EQ(trades_[0].taker_side, Side::Buy);
    EXPECT_EQ(trades_[0].timestamp, 20u);

    EXPECT_EQ(book_.orderCount(), 0u);
    EXPECT_FALSE(book_.bestBid().has_value());
    EXPECT_FALSE(book_.bestAsk().has_value());
    EXPECT_EQ(book_.totalTradedVolume(), 100u);
    EXPECT_EQ(book_.tradeCount(), 1u);
}

TEST_F(OrderBookTest, ExactFillSellCrossesBidAtMakerPrice) {
    const Price p102 = priceFromDollars(102);
    const Price p98 = priceFromDollars(98);

    book_.addOrder(1, Side::Buy, OrderType::Limit, p102, 75, 10, &trades_);
    auto r2 = book_.addOrder(2, Side::Sell, OrderType::Limit, p98, 75, 20, &trades_);

    EXPECT_EQ(r2.status, OrderStatus::Filled);
    ASSERT_EQ(trades_.size(), 1u);
    EXPECT_EQ(trades_[0].maker_order_id, 1u);
    EXPECT_EQ(trades_[0].taker_order_id, 2u);
    EXPECT_EQ(trades_[0].price, p102);
    EXPECT_EQ(trades_[0].quantity, 75u);
    EXPECT_EQ(trades_[0].taker_side, Side::Sell);
    EXPECT_EQ(book_.orderCount(), 0u);
}

TEST_F(OrderBookTest, PartialFillMakerRemainsWithFifoPriority) {
    const Price p100 = priceFromDollars(100);

    book_.addOrder(1, Side::Sell, OrderType::Limit, p100, 100, 1, &trades_);
    book_.addOrder(2, Side::Sell, OrderType::Limit, p100, 100, 2, &trades_);

    // Fill 40 of order 1
    auto r3 = book_.addOrder(3, Side::Buy, OrderType::Limit, p100, 40, 3, &trades_);
    EXPECT_EQ(r3.status, OrderStatus::Filled);
    ASSERT_EQ(trades_.size(), 1u);
    EXPECT_EQ(trades_[0].maker_order_id, 1u);
    EXPECT_EQ(trades_[0].quantity, 40u);

    const Order* o1 = book_.findOrder(1);
    ASSERT_NE(o1, nullptr);
    EXPECT_EQ(o1->quantity, 60u);
    EXPECT_EQ(book_.bestAskQuantity(), 160u);

    // Next buy of 80 must finish remaining 60 of order 1 BEFORE touching order 2
    trades_.clear();
    auto r4 = book_.addOrder(4, Side::Buy, OrderType::Limit, p100, 80, 4, &trades_);
    EXPECT_EQ(r4.status, OrderStatus::Filled);
    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0].maker_order_id, 1u);
    EXPECT_EQ(trades_[0].quantity, 60u);
    EXPECT_EQ(trades_[1].maker_order_id, 2u);
    EXPECT_EQ(trades_[1].quantity, 20u);

    EXPECT_EQ(book_.findOrder(1), nullptr);
    ASSERT_NE(book_.findOrder(2), nullptr);
    EXPECT_EQ(book_.findOrder(2)->quantity, 80u);
    EXPECT_EQ(book_.bestAskQuantity(), 80u);
}

TEST_F(OrderBookTest, PartialFillTakerRestsRemainder) {
    const Price p100 = priceFromDollars(100);
    const Price p101 = priceFromDollars(101);

    book_.addOrder(1, Side::Sell, OrderType::Limit, p100, 30, 1, &trades_);

    auto r2 = book_.addOrder(2, Side::Buy, OrderType::Limit, p101, 100, 2, &trades_);
    EXPECT_EQ(r2.status, OrderStatus::Accepted);
    EXPECT_EQ(r2.filled_qty, 30u);
    EXPECT_EQ(r2.remaining_qty, 70u);

    ASSERT_EQ(trades_.size(), 1u);
    EXPECT_EQ(trades_[0].price, p100);
    EXPECT_EQ(trades_[0].quantity, 30u);

    EXPECT_FALSE(book_.bestAsk().has_value());
    ASSERT_TRUE(book_.bestBid().has_value());
    EXPECT_EQ(*book_.bestBid(), p101);
    EXPECT_EQ(book_.bestBidQuantity(), 70u);
    EXPECT_EQ(book_.orderCount(), 1u);
    assertNoCrossedBook();
}

TEST_F(OrderBookTest, MultiLevelSweepAndEmptyLevelPruning) {
    const Price p100 = priceFromDollars(100);
    const Price p101 = priceFromDollars(101);
    const Price p102 = priceFromDollars(102);
    const Price p103 = priceFromDollars(103);

    book_.addOrder(1, Side::Sell, OrderType::Limit, p100, 20, 1, &trades_);
    book_.addOrder(2, Side::Sell, OrderType::Limit, p100, 30, 2, &trades_);
    book_.addOrder(3, Side::Sell, OrderType::Limit, p101, 50, 3, &trades_);
    book_.addOrder(4, Side::Sell, OrderType::Limit, p102, 40, 4, &trades_);
    book_.addOrder(5, Side::Sell, OrderType::Limit, p103, 60, 5, &trades_);

    // Buy 160 @ 102 sweeps 100 (50), 101 (50), 102 (40), and rests 20 @ 102
    auto res = book_.addOrder(6, Side::Buy, OrderType::Limit, p102, 160, 6, &trades_);
    EXPECT_EQ(res.status, OrderStatus::Accepted);
    EXPECT_EQ(res.filled_qty, 140u);
    EXPECT_EQ(res.remaining_qty, 20u);

    ASSERT_EQ(trades_.size(), 4u);
    EXPECT_EQ(trades_[0].maker_order_id, 1u);
    EXPECT_EQ(trades_[0].price, p100);
    EXPECT_EQ(trades_[0].quantity, 20u);
    EXPECT_EQ(trades_[1].maker_order_id, 2u);
    EXPECT_EQ(trades_[1].price, p100);
    EXPECT_EQ(trades_[1].quantity, 30u);
    EXPECT_EQ(trades_[2].maker_order_id, 3u);
    EXPECT_EQ(trades_[2].price, p101);
    EXPECT_EQ(trades_[2].quantity, 50u);
    EXPECT_EQ(trades_[3].maker_order_id, 4u);
    EXPECT_EQ(trades_[3].price, p102);
    EXPECT_EQ(trades_[3].quantity, 40u);

    // Swept levels must be immediately pruned; only 103 remains on asks and 102 on bids
    EXPECT_EQ(book_.askLevelCount(), 1u);
    EXPECT_EQ(book_.bidLevelCount(), 1u);
    EXPECT_EQ(*book_.bestBid(), p102);
    EXPECT_EQ(book_.bestBidQuantity(), 20u);
    EXPECT_EQ(*book_.bestAsk(), p103);
    EXPECT_EQ(book_.bestAskQuantity(), 60u);
    assertNoCrossedBook();
}

TEST_F(OrderBookTest, MarketOrderOnEmptyBookCancelsImmediately) {
    auto res = book_.addOrder(1, Side::Buy, OrderType::Market, 0, 100, 1, &trades_);
    EXPECT_EQ(res.status, OrderStatus::Canceled);
    EXPECT_EQ(res.reject_reason, RejectReason::None);
    EXPECT_EQ(res.filled_qty, 0u);
    EXPECT_EQ(res.remaining_qty, 100u);
    EXPECT_TRUE(trades_.empty());
    EXPECT_EQ(book_.orderCount(), 0u);
}

TEST_F(OrderBookTest, MarketOrderSweepsOppositeBookAndCancelsRemainder) {
    const Price p100 = priceFromDollars(100);
    const Price p99 = priceFromDollars(99);

    book_.addOrder(1, Side::Buy, OrderType::Limit, p100, 40, 1, &trades_);
    book_.addOrder(2, Side::Buy, OrderType::Limit, p99, 30, 2, &trades_);

    auto res = book_.addOrder(3, Side::Sell, OrderType::Market, 0, 100, 3, &trades_);
    EXPECT_EQ(res.status, OrderStatus::Canceled);
    EXPECT_EQ(res.filled_qty, 70u);
    EXPECT_EQ(res.remaining_qty, 30u);

    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0].maker_order_id, 1u);
    EXPECT_EQ(trades_[0].price, p100);
    EXPECT_EQ(trades_[0].quantity, 40u);
    EXPECT_EQ(trades_[1].maker_order_id, 2u);
    EXPECT_EQ(trades_[1].price, p99);
    EXPECT_EQ(trades_[1].quantity, 30u);

    // Market order remainder must never rest on the book
    EXPECT_EQ(book_.orderCount(), 0u);
    EXPECT_FALSE(book_.bestBid().has_value());
    EXPECT_FALSE(book_.bestAsk().has_value());
}

TEST_F(OrderBookTest, CancelHeadMiddleTailAndPruneEmptyLevel) {
    const Price p100 = priceFromDollars(100);
    const Price p99 = priceFromDollars(99);

    book_.addOrder(1, Side::Buy, OrderType::Limit, p100, 10, 1, &trades_);
    book_.addOrder(2, Side::Buy, OrderType::Limit, p100, 20, 2, &trades_);
    book_.addOrder(3, Side::Buy, OrderType::Limit, p100, 30, 3, &trades_);
    book_.addOrder(4, Side::Buy, OrderType::Limit, p99, 40, 4, &trades_);

    // Cancel middle node (2)
    auto c2 = book_.cancelOrder(2);
    EXPECT_EQ(c2.status, OrderStatus::Canceled);
    EXPECT_EQ(c2.remaining_qty, 20u);
    EXPECT_EQ(book_.bestBidQuantity(), 40u);
    EXPECT_EQ(book_.findOrder(2), nullptr);

    // Cancel head node (1)
    auto c1 = book_.cancelOrder(1);
    EXPECT_EQ(c1.status, OrderStatus::Canceled);
    EXPECT_EQ(book_.bestBidQuantity(), 30u);

    // Cancel tail/last node (3) -> prunes p100, bestBid falls back to p99
    auto c3 = book_.cancelOrder(3);
    EXPECT_EQ(c3.status, OrderStatus::Canceled);
    ASSERT_TRUE(book_.bestBid().has_value());
    EXPECT_EQ(*book_.bestBid(), p99);
    EXPECT_EQ(book_.bestBidQuantity(), 40u);
    EXPECT_EQ(book_.bidLevelCount(), 1u);

    // Canceling an already-canceled or nonexistent order fails cleanly
    auto missing = book_.cancelOrder(2);
    EXPECT_EQ(missing.status, OrderStatus::Rejected);
    EXPECT_EQ(missing.reject_reason, RejectReason::OrderNotFound);
}

TEST_F(OrderBookTest, ModifySamePriceSmallerQuantityPreservesFifoPriority) {
    const Price p100 = priceFromDollars(100);

    book_.addOrder(1, Side::Buy, OrderType::Limit, p100, 100, 1, &trades_);
    book_.addOrder(2, Side::Buy, OrderType::Limit, p100, 100, 2, &trades_);

    // Reduce order 1 quantity from 100 -> 60 at same price: MUST keep priority ahead of order 2
    auto mod = book_.modifyOrder(1, p100, 60, 3, &trades_);
    EXPECT_EQ(mod.status, OrderStatus::Modified);
    EXPECT_EQ(mod.remaining_qty, 60u);
    EXPECT_EQ(book_.bestBidQuantity(), 160u);

    // Sell 70 must fill all 60 of order 1 FIRST, then 10 of order 2
    book_.addOrder(3, Side::Sell, OrderType::Limit, p100, 70, 4, &trades_);
    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0].maker_order_id, 1u);
    EXPECT_EQ(trades_[0].quantity, 60u);
    EXPECT_EQ(trades_[1].maker_order_id, 2u);
    EXPECT_EQ(trades_[1].quantity, 10u);
}

TEST_F(OrderBookTest, ModifySamePriceLargerQuantityResetsFifoPriority) {
    const Price p100 = priceFromDollars(100);

    book_.addOrder(1, Side::Buy, OrderType::Limit, p100, 50, 1, &trades_);
    book_.addOrder(2, Side::Buy, OrderType::Limit, p100, 50, 2, &trades_);

    // Increase order 1 quantity from 50 -> 80: MUST lose priority and move behind order 2
    auto mod = book_.modifyOrder(1, p100, 80, 3, &trades_);
    EXPECT_EQ(mod.status, OrderStatus::Modified);
    EXPECT_EQ(mod.remaining_qty, 80u);
    EXPECT_EQ(book_.bestBidQuantity(), 130u);

    // Sell 60 must fill all 50 of order 2 FIRST, then 10 of order 1
    book_.addOrder(3, Side::Sell, OrderType::Limit, p100, 60, 4, &trades_);
    ASSERT_EQ(trades_.size(), 2u);
    EXPECT_EQ(trades_[0].maker_order_id, 2u);
    EXPECT_EQ(trades_[0].quantity, 50u);
    EXPECT_EQ(trades_[1].maker_order_id, 1u);
    EXPECT_EQ(trades_[1].quantity, 10u);
}

TEST_F(OrderBookTest, ModifyPriceChangeNonCrossingAndCrossing) {
    const Price p99 = priceFromDollars(99);
    const Price p100 = priceFromDollars(100);
    const Price p101 = priceFromDollars(101);
    const Price p102 = priceFromDollars(102);

    book_.addOrder(1, Side::Buy, OrderType::Limit, p99, 50, 1, &trades_);
    book_.addOrder(2, Side::Buy, OrderType::Limit, p100, 40, 2, &trades_);
    book_.addOrder(3, Side::Sell, OrderType::Limit, p101, 60, 3, &trades_);

    // Move order 1 from p99 to p100 -> p99 pruned, order 1 placed behind order 2
    auto mod1 = book_.modifyOrder(1, p100, 50, 4, &trades_);
    EXPECT_EQ(mod1.status, OrderStatus::Modified);
    EXPECT_EQ(book_.bidLevelCount(), 1u);
    EXPECT_EQ(book_.bestBidQuantity(), 90u);

    // Move order 2 to p101 with qty 80 -> crosses ask order 3 (60 @ 101), rests 20 @ 101
    auto mod2 = book_.modifyOrder(2, p101, 80, 5, &trades_);
    EXPECT_EQ(mod2.status, OrderStatus::Modified);
    EXPECT_EQ(mod2.filled_qty, 60u);
    EXPECT_EQ(mod2.remaining_qty, 20u);

    ASSERT_EQ(trades_.size(), 1u);
    EXPECT_EQ(trades_[0].maker_order_id, 3u);
    EXPECT_EQ(trades_[0].taker_order_id, 2u);
    EXPECT_EQ(trades_[0].price, p101);
    EXPECT_EQ(trades_[0].quantity, 60u);

    EXPECT_FALSE(book_.bestAsk().has_value());
    EXPECT_EQ(*book_.bestBid(), p101);
    EXPECT_EQ(book_.bestBidQuantity(), 20u);
    assertNoCrossedBook();

    // Aggressive modify that fills completely removes order from book
    book_.addOrder(4, Side::Sell, OrderType::Limit, p102, 100, 6, &trades_);
    trades_.clear();
    auto mod3 = book_.modifyOrder(1, p102, 50, 7, &trades_);
    EXPECT_EQ(mod3.status, OrderStatus::Filled);
    EXPECT_EQ(mod3.filled_qty, 50u);
    EXPECT_EQ(mod3.remaining_qty, 0u);
    EXPECT_EQ(book_.findOrder(1), nullptr);
    ASSERT_EQ(trades_.size(), 1u);
    EXPECT_EQ(trades_[0].maker_order_id, 4u);
    EXPECT_EQ(trades_[0].taker_order_id, 1u);
    EXPECT_EQ(book_.bestAskQuantity(), 50u);
    assertNoCrossedBook();
}

TEST_F(OrderBookTest, ValidationAndDuplicateOrderIdHandling) {
    const Price p100 = priceFromDollars(100);

    // Invalid inputs
    EXPECT_EQ(book_.addOrder(0, Side::Buy, OrderType::Limit, p100, 10).reject_reason, RejectReason::InvalidOrderId);
    EXPECT_EQ(book_.addOrder(1, Side::Buy, OrderType::Limit, p100, 0).reject_reason, RejectReason::InvalidQuantity);
    EXPECT_EQ(book_.addOrder(1, Side::Buy, OrderType::Limit, 0, 10).reject_reason, RejectReason::InvalidPrice);
    EXPECT_EQ(book_.addOrder(1, Side::Buy, OrderType::Limit, -100, 10).reject_reason, RejectReason::InvalidPrice);

    // Duplicate live OrderId rejected
    EXPECT_EQ(book_.addOrder(10, Side::Buy, OrderType::Limit, p100, 25).status, OrderStatus::Accepted);
    auto dup = book_.addOrder(10, Side::Sell, OrderType::Limit, p100, 25);
    EXPECT_EQ(dup.status, OrderStatus::Rejected);
    EXPECT_EQ(dup.reject_reason, RejectReason::DuplicateOrderId);
    EXPECT_EQ(book_.orderCount(), 1u);

    // Invalid modify leaves resting order untouched
    EXPECT_EQ(book_.modifyOrder(10, p100, 0).reject_reason, RejectReason::InvalidQuantity);
    EXPECT_EQ(book_.modifyOrder(10, -5, 10).reject_reason, RejectReason::InvalidPrice);
    EXPECT_EQ(book_.modifyOrder(999, p100, 10).reject_reason, RejectReason::OrderNotFound);
    EXPECT_EQ(book_.findOrder(10)->quantity, 25u);

    // Once canceled, OrderId can be reused cleanly
    EXPECT_EQ(book_.cancelOrder(10).status, OrderStatus::Canceled);
    EXPECT_EQ(book_.addOrder(10, Side::Sell, OrderType::Limit, p100, 15).status, OrderStatus::Accepted);
}

TEST_F(OrderBookTest, TradeCallbackReceivesAllExecutions) {
    std::vector<Trade> callback_trades;
    book_.setTradeCallback([&](const Trade& t) { callback_trades.push_back(t); });

    const Price p100 = priceFromDollars(100);
    book_.addOrder(1, Side::Sell, OrderType::Limit, p100, 40, 1);
    book_.addOrder(2, Side::Sell, OrderType::Limit, p100, 60, 2);
    book_.addOrder(3, Side::Buy, OrderType::Limit, p100, 75, 3, &trades_);

    EXPECT_EQ(callback_trades, trades_);
    EXPECT_EQ(callback_trades.size(), 2u);
}

TEST_F(OrderBookTest, RandomizedStressMaintainsAllBookInvariants) {
    std::mt19937_64 rng(42);
    std::uniform_int_distribution<int> action_dist(0, 99);
    std::uniform_int_distribution<int> price_tick_dist(95, 105);
    std::uniform_int_distribution<Quantity> qty_dist(1, 50);

    std::vector<OrderId> active_ids;
    OrderId next_id = 1;

    for (Timestamp ts = 1; ts <= 10'000; ++ts) {
        const int action = action_dist(rng);

        if (action < 55 || active_ids.empty()) {
            const Side side = (rng() & 1u) ? Side::Buy : Side::Sell;
            const OrderType type = (action < 5) ? OrderType::Market : OrderType::Limit;
            const Price price = priceFromDollars(price_tick_dist(rng));
            const Quantity qty = qty_dist(rng);

            const OrderId id = next_id++;
            const auto res = book_.addOrder(id, side, type, price, qty, ts);
            if (res.status == OrderStatus::Accepted) {
                active_ids.push_back(id);
            }
        } else if (action < 80) {
            const std::size_t idx = rng() % active_ids.size();
            const OrderId id = active_ids[idx];
            const Price new_price = priceFromDollars(price_tick_dist(rng));
            const Quantity new_qty = qty_dist(rng);
            const auto res = book_.modifyOrder(id, new_price, new_qty, ts);
            if (res.status == OrderStatus::Filled || res.status == OrderStatus::Rejected) {
                active_ids[idx] = active_ids.back();
                active_ids.pop_back();
            }
        } else {
            const std::size_t idx = rng() % active_ids.size();
            const OrderId id = active_ids[idx];
            book_.cancelOrder(id);
            active_ids[idx] = active_ids.back();
            active_ids.pop_back();
        }

        // Verify structural invariants periodically (and always check no-cross)
        assertNoCrossedBook();
        if (ts % 250 == 0) {
            const BookSnapshot snap = book_.snapshot(1000);
            std::size_t counted_orders = 0;
            for (const auto& lvl : snap.bids) {
                EXPECT_GT(lvl.total_quantity, 0u);
                EXPECT_GT(lvl.order_count, 0u);
                counted_orders += lvl.order_count;
            }
            for (const auto& lvl : snap.asks) {
                EXPECT_GT(lvl.total_quantity, 0u);
                EXPECT_GT(lvl.order_count, 0u);
                counted_orders += lvl.order_count;
            }
            EXPECT_EQ(counted_orders, book_.orderCount());
        }
    }

    EXPECT_GT(book_.tradeCount(), 0u);
    EXPECT_GT(book_.totalTradedVolume(), 0u);
}

} // namespace
} // namespace lob
