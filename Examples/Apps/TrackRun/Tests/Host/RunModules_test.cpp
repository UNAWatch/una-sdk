// The service-side helpers with no SDK (Software/Libs/*/Run): the
// sensor clock, the pace window, the weak GPS flag, the tick log, the split
// buffer and the GPS trace lines.

#include "PortableRandom.hpp"
#include "TraceCsv.hpp"

#include "Oval/PauseLog.hpp"
#include "Run/PaceWindow.hpp"
#include "Run/SensorClock.hpp"
#include "Run/TimeUnwrap.hpp"
#include "Run/TickLog.hpp"
#include "Run/TraceFormat.hpp"
#include "Run/WeakGps.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <random>
#include <sstream>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// SensorClock
// ---------------------------------------------------------------------------

TEST(SensorClock, NeverGoesBackAndStaysWithinTheLatency)
{
    // The sensor clock runs 123456 ms ahead of the system clock. Readings
    // arrive 20 to 300 ms after their timestamp; now() is asked every 100 ms.
    std::mt19937 rng(PortableRandom::seeded(5));
    PortableRandom::UniformInt lat(20, 300);
    Run::SensorClock c;
    const uint32_t ahead = 123456u;
    uint32_t last = 0;
    bool     have = false;
    int32_t  worstLag = 0, worstLead = 0;
    for (uint32_t sys = 1000u; sys < 1000u + 3600u * 1000u; sys += 100u) {
        if (sys % 1000u == 0u) {
            const uint32_t stamp = sys + ahead - static_cast<uint32_t>(lat(rng));
            const int32_t  jump  = c.onSample(stamp, sys);
            if (sys > 1000u) {
                EXPECT_EQ(jump, 0);
            }
        }
        const uint32_t n = c.now(sys);
        if (have) {
            ASSERT_GE(static_cast<int32_t>(n - last), 0) << "now() went back at " << sys;
        }
        have = true;
        last = n;
        if (c.synced()) {
            const int32_t err = static_cast<int32_t>(n - (sys + ahead));
            worstLag  = std::min(worstLag, err);
            worstLead = std::max(worstLead, err);
        }
    }
    // Never ahead of the truth, and never further behind than the latency.
    EXPECT_LE(worstLead, 0);
    EXPECT_GE(worstLag, -300);
}

TEST(TimeUnwrap, TheWatchClocksWrapCarriesOnModulo2To32)
{
    Run::TimeUnwrap u;
    const uint32_t w = Run::TimeUnwrap::kWatchWrapMs;
    EXPECT_EQ(u(w - 2000u), w - 2000u);
    EXPECT_EQ(u(w - 1u), w - 1u);
    EXPECT_EQ(u(0u), w) << "the step after the wrap is 1 ms, not 28 hours";
    EXPECT_EQ(u(1500u), w + 1500u);
    EXPECT_EQ(static_cast<int32_t>(u(1500u) - u(w - 1000u)), 2500) << "a straggler from before the wrap";
    // The next wrap, 48.5 days on, carries on past 2^32.
    for (uint64_t t = 1000000000u; t < w; t += 1000000000u) { // 64-bit: 5e9 would wrap
        EXPECT_EQ(u(static_cast<uint32_t>(t)), w + static_cast<uint32_t>(t));
    }
    EXPECT_EQ(u(w - 1u), w + w - 1u);
    EXPECT_EQ(u(5u), w + w + 5u);
}

TEST(TimeUnwrap, AClockThatWrapsAt2To32PassesThrough)
{
    Run::TimeUnwrap u;
    EXPECT_EQ(u(0xFFFFFF00u), 0xFFFFFF00u);
    EXPECT_EQ(u(0x10u), 0x10u);
    EXPECT_EQ(u(0x20u), 0x20u);
    EXPECT_EQ(u(0x18u), 0x18u) << "slightly out of order: unchanged";
}

TEST(SensorClock, FirstReadingSetsTheOffsetAndReportsTheJump)
{
    Run::SensorClock c;
    EXPECT_EQ(c.now(5000u), 5000u); // the system clock until the first reading
    const int32_t jump = c.onSample(90000u, 5100u);
    EXPECT_EQ(jump, 90000 - 5100);
    EXPECT_EQ(c.now(5100u), 90000u);
}

