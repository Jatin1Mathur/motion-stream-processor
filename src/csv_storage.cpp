#include <stdexcept>

#include "msp/postgres_storage.hpp"
#include "msp/storage.hpp"

namespace msp {

const std::vector<std::string>& feature_columns() {
    static const std::vector<std::string> cols = {
        "device_id",    "session_id",   "window_start_us", "window_end_us", "n_samples",
        "label",        "acc_mag_mean", "acc_mag_std",     "acc_mag_min",   "acc_mag_max",
        "ax_mean",      "ay_mean",      "az_mean",         "ax_std",        "ay_std",
        "az_std",       "gyro_mag_mean", "gyro_mag_std",   "sma",           "jerk",
        "dominant_freq_hz", "steps",    "cadence_spm",     "pitch_deg",     "roll_deg"};
    return cols;
}

CsvStorage::CsvStorage(const std::string& path) : path_(path) {
    std::ifstream probe(path_);
    const bool exists = probe.good() && probe.peek() != std::ifstream::traits_type::eof();
    probe.close();
    out_.open(path_, std::ios::app);
    if (!out_) throw std::runtime_error("cannot open " + path_);
    if (!exists) {
        const auto& cols = feature_columns();
        for (std::size_t i = 0; i < cols.size(); ++i) out_ << (i ? "," : "") << cols[i];
        out_ << '\n';
    }
}

void CsvStorage::write_batch(const std::vector<FeatureRow>& rows) {
    for (const auto& r : rows) {
        const Features& f = r.f;
        out_ << r.device_id << ',' << r.session_id << ',' << r.window_start_us << ','
             << r.window_end_us << ',' << r.n_samples << ',' << r.label << ',' << f.acc_mag_mean
             << ',' << f.acc_mag_std << ',' << f.acc_mag_min << ',' << f.acc_mag_max << ','
             << f.ax_mean << ',' << f.ay_mean << ',' << f.az_mean << ',' << f.ax_std << ','
             << f.ay_std << ',' << f.az_std << ',' << f.gyro_mag_mean << ',' << f.gyro_mag_std
             << ',' << f.sma << ',' << f.jerk << ',' << f.dominant_freq_hz << ',' << f.steps
             << ',' << f.cadence_spm << ',' << f.pitch_deg << ',' << f.roll_deg << '\n';
    }
    out_.flush();
    if (!out_) throw std::runtime_error("write failed: " + path_);
}

std::unique_ptr<Storage> make_storage(const std::string& spec) {
    if (spec == "null") return std::make_unique<NullStorage>();
    if (spec.rfind("csv:", 0) == 0) return std::make_unique<CsvStorage>(spec.substr(4));
    return std::make_unique<PostgresStorage>(spec);
}

}  // namespace msp
