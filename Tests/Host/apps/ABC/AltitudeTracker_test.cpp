#include <gtest/gtest.h>

#include "AltitudeTracker.hpp"

#include <limits>

TEST(AltitudeTracker, StartsEmpty)
{
    AltitudeTracker t;
    float rate = 0.0f;
    EXPECT_FALSE(t.hasValue());
    EXPECT_FALSE(t.verticalSpeed(rate));
}

TEST(AltitudeTracker, WanderBelowTheStepIsNotClimbing)
{
    AltitudeTracker t;
    uint32_t ms = 0;
    for (int i = 0; i < 600; ++i) {
        t.add(100.0f + ((i % 2) ? 1.2f : -1.2f), ms);
        ms += 1000;
    }
    EXPECT_FLOAT_EQ(t.ascent(), 0.0f);
    EXPECT_FLOAT_EQ(t.descent(), 0.0f);
}

TEST(AltitudeTracker, ClimbAndDescentAreCounted)
{
    AltitudeTracker t;
    uint32_t ms = 0;
    for (int i = 0; i <= 100; ++i) {     // 100 m up, a metre a second
        t.add(1000.0f + i, ms);
        ms += 1000;
    }
    for (int i = 1; i <= 40; ++i) {      // 40 m down
        t.add(1100.0f - i, ms);
        ms += 1000;
    }
    EXPECT_NEAR(t.ascent(), 100.0f, AltitudeTracker::kStepM);
    EXPECT_NEAR(t.descent(), 40.0f, AltitudeTracker::kStepM);
    EXPECT_FLOAT_EQ(t.maximum(), 1100.0f);
    EXPECT_FLOAT_EQ(t.minimum(), 1000.0f);
    EXPECT_FLOAT_EQ(t.current(), 1060.0f);
}

TEST(AltitudeTracker, VerticalSpeedNeedsHistory)
{
    AltitudeTracker t;
    float rate = 0.0f;
    t.add(0.0f, 0);
    t.add(5.0f, 10000);
    EXPECT_FALSE(t.verticalSpeed(rate));
}

TEST(AltitudeTracker, VerticalSpeedInMetresPerMinute)
{
    AltitudeTracker t;
    for (uint32_t s = 0; s <= 120; ++s) {   // 10 m a minute
        t.add(static_cast<float>(s) / 6.0f, s * 1000u);
    }
    float rate = 0.0f;
    ASSERT_TRUE(t.verticalSpeed(rate));
    EXPECT_NEAR(rate, 10.0f, 0.5f);
}

TEST(AltitudeTracker, VerticalSpeedLeavesOutSamplesBeforeAGap)
{
    AltitudeTracker t;
    t.add(0.0f, 0);
    t.add(120.0f, 120000);   // two minutes later: nothing inside one minute
    float rate = 0.0f;
    EXPECT_FALSE(t.verticalSpeed(rate));

    for (uint32_t s = 125; s <= 180; s += 5) {   // then 10 m a minute
        t.add(120.0f + static_cast<float>(s - 120) / 6.0f, s * 1000u);
    }
    ASSERT_TRUE(t.verticalSpeed(rate));
    EXPECT_NEAR(rate, 10.0f, 0.5f);
}

TEST(AltitudeTracker, SurvivesTheTickWrapping)
{
    AltitudeTracker t;
    uint32_t ms = 0xFFFFFFFFu - 30000u;
    for (int s = 0; s <= 90; ++s) {
        t.add(static_cast<float>(-s), ms);
        ms += 1000u;
    }
    float rate = 0.0f;
    ASSERT_TRUE(t.verticalSpeed(rate));
    EXPECT_NEAR(rate, -60.0f, 1.0f);
}

TEST(AltitudeTracker, IgnoresNonFiniteSamples)
{
    AltitudeTracker t;
    t.add(std::numeric_limits<float>::quiet_NaN(), 0);
    EXPECT_FALSE(t.hasValue());
    t.add(50.0f, 0);
    t.add(std::numeric_limits<float>::infinity(), 1000);
    EXPECT_FLOAT_EQ(t.current(), 50.0f);
}

TEST(AltitudeTracker, ResetStartsANewSession)
{
    AltitudeTracker t;
    t.add(0.0f, 0);
    t.add(50.0f, 1000);
    t.reset();
    t.add(10.0f, 2000);
    EXPECT_FLOAT_EQ(t.ascent(), 0.0f);
    EXPECT_FLOAT_EQ(t.maximum(), 10.0f);
}

TEST(AltitudeTracker, ResetTotalsKeepsTheAltitude)
{
    AltitudeTracker t;
    t.add(0.0f, 0);
    t.add(50.0f, 1000);
    t.resetTotals();
    EXPECT_TRUE(t.hasValue());
    EXPECT_FLOAT_EQ(t.current(), 50.0f);
    EXPECT_FLOAT_EQ(t.ascent(), 0.0f);
    t.add(53.5f, 2000);
    EXPECT_FLOAT_EQ(t.ascent(), 3.5f);
}

TEST(AltitudeTracker, AltitudeFromPressureAndReference)
{
    EXPECT_NEAR(AltitudeTracker::altitudeM(101325.0f, 101325.0f), 0.0f, 0.01f);
    // ISA: about 111 m at 1000 hPa against the standard reference.
    EXPECT_NEAR(AltitudeTracker::altitudeM(100000.0f, 101325.0f), 110.9f, 0.5f);
    // A higher reference puts the same air higher.
    EXPECT_GT(AltitudeTracker::altitudeM(100000.0f, 102000.0f),
              AltitudeTracker::altitudeM(100000.0f, 101325.0f));
    EXPECT_TRUE(std::isnan(AltitudeTracker::altitudeM(0.0f, 101325.0f)));
    EXPECT_TRUE(std::isnan(AltitudeTracker::altitudeM(100000.0f, std::nanf(""))));
}

TEST(AltitudeTracker, NewReferenceIsNotClimbing)
{
    // Standing still at 200 m, then the phone's reference moves the reading
    // up by 120 m: neither climb, range nor vertical speed may show it.
    AltitudeTracker t;
    uint32_t ms = 0;
    for (int i = 0; i < 90; ++i) {
        t.add(200.0f, ms);
        ms += 1000;
    }
    t.shift(120.0f);
    for (int i = 0; i < 90; ++i) {
        t.add(320.0f, ms);
        ms += 1000;
    }
    float rate = 1.0f;
    ASSERT_TRUE(t.verticalSpeed(rate));
    EXPECT_NEAR(rate, 0.0f, 0.01f);
    EXPECT_FLOAT_EQ(t.ascent(), 0.0f);
    EXPECT_FLOAT_EQ(t.descent(), 0.0f);
    EXPECT_FLOAT_EQ(t.current(), 320.0f);
    EXPECT_FLOAT_EQ(t.minimum(), 320.0f);
    EXPECT_FLOAT_EQ(t.maximum(), 320.0f);
}

TEST(AltitudeTracker, ShiftKeepsRealClimbing)
{
    AltitudeTracker t;
    uint32_t ms = 0;
    for (int i = 0; i <= 50; ++i) {      // 50 m up
        t.add(100.0f + i, ms);
        ms += 1000;
    }
    t.shift(-30.0f);                     // new reference: 30 m lower
    for (int i = 1; i <= 20; ++i) {      // 20 m more
        t.add(120.0f + i, ms);
        ms += 1000;
    }
    EXPECT_NEAR(t.ascent(), 70.0f, AltitudeTracker::kStepM);
    EXPECT_FLOAT_EQ(t.descent(), 0.0f);
}
