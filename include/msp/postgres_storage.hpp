/// @file postgres_storage.hpp
/// @brief PostgreSQL sink using COPY into a staging table.
#pragma once

#include <memory>
#include <string>

#include "msp/storage.hpp"

namespace pqxx {
class connection;
}

namespace msp {

/// @brief Writes feature rows to PostgreSQL in batches.
///
/// Each batch is one transaction:
/// 1. `COPY` the rows into a temporary staging table (binary-safe, far faster
///    than one INSERT per row),
/// 2. `INSERT ... SELECT ... ON CONFLICT DO NOTHING` into motion_features.
///
/// Step 2 makes writes idempotent: if a batch is retried after a lost
/// connection, rows that already arrived are skipped instead of failing on the
/// primary key. On a broken connection the next call reconnects.
class PostgresStorage final : public Storage {
public:
    /// @param conninfo libpq connection string or URI
    explicit PostgresStorage(std::string conninfo);
    ~PostgresStorage() override;

    void write_batch(const std::vector<FeatureRow>& rows) override;
    std::string name() const override { return "postgresql"; }

    /// @brief Runs sql/schema.sql-equivalent DDL (CREATE TABLE IF NOT EXISTS).
    void ensure_schema();

private:
    void connect();
    void prepare_staging();

    std::string conninfo_;
    std::unique_ptr<pqxx::connection> conn_;
    bool staging_ready_ = false;
};

}  // namespace msp
