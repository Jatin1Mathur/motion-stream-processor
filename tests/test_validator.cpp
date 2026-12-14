#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "msp/validator.hpp"

using msp::BatchError;

namespace {
msp::Batch good() {
    msp::Batch b;
    b.device_id = "d1";
    b.session_id = "s1";
    b.sample_rate_hz = 10;
    for (std::uint64_t i = 0; i < 3; ++i) {
        b.samples.push_back({i, static_cast<std::int64_t>(i) * 100000, 0, 0, 1, 0, 0, 0});
    }
    return b;
}
}  // namespace

TEST(Validator, AcceptsGoodBatch) { EXPECT_EQ(msp::validate(good(), "d1"), BatchError::Ok); }

TEST(Validator, RejectsTopicMismatch) {
    EXPECT_EQ(msp::validate(good(), "other"), BatchError::DeviceTopicMismatch);
}

TEST(Validator, RejectsMissingFields) {
    auto b = good();
    b.device_id.clear();
    EXPECT_EQ(msp::validate(b, ""), BatchError::MissingDevice);
    b = good();
    b.session_id.clear();
    EXPECT_EQ(msp::validate(b, "d1"), BatchError::MissingSession);
    b = good();
    b.sample_rate_hz = 0;
    EXPECT_EQ(msp::validate(b, "d1"), BatchError::BadSampleRate);
    b = good();
    b.samples.clear();
    EXPECT_EQ(msp::validate(b, "d1"), BatchError::Empty);
}

TEST(Validator, RejectsNaNAndInfinity) {
    auto b = good();
    b.samples[1].gy = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(msp::validate(b, "d1"), BatchError::NonFinite);
    b = good();
    b.samples[2].ax = std::numeric_limits<float>::infinity();
    EXPECT_EQ(msp::validate(b, "d1"), BatchError::NonFinite);
}

TEST(Validator, RejectsOutOfRange) {
    auto b = good();
    b.samples[0].az = 500.0F;
    EXPECT_EQ(msp::validate(b, "d1"), BatchError::OutOfRange);
}

TEST(Validator, RejectsTimeGoingBackwardsInsideBatch) {
    auto b = good();
    b.samples[2].t_us = b.samples[1].t_us;
    EXPECT_EQ(msp::validate(b, "d1"), BatchError::NonMonotonicTime);
}

TEST(Validator, RejectsTooManySamples) {
    msp::ValidationLimits limits;
    limits.max_samples_per_batch = 2;
    EXPECT_EQ(msp::validate(good(), "d1", limits), BatchError::TooManySamples);
}
