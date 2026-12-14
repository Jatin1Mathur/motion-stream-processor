/// @file validator.hpp
/// @brief Checks decoded batches before they reach feature extraction.
#pragma once

#include <string>

#include "msp/types.hpp"

namespace msp {

/// @brief Physical limits used to reject corrupt readings.
struct ValidationLimits {
    float max_abs_acc = 160.0F;   ///< 16 g in m/s^2 covers typical IMU ranges
    float max_abs_gyro = 2000.0F; ///< deg/s, also covers rad/s
    std::uint32_t max_samples_per_batch = 10000;  ///< protects against oversized payloads
};

/// @brief Why a batch was rejected (Ok = accepted).
enum class BatchError {
    Ok,
    MissingDevice,
    DeviceTopicMismatch,
    MissingSession,
    BadSampleRate,
    Empty,
    TooManySamples,
    NonFinite,
    OutOfRange,
    NonMonotonicTime,
};

/// @brief Human-readable name of a BatchError.
const char* to_string(BatchError e);

/// @brief Stateless batch validation.
///
/// A batch is rejected as a whole: a partially valid batch usually means a
/// corrupted payload, and accepting part of it would hide the problem.
/// Sequence gaps and duplicates are *not* checked here, because that needs
/// per-device state; the Windower handles them.
BatchError validate(const Batch& batch, const std::string& topic_device,
                    const ValidationLimits& limits = {});

}  // namespace msp
