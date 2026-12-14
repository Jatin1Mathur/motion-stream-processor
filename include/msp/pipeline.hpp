/// @file pipeline.hpp
/// @brief The processing pipeline: sharded worker pool + batching database writer.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "msp/bounded_queue.hpp"
#include "msp/storage.hpp"
#include "msp/types.hpp"
#include "msp/validator.hpp"
#include "msp/windower.hpp"

namespace msp {

/// @brief Pipeline tuning.
struct PipelineConfig {
    std::size_t workers = 4;              ///< worker threads (shards)
    std::size_t shard_capacity = 4096;    ///< messages queued per worker
    std::size_t output_capacity = 16384;  ///< feature rows queued for the writer
    std::size_t db_batch_rows = 500;      ///< flush when this many rows are buffered
    std::chrono::milliseconds flush_interval{250};      ///< ...or after this long
    std::chrono::milliseconds submit_timeout{200};      ///< wait for a full shard before dropping
    int max_write_attempts = 6;           ///< attempts per batch before it is dropped
    std::chrono::milliseconds retry_backoff{100};       ///< first retry delay, doubled each time
    WindowConfig window;       ///< window length and hop
    FeatureConfig features;    ///< feature-extraction tuning
    ValidationLimits limits;   ///< physical limits for validation
};

/// @brief Snapshot of the pipeline counters.
struct MetricsSnapshot {
    std::uint64_t received = 0;        ///< messages submitted
    std::uint64_t dropped_full = 0;    ///< messages dropped: shard queue stayed full
    std::uint64_t decode_errors = 0;   ///< payload was not a valid ImuBatch
    std::uint64_t invalid = 0;         ///< decoded but rejected by validate()
    std::uint64_t batches_ok = 0;      ///< accepted batches
    std::uint64_t samples = 0;         ///< samples accepted into windows
    std::uint64_t duplicates = 0;      ///< duplicate samples dropped
    std::uint64_t gaps = 0;            ///< sequence gaps seen
    std::uint64_t lost_samples = 0;    ///< samples missing in gaps
    std::uint64_t windows = 0;         ///< feature rows produced
    std::uint64_t rows_written = 0;    ///< rows confirmed by the storage
    std::uint64_t rows_failed = 0;     ///< rows dropped after all write attempts failed
    std::uint64_t write_retries = 0;   ///< failed write attempts that were retried
    std::array<std::uint64_t, 10> invalid_by_reason{};  ///< indexed by BatchError
};

/// @brief Multi-threaded processing pipeline.
///
/// ```
///  submit() --hash(device)--> shard queue[i] --> worker i --(rows)--> output queue --> writer --> Storage
///   (MQTT thread)             (bounded)          decode, validate,     (bounded)       batches
///                                                window, features                      + retries
/// ```
///
/// - **Sharding** by device id: one device always goes to the same worker, so its
///   samples stay in order and its window state needs no lock. Different devices
///   are processed in parallel.
/// - **Backpressure**: all queues are bounded. If the database is slow, the output
///   queue fills, workers block, shard queues fill, and submit() waits up to
///   submit_timeout before dropping (counted in dropped_full).
/// - **Shutdown** (stop()): close shard queues -> workers drain and exit ->
///   close output queue -> writer flushes the last batch -> join. No accepted
///   message is lost on a clean shutdown.
class Pipeline {
public:
    /// @brief Creates queues; no thread runs before start(). @p storage must outlive the pipeline.
    Pipeline(PipelineConfig cfg, Storage& storage);
    ~Pipeline();

    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;

    /// @brief Starts worker and writer threads.
    void start();

    /// @brief Hands one raw MQTT message to the worker that owns its device.
    /// Thread-safe. @return false if dropped (queue full past timeout, or stopped).
    bool submit(RawMessage msg);

    /// @brief Drains all queues, flushes the storage and joins all threads. Idempotent.
    void stop();

    /// @brief Current counters (safe to call from any thread at any time).
    MetricsSnapshot metrics() const;
    /// @brief The configuration in use.
    const PipelineConfig& config() const { return cfg_; }

    /// @brief Shard index for a device id (stable for the lifetime of the process).
    std::size_t shard_of(const std::string& device_id) const;

private:
    void worker_loop(std::size_t index);
    void writer_loop();
    void flush(std::vector<FeatureRow>& buffer);

    PipelineConfig cfg_;
    Storage& storage_;
    std::vector<std::unique_ptr<BoundedQueue<RawMessage>>> shards_;
    BoundedQueue<FeatureRow> output_;
    std::vector<std::thread> workers_;
    std::thread writer_;
    std::mutex lifecycle_mutex_;
    bool started_ = false;
    bool stopped_ = false;

    struct Counters {
        std::atomic<std::uint64_t> received{0}, dropped_full{0}, decode_errors{0}, invalid{0},
            batches_ok{0}, samples{0}, duplicates{0}, gaps{0}, lost_samples{0}, windows{0},
            rows_written{0}, rows_failed{0}, write_retries{0};
        std::array<std::atomic<std::uint64_t>, 10> invalid_by_reason{};
    };
    Counters c_;
};

}  // namespace msp