TEST(SensorClock, FollowsALargerLatencySlowlyAndASmallerOneAtOnce)
{
    Run::SensorClock c;
    c.onSample(10000u, 0u);           // offset 10000
    // The clocks drift: every reading now arrives with 500 ms more latency.
    uint32_t prev = c.now(0u);
    for (uint32_t s = 1u; s <= 100u; ++s) {
        c.onSample(10000u + s * 1000u - 500u, s * 1000u);
        const uint32_t n = c.now(s * 1000u);
        EXPECT_GE(static_cast<int32_t>(n - prev), 0);
        prev = n;
    }
    // 1 ms a second: 100 ms followed after 100 s, not 500.
    EXPECT_EQ(c.offsetMs(), 10000 - 100);
    // A reading with less latency again: taken at once.
    c.onSample(10000u + 101u * 1000u, 101u * 1000u);
    EXPECT_EQ(c.offsetMs(), 10000);
}

// ---------------------------------------------------------------------------
// PaceWindow
// ---------------------------------------------------------------------------

TEST(PaceWindow, SpeedOverTheWindow)
{
    Run::PaceWindow p;
    EXPECT_EQ(p.speedMps(), 0.0f);
    for (uint32_t i = 0; i <= 30; ++i) {
        p.add(1000u * i, 4.0f * static_cast<float>(i));
    }
    EXPECT_NEAR(p.speedMps(), 4.0f, 1e-4f);
}

TEST(PaceWindow, ReadyOnceTheWindowSpansEnough)
{
    // Not ready with no readings, one, or a span under kMinSpanMs; ready
    // from kMinSpanMs on. Standing (the total not moving), it is ready with
    // a speed of 0: a measured speed, not too little data.
    Run::PaceWindow p;
    EXPECT_FALSE(p.ready());
    p.add(1000u, 10.0f);
    EXPECT_FALSE(p.ready());
    p.add(1000u + Run::PaceWindow::kMinSpanMs - 1000u, 10.0f + 12.0f);
    EXPECT_FALSE(p.ready());
    EXPECT_EQ(p.speedMps(), 0.0f);
    p.add(1000u + Run::PaceWindow::kMinSpanMs, 10.0f + 16.0f);
    EXPECT_TRUE(p.ready());
    EXPECT_NEAR(p.speedMps(), 4.0f, 1e-4f);

    Run::PaceWindow still;
    for (uint32_t i = 0; i <= 20; ++i) {
        still.add(1000u * i, 250.0f);
    }
    EXPECT_TRUE(still.ready());
    EXPECT_EQ(still.speedMps(), 0.0f);
}

TEST(PaceWindow, ARebasedJumpDoesNotSpikeTheSpeed)
{
    Run::PaceWindow p;
    float total = 0.0f;
    for (uint32_t i = 0; i <= 20; ++i) {
        p.add(1000u * i, total);
        total += 4.0f;
    }
    // A correction of 150 m lands with one second of running.
    const float before = p.speedMps();
    const float rise   = 4.0f + 150.0f;
    const float jump   = Run::correctionJumpM(rise, 1000u, before, true);
    EXPECT_NEAR(jump, 150.0f - 1.0f - 2.0f, 1e-3f); // 25% and 2 m of slack stay as running
    total += 150.0f;
    p.add(21000u, total);
    p.rebase(jump);
    EXPECT_LT(p.speedMps(), 4.0f * 1.3f);
}

TEST(PaceWindow, RunningIsNotAJumpUnlessForced)
{
    EXPECT_EQ(Run::correctionJumpM(6.0f, 1000u, 4.0f, false), 0.0f);
    EXPECT_EQ(Run::correctionJumpM(11.9f, 1000u, 4.0f, false), 0.0f);
    EXPECT_GT(Run::correctionJumpM(40.0f, 1000u, 4.0f, false), 30.0f);
    EXPECT_EQ(Run::correctionJumpM(-3.0f, 1000u, 4.0f, true), 0.0f);
}

// ---------------------------------------------------------------------------
// WeakGps
// ---------------------------------------------------------------------------

