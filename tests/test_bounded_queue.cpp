#include <gtest/gtest.h>

#include <atomic>
#include <numeric>
#include <thread>
#include <vector>

#include "msp/bounded_queue.hpp"

using msp::BoundedQueue;
using namespace std::chrono_literals;

TEST(BoundedQueue, FifoOrder) {
    BoundedQueue<int> q(8);
    for (int i = 0; i < 5; ++i) ASSERT_TRUE(q.push(i));
    for (int i = 0; i < 5; ++i) EXPECT_EQ(q.pop().value(), i);
}

TEST(BoundedQueue, TryPushFailsWhenFull) {
    BoundedQueue<int> q(2);
    EXPECT_TRUE(q.try_push(1));
    EXPECT_TRUE(q.try_push(2));
    EXPECT_FALSE(q.try_push(3));
    EXPECT_EQ(q.size(), 2u);
}

TEST(BoundedQueue, PushForTimesOutWhenFull) {
    BoundedQueue<int> q(1);
    ASSERT_TRUE(q.push(1));
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_FALSE(q.push_for(2, 30ms));
    EXPECT_GE(std::chrono::steady_clock::now() - t0, 25ms);
}

TEST(BoundedQueue, PopForTimesOutWhenEmpty) {
    BoundedQueue<int> q(1);
    EXPECT_FALSE(q.pop_for(10ms).has_value());
}

TEST(BoundedQueue, CloseDrainsRemainingItemsThenReturnsNullopt) {
    BoundedQueue<int> q(4);
    q.push(1);
    q.push(2);
    q.close();
    EXPECT_FALSE(q.push(3));
    EXPECT_EQ(q.pop().value(), 1);
    EXPECT_EQ(q.pop().value(), 2);
    EXPECT_FALSE(q.pop().has_value());
}

TEST(BoundedQueue, CloseWakesBlockedConsumer) {
    BoundedQueue<int> q(1);
    std::atomic<bool> woke{false};
    std::thread consumer([&] {
        EXPECT_FALSE(q.pop().has_value());
        woke = true;
    });
    std::this_thread::sleep_for(20ms);
    q.close();
    consumer.join();
    EXPECT_TRUE(woke);
}

TEST(BoundedQueue, CloseWakesBlockedProducer) {
    BoundedQueue<int> q(1);
    q.push(0);
    std::thread producer([&] { EXPECT_FALSE(q.push(1)); });
    std::this_thread::sleep_for(20ms);
    q.close();
    producer.join();
}

// Many producers and consumers on a tiny queue: every item arrives exactly once.
// Run under ThreadSanitizer in CI to catch data races.
TEST(BoundedQueue, MultiProducerMultiConsumerStress) {
    constexpr int kProducers = 4, kConsumers = 4, kPerProducer = 20000;
    BoundedQueue<int> q(16);
    std::atomic<long long> sum{0};
    std::atomic<int> count{0};

    std::vector<std::thread> consumers;
    for (int c = 0; c < kConsumers; ++c) {
        consumers.emplace_back([&] {
            while (auto v = q.pop()) {
                sum += *v;
                ++count;
            }
        });
    }
    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&, p] {
            for (int i = 0; i < kPerProducer; ++i) ASSERT_TRUE(q.push(p * kPerProducer + i));
        });
    }
    for (auto& t : producers) t.join();
    q.close();
    for (auto& t : consumers) t.join();

    const long long n = static_cast<long long>(kProducers) * kPerProducer;
    EXPECT_EQ(count.load(), n);
    EXPECT_EQ(sum.load(), n * (n - 1) / 2);
}
