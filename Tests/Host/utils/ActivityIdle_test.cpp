#include <gtest/gtest.h>
#include "SDK/GUI/ActivityIdle.hpp"
#include "KernelTestDoubles.hpp"

namespace
{
using Idle = SDK::GUI::ActivityIdle;
using Screen = Idle::Screen;
namespace Btn = SDK::GUI::Button;

struct ActivityIdleTest : testing::Test {
    SDK::TestSupport::KernelFixture fixture;
    struct Buzzer : SDK::TestSupport::StubAppComm {
        int count = 0;
        bool sendMessage(SDK::MessageBase* msg, uint32_t) override
        {
            EXPECT_EQ(msg->getType(), SDK::MessageType::REQUEST_BUZZER_PLAY);
            ++count;
            return true;
        }
    } buzzer;
    SDK::Kernel kernel{fixture.system, fixture.logger, fixture.memory, buzzer, fixture.fileSystem};
    Idle idle;
    Screen screen = Screen::Start;
    int updates = 0;
    int seconds = 0;

    Screen idleScreen() { return screen; }
    void showReminder(uint8_t left)
    {
        ++updates;
        seconds = left;
    }

    bool consume(uint8_t key) { return idle.consume(key, kernel); }

    bool frame(uint32_t now, bool fixed = true, bool inactive = true)
    {
        fixture.system.nowMs = now;
        return idle.update(kernel, *this, inactive, fixed);
    }
};

TEST_F(ActivityIdleTest, RequiresContinuousFixAndGivesThirtyFullSeconds)
{
    EXPECT_FALSE(frame(0, false));
    EXPECT_FALSE(frame(180000));
    EXPECT_FALSE(frame(299999, false));
    EXPECT_FALSE(frame(300000));
    EXPECT_FALSE(frame(419999));
    EXPECT_EQ(updates, 0);
    EXPECT_FALSE(frame(420100));
    EXPECT_EQ(seconds, 30);
    EXPECT_FALSE(frame(421099));
    EXPECT_EQ(updates, 1);
    EXPECT_FALSE(frame(449999));
    EXPECT_EQ(seconds, 1);
    EXPECT_TRUE(frame(450100));
}

TEST_F(ActivityIdleTest, BeepsEveryThirdSecondThenEverySecondWithoutFrameDuplicates)
{
    frame(0);
    int expected = 0;
    for (int left = 30; left > 0; --left) {
        const uint32_t now = 120000 + (30 - left) * 1000;
        EXPECT_FALSE(frame(now));
        EXPECT_FALSE(frame(now + 999));
        EXPECT_EQ(seconds, left);
        if (left == 30 || left == 27 || left == 24 || left == 21 ||
            left == 18 || left == 15 || left == 12 || left <= 10) {
            ++expected;
        }
        EXPECT_EQ(buzzer.count, expected) << left;
    }
    EXPECT_TRUE(frame(150000));
    EXPECT_EQ(buzzer.count, 17);
}

TEST_F(ActivityIdleTest, DismissingDuringFinalTenStopsTheBuzzer)
{
    frame(0);
    frame(120000);
    frame(140000);
    EXPECT_EQ(buzzer.count, 2);
    EXPECT_TRUE(consume(Btn::L1));
    for (uint32_t now = 141000; now <= 151000; now += 1000) {
        EXPECT_FALSE(frame(now));
    }
    EXPECT_EQ(buzzer.count, 2);
}

TEST_F(ActivityIdleTest, EveryButtonConsumesPressAndClickAndNeverRepeats)
{
    for (auto key : {Btn::L1, Btn::L2, Btn::R1, Btn::R2}) {
        idle = Idle{};
        updates = 0;
        frame(0);
        frame(120000);
        ASSERT_EQ(updates, 1);
        EXPECT_TRUE(consume("qwer"[key - Btn::L1]));
        EXPECT_TRUE(consume(key));
        EXPECT_FALSE(consume("asdf"[key - Btn::L1]));
        EXPECT_FALSE(consume(key));
        screen = Screen::Other;
        frame(125000);
        screen = Screen::Start;
        frame(130000);
        EXPECT_FALSE(frame(309999));
        EXPECT_TRUE(frame(310000));
        EXPECT_EQ(updates, 1);
    }
}

TEST_F(ActivityIdleTest, DismissalGivesThreeSilentMinutesEvenIfGpsDrops)
{
    frame(0);
    frame(120000);
    frame(142000);
    ASSERT_TRUE(consume(Btn::R1_PRESS));
    EXPECT_FALSE(frame(142100));
    EXPECT_TRUE(consume(Btn::R1));
    EXPECT_FALSE(consume(Btn::R1_RELEASE));
    EXPECT_FALSE(frame(321999, false));
    EXPECT_TRUE(frame(322000, false));
    EXPECT_EQ(updates, 2);
    EXPECT_EQ(buzzer.count, 2);
}

TEST_F(ActivityIdleTest, StartingAfterDismissalCancelsExit)
{
    frame(0);
    frame(120000);
    ASSERT_TRUE(consume(Btn::L2));
    frame(120001);
    EXPECT_FALSE(frame(299999, true, false));
    EXPECT_FALSE(frame(400000, true, false));
    screen = Screen::Summary;
    EXPECT_FALSE(frame(500000));
    EXPECT_FALSE(frame(799999));
    EXPECT_TRUE(frame(800000));
}

TEST_F(ActivityIdleTest, AcceptsClickAloneAndLongPressWithoutClick)
{
    frame(0);
    frame(120000);
    EXPECT_TRUE(consume(Btn::R2));
    EXPECT_FALSE(consume(Btn::R2));
    idle = Idle{};
    frame(0);
    frame(120000);
    EXPECT_TRUE(consume(Btn::R1_PRESS));
    EXPECT_TRUE(consume(Btn::R1_RELEASE));
    EXPECT_FALSE(consume(Btn::R1));
}

TEST_F(ActivityIdleTest, OnlyFinishedSummaryTimesOutAndClockCanWrap)
{
    screen = Screen::Summary;
    EXPECT_FALSE(frame(0, false, false));
    EXPECT_FALSE(frame(600000, false, false));
    const uint32_t start = UINT32_MAX - 100;
    EXPECT_FALSE(frame(start, false));
    EXPECT_FALSE(frame(start + 299999, false));
    EXPECT_TRUE(frame(start + 300000, false));
    EXPECT_EQ(updates, 0);
}

TEST_F(ActivityIdleTest, StartingOrLeavingBeforeDeadlineCancels)
{
    frame(0);
    EXPECT_FALSE(frame(120000, true, false));
    screen = Screen::Other;
    EXPECT_FALSE(frame(500000));
    EXPECT_EQ(updates, 0);
}
} // namespace
