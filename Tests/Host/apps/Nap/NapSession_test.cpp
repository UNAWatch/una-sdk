#include <gtest/gtest.h>

#include "NapSession.hpp"
#include "NapSleepEstimator.hpp"

using State = NapSession::State;

TEST(NapSession, DefaultIsTwentyMinutes)
{
    EXPECT_EQ(NapSession::kPresetsMin[NapSession::kDefaultIndex], 20u);
}

TEST(NapSession, RingsOnceAtTheEnd)
{
    NapSession n;
    ASSERT_TRUE(n.start(1000, 20));
    EXPECT_EQ(n.state(), State::Napping);
    EXPECT_FALSE(n.tick(1000 + 20 * 60000 - 1));
    EXPECT_EQ(n.remainingMs(1000 + 20 * 60000 - 1), 1u);
    EXPECT_TRUE(n.tick(1000 + 20 * 60000));
    EXPECT_EQ(n.state(), State::Ringing);
    EXPECT_FALSE(n.tick(1000 + 20 * 60000 + 500));
}

TEST(NapSession, CannotStartTwice)
{
    NapSession n;
    ASSERT_TRUE(n.start(0, 20));
    EXPECT_FALSE(n.start(10, 30));
    EXPECT_EQ(n.plannedMin(), 20u);
}

TEST(NapSession, SnoozeRingsAgainLater)
{
    NapSession n;
    n.start(0, 10);
    ASSERT_TRUE(n.tick(10 * 60000));
    ASSERT_TRUE(n.snooze(10 * 60000));
    EXPECT_EQ(n.state(), State::Napping);
    EXPECT_EQ(n.snoozes(), 1u);
    EXPECT_FALSE(n.tick(14 * 60000));
    EXPECT_TRUE(n.tick(15 * 60000));
}

TEST(NapSession, SnoozeOnlyWhileRinging)
{
    NapSession n;
    n.start(0, 10);
    EXPECT_FALSE(n.snooze(1000));
}

TEST(NapSession, StopKeepsTheTally)
{
    NapSession n;
    n.start(0, 20);
    ASSERT_TRUE(n.stop(12 * 60000 + 40000));
    EXPECT_EQ(n.state(), State::Done);
    EXPECT_EQ(n.nappedMin(), 13u);
    EXPECT_FALSE(n.isActive());
    n.clear();
    EXPECT_EQ(n.state(), State::Idle);
}

TEST(NapSession, UnansweredAlarmEndsTheNap)
{
    NapSession n;
    n.start(0, 10);
    ASSERT_TRUE(n.tick(10 * 60000));
    n.tick(10 * 60000 + NapSession::kRingTimeoutMs);
    EXPECT_EQ(n.state(), State::Done);
    EXPECT_EQ(n.nappedMin(), 15u);
}

TEST(NapSession, SurvivesTheTickWrapping)
{
    NapSession n;
    const uint32_t start = 0xFFFFFFFFu - 60000u;
    n.start(start, 10);
    EXPECT_FALSE(n.tick(start + 5 * 60000));     // past the wrap, not yet due
    EXPECT_EQ(n.state(), State::Napping);
    EXPECT_TRUE(n.tick(start + 10 * 60000));
}

TEST(NapSession, PresetSteppingStopsAtTheEnds)
{
    EXPECT_EQ(NapSession::stepPreset(0, -1), 0u);
    EXPECT_EQ(NapSession::stepPreset(0, +1), 1u);
    EXPECT_EQ(NapSession::stepPreset(NapSession::kPresetCount - 1, +1), NapSession::kPresetCount - 1);
}

TEST(NapSleepEstimator, UnknownUntilTheWatchCanTell)
{
    NoSleepEstimator e;
    e.onNapStart(0);
    e.onNapEnd(20 * 60000);
    EXPECT_EQ(e.sleepOnsetMin(), INapSleepEstimator::kUnknown);
    EXPECT_EQ(e.sleptMin(), INapSleepEstimator::kUnknown);
}

TEST(NapSession, LegIsTheNapThenTheSnooze)
{
    NapSession n;
    n.start(0, 20);
    EXPECT_EQ(n.legMs(), 20u * 60000u);
    ASSERT_TRUE(n.tick(20 * 60000));             // rings
    ASSERT_TRUE(n.snooze(20 * 60000 + 3000));
    EXPECT_EQ(n.legMs(), static_cast<uint32_t>(NapSession::kSnoozeMin) * 60000u);
    // The countdown starts full: all of the snooze is left.
    EXPECT_EQ(n.remainingMs(20 * 60000 + 3000), n.legMs());
}
