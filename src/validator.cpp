#include "msp/validator.hpp"

#include <cmath>

namespace msp {

const char* to_string(BatchError e) {
    switch (e) {
        case BatchError::Ok: return "ok";
        case BatchError::MissingDevice: return "missing_device";
        case BatchError::DeviceTopicMismatch: return "device_topic_mismatch";
        case BatchError::MissingSession: return "missing_session";
        case BatchError::BadSampleRate: return "bad_sample_rate";
        case BatchError::Empty: return "empty";
        case BatchError::TooManySamples: return "too_many_samples";
        case BatchError::NonFinite: return "non_finite";
        case BatchError::OutOfRange: return "out_of_range";
        case BatchError::NonMonotonicTime: return "non_monotonic_time";
    }
    return "unknown";
}

namespace {
bool finite(const Sample& s) {
    return std::isfinite(s.ax) && std::isfinite(s.ay) && std::isfinite(s.az) &&
           std::isfinite(s.gx) && std::isfinite(s.gy) && std::isfinite(s.gz);
}

bool in_range(const Sample& s, const ValidationLimits& l) {
    return std::fabs(s.ax) <= l.max_abs_acc && std::fabs(s.ay) <= l.max_abs_acc &&
           std::fabs(s.az) <= l.max_abs_acc && std::fabs(s.gx) <= l.max_abs_gyro &&
           std::fabs(s.gy) <= l.max_abs_gyro && std::fabs(s.gz) <= l.max_abs_gyro;
}
}  // namespace

BatchError validate(const Batch& b, const std::string& topic_device, const ValidationLimits& l) {
    if (b.device_id.empty()) return BatchError::MissingDevice;
    // The topic is what the broker ACL protects; the payload must agree with it,
    // otherwise one device could write data in another device's name.
    if (!topic_device.empty() && topic_device != b.device_id) {
        return BatchError::DeviceTopicMismatch;
    }
    if (b.session_id.empty()) return BatchError::MissingSession;
    if (b.sample_rate_hz == 0 || b.sample_rate_hz > 10000) return BatchError::BadSampleRate;
    if (b.samples.empty()) return BatchError::Empty;
    if (b.samples.size() > l.max_samples_per_batch) return BatchError::TooManySamples;

    for (std::size_t i = 0; i < b.samples.size(); ++i) {
        const Sample& s = b.samples[i];
        if (!finite(s)) return BatchError::NonFinite;
        if (!in_range(s, l)) return BatchError::OutOfRange;
        if (i > 0 && (s.t_us <= b.samples[i - 1].t_us || s.seq <= b.samples[i - 1].seq)) {
            return BatchError::NonMonotonicTime;
        }
    }
    return BatchError::Ok;
}

}  // namespace msp
