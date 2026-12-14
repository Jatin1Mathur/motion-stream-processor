/// @file bounded_queue.hpp
/// @brief Thread-safe, bounded, closable FIFO queue (multi-producer, multi-consumer).
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>

namespace msp {

/// @brief Bounded blocking queue used between pipeline stages.
///
/// - **Bounded**: a full queue makes producers wait (or fail with try_push),
///   which is how backpressure travels from a slow database back to the network.
/// - **Closable**: close() wakes every waiting thread. Consumers still drain the
///   remaining items and then receive std::nullopt, which is the shutdown signal.
///
/// One mutex and two condition variables (not_full_, not_empty_) are enough at
/// the message rates of this project; the lock is held only to move an element.
template <typename T>
class BoundedQueue {
public:
    /// @param capacity maximum number of queued elements (must be > 0)
    explicit BoundedQueue(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {}

    BoundedQueue(const BoundedQueue&) = delete;
    BoundedQueue& operator=(const BoundedQueue&) = delete;

    /// @brief Blocks while the queue is full.
    /// @return false if the queue was closed (the item is not enqueued).
    bool push(T item) {
        std::unique_lock<std::mutex> lock(mutex_);
        not_full_.wait(lock, [&] { return closed_ || items_.size() < capacity_; });
        if (closed_) return false;
        items_.push_back(std::move(item));
        lock.unlock();
        not_empty_.notify_one();
        return true;
    }

    /// @brief Like push(), but gives up after @p timeout.
    /// @return false on timeout or if the queue is closed.
    template <typename Rep, typename Period>
    bool push_for(T item, std::chrono::duration<Rep, Period> timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!not_full_.wait_for(lock, timeout,
                                [&] { return closed_ || items_.size() < capacity_; })) {
            return false;
        }
        if (closed_) return false;
        items_.push_back(std::move(item));
        lock.unlock();
        not_empty_.notify_one();
        return true;
    }

    /// @brief Never blocks. @return false if full or closed.
    bool try_push(T item) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (closed_ || items_.size() >= capacity_) return false;
        items_.push_back(std::move(item));
        lock.unlock();
        not_empty_.notify_one();
        return true;
    }

    /// @brief Blocks until an item is available or the queue is closed and empty.
    /// @return the item, or std::nullopt once closed and drained.
    std::optional<T> pop() {
        std::unique_lock<std::mutex> lock(mutex_);
        not_empty_.wait(lock, [&] { return closed_ || !items_.empty(); });
        return take(lock);
    }

    /// @brief Like pop(), but returns std::nullopt after @p timeout if nothing arrived.
    template <typename Rep, typename Period>
    std::optional<T> pop_for(std::chrono::duration<Rep, Period> timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        not_empty_.wait_for(lock, timeout, [&] { return closed_ || !items_.empty(); });
        return take(lock);
    }

    /// @brief Rejects new items and wakes all waiting threads. Idempotent.
    void close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        not_empty_.notify_all();
        not_full_.notify_all();
    }

    /// @brief True after close().
    bool closed() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_;
    }

    /// @brief Current number of queued items (a snapshot).
    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return items_.size();
    }

    /// @brief Maximum number of queued items.
    std::size_t capacity() const { return capacity_; }

private:
    std::optional<T> take(std::unique_lock<std::mutex>& lock) {
        if (items_.empty()) return std::nullopt;
        T item = std::move(items_.front());
        items_.pop_front();
        lock.unlock();
        not_full_.notify_one();
        return item;
    }

    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::condition_variable not_full_;
    std::deque<T> items_;
    bool closed_ = false;
};

}  // namespace msp
