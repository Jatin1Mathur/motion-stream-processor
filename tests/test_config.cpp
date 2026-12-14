#include <gtest/gtest.h>

#include <cstdlib>

#include "msp/config.hpp"

TEST(Config, Defaults) {
    const auto c = msp::parse_config({});
    EXPECT_EQ(c.mqtt.topic, "imu/+");
    EXPECT_EQ(c.pipeline.workers, 4u);
}

TEST(Config, CommandLineBothSyntaxes) {
    const auto c = msp::parse_config({"--workers", "8", "--window=128", "--hop", "64",
                                      "--storage", "null", "--no-init-schema"});
    EXPECT_EQ(c.pipeline.workers, 8u);
    EXPECT_EQ(c.pipeline.window.size, 128u);
    EXPECT_EQ(c.pipeline.window.hop, 64u);
    EXPECT_EQ(c.storage, "null");
    EXPECT_FALSE(c.init_schema);
}

TEST(Config, EnvironmentIsOverriddenByCommandLine) {
    setenv("MSP_BROKER_HOST", "broker.local", 1);
    setenv("MSP_WORKERS", "3", 1);
    const auto c = msp::parse_config({"--workers", "5"});
    unsetenv("MSP_BROKER_HOST");
    unsetenv("MSP_WORKERS");
    EXPECT_EQ(c.mqtt.host, "broker.local");
    EXPECT_EQ(c.pipeline.workers, 5u);
}

TEST(Config, RejectsBadValues) {
    EXPECT_THROW(msp::parse_config({"--workers", "0"}), msp::ConfigError);
    EXPECT_THROW(msp::parse_config({"--broker-port", "abc"}), msp::ConfigError);
    EXPECT_THROW(msp::parse_config({"--nope", "1"}), msp::ConfigError);
    EXPECT_THROW(msp::parse_config({"--workers"}), msp::ConfigError);
    EXPECT_THROW(msp::parse_config({"--window", "10", "--hop", "20"}), msp::ConfigError);
}
