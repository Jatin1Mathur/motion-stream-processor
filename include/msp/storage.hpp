/// @file storage.hpp
/// @brief Output sinks for feature rows.
#pragma once

#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "msp/types.hpp"

namespace msp {

/// @brief Interface of a feature-row sink.
///
/// write_batch() is only ever called from the single writer thread, so
/// implementations do not need to be thread-safe. It may throw; the writer
/// thread retries with backoff.
class Storage {
public:
    virtual ~Storage() = default;
    /// @brief Persists a batch of rows. Must be idempotent for rows already stored.
    virtual void write_batch(const std::vector<FeatureRow>& rows) = 0;
    /// @brief Short name for logs.
    virtual std::string name() const = 0;
};

/// @brief Discards rows (benchmarks).
class NullStorage final : public Storage {
public:
    void write_batch(const std::vector<FeatureRow>& rows) override { count_ += rows.size(); }
    std::string name() const override { return "null"; }
    /// @brief Rows discarded so far.
    std::size_t count() const { return count_; }

private:
    std::size_t count_ = 0;
};

/// @brief Keeps rows in memory (tests). Thread-safe so tests can read while it runs.
class MemoryStorage final : public Storage {
public:
    void write_batch(const std::vector<FeatureRow>& rows) override {
        std::lock_guard<std::mutex> lock(mutex_);
        rows_.insert(rows_.end(), rows.begin(), rows.end());
    }
    std::string name() const override { return "memory"; }
    /// @brief Copy of all rows written so far.
    std::vector<FeatureRow> rows() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return rows_;
    }

private:
    mutable std::mutex mutex_;
    std::vector<FeatureRow> rows_;
};

/// @brief Appends rows to a CSV file (runs without a database).
class CsvStorage final : public Storage {
public:
    /// @brief Opens @p path for appending; writes the header if the file is new.
    explicit CsvStorage(const std::string& path);
    void write_batch(const std::vector<FeatureRow>& rows) override;
    std::string name() const override { return "csv:" + path_; }

private:
    std::string path_;
    std::ofstream out_;
};

/// @brief Column names shared by the CSV and PostgreSQL sinks, in output order.
const std::vector<std::string>& feature_columns();

/// @brief Creates a sink from a URI-like spec:
/// "postgresql://..." or "host=... dbname=..." -> PostgreSQL,
/// "csv:<path>" -> CSV, "null" -> NullStorage.
std::unique_ptr<Storage> make_storage(const std::string& spec);

}  // namespace msp
