/// @file config.hpp
/// @brief Command-line / environment configuration of the processor.
#pragma once

#include <stdexcept>
#include <string>
#include <vector>

#include "msp/mqtt_subscriber.hpp"
#include "msp/pipeline.hpp"

namespace msp {

/// @brief Complete runtime configuration.
struct AppConfig {
    MqttConfig mqtt;          ///< broker connection
    PipelineConfig pipeline;  ///< threads, queues, windows
    /// "postgresql://user:pw@host/db", "csv:<path>" or "null"
    std::string storage = "csv:features.csv";
    bool init_schema = true;      ///< create table/index/view on start-up (PostgreSQL only)
    int metrics_interval_s = 10;  ///< 0 disables periodic metrics logs
    double run_seconds = 0;       ///< stop automatically after this long (0 = until a signal)
    std::string log_level = "info";  ///< debug | info | warn | error
    bool show_help = false;          ///< --help was given
};

/// @brief Thrown for invalid arguments; the message is printed with the usage text.
struct ConfigError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// @brief Parses argv. Every option can also be set via an environment variable
/// (MSP_BROKER_HOST, MSP_STORAGE, ...); the command line wins.
AppConfig parse_config(const std::vector<std::string>& args);

/// @brief The --help text.
std::string usage();

}  // namespace msp