TEST(WeakGps, WeakAfterTenSecondsWithoutAGoodReading)
{
    Run::WeakGps w;
    EXPECT_FALSE(w.weak(0u));
    w.add(1000u, true, 1.0f, 4.0f);
    for (uint32_t t = 2000u; t <= 11000u; t += 1000u) {
        w.add(t, true, 5.0f, 4.0f); // HDOP over the limit
        EXPECT_FALSE(w.weak(t)) << t;
    }
    w.add(12000u, true, 5.0f, 4.0f);
    EXPECT_TRUE(w.weak(12000u));
    w.add(13000u, true, -1.0f, 4.0f); // no HDOP counts as good
    EXPECT_FALSE(w.weak(13000u));
    EXPECT_TRUE(w.weak(23001u)) << "no reading at all for over 10 s";
    w.reset();
    w.add(0u, false, 1.0f, 4.0f);
    EXPECT_TRUE(w.weak(10001u)) << "no fix";
}

// ---------------------------------------------------------------------------
// TickLog
// ---------------------------------------------------------------------------

namespace {

// A tick a second from fromS to toS (seconds), climbing 0.5 m a second from
// 100 m at 0 s.
void climb(Run::TickLog& log, uint32_t fromS, uint32_t toS)
{
    for (uint32_t s = fromS; s <= toS; ++s) {
        const float up = 0.5f * static_cast<float>(s);
        log.add(1000u * s, 100.0f + up, up, 0.25f * up);
    }
}

} // namespace

TEST(TickLog, ClimbSinceALateJoinIsBackedOutAndFlattened)
{
    Run::TickLog log;
    float asc = 0.0f, desc = 0.0f, alt = 0.0f;
    EXPECT_FALSE(log.since(0u, asc, desc, alt)) << "nothing logged";
    climb(log, 0u, 99u);
    EXPECT_EQ(log.count(), 100u);

    // Joined at 60.5 s: from the tick at 60 s, the last at or before it.
    ASSERT_TRUE(log.since(60500u, asc, desc, alt));
    EXPECT_NEAR(asc, 19.5f, 0.051f);
    EXPECT_NEAR(desc, 4.9f, 0.051f);
    EXPECT_NEAR(alt, 130.0f, 1e-3f);

    log.flattenFrom(60500u, alt);
    ASSERT_TRUE(log.since(60500u, asc, desc, alt));
    EXPECT_NEAR(asc, 0.0f, 1e-3f) << "no climb after the join";
    EXPECT_NEAR(desc, 0.0f, 1e-3f);
    EXPECT_NEAR(alt, 130.0f, 1e-3f) << "the tick at the join keeps its altitude";
    ASSERT_TRUE(log.since(80000u, asc, desc, alt));
    EXPECT_NEAR(asc, 0.0f, 1e-3f);
    EXPECT_NEAR(alt, 130.0f, 1e-3f) << "later ticks take the join's altitude";
    ASSERT_TRUE(log.since(59000u, asc, desc, alt));
    EXPECT_NEAR(asc, 0.5f, 0.051f) << "the ticks before the join keep their climb";
    EXPECT_NEAR(alt, 129.5f, 1e-3f);

    // Climb after the flattening counts from the level it left.
    log.add(100000u, 140.0f, 30.0f + 3.0f, 0.0f);
    ASSERT_TRUE(log.since(60000u, asc, desc, alt));
    EXPECT_NEAR(asc, 3.0f, 0.051f);
}

TEST(TickLog, AJoinBeforeTheOldestTickCountsFromThatTick)
{
    Run::TickLog log;
    const uint32_t n = Run::TickLog::kSize + 100u;
    climb(log, 0u, n - 1u); // ticks 0 to 99 s have left
    EXPECT_EQ(log.count(), Run::TickLog::kSize);

    float asc = 0.0f, desc = 0.0f, alt = 0.0f;
    ASSERT_TRUE(log.since(10000u, asc, desc, alt));
    const float span = 0.5f * static_cast<float>(n - 1u - 100u);
    EXPECT_NEAR(asc, span, 0.051f) << "from the oldest tick kept, 100 s";
    EXPECT_NEAR(alt, 150.0f, 1e-3f);

    // Flattened from there, every tick kept is the join's: the oldest takes
    // its altitude too, as it is after the join.
    log.flattenFrom(10000u, 123.0f);
    ASSERT_TRUE(log.since(10000u, asc, desc, alt));
    EXPECT_NEAR(asc, 0.0f, 1e-3f);
    EXPECT_NEAR(desc, 0.0f, 1e-3f);
    EXPECT_NEAR(alt, 123.0f, 1e-3f);
}

