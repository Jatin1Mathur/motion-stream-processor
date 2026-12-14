#include <gtest/gtest.h>

#include "msp/windower.hpp"

namespace {
msp::Batch batch(const std::string& session, std::uint64_t first_seq, std::size_t n,
                 int label = 0) {
    msp::Batch b;
    b.device_id = "d1";
    b.session_id = session;
    b.sample_rate_hz = 10;
    b.label = label;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint64_t seq = first_seq + i;
        b.samples.push_back({seq, static_cast<std::int64_t>(seq) * 100000, 0, 0, 1, 0, 0, 0});
    }
    return b;
}

msp::Windower make(std::size_t size, std::size_t hop) {
    return msp::Windower({size, hop}, msp::FeatureExtractor());
}
}  // namespace

TEST(Windower, SlidingWindowsWithOverlap) {
    auto w = make(10, 5);
    std::vector<msp::FeatureRow> rows;
    // 30 samples, window 10, hop 5 -> windows start at 0,5,10,15,20 = 5 windows
    w.add(batch("s", 0, 30), rows);
    ASSERT_EQ(rows.size(), 5u);
    EXPECT_EQ(rows[0].window_start_us, 0);
    EXPECT_EQ(rows[1].window_start_us, 5 * 100000);
    EXPECT_EQ(rows[4].window_end_us, 29 * 100000);
    EXPECT_EQ(rows[0].n_samples, 10u);
}

TEST(Windower, WindowsSpanMultipleBatches) {
    auto w = make(10, 10);
    std::vector<msp::FeatureRow> rows;
    w.add(batch("s", 0, 4), rows);
    w.add(batch("s", 4, 4), rows);
    EXPECT_TRUE(rows.empty());
    w.add(batch("s", 8, 4), rows);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].window_end_us, 9 * 100000);
}

TEST(Windower, DuplicatesAreDropped) {
    auto w = make(10, 10);
    std::vector<msp::FeatureRow> rows;
    w.add(batch("s", 0, 6), rows);
    w.add(batch("s", 0, 6), rows);  // QoS 1 redelivery of the same batch
    EXPECT_EQ(w.stats().duplicates, 6u);
    EXPECT_EQ(w.stats().samples, 6u);
    EXPECT_TRUE(rows.empty());
}

TEST(Windower, GapResetsTheWindow) {
    auto w = make(10, 10);
    std::vector<msp::FeatureRow> rows;
    w.add(batch("s", 0, 8), rows);
    w.add(batch("s", 12, 8), rows);  // samples 8..11 lost
    EXPECT_EQ(w.stats().gaps, 1u);
    EXPECT_EQ(w.stats().lost_samples, 4u);
    EXPECT_TRUE(rows.empty());  // 8 + 8 samples, but never 10 contiguous
    w.add(batch("s", 20, 2), rows);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].window_start_us, 12 * 100000);
}

TEST(Windower, SessionChangeDiscardsPartialWindow) {
    auto w = make(10, 10);
    std::vector<msp::FeatureRow> rows;
    w.add(batch("a", 0, 7, 1), rows);
    w.add(batch("b", 7, 10, 2), rows);
    EXPECT_EQ(w.stats().session_resets, 1u);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].session_id, "b");
    EXPECT_EQ(rows[0].label, 2);
    EXPECT_EQ(rows[0].window_start_us, 7 * 100000);
}

TEST(Windower, DevicesAreIndependent) {
    auto w = make(4, 4);
    std::vector<msp::FeatureRow> rows;
    auto a = batch("s", 0, 4);
    auto b = batch("s", 100, 4);
    b.device_id = "d2";
    w.add(a, rows);
    w.add(b, rows);
    EXPECT_EQ(rows.size(), 2u);
    EXPECT_EQ(w.device_count(), 2u);
}
