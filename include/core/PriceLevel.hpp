#pragma once

#include "common/Types.hpp"
#include "core/Order.hpp"

#include <cassert>
#include <cstddef>

namespace lob {

// FIFO doubly-linked queue of resting orders at a single price tick.
// Non-copyable and non-movable because resting Order nodes hold raw pointers to their parent PriceLevel.
struct PriceLevel {
    Price price{0};
    Volume total_quantity{0};
    std::size_t order_count{0};
    Order* head{nullptr};
    Order* tail{nullptr};

    explicit PriceLevel(Price p) noexcept : price(p) {}

    PriceLevel(const PriceLevel&) = delete;
    PriceLevel& operator=(const PriceLevel&) = delete;
    PriceLevel(PriceLevel&&) = delete;
    PriceLevel& operator=(PriceLevel&&) = delete;

    [[nodiscard]] bool empty() const noexcept { return head == nullptr; }
    [[nodiscard]] Order* front() const noexcept { return head; }
    [[nodiscard]] Order* back() const noexcept { return tail; }

    // O(1) append to tail of FIFO queue.
    void pushBack(Order* order) noexcept {
        assert(order != nullptr);
        assert(order->prev == nullptr && order->next == nullptr && order->level == nullptr);

        order->prev = tail;
        order->next = nullptr;
        order->level = this;

        if (tail != nullptr) {
            tail->next = order;
        } else {
            head = order;
        }
        tail = order;

        total_quantity += order->quantity;
        ++order_count;
    }

    // O(1) unlink from anywhere in the FIFO queue.
    void remove(Order* order) noexcept {
        assert(order != nullptr);
        assert(order->level == this);
        assert(order_count > 0);
        assert(total_quantity >= order->quantity);

        if (order->prev != nullptr) {
            order->prev->next = order->next;
        } else {
            head = order->next;
        }

        if (order->next != nullptr) {
            order->next->prev = order->prev;
        } else {
            tail = order->prev;
        }

        order->prev = nullptr;
        order->next = nullptr;
        order->level = nullptr;

        total_quantity -= order->quantity;
        --order_count;
    }

    // O(1) in-place quantity reduction (preserves FIFO priority).
    void reduceOrderQuantity(Order* order, Quantity delta) noexcept {
        assert(order != nullptr);
        assert(order->level == this);
        assert(delta <= order->quantity);
        assert(delta <= total_quantity);

        order->quantity -= delta;
        total_quantity -= delta;
    }
};

} // namespace lob