TEST(TickLog, AscentIsRightAcrossItsModulo)
{
    // Ascent and descent are kept in decimetres modulo 65536 (6553.6 m):
    // the climb since a tick is right across the wrap.
    Run::TickLog log;
    log.add(1000u, 10.0f, 6550.0f, 6553.0f);
    log.add(2000u, 10.0f, 6555.0f, 6554.0f);
    log.add(3000u, 10.0f, 6560.0f, 6560.5f);
    float asc = 0.0f, desc = 0.0f, alt = 0.0f;
    ASSERT_TRUE(log.since(1000u, asc, desc, alt));
    EXPECT_NEAR(asc, 10.0f, 0.051f);
    EXPECT_NEAR(desc, 7.5f, 0.051f);
    log.flattenFrom(2000u, 10.0f);
    ASSERT_TRUE(log.since(1000u, asc, desc, alt));
    EXPECT_NEAR(asc, 5.0f, 0.051f);
    EXPECT_NEAR(desc, 1.0f, 0.051f);
}

TEST(TickLog, TheSensorClockWrapping)
{
    // Ticks either side of the 32-bit sensor clock's wrap stay in order; a
    // tick not after the newest is ignored.
    Run::TickLog log;
    const uint32_t t0 = 0xFFFFFFFFu - 2500u;
    for (uint32_t s = 0; s < 6; ++s) {
        log.add(t0 + 1000u * s, 100.0f + static_cast<float>(s), static_cast<float>(s), 0.0f);
    }
    log.add(t0 + 4000u, 0.0f, 99.0f, 0.0f); // not after the newest
    log.add(t0, 0.0f, 99.0f, 0.0f);
    EXPECT_EQ(log.count(), 6u);
    float asc = 0.0f, desc = 0.0f, alt = 0.0f;
    ASSERT_TRUE(log.since(t0 + 1500u, asc, desc, alt)); // before the wrap: the tick at t0 + 1 s
    EXPECT_NEAR(asc, 4.0f, 0.051f);
    EXPECT_NEAR(alt, 101.0f, 1e-3f);
    ASSERT_TRUE(log.since(t0 + 3000u, asc, desc, alt)); // after it
    EXPECT_NEAR(asc, 2.0f, 0.051f);
    EXPECT_NEAR(alt, 103.0f, 1e-3f);
    log.flattenFrom(t0 + 2000u, 102.0f);
    ASSERT_TRUE(log.since(t0 + 2000u, asc, desc, alt));
    EXPECT_NEAR(asc, 0.0f, 1e-3f);
    ASSERT_TRUE(log.since(t0 + 1000u, asc, desc, alt));
    EXPECT_NEAR(asc, 1.0f, 0.051f) << "the tick before the wrap kept its climb";
}

TEST(TraceFormat, FixedDecimals)
{
    char b[32];
    auto f = [&](double v, int d) { const size_t n = Run::TraceFormat::fixed(b, sizeof b, v, d); return std::string(b, n); };
    EXPECT_EQ(f(55.9496536, 7), "55.9496536");
    EXPECT_EQ(f(-3.18996914, 7), "-3.1899691");
    EXPECT_EQ(f(0.004, 2), "0.00");
    EXPECT_EQ(f(-0.004, 2), "0.00");
    EXPECT_EQ(f(1234.5, 0), "1235");
    EXPECT_EQ(f(9.9951, 2), "10.00");
    EXPECT_EQ(Run::TraceFormat::fixed(b, sizeof b, std::nan(""), 2), 0u);
}

