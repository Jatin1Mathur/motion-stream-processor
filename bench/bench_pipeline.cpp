/// @file bench_pipeline.cpp
/// @brief Throughput of decode + validate + windowing + features, without network or DB.
///
/// One producer thread submits pre-encoded Protobuf batches (as the MQTT thread
/// would); N workers process them; rows go to a NullStorage.
///
/// Usage: msp_bench [devices=64] [seconds_of_data=600] [rate_hz=50] [batch=10]

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "msp/decoder.hpp"
#include "msp/pipeline.hpp"

namespace {

std::vector<msp::RawMessage> make_messages(int devices, int seconds, int rate, int batch) {
    std::vector<msp::RawMessage> out;
    const int per_device = seconds * rate;
    for (int start = 0; start < per_device; start += batch) {
        for (int d = 0; d < devices; ++d) {
            msp::Batch b;
            b.device_id = "dev" + std::to_string(d);
            b.session_id = "s0";
            b.sample_rate_hz = static_cast<std::uint32_t>(rate);
            for (int i = start; i < start + batch && i < per_device; ++i) {
                const double t = static_cast<double>(i) / rate;
                const double walk = 0.3 * std::sin(2 * 3.14159265 * 1.8 * t + d);
                msp::Sample s;
                s.seq = static_cast<std::uint64_t>(i);
                s.t_us = static_cast<std::int64_t>(t * 1e6);
                s.ax = static_cast<float>(0.05 * std::cos(t));
                s.ay = static_cast<float>(0.02);
                s.az = static_cast<float>(1.0 + walk);
                s.gx = static_cast<float>(0.1 * walk);
                s.gy = 0.01F;
                s.gz = 0.02F;
                b.samples.push_back(s);
            }
            out.push_back({"imu/" + b.device_id, msp::encode_batch(b), 0});
        }
    }
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    const int devices = argc > 1 ? std::atoi(argv[1]) : 64;
    const int seconds = argc > 2 ? std::atoi(argv[2]) : 600;
    const int rate = argc > 3 ? std::atoi(argv[3]) : 50;
    const int batch = argc > 4 ? std::atoi(argv[4]) : 10;

    const auto messages = make_messages(devices, seconds, rate, batch);
    const double samples = static_cast<double>(devices) * seconds * rate;
    std::printf("data: %d devices x %d s x %d Hz = %.0f samples in %zu messages (%d samples/msg)\n",
                devices, seconds, rate, samples, messages.size(), batch);
    std::printf("hardware threads: %u\n\n", std::thread::hardware_concurrency());
    std::printf("%8s %14s %16s %10s\n", "workers", "messages/s", "samples/s", "windows");

    const unsigned max_workers = std::max(4U, std::thread::hardware_concurrency());
    for (unsigned workers = 1; workers <= max_workers; workers *= 2) {
        msp::NullStorage sink;
        msp::PipelineConfig cfg;
        cfg.workers = workers;
        cfg.window = {128, 64};  // 2.56 s at 50 Hz
        cfg.submit_timeout = std::chrono::milliseconds(60000);
        msp::Pipeline p(cfg, sink);
        p.start();
        const auto t0 = std::chrono::steady_clock::now();
        for (const auto& m : messages) p.submit(m);
        p.stop();
        const double dt =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const auto met = p.metrics();
        std::printf("%8u %14.0f %16.0f %10llu\n", workers,
                    static_cast<double>(messages.size()) / dt, samples / dt,
                    static_cast<unsigned long long>(met.windows));
    }
    return 0;
}
