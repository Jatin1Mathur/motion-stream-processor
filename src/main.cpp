/// @file main.cpp
/// @brief msp_processor: MQTT -> Pipeline -> Storage, with signal-driven shutdown.
///
/// Process handling:
/// - SIGINT, SIGTERM and SIGHUP are *blocked* in every thread (the mask is set
///   before any thread is created and inherited by all of them). The main
///   thread receives them synchronously with sigtimedwait(), so no async-signal
///   handler is needed and normal C++ code can run in response.
/// - SIGTERM/SIGINT: stop the MQTT client (no new input), drain the pipeline,
///   flush the database, print final metrics, exit 0.
/// - SIGHUP: log the current metrics and keep running.
/// - Exit codes: 0 clean, 1 rows were lost (write failures), 2 bad configuration,
///   3 start-up failure (e.g. database unreachable).

#include <csignal>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <iostream>
#include <memory>

#include "msp/config.hpp"
#include "msp/log.hpp"
#include "msp/mqtt_subscriber.hpp"
#include "msp/pipeline.hpp"
#include "msp/postgres_storage.hpp"
#include "msp/storage.hpp"
#include "msp/validator.hpp"

namespace {

std::int64_t steady_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void log_metrics(const msp::MetricsSnapshot& m, double seconds, const char* prefix) {
    const double rate = seconds > 0 ? static_cast<double>(m.received) / seconds : 0;
    msp::log::info(prefix, " received=", m.received, " (", static_cast<long>(rate), " msg/s)",
                   " ok=", m.batches_ok, " samples=", m.samples, " windows=", m.windows,
                   " written=", m.rows_written, " dropped_full=", m.dropped_full,
                   " decode_err=", m.decode_errors, " invalid=", m.invalid,
                   " dup=", m.duplicates, " gaps=", m.gaps, " lost=", m.lost_samples,
                   " write_retries=", m.write_retries, " rows_failed=", m.rows_failed);
    for (std::size_t i = 1; i < m.invalid_by_reason.size(); ++i) {
        if (m.invalid_by_reason[i] > 0) {
            msp::log::info("  invalid[", msp::to_string(static_cast<msp::BatchError>(i)),
                           "]=", m.invalid_by_reason[i]);
        }
    }
}

msp::log::Level parse_level(const std::string& s) {
    if (s == "debug") return msp::log::Level::Debug;
    if (s == "warn") return msp::log::Level::Warn;
    if (s == "error") return msp::log::Level::Error;
    return msp::log::Level::Info;
}

}  // namespace

/// Entry point: see the file description for the shutdown sequence and exit codes.
int main(int argc, char** argv) {
    // Block the shutdown signals before any thread exists; all threads inherit the mask.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGHUP);
    pthread_sigmask(SIG_BLOCK, &signals, nullptr);

    msp::AppConfig cfg;
    try {
        cfg = msp::parse_config(std::vector<std::string>(argv + 1, argv + argc));
    } catch (const msp::ConfigError& e) {
        std::cerr << "error: " << e.what() << "\n\n" << msp::usage();
        return 2;
    }
    if (cfg.show_help) {
        std::cout << msp::usage();
        return 0;
    }
    msp::log::threshold() = parse_level(cfg.log_level);

    std::unique_ptr<msp::Storage> storage;
    try {
        storage = msp::make_storage(cfg.storage);
        if (auto* pg = dynamic_cast<msp::PostgresStorage*>(storage.get()); pg && cfg.init_schema) {
            pg->ensure_schema();
        }
    } catch (const std::exception& e) {
        msp::log::error("storage start-up failed: ", e.what());
        return 3;
    }

    msp::Pipeline pipeline(cfg.pipeline, *storage);
    pipeline.start();

    msp::MqttSubscriber mqtt(cfg.mqtt, [&pipeline](std::string topic, std::string payload) {
        pipeline.submit(msp::RawMessage{std::move(topic), std::move(payload), steady_us()});
    });
    try {
        mqtt.start();
    } catch (const std::exception& e) {
        msp::log::error("mqtt start-up failed: ", e.what());
        pipeline.stop();
        return 3;
    }

    msp::log::info("msp_processor started: workers=", cfg.pipeline.workers,
                   " window=", cfg.pipeline.window.size, "/", cfg.pipeline.window.hop,
                   " storage=", storage->name());

    const auto t0 = std::chrono::steady_clock::now();
    auto last_metrics = t0;
    const auto elapsed = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    };

    for (;;) {
        timespec timeout{1, 0};
        const int sig = sigtimedwait(&signals, nullptr, &timeout);
        if (sig == SIGINT || sig == SIGTERM) {
            msp::log::info("received ", sig == SIGINT ? "SIGINT" : "SIGTERM", ", shutting down");
            break;
        }
        if (sig == SIGHUP) log_metrics(pipeline.metrics(), elapsed(), "[SIGHUP]");
        if (sig < 0 && errno != EAGAIN && errno != EINTR) {
            msp::log::error("sigtimedwait failed, shutting down");
            break;
        }
        const auto now = std::chrono::steady_clock::now();
        if (cfg.metrics_interval_s > 0 &&
            now - last_metrics >= std::chrono::seconds(cfg.metrics_interval_s)) {
            log_metrics(pipeline.metrics(), elapsed(), "[metrics]");
            last_metrics = now;
        }
        if (cfg.run_seconds > 0 && elapsed() >= cfg.run_seconds) {
            msp::log::info("run time of ", cfg.run_seconds, " s reached, shutting down");
            break;
        }
    }

    mqtt.stop();      // 1. no new input
    pipeline.stop();  // 2. drain queues and flush storage
    const auto m = pipeline.metrics();
    log_metrics(m, elapsed(), "[final]");
    return m.rows_failed > 0 ? 1 : 0;
}
