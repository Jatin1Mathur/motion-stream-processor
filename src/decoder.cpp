#include "msp/decoder.hpp"

#include <limits>

#include "imu.pb.h"

namespace msp {

std::optional<Batch> decode_batch(std::string_view payload) {
    if (payload.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return std::nullopt;
    }
    msp::v1::ImuBatch pb;
    if (!pb.ParseFromArray(payload.data(), static_cast<int>(payload.size()))) {
        return std::nullopt;
    }
    Batch b;
    b.device_id = pb.device_id();
    b.session_id = pb.session_id();
    b.sample_rate_hz = pb.sample_rate_hz();
    b.label = pb.label();
    b.samples.reserve(static_cast<std::size_t>(pb.samples_size()));
    for (const auto& s : pb.samples()) {
        b.samples.push_back(Sample{s.seq(), s.t_us(), s.ax(), s.ay(), s.az(),
                                   s.gx(), s.gy(), s.gz()});
    }
    return b;
}

std::string encode_batch(const Batch& batch) {
    msp::v1::ImuBatch pb;
    pb.set_device_id(batch.device_id);
    pb.set_session_id(batch.session_id);
    pb.set_sample_rate_hz(batch.sample_rate_hz);
    pb.set_label(batch.label);
    for (const auto& s : batch.samples) {
        auto* p = pb.add_samples();
        p->set_seq(s.seq);
        p->set_t_us(s.t_us);
        p->set_ax(s.ax);
        p->set_ay(s.ay);
        p->set_az(s.az);
        p->set_gx(s.gx);
        p->set_gy(s.gy);
        p->set_gz(s.gz);
    }
    return pb.SerializeAsString();
}

std::string device_from_topic(std::string_view topic) {
    const auto pos = topic.rfind('/');
    if (pos == std::string_view::npos || pos + 1 >= topic.size()) return {};
    return std::string(topic.substr(pos + 1));
}

}  // namespace msp
