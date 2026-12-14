/// @file log.hpp
/// @brief Minimal thread-safe logger (one line per call, to stderr).
#pragma once

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <sstream>
#include <string>

namespace msp::log {

/// Severity of a log line.
enum class Level { Debug = 0, Info = 1, Warn = 2, Error = 3 };

/// Lines below this level are suppressed (process-wide).
inline Level& threshold() {
    static Level level = Level::Info;
    return level;
}

/// @brief Writes "2026-12-14T10:00:00.123Z LEVEL message" as one atomic line.
inline void write(Level level, const std::string& msg) {
    if (level < threshold()) return;
    static std::mutex mutex;
    static const char* names[] = {"DEBUG", "INFO ", "WARN ", "ERROR"};
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        now.time_since_epoch()).count() % 1000;
    std::tm tm{};
    gmtime_r(&t, &tm);
    char ts[32];
    std::strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%S", &tm);
    std::lock_guard<std::mutex> lock(mutex);
    std::fprintf(stderr, "%s.%03lldZ %s %s\n", ts, static_cast<long long>(ms),
                 names[static_cast<int>(level)], msg.c_str());
}

/// Streams all arguments into one string.
template <typename... Args>
std::string concat(Args&&... args) {
    std::ostringstream os;
    (os << ... << args);
    return os.str();
}

/// Logs at Info level.
template <typename... Args> void info(Args&&... a) { write(Level::Info, concat(a...)); }
/// Logs at Warn level.
template <typename... Args> void warn(Args&&... a) { write(Level::Warn, concat(a...)); }
/// Logs at Error level.
template <typename... Args> void error(Args&&... a) { write(Level::Error, concat(a...)); }
/// Logs at Debug level.
template <typename... Args> void debug(Args&&... a) { write(Level::Debug, concat(a...)); }

}  // namespace msp::log
