/// @file types.hpp
/// @brief Plain data types shared by all pipeline stages.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace msp {

/// @brief One 6-axis IMU reading after decoding.
struct Sample {
    std::uint64_t seq = 0;  ///< per-device sequence number
    std::int64_t t_us = 0;  ///< device timestamp [us]
    float ax = 0;  ///< acceleration x
    float ay = 0;  ///< acceleration y
    float az = 0;  ///< acceleration z
    float gx = 0;  ///< angular rate x
    float gy = 0;  ///< angular rate y
    float gz = 0;  ///< angular rate z
};

/// @brief A decoded MQTT message: one batch of samples from one device.
struct Batch {
    std::string device_id;              ///< sender, must match the MQTT topic
    std::string session_id;             ///< recording session; windows never span two
    std::uint32_t sample_rate_hz = 0;   ///< samples per second
    int label = -1;                     ///< ground truth for replayed data, -1 = unknown
    std::vector<Sample> samples;        ///< samples in time order
};

/// @brief A raw MQTT message as it leaves the network thread.
///
/// Decoding is deliberately *not* done on the network thread: the payload is
/// handed to a worker, so Protobuf parsing runs in parallel.
struct RawMessage {
    std::string topic;    ///< e.g. "imu/watch-7"
    std::string payload;  ///< serialized msp.v1.ImuBatch
    std::int64_t received_us = 0;  ///< steady-clock receive time, for latency
};

/// @brief Motion features computed from one window of samples.
struct Features {
    float acc_mag_mean = 0;  ///< mean of |a|
    float acc_mag_std = 0;  ///< standard deviation of |a|
    float acc_mag_min = 0;  ///< minimum of |a|
    float acc_mag_max = 0;  ///< maximum of |a|
    float ax_mean = 0;  ///< mean acceleration, x
    float ay_mean = 0;  ///< mean acceleration, y
    float az_mean = 0;  ///< mean acceleration, z
    float ax_std = 0;  ///< std of acceleration, x
    float ay_std = 0;  ///< std of acceleration, y
    float az_std = 0;  ///< std of acceleration, z
    float gyro_mag_mean = 0;  ///< mean of |w|
    float gyro_mag_std = 0;  ///< standard deviation of |w|
    /// signal magnitude area: mean(|ax-mean|+|ay-mean|+|az-mean|), an activity-level measure
    float sma = 0;
    /// mean absolute change of |a| per second (jerk proxy)
    float jerk = 0;
    /// dominant frequency of the detrended |a| signal [Hz]
    float dominant_freq_hz = 0;
    /// steps detected in the window (peak detection on smoothed |a|)
    std::uint32_t steps = 0;
    /// steps per minute
    float cadence_spm = 0;
    // Tilt from the mean acceleration vector; meaningful when gravity is in the signal.
    float pitch_deg = 0;  ///< pitch from the gravity direction [deg]
    float roll_deg = 0;   ///< roll from the gravity direction [deg]
};

/// @brief One output row: a window's identity plus its features.
struct FeatureRow {
    std::string device_id;             ///< device that produced the window
    std::string session_id;            ///< session of the window
    std::int64_t window_start_us = 0;  ///< device time of the first sample
    std::int64_t window_end_us = 0;    ///< device time of the last sample
    std::uint32_t n_samples = 0;       ///< samples in the window
    int label = -1;                    ///< ground truth, -1 = unknown
    Features f;                        ///< computed features
};

}  // namespace msp
