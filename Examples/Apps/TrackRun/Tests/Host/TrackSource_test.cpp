// Run::TrackSource: the run's distance, live speed and altitude as the
// service takes them, over generated traces.

#include "OvalTestUtil.hpp"
#include "SessionTestUtil.hpp"
#include "TraceGen.hpp"

#include "Oval/LaneTable.hpp"
#include "Oval/TrackStore.hpp"
#include "Run/TrackSource.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

namespace {

struct Out {
    std::vector<float> totalM;    ///< After each reading
    std::vector<uint8_t> onLine;  ///< After each reading: measured on the lane line
    std::vector<float> speedMps;  ///< After each tick
    float              maxSpeedMps = 0.0f;
    std::vector<float> altM;      ///< After each tick
    float              ascentM = 0.0f;
};

/// Drives a TrackSource as the service does: the pre-run readings prime it,
/// Start at the trace's start in its lane, each command before its reading,
/// each reading, and a 1 Hz tick at each reading's time with the barometer
/// from baroAltM (or none).
Out drive(const TraceGen::Trace& tr, Run::TrackSource& src, const Oval::TrackStore* store = nullptr,
          const std::vector<float>* baroAltM = nullptr,
          const std::function<void(size_t, Run::TrackSource&)>& afterTick = nullptr)
{
    Out o;
    for (size_t i = 0; i < tr.startIndex; ++i) {
        src.prime(tr.samples[i]);
    }
    EXPECT_TRUE(src.start(tr.startMs, tr.startLane, Oval::LaneTable::outdoor(), store));
    size_t cmd = 0;
    bool   paused = false;
    float  asc = 0.0f, desc = 0.0f, lastAlt = NAN;
    for (size_t i = tr.startIndex; i < tr.samples.size(); ++i) {
        for (; cmd < tr.commands.size() && tr.commands[cmd].beforeSample <= i; ++cmd) {
            const TraceGen::Command& c = tr.commands[cmd];
            switch (c.kind) {
                case TraceGen::CmdKind::Pause:   src.pause(c.tMs); paused = true; break;
                case TraceGen::CmdKind::Resume:  src.resume(c.tMs); paused = false; break;
                case TraceGen::CmdKind::SetLane: src.setLane(c.lane, c.tMs); break;
                default: break;   // Run's laps: the Lap button is not the Session's
            }
        }
        src.reading(tr.samples[i]);
        o.totalM.push_back(src.totalM());
        const Oval::Session& ses = src.session();
        o.onLine.push_back(ses.segment() == Oval::Session::Segment::Track && ses.tracker().isRunning()
                                   && ses.tracker().onLine()
                               ? 1
                               : 0);
        if (!paused) {
            Run::Baro b;
            if (baroAltM != nullptr) {
                const float a = (*baroAltM)[i];
                if (std::isfinite(lastAlt)) {
                    asc += a > lastAlt ? a - lastAlt : 0.0f;
                    desc += a < lastAlt ? lastAlt - a : 0.0f;
                }
                lastAlt    = a;
                b.valid    = true;
                b.altM     = a;
                b.ascentM  = asc;
                b.descentM = desc;
            }
            src.tick(tr.samples[i].tMs, b);
            o.speedMps.push_back(src.speedMps());
            o.maxSpeedMps = std::max(o.maxSpeedMps, src.speedMps());
            float alt = NAN;
            o.altM.push_back(src.altitude(alt) ? alt : NAN);
            if (afterTick) {
                afterTick(i, src);
            }
        }
    }
    src.finish();
    o.ascentM = src.ascentM();
    return o;
}

bool neverDecreases(const std::vector<float>& v)
{
    for (size_t i = 0; i < v.size(); ++i) {
        if (!std::isfinite(v[i]) || (i > 0 && v[i] < v[i - 1])) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST(TrackSource, ReacquisitionAddsOnlyFreshClimbToRestoredTotals)
{
    Run::TrackSource src;
    ASSERT_TRUE(src.start(1000, 2, Oval::LaneTable::outdoor(), nullptr));
    src.restoreElevation(20, 12);
    Run::Baro b{};
    b.valid = true;
    b.ascentM = 50;
    b.descentM = 30;
    src.tick(2000, b);
    EXPECT_FLOAT_EQ(src.ascentM(), 20);
    EXPECT_FLOAT_EQ(src.descentM(), 12);
    b.ascentM += 3;
    b.descentM += 2;
    src.tick(3000, b);
    EXPECT_FLOAT_EQ(src.ascentM(), 23);
    EXPECT_FLOAT_EQ(src.descentM(), 14);
}

TEST(TrackSource, TheDistanceFollowsTheLaneAndNeverDecreases)
{
    // Five laps in lane 3 of a track not stored, at 4 m/s: the distance is
    // the lane's (about 15.3 m a lap more than lane 1), and never runs back.
    for (uint32_t seed : {1u, 2u, 3u}) {
        TraceGen::Generator g(TraceGen::Track(), OvalTest::noisy(2.0f), seed);
        g.begin(0.0f, 3);
        g.runLaps(5.0, SessionTest::jog(4.0f));
        const TraceGen::Trace tr = g.finish();
        static Run::TrackSource src;
        src = Run::TrackSource();
        const Out o = drive(tr, src);
        const double lane3M = Oval::LaneTable::outdoor().lapLengthM(3);
        EXPECT_TRUE(neverDecreases(o.totalM)) << "seed " << seed;
        // Until calibration's first fit, after about a lap, the distance is
        // GPS distance, which the generator makes read about 12% over; on the
        // lane line from there.
        const double trueM = 5.0 * lane3M;
        EXPECT_GE(o.totalM.back(), 0.98 * trueM) << "seed " << seed;
        EXPECT_LE(o.totalM.back(), 1.02 * trueM + 0.15 * 1.5 * lane3M) << "seed " << seed;
        // The stretch measured on the line against the true distance run in
        // lane 3 over it: lane 1's line would read 15.3 m a lap short, about
        // 60 m over the four laps after the line starts. Seed sets 0 to 3: the
        // line starts 104 to 130 s in, and the two differ by 6.5 m at most.
        size_t lineAt = SIZE_MAX;
        for (size_t k = 0; k < o.onLine.size() && lineAt == SIZE_MAX; ++k) {
            lineAt = o.onLine[k] != 0 ? k : SIZE_MAX;
        }
        ASSERT_NE(lineAt, SIZE_MAX) << "seed " << seed << ": never on the line";
        const double onLineM = o.totalM.back() - o.totalM[lineAt];
        const double trueOnLineM = tr.truePhysM.back() - tr.truePhysM[tr.startIndex + lineAt];
        std::printf("[ source   ] seed %u: on the line from %.0f s, %.1f m measured, %.1f m run in lane 3\n", seed,
                    (tr.samples[tr.startIndex + lineAt].tMs - tr.startMs) / 1000.0, onLineM, trueOnLineM);
        EXPECT_NEAR(onLineM, trueOnLineM, 10.0) << "seed " << seed << ": the distance on the line";
        // The live speed over the last minute, on average: a single reading
        // carries the GPS noise.
        ASSERT_GT(o.speedMps.size(), 60u);
        float sum = 0.0f;
        for (size_t k = o.speedMps.size() - 60; k < o.speedMps.size(); ++k) {
            sum += o.speedMps[k];
        }
        EXPECT_NEAR(sum / 60.0f, 4.0f, 0.2f) << "seed " << seed << ": the live speed";
    }
}

TEST(TrackSource, ALaneChangeDoesNotShowAsABurstOfPace)
{
    // On a stored track, lane 1 for one and a half laps, the lane set to 4
    // mid-lap, then on: the runner keeps their place on the track and is
    // measured on lane 4's line from there (no jump), so the live speed over
    // the next half minute stays near the running speed, as before the change.
    for (uint32_t seed : {4u, 5u, 6u}) {
        TraceGen::Track tk;
        Oval::TrackStore store;
        SessionTest::storeTrack(store, tk, 0.0, 0.0);
        TraceGen::Generator g(tk, OvalTest::noisy(1.5f), seed);
        g.begin(0.0f, 1);
        g.runLaps(1.5, SessionTest::jog(4.0f));
        g.changeLane(4);
        g.runLaps(1.0, SessionTest::jog(4.0f));
        const TraceGen::Trace tr = g.finish();
        static Run::TrackSource src;
        src = Run::TrackSource();
        const Out o = drive(tr, src, &store);
        EXPECT_TRUE(neverDecreases(o.totalM)) << "seed " << seed;
        size_t change = 0;
        for (const TraceGen::Command& c : tr.commands) {
            change = c.kind == TraceGen::CmdKind::SetLane ? c.beforeSample - tr.startIndex : change;
        }
        ASSERT_GT(change, 30u);
        ASSERT_LT(change, o.onLine.size());
        // Measured on the line either side of the change, so the speed
        // below compares the line's distance, lane 1's and then lane 4's.
        EXPECT_NE(o.onLine[change - 1], 0u) << "seed " << seed << ": on the line before the lane change";
        EXPECT_NE(o.onLine[change], 0u) << "seed " << seed << ": on the line after the lane change";
        float before = 0.0f, after = 0.0f;
        for (size_t k = change - 30; k < change; ++k) {
            before = std::max(before, o.speedMps[k]);
        }
        for (size_t k = change; k < change + 30 && k < o.speedMps.size(); ++k) {
            after = std::max(after, o.speedMps[k]);
        }
        EXPECT_LT(after, before * 1.15f) << "seed " << seed << ": no burst of pace from the lane change";
    }
}

TEST(TrackSource, APauseHoldsTheDistance)
{
    // A minute paused, the runner walking on: the total holds while paused.
    TraceGen::Generator g(TraceGen::Track(), OvalTest::noisy(1.5f), 7);
    g.begin(0.0f, 1);
    g.runLaps(1.0, SessionTest::jog(4.0f));
    g.pause();
    g.run(80.0, SessionTest::jog(1.3f));
    g.resume();
    g.runLaps(1.0, SessionTest::jog(4.0f));
    const TraceGen::Trace tr = g.finish();
    static Run::TrackSource src;
    src = Run::TrackSource();
    const Out o = drive(tr, src);
    EXPECT_TRUE(neverDecreases(o.totalM));
    size_t firstPaused = 0, lastPaused = 0;
    for (size_t i = tr.startIndex; i < tr.samples.size(); ++i) {
        if (tr.pausedAt[i] != 0) {
            firstPaused = firstPaused == 0 ? i : firstPaused;
            lastPaused  = i;
        }
    }
    ASSERT_GT(lastPaused, firstPaused);
    const size_t base = tr.startIndex;
    ASSERT_GT(firstPaused, base) << "a reading before the pause";
    // The first paused reading adds the share of its step run before the
    // pause (under a second at 4 m/s); from there nothing counts.
    EXPECT_LE(o.totalM[firstPaused - base] - o.totalM[firstPaused - 1 - base], 5.0f) << "the step into the pause";
    EXPECT_NEAR(o.totalM[lastPaused - base], o.totalM[firstPaused - base], 0.01f) << "nothing counts while paused";
}

TEST(TrackSource, TheElevationIsHeldOnATrack)
{
    // The barometer wandering by a few metres on a flat track: the record's
    // altitude stays where the run joined the track, and no climb counts.
    TraceGen::Generator g(TraceGen::Track(), OvalTest::noisy(1.5f), 9);
    g.begin(0.0f, 2);
    g.runLaps(4.0, SessionTest::jog(4.0f));
    const TraceGen::Trace tr = g.finish();
    std::vector<float> baro(tr.samples.size());
    for (size_t i = 0; i < baro.size(); ++i) {
        baro[i] = 50.0f + 3.0f * std::sin(static_cast<float>(i) / 20.0f);
    }
    static Run::TrackSource src;
    src = Run::TrackSource();
    const Out o = drive(tr, src, nullptr, &baro);
    ASSERT_FALSE(o.altM.empty());
    const float last = o.altM.back();
    ASSERT_TRUE(std::isfinite(last));
    size_t held = 0;
    for (float a : o.altM) {
        held += a == last ? 1u : 0u;
    }
    EXPECT_GT(held, o.altM.size() / 2) << "held for most of the run";
    EXPECT_LT(o.ascentM, 3.0f) << "the barometer's wander is not climbing on a track";
}

TEST(TrackSource, ALapSavedBeforeTheElevationIsHeldKeepsItsClimb)
{
    // A slope up to the track and a new track: the climb since the join is
    // backed out when the hold begins, at the lock. A lap saved between the
    // join and the hold holds some of that climb, and cannot give it back:
    // the back-out stops there, so the laps add up to the run's ascent.
    TraceGen::Generator g(TraceGen::Track(), OvalTest::noisy(1.5f), 9);
    g.begin(0.0f, 2);
    g.runLaps(4.0, SessionTest::jog(4.0f));
    const TraceGen::Trace tr = g.finish();
    std::vector<float> baro(tr.samples.size());
    for (size_t i = 0; i < baro.size(); ++i) {
        baro[i] = 50.0f + 0.1f * static_cast<float>(i);
    }
    static Run::TrackSource src;
    size_t holdAt = SIZE_MAX;
    src = Run::TrackSource();
    (void)drive(tr, src, nullptr, &baro, [&](size_t i, Run::TrackSource& s) {
        if (holdAt == SIZE_MAX && s.session().holdElevation()) {
            holdAt = i;
        }
    });
    ASSERT_NE(holdAt, SIZE_MAX);
    ASSERT_GT(holdAt, tr.startIndex + 20u);

    // The lap ends ten readings before the hold.
    float lapAsc = -1.0f;
    src = Run::TrackSource();
    const Out o = drive(tr, src, nullptr, &baro, [&](size_t i, Run::TrackSource& s) {
        if (i == holdAt - 10u) {
            lapAsc = s.ascentM();
            s.lapsHold(s.ascentM(), s.descentM());
        }
    });
    ASSERT_GT(lapAsc, 1.0f) << "the lap climbed";
    EXPECT_GE(o.ascentM, lapAsc) << "the run's ascent holds the saved lap's";
    EXPECT_LT(o.ascentM, lapAsc + 3.0f) << "the climb after the lap is backed out";
}

TEST(TrackSource, TheStartScreenFindsAStoredTrack)
{
    TraceGen::Track tk;
    Oval::TrackStore store;
    const uint8_t number = SessionTest::storeTrack(store, tk, 0.0, 0.0);
    ASSERT_NE(number, 0u);

    TraceGen::Generator g(tk, OvalTest::noisy(1.5f), 3);
    g.begin(0.0f, 1);
    g.runLaps(0.2, SessionTest::jog(4.0f));
    const TraceGen::Trace tr = g.finish();
    Run::TrackSource src;
    const uint32_t   now = tr.samples[tr.startIndex].tMs;
    EXPECT_EQ(src.preRun(&store, now).status, Run::PreRun::Status::Unknown) << "no fix yet";
    for (size_t i = 0; i < tr.startIndex; ++i) {
        src.prime(tr.samples[i]);
    }
    const Run::PreRun p = src.preRun(&store, now);
    EXPECT_EQ(p.status, Run::PreRun::Status::Stored);
    EXPECT_EQ(p.trackNumber, number);
    EXPECT_EQ(src.preRun(nullptr, now).status, Run::PreRun::Status::New) << "no stored tracks: a new track";
    // The fixes 9 s old: Start would look nothing up (primeWindowMs), and
    // the screen says so too.
    EXPECT_EQ(src.preRun(&store, now + 9000u).status, Run::PreRun::Status::Unknown) << "fixes too old for Start";
}

static TraceGen::Track movedBy(const TraceGen::Track& t, double eastM, double northM)
{
    Oval::LocalFrame f;
    f.setOrigin(t.centreLat, t.centreLon);
    TraceGen::Track m = t;
    f.toLatLon(Oval::Vec2{static_cast<float>(eastM), static_cast<float>(northM)}, m.centreLat, m.centreLon);
    return m;
}

TEST(TrackSource, TheStatusFollowsTheLaneLine)
{
    // A track not stored, locked on a first visit, left, and joined again on
    // the run's own fit; then four laps of HDOP 3.4 to 3.9, so the visit's
    // own fit can fail its checks and the calibrator reject. The fit in use
    // stays in use, and the line with it: the status says so (Locked), never
    // "not standard" or "calibrating" while the distance is the lane line's.
    for (uint32_t seed = 1; seed <= 3; ++seed) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = SessionTest::randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(3.2f), seed);
        const uint8_t lane = 2;
        g.begin(0.1f, lane);
        g.runLaps(2.5, OvalTest::runner(4.5f));
        g.leaveToRoad();
        const double tauOut = g.tauNow();
        g.road(SessionTest::routeOut(g, lane, 250.0, rng), OvalTest::steady(3.0f));
        const double tauRe = g.tauAfter(tauOut, lane, 90.0);
        g.road({g.trackPointAt(tauRe, lane, 30.0), g.trackPointAt(g.tauAfter(tauRe, lane, -12.0), lane, 20.0),
                g.trackPointAt(tauRe, lane, 0.0)},
               OvalTest::steady(3.0f));
        g.joinTrack(tauRe, lane);
        g.runLaps(0.5, OvalTest::runner(4.5f));
        g.poorHdop(true, 3.4f, 3.9f);
        g.runLaps(4.0, OvalTest::runner(4.5f));
        g.poorHdop(false);
        g.runLaps(2.0, OvalTest::runner(4.5f));
        const TraceGen::Trace tr = g.finish();

        Oval::TrackStore  store;
        Run::TrackSource  src;
        size_t            cmd = 0;
        size_t            onLineReadings = 0;
        for (size_t i = 0; i < tr.samples.size(); ++i) {
            const Oval::Sample& s = tr.samples[i];
            if (i < tr.startIndex) {
                src.prime(s);
                continue;
            }
            if (i == tr.startIndex) {
                src.start(tr.startMs, tr.startLane, Oval::LaneTable::outdoor(), &store);
            }
            while (cmd < tr.commands.size() && tr.commands[cmd].beforeSample <= i) {
                const TraceGen::Command& c = tr.commands[cmd++];
                if (c.kind == TraceGen::CmdKind::SetLane) {
                    src.setLane(c.lane, c.tMs);
                } else if (c.kind == TraceGen::CmdKind::Pause) {
                    src.pause(c.tMs);
                } else {
                    src.resume(c.tMs);
                }
            }
            src.reading(s);
            const Oval::Tracker& T = src.session().tracker();
            if (src.session().segment() == Oval::Session::Segment::Track && T.isRunning() && T.onLine()) {
                ++onLineReadings;
                const Run::CalState cal = src.status(s.tMs).cal;
                ASSERT_TRUE(cal == Run::CalState::Locked || cal == Run::CalState::Stored)
                    << "seed " << seed << ", " << (s.tMs - tr.startMs) / 1000u << " s: status "
                    << static_cast<int>(cal) << " on the line";
            }
        }
        EXPECT_GT(onLineReadings, 0u) << "seed " << seed;
    }
}

TEST(TrackSource, ADroppedPickOnTheLineIsLockedButNotYetSaved)
{
    // A stored neighbour 5 m away, turned 11 to 20 degrees, is picked at
    // Start, lined up and dropped at a check fit: the line can start on that
    // fit before the visit's own calibration locks. The status says Locked
    // (the distance is the lane line's), but fitLocked, which the GUI's
    // "Track locked, saves as" notice follows, waits for the calibration to
    // lock: until then nothing would be saved.
    std::mt19937 rng(PortableRandom::seeded(12345u));
    auto uni = [&](double a, double b) { return PortableRandom::Uniform(a, b)(rng); };
    size_t lineBeforeLock = 0;
    for (int run = 0; run < 600; ++run) {
        const TraceGen::Track real = SessionTest::randomTrack(rng);
        const double bearing = uni(0.0, 6.283185307179586);
        TraceGen::Track other = movedBy(real, 5.0 * PortableMath::cos(bearing), 5.0 * PortableMath::sin(bearing));
        other.headingDeg = static_cast<float>(real.headingDeg + (uni(0.0, 1.0) < 0.5 ? -1.0 : 1.0) * uni(11.0, 20.0));
        const float    sigma = static_cast<float>(uni(2.0, 5.0));
        const uint32_t seed  = rng();
        TraceGen::Generator g(real, OvalTest::noisy(sigma, 0.1f), seed);
        g.begin(static_cast<float>(uni(0.0, 1.0)), 2);
        g.runLaps(4.5, OvalTest::runner(4.5f));
        const TraceGen::Trace tr = g.finish();
        Oval::TrackStore store;
        SessionTest::storeTrack(store, other, 0.0, 0.0);
        Run::TrackSource src;
        for (size_t i = 0; i < tr.samples.size(); ++i) {
            const Oval::Sample& s = tr.samples[i];
            if (i < tr.startIndex) {
                src.prime(s);
                continue;
            }
            if (i == tr.startIndex) {
                src.start(tr.startMs, tr.startLane, Oval::LaneTable::outdoor(), &store);
            }
            src.reading(s);
            const Run::TrackStatus st = src.status(s.tMs);
            const Oval::Tracker&   T  = src.session().tracker();
            const bool calLocked = T.calibrator().stage() == Oval::Calibrator::Stage::Locked;
            if (st.fitLocked) {
                ASSERT_TRUE(calLocked) << "run " << run << ": fitLocked before the calibration locked";
            }
            if (st.segment == Oval::Session::Segment::Track && T.isRunning() && T.onLine() && st.trackNumber == 0
                && !calLocked && T.calibrationStage() == Oval::Tracker::CalStage::None) {
                ++lineBeforeLock;
                ASSERT_EQ(st.cal, Run::CalState::Locked) << "run " << run << ": on the line on a check fit";
                ASSERT_FALSE(st.fitLocked) << "run " << run;
            }
        }
    }
    std::printf("[ dropped  ] readings on the line before the lock: %zu\n", lineBeforeLock);
    // The case arises: some runs measure on the line before the lock (96 to
    // 188 readings over the four seed sets).
    EXPECT_GT(lineBeforeLock, 0u);
}
