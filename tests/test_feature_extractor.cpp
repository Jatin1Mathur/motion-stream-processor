#include <gtest/gtest.h>

#include <cmath>

#include "msp/feature_extractor.hpp"

namespace {
constexpr double kPi = 3.14159265358979323846;

// Builds a window from functions of time t [s].
template <typename F>
std::vector<msp::Sample> make(double fs, double seconds, F accel) {
    std::vector<msp::Sample> w;
    const int n = static_cast<int>(fs * seconds);
    for (int i = 0; i < n; ++i) {
        const double t = i / fs;
        msp::Sample s;
        s.seq = static_cast<std::uint64_t>(i);
        s.t_us = static_cast<std::int64_t>(t * 1e6);
        accel(t, s);
        w.push_back(s);
    }
    return w;
}
}  // namespace

TEST(FeatureExtractor, DeviceAtRest) {
    const auto w = make(50, 4, [](double, msp::Sample& s) { s.az = 1.0F; });
    const auto f = msp::FeatureExtractor().compute(w, 50);
    EXPECT_NEAR(f.acc_mag_mean, 1.0, 1e-6);
    EXPECT_NEAR(f.acc_mag_std, 0.0, 1e-6);
    EXPECT_NEAR(f.sma, 0.0, 1e-6);
    EXPECT_NEAR(f.pitch_deg, 0.0, 1e-4);
    EXPECT_NEAR(f.roll_deg, 0.0, 1e-4);
    EXPECT_EQ(f.steps, 0u);
    EXPECT_FLOAT_EQ(f.dominant_freq_hz, 0.0F);
}

TEST(FeatureExtractor, RollFromGravityDirection) {
    const double roll = 30 * kPi / 180;
    const auto w = make(50, 2, [&](double, msp::Sample& s) {
        s.ay = static_cast<float>(std::sin(roll));
        s.az = static_cast<float>(std::cos(roll));
    });
    const auto f = msp::FeatureExtractor().compute(w, 50);
    EXPECT_NEAR(f.roll_deg, 30.0, 1e-3);
    EXPECT_NEAR(f.pitch_deg, 0.0, 1e-3);
}

TEST(FeatureExtractor, PitchFromGravityDirection) {
    const double pitch = 20 * kPi / 180;
    const auto w = make(50, 2, [&](double, msp::Sample& s) {
        s.ax = static_cast<float>(-std::sin(pitch));
        s.az = static_cast<float>(std::cos(pitch));
    });
    EXPECT_NEAR(msp::FeatureExtractor().compute(w, 50).pitch_deg, 20.0, 1e-3);
}

// Walking: |a| oscillates once per step. 2 steps/s for 10 s -> 20 steps, 120 steps/min.
TEST(FeatureExtractor, WalkingCadenceAndDominantFrequency) {
    const auto w = make(50, 10, [](double t, msp::Sample& s) {
        s.az = static_cast<float>(1.0 + 0.3 * std::sin(2 * kPi * 2.0 * t));
    });
    const auto f = msp::FeatureExtractor().compute(w, 50);
    EXPECT_NEAR(f.dominant_freq_hz, 2.0, 0.11);
    EXPECT_NEAR(static_cast<double>(f.steps), 20.0, 1.0);
    EXPECT_NEAR(f.cadence_spm, 120.0, 6.0);
    EXPECT_GT(f.sma, 0.1);
}

TEST(FeatureExtractor, SmallVibrationIsNotAStep) {
    const auto w = make(50, 10, [](double t, msp::Sample& s) {
        s.az = static_cast<float>(1.0 + 0.04 * std::sin(2 * kPi * 2.0 * t));
    });
    EXPECT_EQ(msp::FeatureExtractor().compute(w, 50).steps, 0u);
}

TEST(FeatureExtractor, MinimumStepIntervalLimitsCadence) {
    // 5 Hz shaking would be 300 "steps"/min; the 0.25 s refractory period caps it.
    const auto w = make(100, 10, [](double t, msp::Sample& s) {
        s.az = static_cast<float>(1.0 + 0.5 * std::sin(2 * kPi * 5.0 * t));
    });
    const auto f = msp::FeatureExtractor().compute(w, 100);
    EXPECT_LE(f.cadence_spm, 240.0F);
    EXPECT_NEAR(f.dominant_freq_hz, 5.0, 0.11);
}

TEST(FeatureExtractor, GyroMagnitude) {
    const auto w = make(10, 2, [](double, msp::Sample& s) {
        s.gx = 3.0F;
        s.gy = 4.0F;
    });
    EXPECT_NEAR(msp::FeatureExtractor().compute(w, 10).gyro_mag_mean, 5.0, 1e-5);
}

TEST(FeatureExtractor, MovingAverageKeepsConstantSignal) {
    const std::vector<double> x(20, 3.5);
    for (double v : msp::FeatureExtractor::moving_average(x, 5)) EXPECT_DOUBLE_EQ(v, 3.5);
}

TEST(FeatureExtractor, TooShortWindowGivesZeros) {
    const auto f = msp::FeatureExtractor().compute({msp::Sample{}}, 50);
    EXPECT_EQ(f.steps, 0u);
    EXPECT_FLOAT_EQ(f.acc_mag_mean, 0.0F);
}
