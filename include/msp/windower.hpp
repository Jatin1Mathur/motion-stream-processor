/// @file windower.hpp
/// @brief Per-device sliding windows with sequence-gap and duplicate handling.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "msp/feature_extractor.hpp"
#include "msp/types.hpp"

namespace msp {

/// @brief Window length and hop, in samples.
struct WindowConfig {
    std::size_t size = 50;  ///< samples per window (5 s at 10 Hz)
    std::size_t hop = 25;   ///< step between window starts (50 % overlap)
};

/// @brief Counters reported by a Windower.
struct WindowerStats {
    std::uint64_t samples = 0;         ///< samples accepted into windows
    std::uint64_t duplicates = 0;      ///< samples with seq <= last seq (dropped)
    std::uint64_t gaps = 0;            ///< number of sequence gaps
    std::uint64_t lost_samples = 0;    ///< samples missing inside those gaps
    std::uint64_t session_resets = 0;  ///< partial windows discarded at a session change
    std::uint64_t windows = 0;         ///< feature rows emitted
};

/// @brief Turns a stream of batches into feature rows, one sliding window at a time.
///
/// Not thread-safe by design: the pipeline routes every device to exactly one
/// worker (hash of the device id), so each Windower is only ever used by one
/// thread. That removes all locking from the hot path *and* keeps the samples
/// of one device in order.
///
/// Rules:
/// - A window never spans a session change or a sequence gap: the buffer is
///   cleared, because features over a discontinuity are meaningless.
/// - Samples with seq <= the last seen seq are duplicates (e.g. an MQTT QoS 1
///   redelivery) and are dropped.
class Windower {
public:
    /// @brief hop is clamped to [1, size]; size to at least 2.
    Windower(WindowConfig wc, FeatureExtractor fx);

    /// @brief Adds a validated batch; appends any completed windows to @p out.
    void add(const Batch& batch, std::vector<FeatureRow>& out);

    /// @brief Counters since construction.
    const WindowerStats& stats() const { return stats_; }
    /// @brief Devices seen so far.
    std::size_t device_count() const { return devices_.size(); }

private:
    struct DeviceState {
        std::string session_id;
        int label = -1;
        std::uint32_t rate_hz = 0;
        bool has_last = false;
        std::uint64_t last_seq = 0;
        std::vector<Sample> buffer;
    };

    void emit(const std::string& device, DeviceState& st, std::vector<FeatureRow>& out);

    WindowConfig wc_;
    FeatureExtractor fx_;
    std::unordered_map<std::string, DeviceState> devices_;
    WindowerStats stats_;
};

}  // namespace msp
