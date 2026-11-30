// Oval::LaneTable: lap lengths and line offsets.

#include "Oval/LaneTable.hpp"

#include <gtest/gtest.h>

#include <cmath>

using Oval::LaneTable;

TEST(LaneTable, OutdoorLengthsMatchTheStandard)
{
    const LaneTable t = LaneTable::outdoor();
    const float expected[8] = {400.00f, 407.04f, 414.70f, 422.37f, 430.03f, 437.70f, 445.37f, 453.03f};
    ASSERT_EQ(t.laneCount(), 8);
    for (uint8_t lane = 1; lane <= 8; ++lane) {
        EXPECT_NEAR(t.lapLengthM(lane), expected[lane - 1], 0.01f) << "lane " << int(lane);
    }
}

TEST(LaneTable, OutdoorLineOffsets)
{
    const LaneTable t = LaneTable::outdoor();
    const float expected[8] = {0.30f, 1.42f, 2.64f, 3.86f, 5.08f, 6.30f, 7.52f, 8.74f};
    for (uint8_t lane = 1; lane <= 8; ++lane) {
        EXPECT_NEAR(t.lineOffsetM(lane), expected[lane - 1], 1e-5f) << "lane " << int(lane);
    }
}

// The lanes differ only on the bends: each lane's line runs its offset from
// lane 1's further out round a full turn, so a lap is 2 pi times that
// longer. On a 400 m track the bend radius cancels (the straights shrink as
// the bends grow), so the table needs none, and the lengths agree with the
// line offsets the calibration uses.
TEST(LaneTable, OutdoorLapLengthsFollowTheLineOffsets)
{
    const LaneTable t  = LaneTable::outdoor();
    const double    pi = 3.141592653589793;
    EXPECT_FLOAT_EQ(t.lapLengthM(1), 400.0f);
    for (uint8_t lane = 2; lane <= 8; ++lane) {
        const double extra = 2.0 * pi * (t.lineOffsetM(lane) - t.lineOffsetM(1));
        EXPECT_NEAR(t.lapLengthM(lane) - t.lapLengthM(1), extra, 1e-3) << "lane " << int(lane);
    }
}

TEST(LaneTable, InvalidLanes)
{
    const LaneTable t = LaneTable::outdoor();
    EXPECT_FALSE(t.isValidLane(0));
    EXPECT_FALSE(t.isValidLane(9));
    EXPECT_EQ(t.lapLengthM(0), 0.0f);
    EXPECT_EQ(t.lapLengthM(9), 0.0f);
    EXPECT_EQ(t.lineOffsetM(9), 0.0f);
}

TEST(LaneTable, DefaultIsOutdoor)
{
    const LaneTable t;
    EXPECT_EQ(t.laneCount(), 8);
    EXPECT_FLOAT_EQ(t.lapLengthM(1), 400.0f);
}

