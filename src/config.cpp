#include "msp/config.hpp"

#include <cstdlib>
#include <functional>
#include <map>

namespace msp {

namespace {

long to_long(const std::string& name, const std::string& v, long min, long max) {
    char* end = nullptr;
    const long x = std::strtol(v.c_str(), &end, 10);
    if (v.empty() || *end != '\0' || x < min || x > max) {
        throw ConfigError(name + ": expected an integer in [" + std::to_string(min) + ", " +
                          std::to_string(max) + "], got '" + v + "'");
    }
    return x;
}

double to_double(const std::string& name, const std::string& v, double min) {
    char* end = nullptr;
    const double x = std::strtod(v.c_str(), &end);
    if (v.empty() || *end != '\0' || x < min) {
        throw ConfigError(name + ": expected a number >= " + std::to_string(min) + ", got '" +
                          v + "'");
    }
    return x;
}

struct Option {
    const char* env;
    const char* help;
    std::function<void(AppConfig&, const std::string&, const std::string&)> apply;
};

const std::map<std::string, Option>& options() {
    using std::chrono::milliseconds;
    static const std::map<std::string, Option> opts = {
        {"--broker-host", {"MSP_BROKER_HOST", "MQTT broker host [localhost]",
            [](AppConfig& c, const std::string&, const std::string& v) { c.mqtt.host = v; }}},
        {"--broker-port", {"MSP_BROKER_PORT", "MQTT broker port [1883]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.mqtt.port = static_cast<int>(to_long(n, v, 1, 65535)); }}},
        {"--topic", {"MSP_TOPIC", "topic filter [imu/+]",
            [](AppConfig& c, const std::string&, const std::string& v) { c.mqtt.topic = v; }}},
        {"--qos", {"MSP_QOS", "subscription QoS 0..2 [1]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.mqtt.qos = static_cast<int>(to_long(n, v, 0, 2)); }}},
        {"--client-id", {"MSP_CLIENT_ID", "MQTT client id [msp-processor]",
            [](AppConfig& c, const std::string&, const std::string& v) { c.mqtt.client_id = v; }}},
        {"--mqtt-user", {"MSP_MQTT_USER", "MQTT username",
            [](AppConfig& c, const std::string&, const std::string& v) { c.mqtt.username = v; }}},
        {"--mqtt-password", {"MSP_MQTT_PASSWORD", "MQTT password (prefer the env variable)",
            [](AppConfig& c, const std::string&, const std::string& v) { c.mqtt.password = v; }}},
        {"--storage", {"MSP_STORAGE", "postgresql://... | csv:<path> | null [csv:features.csv]",
            [](AppConfig& c, const std::string&, const std::string& v) { c.storage = v; }}},
        {"--no-init-schema", {nullptr, "do not create the table on start-up",
            [](AppConfig& c, const std::string&, const std::string&) { c.init_schema = false; }}},
        {"--workers", {"MSP_WORKERS", "worker threads [4]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.pipeline.workers = static_cast<std::size_t>(to_long(n, v, 1, 256)); }}},
        {"--queue-capacity", {"MSP_QUEUE_CAPACITY", "messages per worker queue [4096]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.pipeline.shard_capacity = static_cast<std::size_t>(to_long(n, v, 1, 10000000)); }}},
        {"--window", {"MSP_WINDOW", "samples per window [50]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.pipeline.window.size = static_cast<std::size_t>(to_long(n, v, 2, 100000)); }}},
        {"--hop", {"MSP_HOP", "samples between window starts [25]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.pipeline.window.hop = static_cast<std::size_t>(to_long(n, v, 1, 100000)); }}},
        {"--step-threshold", {"MSP_STEP_THRESHOLD", "min peak height for a step, device units [0.1]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.pipeline.features.step_min_amplitude = static_cast<float>(to_double(n, v, 0)); }}},
        {"--db-batch", {"MSP_DB_BATCH", "rows per database write [500]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.pipeline.db_batch_rows = static_cast<std::size_t>(to_long(n, v, 1, 1000000)); }}},
        {"--flush-ms", {"MSP_FLUSH_MS", "max time rows wait before a write [250]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.pipeline.flush_interval = milliseconds(to_long(n, v, 1, 600000)); }}},
        {"--metrics-interval", {"MSP_METRICS_INTERVAL", "seconds between metric logs, 0 = off [10]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.metrics_interval_s = static_cast<int>(to_long(n, v, 0, 86400)); }}},
        {"--run-seconds", {"MSP_RUN_SECONDS", "stop after N seconds, 0 = run until SIGINT/SIGTERM [0]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                c.run_seconds = to_double(n, v, 0); }}},
        {"--log-level", {"MSP_LOG_LEVEL", "debug | info | warn | error [info]",
            [](AppConfig& c, const std::string& n, const std::string& v) {
                if (v != "debug" && v != "info" && v != "warn" && v != "error")
                    throw ConfigError(n + ": unknown level '" + v + "'");
                c.log_level = v; }}},
    };
    return opts;
}

bool is_flag(const std::string& name) { return name == "--no-init-schema"; }

}  // namespace

std::string usage() {
    std::string s =
        "Usage: msp_processor [options]\n\n"
        "Subscribes to IMU batches (Protobuf over MQTT), computes motion features in\n"
        "parallel and stores them. Stops cleanly on SIGINT / SIGTERM.\n\nOptions:\n";
    for (const auto& [name, opt] : options()) {
        std::string left = "  " + name + (is_flag(name) ? "" : " <v>");
        left.resize(26, ' ');
        s += left + opt.help;
        if (opt.env) s += std::string("  (env ") + opt.env + ")";
        s += '\n';
    }
    s += "  --help                  show this text\n";
    return s;
}

AppConfig parse_config(const std::vector<std::string>& args) {
    AppConfig cfg;
    // 1. environment
    for (const auto& [name, opt] : options()) {
        if (!opt.env) continue;
        if (const char* v = std::getenv(opt.env)) opt.apply(cfg, opt.env, v);
    }
    // 2. command line (wins over the environment)
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string name = args[i];
        std::string value;
        if (name == "--help" || name == "-h") {
            cfg.show_help = true;
            continue;
        }
        if (const auto eq = name.find('='); eq != std::string::npos) {
            value = name.substr(eq + 1);
            name = name.substr(0, eq);
        } else if (!is_flag(name)) {
            if (i + 1 >= args.size()) throw ConfigError(name + ": missing value");
            value = args[++i];
        }
        const auto it = options().find(name);
        if (it == options().end()) throw ConfigError("unknown option '" + name + "'");
        it->second.apply(cfg, name, value);
    }
    if (cfg.pipeline.window.hop > cfg.pipeline.window.size) {
        throw ConfigError("--hop must not be larger than --window");
    }
    return cfg;
}

}  // namespace msp
