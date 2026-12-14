#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <stdexcept>
#include <thread>

#include "msp/decoder.hpp"
#include "msp/pipeline.hpp"

using namespace std::chrono_literals;

namespace {

msp::RawMessage message(const std::string& device, std::uint64_t first_seq, std::size_t n) {
    msp::Batch b;
    b.device_id = device;
    b.session_id = "s";
    b.sample_rate_hz = 10;
    for (std::size_t i = 0; i < n; ++i) {
        const auto seq = first_seq + i;
        b.samples.push_back({seq, static_cast<std::int64_t>(seq) * 100000, 0, 0, 1, 0, 0, 0});
    }
    return {"imu/" + device, msp::encode_batch(b), 0};
}

msp::PipelineConfig config(std::size_t workers) {
    msp::PipelineConfig c;
    c.workers = workers;
    c.window = {10, 10};
    c.db_batch_rows = 7;
    c.flush_interval = 20ms;
    return c;
}

// Fails the first N writes, then delegates to a MemoryStorage.
class FlakyStorage : public msp::Storage {
public:
    explicit FlakyStorage(int failures) : failures_(failures) {}
    void write_batch(const std::vector<msp::FeatureRow>& rows) override {
        if (failures_-- > 0) throw std::runtime_error("db down");
        inner.write_batch(rows);
    }
    std::string name() const override { return "flaky"; }
    msp::MemoryStorage inner;

private:
    int failures_;
};

}  // namespace

// 16 devices x 100 samples through 4 workers, submitted from 2 threads:
// every window is produced once and each device's windows stay in time order.
TEST(Pipeline, ProcessesAllDevicesInParallelAndKeepsPerDeviceOrder) {
    msp::MemoryStorage store;
    msp::Pipeline p(config(4), store);
    p.start();

    auto produce = [&](int first_device) {
        for (std::uint64_t seq = 0; seq < 100; seq += 5) {
            for (int d = first_device; d < first_device + 8; ++d) {
                ASSERT_TRUE(p.submit(message("dev" + std::to_string(d), seq, 5)));
            }
        }
    };
    std::thread t1(produce, 0), t2(produce, 8);
    t1.join();
    t2.join();
    p.stop();

    const auto m = p.metrics();
    EXPECT_EQ(m.received, 16u * 20u);
    EXPECT_EQ(m.batches_ok, 16u * 20u);
    EXPECT_EQ(m.samples, 1600u);
    EXPECT_EQ(m.windows, 160u);
    EXPECT_EQ(m.rows_written, 160u);

    std::map<std::string, std::vector<std::int64_t>> starts;
    for (const auto& r : store.rows()) starts[r.device_id].push_back(r.window_start_us);
    ASSERT_EQ(starts.size(), 16u);
    for (const auto& [dev, v] : starts) {
        EXPECT_EQ(v.size(), 10u) << dev;
        EXPECT_TRUE(std::is_sorted(v.begin(), v.end())) << dev;
    }
}

TEST(Pipeline, CountsDecodeErrorsAndInvalidBatches) {
    msp::MemoryStorage store;
    msp::Pipeline p(config(2), store);
    p.start();
    p.submit({"imu/x", std::string(8, '\xff'), 0});            // not protobuf
    p.submit(message("dev1", 0, 3));                           // ok
    auto wrong = message("dev1", 3, 3);
    wrong.topic = "imu/someone-else";                          // payload/topic mismatch
    p.submit(wrong);
    p.stop();
    const auto m = p.metrics();
    EXPECT_EQ(m.decode_errors, 1u);
    EXPECT_EQ(m.invalid, 1u);
    EXPECT_EQ(m.invalid_by_reason[static_cast<std::size_t>(msp::BatchError::DeviceTopicMismatch)],
              1u);
    EXPECT_EQ(m.batches_ok, 1u);
}

TEST(Pipeline, RetriesFailedWritesWithoutLosingRows) {
    FlakyStorage store(2);
    auto cfg = config(1);
    cfg.retry_backoff = 1ms;
    msp::Pipeline p(cfg, store);
    p.start();
    p.submit(message("dev1", 0, 30));
    p.stop();
    const auto m = p.metrics();
    EXPECT_EQ(m.write_retries, 2u);
    EXPECT_EQ(m.rows_written, 3u);
    EXPECT_EQ(m.rows_failed, 0u);
    EXPECT_EQ(store.inner.rows().size(), 3u);
}

TEST(Pipeline, GivesUpAfterMaxAttemptsAndCountsLostRows) {
    FlakyStorage store(1000);
    auto cfg = config(1);
    cfg.retry_backoff = 1ms;
    cfg.max_write_attempts = 3;
    msp::Pipeline p(cfg, store);
    p.start();
    p.submit(message("dev1", 0, 10));
    p.stop();
    EXPECT_EQ(p.metrics().rows_failed, 1u);
    EXPECT_EQ(p.metrics().rows_written, 0u);
}

TEST(Pipeline, StopIsIdempotentAndSubmitAfterStopFails) {
    msp::NullStorage store;
    msp::Pipeline p(config(2), store);
    p.start();
    p.stop();
    p.stop();
    EXPECT_FALSE(p.submit(message("dev1", 0, 1)));
    EXPECT_EQ(p.metrics().dropped_full, 1u);
}

TEST(Pipeline, SameDeviceAlwaysMapsToSameShard) {
    msp::NullStorage store;
    msp::Pipeline p(config(8), store);
    EXPECT_EQ(p.shard_of("watch-1"), p.shard_of("watch-1"));
    EXPECT_LT(p.shard_of("watch-1"), 8u);
}
