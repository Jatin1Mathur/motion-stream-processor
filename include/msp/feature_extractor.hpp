/// @file feature_extractor.hpp
/// @brief Motion-analysis algorithms applied to one window of IMU samples.
#pragma once

#include <vector>

#include "msp/types.hpp"

namespace msp {

/// @brief Tuning parameters for feature extraction.
struct FeatureConfig {
    /// A peak must rise this far above the window mean of |a| to count as a step
    /// (device units: 0.1 g, or ~1 m/s^2 if the device sends m/s^2).
    float step_min_amplitude = 0.1F;
    /// Minimum time between two steps [s]; 0.25 s caps cadence at 240 steps/min.
    float step_min_interval_s = 0.25F;
    /// Width of the moving-average smoothing before peak detection [s].
    float smooth_window_s = 0.1F;
};

/// @brief Computes Features for one window.
///
/// All functions are pure (no shared state), so any number of worker threads
/// can call them at the same time without locking.
class FeatureExtractor {
public:
    /// @brief Creates an extractor with the given tuning.
    explicit FeatureExtractor(FeatureConfig cfg = {}) : cfg_(cfg) {}

    /// @param window samples in time order (at least 2)
    /// @param sample_rate_hz sampling rate of the window
    Features compute(const std::vector<Sample>& window, double sample_rate_hz) const;

    /// @brief Counts steps in a detrended, smoothed magnitude signal.
    ///
    /// A sample is a step if it is a local maximum, exceeds the amplitude
    /// threshold, and is at least step_min_interval_s after the previous step.
    std::uint32_t count_steps(const std::vector<double>& detrended, double sample_rate_hz) const;

    /// @brief Frequency [Hz] with the largest DFT magnitude (DC excluded).
    /// Returns 0 for a flat signal. O(N^2), fine for windows of a few hundred samples.
    static double dominant_frequency(const std::vector<double>& detrended, double sample_rate_hz);

    /// @brief Centered moving average with an odd window of @p width samples.
    static std::vector<double> moving_average(const std::vector<double>& x, std::size_t width);

    /// @brief The tuning in use.
    const FeatureConfig& config() const { return cfg_; }

private:
    FeatureConfig cfg_;
};

}  // namespace msp
