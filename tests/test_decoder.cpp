#include <gtest/gtest.h>

#include "msp/decoder.hpp"

TEST(Decoder, RoundTrip) {
    msp::Batch b;
    b.device_id = "watch-7";
    b.session_id = "s42";
    b.sample_rate_hz = 50;
    b.label = 2;
    b.samples.push_back({1, 1000, 0.1F, -0.2F, 0.98F, 1.5F, -2.5F, 0.0F});
    b.samples.push_back({2, 21000, 0.2F, -0.1F, 1.01F, 0.5F, 2.5F, -1.0F});

    const auto decoded = msp::decode_batch(msp::encode_batch(b));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->device_id, "watch-7");
    EXPECT_EQ(decoded->session_id, "s42");
    EXPECT_EQ(decoded->sample_rate_hz, 50u);
    EXPECT_EQ(decoded->label, 2);
    ASSERT_EQ(decoded->samples.size(), 2u);
    EXPECT_EQ(decoded->samples[1].seq, 2u);
    EXPECT_EQ(decoded->samples[1].t_us, 21000);
    EXPECT_FLOAT_EQ(decoded->samples[1].az, 1.01F);
    EXPECT_FLOAT_EQ(decoded->samples[1].gz, -1.0F);
}

TEST(Decoder, NegativeLabelSurvivesZigZagEncoding) {
    msp::Batch b;
    b.device_id = "d";
    b.label = -1;
    EXPECT_EQ(msp::decode_batch(msp::encode_batch(b))->label, -1);
}

TEST(Decoder, RejectsGarbage) {
    // 0xFF... is an invalid varint / wire type sequence.
    EXPECT_FALSE(msp::decode_batch(std::string(16, '\xff')).has_value());
}

TEST(Decoder, DeviceFromTopic) {
    EXPECT_EQ(msp::device_from_topic("imu/watch-7"), "watch-7");
    EXPECT_EQ(msp::device_from_topic("site/a/imu/watch-7"), "watch-7");
    EXPECT_EQ(msp::device_from_topic("imu/"), "");
    EXPECT_EQ(msp::device_from_topic("imu"), "");
}
