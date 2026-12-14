#include "msp/feature_extractor.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace msp {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRadToDeg = 180.0 / kPi;

struct Stats {
    double mean = 0, stddev = 0, min = 0, max = 0;
};

// Two-pass mean / standard deviation (population). Two passes are more
// accurate than the sum-of-squares shortcut when the mean is large (gravity).
Stats stats(const std::vector<double>& x) {
    Stats s;
    if (x.empty()) return s;
    s.mean = std::accumulate(x.begin(), x.end(), 0.0) / static_cast<double>(x.size());
    double ss = 0;
    for (double v : x) ss += (v - s.mean) * (v - s.mean);
    s.stddev = std::sqrt(ss / static_cast<double>(x.size()));
    const auto [mn, mx] = std::minmax_element(x.begin(), x.end());
    s.min = *mn;
    s.max = *mx;
    return s;
}

float f(double v) { return static_cast<float>(v); }

}  // namespace

std::vector<double> FeatureExtractor::moving_average(const std::vector<double>& x,
                                                     std::size_t width) {
    if (width <= 1 || x.size() < 3) return x;
    if (width % 2 == 0) ++width;
    const std::size_t half = width / 2;
    std::vector<double> out(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) {
        const std::size_t lo = i >= half ? i - half : 0;
        const std::size_t hi = std::min(x.size() - 1, i + half);
        double sum = 0;
        for (std::size_t j = lo; j <= hi; ++j) sum += x[j];
        out[i] = sum / static_cast<double>(hi - lo + 1);
    }
    return out;
}

std::uint32_t FeatureExtractor::count_steps(const std::vector<double>& d,
                                            double fs) const {
    if (d.size() < 3 || fs <= 0) return 0;
    const auto min_gap = static_cast<std::size_t>(
        std::max(1.0, std::round(static_cast<double>(cfg_.step_min_interval_s) * fs)));
    std::uint32_t steps = 0;
    bool have_last = false;
    std::size_t last = 0;
    for (std::size_t i = 1; i + 1 < d.size(); ++i) {
        const bool is_peak = d[i] > d[i - 1] && d[i] >= d[i + 1];
        if (!is_peak || d[i] < static_cast<double>(cfg_.step_min_amplitude)) continue;
        if (have_last && i - last < min_gap) continue;
        ++steps;
        last = i;
        have_last = true;
    }
    return steps;
}

double FeatureExtractor::dominant_frequency(const std::vector<double>& d, double fs) {
    const std::size_t n = d.size();
    if (n < 4 || fs <= 0) return 0.0;
    double best_power = 0;
    std::size_t best_k = 0;
    for (std::size_t k = 1; k <= n / 2; ++k) {
        double re = 0, im = 0;
        for (std::size_t t = 0; t < n; ++t) {
            const double angle = 2.0 * kPi * static_cast<double>(k * t) / static_cast<double>(n);
            re += d[t] * std::cos(angle);
            im -= d[t] * std::sin(angle);
        }
        const double power = re * re + im * im;
        if (power > best_power) {
            best_power = power;
            best_k = k;
        }
    }
    if (best_power < 1e-12) return 0.0;
    return static_cast<double>(best_k) * fs / static_cast<double>(n);
}

Features FeatureExtractor::compute(const std::vector<Sample>& w, double fs) const {
    Features out;
    const std::size_t n = w.size();
    if (n < 2 || fs <= 0) return out;

    std::vector<double> acc_mag(n), gyro_mag(n), ax(n), ay(n), az(n);
    for (std::size_t i = 0; i < n; ++i) {
        const Sample& s = w[i];
        ax[i] = s.ax;
        ay[i] = s.ay;
        az[i] = s.az;
        acc_mag[i] = std::sqrt(ax[i] * ax[i] + ay[i] * ay[i] + az[i] * az[i]);
        gyro_mag[i] = std::sqrt(static_cast<double>(s.gx) * s.gx +
                                static_cast<double>(s.gy) * s.gy +
                                static_cast<double>(s.gz) * s.gz);
    }

    const Stats am = stats(acc_mag);
    const Stats sx = stats(ax), sy = stats(ay), sz = stats(az);
    const Stats gm = stats(gyro_mag);

    out.acc_mag_mean = f(am.mean);
    out.acc_mag_std = f(am.stddev);
    out.acc_mag_min = f(am.min);
    out.acc_mag_max = f(am.max);
    out.ax_mean = f(sx.mean);
    out.ay_mean = f(sy.mean);
    out.az_mean = f(sz.mean);
    out.ax_std = f(sx.stddev);
    out.ay_std = f(sy.stddev);
    out.az_std = f(sz.stddev);
    out.gyro_mag_mean = f(gm.mean);
    out.gyro_mag_std = f(gm.stddev);

    // Activity level: signal magnitude area of the dynamic (gravity-free) part.
    double sma = 0;
    for (std::size_t i = 0; i < n; ++i) {
        sma += std::fabs(ax[i] - sx.mean) + std::fabs(ay[i] - sy.mean) + std::fabs(az[i] - sz.mean);
    }
    out.sma = f(sma / static_cast<double>(n));

    double jerk = 0;
    for (std::size_t i = 1; i < n; ++i) jerk += std::fabs(acc_mag[i] - acc_mag[i - 1]);
    out.jerk = f(jerk / static_cast<double>(n - 1) * fs);

    // Orientation from the mean acceleration vector (gravity direction).
    out.roll_deg = f(std::atan2(sy.mean, sz.mean) * kRadToDeg);
    out.pitch_deg = f(std::atan2(-sx.mean, std::sqrt(sy.mean * sy.mean + sz.mean * sz.mean)) *
                      kRadToDeg);

    // Gait: detrend |a|, smooth, then frequency analysis and peak-based step count.
    std::vector<double> detrended(n);
    for (std::size_t i = 0; i < n; ++i) detrended[i] = acc_mag[i] - am.mean;
    const auto width = static_cast<std::size_t>(
        std::max(1.0, std::round(static_cast<double>(cfg_.smooth_window_s) * fs)));
    const std::vector<double> smooth = moving_average(detrended, width);

    out.dominant_freq_hz = f(dominant_frequency(detrended, fs));
    out.steps = count_steps(smooth, fs);
    const double duration_s = static_cast<double>(n) / fs;
    out.cadence_spm = f(static_cast<double>(out.steps) / duration_s * 60.0);
    return out;
}

}  // namespace msp