TEST(TraceFormat, WatchLinesReadBackWithTheHostReader)
{
    std::string text;
    char line[Run::TraceFormat::kMaxLineBytes];
    auto put = [&](size_t n) { ASSERT_GT(n, 0u); text.append(line, n); };
    put(Run::TraceFormat::versionLine(line, sizeof line));
    put(Run::TraceFormat::metaLine(line, sizeof line, "start_ms", 1005500u));
    put(Run::TraceFormat::metaLine(line, sizeof line, "lane", 2u));
    put(Run::TraceFormat::metaLine(line, sizeof line, "store", "track v=1 n=1 lat=55.9 crc=0"));
    put(Run::TraceFormat::columnsLine(line, sizeof line));
    Run::TraceFormat::Row r;
    r.tMs = 1004000u; r.fix = true; r.lat = 55.9496536f; r.lon = -3.1899691f; r.altM = 50.1f; r.hdop = 0.8f;
    r.mode = "pre"; r.lane = 2;
    put(Run::TraceFormat::rowLine(line, sizeof line, r));
    r.tMs = 1006000u; r.gpsDistM = 1234.5f; r.trackDistM = 0.0f; r.lap = 0; r.mode = "gps"; r.segment = "track";
    put(Run::TraceFormat::rowLine(line, sizeof line, r));
    put(Run::TraceFormat::actionLine(line, sizeof line, "lap_press", 1006500u));
    r.tMs = 1007000u; r.fix = false; r.hdop = -1.0f; r.altM = std::nanf(""); r.trackDistM = 3.25f; r.lap = 1;
    r.mode = "cal"; r.segment = "track";
    put(Run::TraceFormat::rowLine(line, sizeof line, r));

    std::istringstream in(text);
    TraceCsv::File f;
    std::string err;
    ASSERT_TRUE(TraceCsv::parse(in, f, err)) << err;
    EXPECT_EQ(f.version, 2);
    EXPECT_EQ(f.metaValue("start_ms"), "1005500");
    EXPECT_EQ(f.metaValue("store"), "track v=1 n=1 lat=55.9 crc=0");
    ASSERT_EQ(f.rows.size(), 3u);
    EXPECT_EQ(f.rows[0].s.tMs, 1004000u);
    EXPECT_NEAR(f.rows[0].s.lat, 55.9496536, 1e-7);
    EXPECT_NEAR(f.rows[0].s.hdop, 0.8f, 1e-6f);
    EXPECT_EQ(f.rows[0].mode, "pre");
    EXPECT_FALSE(std::isfinite(f.rows[0].s.gpsDistM));
    EXPECT_NEAR(f.rows[1].s.gpsDistM, 1234.5f, 1e-3f);
    EXPECT_EQ(f.rows[1].lap, 0);
    EXPECT_FALSE(f.rows[2].s.fix);
    EXPECT_LT(f.rows[2].s.hdop, 0.0f);
    EXPECT_NEAR(f.rows[2].trackDistM, 3.25f, 1e-4f);
    EXPECT_EQ(f.rows[2].lane, 2);
}

// ---------------------------------------------------------------------------
// PauseLog
// ---------------------------------------------------------------------------

TEST(PauseLog, SpansWithSeveralPausesCountEachOne)
{
    // Pauses at 1.5 to 2 s and 3 to 4 s.
    Oval::PauseLog p;
    p.pause(1500);
    p.resume(2000);
    p.pause(3000);
    p.resume(4000);
    EXPECT_EQ(p.pausedIn(1000, 5000), 1500u);
    EXPECT_FLOAT_EQ(p.activeShare(1000, 5000), 2500.0f / 4000.0f) << "both pauses, not only the latest";
    EXPECT_FLOAT_EQ(p.activeShare(2000, 3000), 1.0f);
    EXPECT_FLOAT_EQ(p.activeShare(3200, 3800), 0.0f);
    EXPECT_EQ(p.pausedBefore(0, 1000), 0u) << "no pause had begun";
    EXPECT_EQ(p.pausedBefore(0, 1750), 250u);
    EXPECT_EQ(p.pausedBefore(0, 3500), 1000u);
    EXPECT_EQ(p.pausedBefore(0, 6000), 1500u);
    EXPECT_TRUE(p.pausedAt(1600));
    EXPECT_FALSE(p.pausedAt(2500));

    // One in force: open to the time asked about.
    p.pause(7000);
    EXPECT_EQ(p.pausedIn(6000, 8000), 1000u);
    EXPECT_EQ(p.pausedBefore(0, 9000), 3500u);
    EXPECT_TRUE(p.pausedAt(7500));
}

TEST(PauseLog, AcrossTheClocksWrap)
{
    Oval::PauseLog p;
    const uint32_t t0 = 0xFFFFFFFFu - 500u;
    p.pause(t0);
    p.resume(t0 + 1000u);   // wraps
    EXPECT_EQ(p.pausedIn(t0 - 1000u, t0 + 2000u), 1000u);
    EXPECT_FLOAT_EQ(p.activeShare(t0 - 1000u, t0 + 1000u), 0.5f);
}
