// Integration test against a real PostgreSQL.
// Runs only when MSP_TEST_PG holds a connection string, e.g.
//   MSP_TEST_PG=postgresql://msp:msp@localhost/msp_test ctest
#include <gtest/gtest.h>

#include <cstdlib>
#include <pqxx/pqxx>

#include "msp/postgres_storage.hpp"

namespace {
const char* conninfo() { return std::getenv("MSP_TEST_PG"); }

msp::FeatureRow row(const std::string& session, std::int64_t start) {
    msp::FeatureRow r;
    r.device_id = "itest-dev";
    r.session_id = session;
    r.window_start_us = start;
    r.window_end_us = start + 1000;
    r.n_samples = 50;
    r.label = 1;
    r.f.steps = 7;
    r.f.cadence_spm = 84.0F;
    return r;
}

long count(pqxx::connection& c) {
    pqxx::work tx(c);
    return tx.query_value<long>(
        "SELECT count(*) FROM motion_features WHERE device_id = 'itest-dev'");
}
}  // namespace

class PostgresStorageTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (!conninfo()) GTEST_SKIP() << "MSP_TEST_PG not set";
        storage = std::make_unique<msp::PostgresStorage>(conninfo());
        storage->ensure_schema();
        pqxx::connection c(conninfo());
        pqxx::work tx(c);
        tx.exec0("DELETE FROM motion_features WHERE device_id = 'itest-dev'");
        tx.commit();
    }
    std::unique_ptr<msp::PostgresStorage> storage;
};

TEST_F(PostgresStorageTest, WritesRowsWithCopy) {
    storage->write_batch({row("a", 0), row("a", 1000), row("b", 0)});
    pqxx::connection c(conninfo());
    EXPECT_EQ(count(c), 3);
    pqxx::work tx(c);
    EXPECT_EQ(tx.query_value<int>("SELECT steps FROM motion_features "
                                  "WHERE device_id='itest-dev' AND session_id='b'"),
              7);
}

TEST_F(PostgresStorageTest, RetriedBatchIsIdempotent) {
    const std::vector<msp::FeatureRow> batch = {row("a", 0), row("a", 1000)};
    storage->write_batch(batch);
    storage->write_batch(batch);  // e.g. retry after a lost commit acknowledgement
    storage->write_batch({row("a", 1000), row("a", 2000)});
    pqxx::connection c(conninfo());
    EXPECT_EQ(count(c), 3);
}
