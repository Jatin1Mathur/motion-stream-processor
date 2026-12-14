#include "msp/pipeline.hpp"

#include <functional>

#include "msp/decoder.hpp"
#include "msp/log.hpp"

namespace msp {

namespace {
using Clock = std::chrono::steady_clock;

// Relaxed ordering is enough for statistics: each counter is independent and
// only needs to be eventually visible to the metrics reader.
void add(std::atomic<std::uint64_t>& c, std::uint64_t v = 1) {
    c.fetch_add(v, std::memory_order_relaxed);
}
std::uint64_t load(const std::atomic<std::uint64_t>& c) {
    return c.load(std::memory_order_relaxed);
}
}  // namespace

Pipeline::Pipeline(PipelineConfig cfg, Storage& storage)
    : cfg_(std::move(cfg)), storage_(storage), output_(cfg_.output_capacity) {
    if (cfg_.workers == 0) cfg_.workers = 1;
    shards_.reserve(cfg_.workers);
    for (std::size_t i = 0; i < cfg_.workers; ++i) {
        shards_.push_back(std::make_unique<BoundedQueue<RawMessage>>(cfg_.shard_capacity));
    }
}

Pipeline::~Pipeline() { stop(); }

void Pipeline::start() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    if (started_) return;
    started_ = true;
    writer_ = std::thread(&Pipeline::writer_loop, this);
    workers_.reserve(cfg_.workers);
    for (std::size_t i = 0; i < cfg_.workers; ++i) {
        workers_.emplace_back(&Pipeline::worker_loop, this, i);
    }
}

std::size_t Pipeline::shard_of(const std::string& device_id) const {
    return std::hash<std::string>{}(device_id) % shards_.size();
}

bool Pipeline::submit(RawMessage msg) {
    add(c_.received);
    const std::string device = device_from_topic(msg.topic);
    auto& shard = *shards_[shard_of(device)];
    if (shard.push_for(std::move(msg), cfg_.submit_timeout)) return true;
    add(c_.dropped_full);
    return false;
}

void Pipeline::worker_loop(std::size_t index) {
    Windower windower(cfg_.window, FeatureExtractor(cfg_.features));
    WindowerStats last{};
    std::vector<FeatureRow> rows;
    auto& queue = *shards_[index];

    while (auto msg = queue.pop()) {
        auto batch = decode_batch(msg->payload);
        if (!batch) {
            add(c_.decode_errors);
            continue;
        }
        const BatchError err = validate(*batch, device_from_topic(msg->topic), cfg_.limits);
        if (err != BatchError::Ok) {
            add(c_.invalid);
            add(c_.invalid_by_reason[static_cast<std::size_t>(err)]);
            continue;
        }
        add(c_.batches_ok);

        rows.clear();
        windower.add(*batch, rows);

        // Publish this worker's windower counters as deltas.
        const WindowerStats& now = windower.stats();
        add(c_.samples, now.samples - last.samples);
        add(c_.duplicates, now.duplicates - last.duplicates);
        add(c_.gaps, now.gaps - last.gaps);
        add(c_.lost_samples, now.lost_samples - last.lost_samples);
        add(c_.windows, now.windows - last.windows);
        last = now;

        for (auto& row : rows) {
            if (!output_.push(std::move(row))) return;  // output closed: shutting down
        }
    }
}

void Pipeline::flush(std::vector<FeatureRow>& buffer) {
    if (buffer.empty()) return;
    auto backoff = cfg_.retry_backoff;
    for (int attempt = 1; attempt <= cfg_.max_write_attempts; ++attempt) {
        try {
            storage_.write_batch(buffer);
            add(c_.rows_written, buffer.size());
            buffer.clear();
            return;
        } catch (const std::exception& e) {
            if (attempt == cfg_.max_write_attempts) break;
            add(c_.write_retries);
            log::warn("storage write failed (attempt ", attempt, "/", cfg_.max_write_attempts,
                      "): ", e.what(), " - retrying in ", backoff.count(), " ms");
            std::this_thread::sleep_for(backoff);
            backoff = std::min(backoff * 2, std::chrono::milliseconds(5000));
        }
    }
    log::error("dropping ", buffer.size(), " rows after ", cfg_.max_write_attempts,
               " failed write attempts");
    add(c_.rows_failed, buffer.size());
    buffer.clear();
}

void Pipeline::writer_loop() {
    std::vector<FeatureRow> buffer;
    buffer.reserve(cfg_.db_batch_rows);
    auto last_flush = Clock::now();

    for (;;) {
        auto row = output_.pop_for(cfg_.flush_interval);
        if (row) buffer.push_back(std::move(*row));
        const bool due = Clock::now() - last_flush >= cfg_.flush_interval;
        if (buffer.size() >= cfg_.db_batch_rows || (due && !buffer.empty())) {
            flush(buffer);
            last_flush = Clock::now();
        }
        if (!row && output_.closed() && output_.size() == 0) break;
    }
    flush(buffer);
}

void Pipeline::stop() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    if (stopped_) return;
    stopped_ = true;
    if (!started_) return;
    for (auto& s : shards_) s->close();      // 1. no new messages; workers drain
    for (auto& t : workers_) t.join();       // 2. all windows computed
    output_.close();                         // 3. writer drains and flushes
    writer_.join();
}

MetricsSnapshot Pipeline::metrics() const {
    MetricsSnapshot m;
    m.received = load(c_.received);
    m.dropped_full = load(c_.dropped_full);
    m.decode_errors = load(c_.decode_errors);
    m.invalid = load(c_.invalid);
    m.batches_ok = load(c_.batches_ok);
    m.samples = load(c_.samples);
    m.duplicates = load(c_.duplicates);
    m.gaps = load(c_.gaps);
    m.lost_samples = load(c_.lost_samples);
    m.windows = load(c_.windows);
    m.rows_written = load(c_.rows_written);
    m.rows_failed = load(c_.rows_failed);
    m.write_retries = load(c_.write_retries);
    for (std::size_t i = 0; i < m.invalid_by_reason.size(); ++i) {
        m.invalid_by_reason[i] = load(c_.invalid_by_reason[i]);
    }
    return m;
}

}  // namespace msp
