#include "msp/windower.hpp"

#include <algorithm>

namespace msp {

Windower::Windower(WindowConfig wc, FeatureExtractor fx) : wc_(wc), fx_(fx) {
    if (wc_.size < 2) wc_.size = 2;
    if (wc_.hop == 0 || wc_.hop > wc_.size) wc_.hop = wc_.size;
}

void Windower::add(const Batch& batch, std::vector<FeatureRow>& out) {
    DeviceState& st = devices_[batch.device_id];

    const bool new_session = st.session_id != batch.session_id || st.label != batch.label ||
                             st.rate_hz != batch.sample_rate_hz;
    if (new_session) {
        if (!st.buffer.empty()) ++stats_.session_resets;
        st.buffer.clear();
        st.session_id = batch.session_id;
        st.label = batch.label;
        st.rate_hz = batch.sample_rate_hz;
    }

    for (const Sample& s : batch.samples) {
        if (st.has_last) {
            if (s.seq <= st.last_seq) {
                ++stats_.duplicates;
                continue;
            }
            if (s.seq > st.last_seq + 1) {
                ++stats_.gaps;
                stats_.lost_samples += s.seq - st.last_seq - 1;
                st.buffer.clear();
            }
        }
        st.has_last = true;
        st.last_seq = s.seq;
        st.buffer.push_back(s);
        ++stats_.samples;
        if (st.buffer.size() == wc_.size) emit(batch.device_id, st, out);
    }
}

void Windower::emit(const std::string& device, DeviceState& st, std::vector<FeatureRow>& out) {
    FeatureRow row;
    row.device_id = device;
    row.session_id = st.session_id;
    row.window_start_us = st.buffer.front().t_us;
    row.window_end_us = st.buffer.back().t_us;
    row.n_samples = static_cast<std::uint32_t>(st.buffer.size());
    row.label = st.label;
    row.f = fx_.compute(st.buffer, static_cast<double>(st.rate_hz));
    out.push_back(std::move(row));
    ++stats_.windows;
    // Slide: keep the last (size - hop) samples as the start of the next window.
    st.buffer.erase(st.buffer.begin(),
                    st.buffer.begin() + static_cast<std::ptrdiff_t>(wc_.hop));
}

}  // namespace msp
