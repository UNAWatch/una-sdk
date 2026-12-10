#include <gtest/gtest.h>

#include "ActivitySummarySerializer.hpp"
#include "KernelTestDoubles.hpp"

#include <string>

namespace {

using SDK::TestSupport::KernelFixture;

constexpr const char* kPath = "Activity/summary.json";

std::string lapsJson(int count)
{
    std::string s = "[";
    for (int i = 0; i < count; ++i) {
        s += (i ? "," : "");
        s += R"({"dur":60,"dist":250.0,"pace":0.24})";
    }
    return s + "]";
}

TEST(RunningActivitySummarySerializer, RoundTrip)
{
    KernelFixture fixture;
    ActivitySummarySerializer serializer(fixture.kernel, kPath);

    ActivitySummary saved{};
    saved.time     = 1800;
    saved.distance = 5000.0f;
    saved.laps     = { { 900, 2500.0f, 0.36f }, { 900, 2500.0f, 0.36f } };
    saved.map.points.push_back({ 10, 20 });
    ASSERT_TRUE(serializer.save(saved));
    EXPECT_EQ(fixture.fileSystem.openHandles[kPath], 0u);

    ActivitySummary loaded{};
    ASSERT_TRUE(serializer.load(loaded));
    EXPECT_EQ(loaded.time, 1800);
    EXPECT_FLOAT_EQ(loaded.distance, 5000.0f);
    EXPECT_EQ(loaded.laps.size(), 2u);
    ASSERT_EQ(loaded.map.points.size(), 1u);
    EXPECT_EQ(loaded.map.points[0].x, 10);
}

// A file claiming more laps than any activity has is corrupt: it is rejected
// before anything is read, so the summary stays as it was.
TEST(RunningActivitySummarySerializer, TooManyLapsRejectsTheFile)
{
    KernelFixture fixture;
    fixture.fileSystem.seedFile(kPath, R"({"time":1800,"lap_count":1000000,"laps":[]})");

    ActivitySummary summary{};
    summary.time = 42;
    ActivitySummarySerializer serializer(fixture.kernel, kPath);
    EXPECT_FALSE(serializer.load(summary));
    EXPECT_EQ(summary.time, 42);
    EXPECT_TRUE(summary.laps.empty());
}

TEST(RunningActivitySummarySerializer, ReadsNoMoreLapsThanTheArrayHolds)
{
    KernelFixture fixture;
    fixture.fileSystem.seedFile(kPath, R"({"lap_count":5,"laps":)" + lapsJson(2) + "}");

    ActivitySummary summary{};
    ActivitySummarySerializer serializer(fixture.kernel, kPath);
    ASSERT_TRUE(serializer.load(summary));
    ASSERT_EQ(summary.laps.size(), 2u);
    EXPECT_EQ(summary.laps[1].duration, 60);
}

// A lap missing a field is still a lap: it and the laps after it load.
TEST(RunningActivitySummarySerializer, LapMissingAFieldStillLoads)
{
    KernelFixture fixture;
    fixture.fileSystem.seedFile(kPath,
        R"({"lap_count":2,"laps":[{"dist":100.0},{"dur":60,"dist":200.0}]})");

    ActivitySummary summary{};
    ActivitySummarySerializer serializer(fixture.kernel, kPath);
    ASSERT_TRUE(serializer.load(summary));
    ASSERT_EQ(summary.laps.size(), 2u);
    EXPECT_EQ(summary.laps[0].duration, 0);
    EXPECT_FLOAT_EQ(summary.laps[0].distance, 100.0f);
    EXPECT_EQ(summary.laps[1].duration, 60);
}

TEST(RunningActivitySummarySerializer, LoadReplacesTheMap)
{
    KernelFixture fixture;
    fixture.fileSystem.seedFile(kPath, R"({"map":"0A140B15"})");

    ActivitySummary summary{};
    summary.map.points.push_back({ 1, 2 });
    ActivitySummarySerializer serializer(fixture.kernel, kPath);
    ASSERT_TRUE(serializer.load(summary));
    ASSERT_EQ(summary.map.points.size(), 2u);
    EXPECT_EQ(summary.map.points[0].x, 0x0A);
    EXPECT_EQ(summary.map.points[1].y, 0x15);
}

// Save writes no more laps than load accepts, so every saved summary loads.
TEST(RunningActivitySummarySerializer, SaveWritesAtMost500Laps)
{
    KernelFixture fixture;
    ActivitySummarySerializer serializer(fixture.kernel, kPath);

    ActivitySummary saved{};
    saved.time = 36000;
    saved.laps.assign(600, LapSummary{ 60, 250.0f, 0.24f });
    ASSERT_TRUE(serializer.save(saved));

    ActivitySummary loaded{};
    ASSERT_TRUE(serializer.load(loaded));
    EXPECT_EQ(loaded.time, 36000);
    EXPECT_EQ(loaded.laps.size(), 500u);
}

TEST(RunningActivitySummarySerializer, SaveFailsWhenAWriteFailsAndClosesTheFile)
{
    KernelFixture fixture;
    fixture.fileSystem.failWritesAfterBytes = 10;

    ActivitySummary summary{};
    summary.laps = { { 900, 2500.0f, 0.36f } };
    ActivitySummarySerializer serializer(fixture.kernel, kPath);
    EXPECT_FALSE(serializer.save(summary));
    EXPECT_EQ(fixture.fileSystem.openHandles[kPath], 0u);
}

}  // namespace
