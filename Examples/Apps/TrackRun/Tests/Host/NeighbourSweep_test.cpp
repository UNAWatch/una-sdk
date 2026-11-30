// A stored neighbour track picked by mistake (docs/OVAL.md).
//
// The runner is on one track; the store holds another 40 or 60 m away, turned
// 15 to 50 degrees (a warm-up track beside the main one), and that is the one
// picked. It must be dropped: while lining it up, or once it is found turned
// from the track run. What was measured while it was in use stays, then GPS
// distance and calibration as a new track. The checks: how often it is kept
// (at most 1 run in 100), what was measured on it against the distance run
// over the same readings, and that no distance run is lost over the visit.
//
// TRACKRUN_NEIGHBOUR_RUNS sets the runs per distance (300 by default).

#include "OvalTestUtil.hpp"
#include "SessionTestUtil.hpp"

#include "Oval/LaneTable.hpp"
#include "Oval/Session.hpp"
#include "Oval/TrackStore.hpp"
#include "Oval/Tracker.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

using namespace OvalTest;

namespace {

TraceGen::Track movedBy(const TraceGen::Track& t, double e, double n)
{
    Oval::LocalFrame f;
    f.setOrigin(t.centreLat, t.centreLon);
    TraceGen::Track m = t;
    f.toLatLon(Oval::Vec2{static_cast<float>(e), static_cast<float>(n)}, m.centreLat, m.centreLon);
    return m;
}

// How far the distance may fall short of the distance run over a visit
// (GPS distance before the line over-reads, so a visit with nothing lost ends
// at or above the distance run, less what the line may miss by: up to 32 m
// on a stored track lined up with the day's GPS, ReturnVisit_test).
constexpr double kLostTolM = 32.0;

} // namespace

TEST(NeighbourSweep, TurnedNeighbourAt40And60m)
{
    const int total = static_cast<int>(envNumber("TRACKRUN_NEIGHBOUR_RUNS", 300));
    for (double apart : {40.0, 60.0}) {
        std::mt19937 rng(PortableRandom::seeded(20261028u + static_cast<uint32_t>(apart)));
        auto uni  = [&](double a, double b) { return PortableRandom::Uniform(a, b)(rng); };
        auto pick = [&](int a, int b) { return PortableRandom::UniformInt(a, b)(rng); };
        size_t kept = 0, dropped = 0, onWrong = 0, lostRuns = 0, decreases = 0;
        std::vector<double> wrongM, wrongErr, lost;
        for (int run = 0; run < total; ++run) {
            TraceGen::Track real;
            real.headingDeg  = static_cast<float>(uni(0.0, 180.0));
            real.kerbRadiusM = static_cast<float>(uni(35.0, 38.0));
            real.centreLat   = uni(-55.0, 60.0);
            real.centreLon   = uni(-170.0, 170.0);
            const double bearing = uni(0.0, 2.0 * 3.14159265358979);
            const double turn    = uni(15.0, 50.0);
            const double sign    = pick(0, 1) == 0 ? -1.0 : 1.0;
            TraceGen::Track other = movedBy(real, apart * PortableMath::cos(bearing), apart * PortableMath::sin(bearing));
            other.headingDeg  = static_cast<float>(real.headingDeg + sign * turn);
            other.kerbRadiusM = static_cast<float>(uni(35.0, 38.0));

            const uint8_t lane  = static_cast<uint8_t>(pick(1, 8));
            const float   speed = static_cast<float>(uni(3.5, 6.0));
            const float   sigma = static_cast<float>(uni(2.0, 5.0));
            TraceGen::Noise n = noisy(sigma, static_cast<float>(uni(0.05, 0.15)));
            const uint32_t seed = rng();
            const float    from = static_cast<float>(uni(0.0, 1.0));
            TraceGen::Generator g(real, n, seed);
            g.begin(from, lane);
            g.runLaps(4.5, runner(speed));
            const TraceGen::Trace tr = g.finish();

            const Oval::TrackModel stored = Replay::truthModel(other);
            size_t dropAt = SIZE_MAX;
            const Replay::TrackerResult r = Replay::runTracker(tr, Oval::LaneTable::outdoor(), Oval::Config(), &stored,
                [&dropAt](size_t i, Oval::Tracker& t) {
                    if (dropAt == SIZE_MAX && t.alignment().abandoned) {
                        dropAt = i;
                    }
                });
            decreases += r.decreases;
            const double lostM = tr.truePhysM.back() - r.finalTotal;
            lost.push_back(lostM);
            if (r.alignment.abandoned) {
                ++dropped;
                // Measured on the wrong track's line before it was dropped:
                // made up to GPS distance from where that line started, as on
                // a track not stored, at the drop.
                if (r.lineAt != SIZE_MAX && r.lineAt < dropAt) {
                    ++onWrong;
                    const double m = static_cast<double>(r.total[dropAt]) - r.total[r.lineAt];
                    wrongM.push_back(m);
                    wrongErr.push_back(m - (static_cast<double>(r.odo[dropAt]) - r.odo[r.lineAt]));
                }
            } else {
                ++kept;
                std::printf("[ neighbour]   kept: %.0f m, run %d, turned %+.0f deg, lane %u, %.1f m/s, %.1f m noise; "
                            "turn found %.1f deg (se %.1f), offset %.1f m, scale %.1f m, lined up after %.0f m; "
                            "confirmed by %d; %.1f m against %.1f m run\n",
                            apart, run, sign * turn, lane, speed, sigma, r.alignment.turnDeg, r.alignment.turnSeDeg,
                            Oval::length(r.alignment.offset), r.alignment.scaleM, r.alignment.endM,
                            r.alignment.confirmedBy, r.finalTotal, tr.truePhysM.back());
            }
            if (lostM > kLostTolM) {
                ++lostRuns;
                std::printf("[ neighbour]   distance lost: %.0f m, run %d, turned %+.0f deg, lane %u, %.1f m/s, %.1f m "
                            "noise: %.1f m against %.1f m run (GPS %.1f m); %s at reading %zu, line from %zu\n",
                            apart, run, sign * turn, lane, speed, sigma, r.finalTotal, tr.truePhysM.back(),
                            r.odo.back(), r.alignment.abandoned ? (r.alignment.turned ? "dropped as turned"
                                                                                     : "dropped lining up")
                                                                : "kept",
                            dropAt, r.lineAt);
            }
        }
        std::printf("[ neighbour] %.0f m apart, %d runs: dropped %zu (%zu after measuring on its line), kept %zu "
                    "(%.1f%%); %zu runs lost over %.0f m\n",
                    apart, total, dropped, onWrong, kept, 100.0 * kept / total, lostRuns, kLostTolM);
        printStats("measured on the wrong line (m)", wrongM);
        printStats("  less the GPS distance (m)", wrongErr);
        printStats("distance run less the total (m)", lost);
        EXPECT_EQ(decreases, 0u) << apart << " m";
        EXPECT_LE(kept * 100, static_cast<size_t>(total)) << apart << " m: kept in over 1% of runs";
        EXPECT_EQ(lostRuns, 0u) << apart << " m: runs that lost distance";
        // At least the GPS distance (to a reading's rounding), and more only
        // where the wrong line gave more.
        for (double e : wrongErr) {
            EXPECT_GE(e, -0.5) << apart << " m: the wrong line's stretch is short of GPS distance";
        }
        EXPECT_LE(worstAbs(wrongErr), kLostTolM) << apart << " m: measured on the wrong line";
    }
}

TEST(NeighbourSweep, SessionEndsOnTheRightTrack)
{
    // A warm-up track W 40 m from the main track M, turned 30 degrees, and
    // Start pressed on M where W's centre is the nearer: W is picked. With
    // only W stored, the run is a new track and W is left alone; with both
    // stored, the run ends on M. Either way the run ends measured on M's
    // line, within what the line may miss by, and no distance run is lost.
    const Oval::LaneTable table = Oval::LaneTable::outdoor();
    size_t runs = 0, right = 0, restarted = 0;
    std::vector<double> lastRunErr, lost;
    for (int both = 0; both < 2; ++both) {
        for (uint32_t seed = 1; seed <= 10; ++seed) {
            std::mt19937 rng(PortableRandom::seeded(4000u + seed));
            auto uni = [&](double a, double b) { return PortableRandom::Uniform(a, b)(rng); };
            TraceGen::Track m;
            m.headingDeg = static_cast<float>(uni(0.0, 180.0));
            const double bearing = uni(0.0, 2.0 * 3.14159265358979);
            TraceGen::Track w = movedBy(m, 40.0 * PortableMath::cos(bearing), 40.0 * PortableMath::sin(bearing));
            w.headingDeg = m.headingDeg + (seed % 2 == 0 ? 30.0f : -30.0f);
            const Oval::TrackModel wm = Replay::truthModel(w);
            const Oval::TrackModel mm = Replay::truthModel(m);
            const uint8_t lane  = static_cast<uint8_t>(1 + seed % 8);
            const float   speed = static_cast<float>(uni(3.5, 5.5));
            const TraceGen::Noise n = noisy(static_cast<float>(uni(2.0, 4.0)));

            // A start on M nearer W's centre than M's.
            float from = -1.0f;
            for (int k = 0; k < 40 && from < 0.0f; ++k) {
                TraceGen::Generator probe(m, n, seed);
                probe.begin(0.025f * static_cast<float>(k), lane);
                const TraceGen::Trace pt = probe.finish();
                Oval::LocalFrame f;
                f.setOrigin(pt.startLat, pt.startLon);
                if (Oval::length(f.toLocal(wm.centreLat(), wm.centreLon()))
                    < Oval::length(f.toLocal(mm.centreLat(), mm.centreLon())) - 5.0f) {
                    from = 0.025f * static_cast<float>(k);
                }
            }
            ASSERT_GE(from, 0.0f) << "seed " << seed;

            Oval::TrackStore store;
            const uint8_t wNum = store.saveNew(wm, Oval::FitQuality{3.0f, 0.5f}, 1760000000u).number;
            const uint8_t mNum = both ? store.saveNew(mm, Oval::FitQuality{3.0f, 0.5f}, 1760000000u).number : 0;

            TraceGen::Generator g(m, n, 5000u + seed);
            g.begin(from, lane);
            g.runLaps(4.5, runner(speed));
            const TraceGen::Trace tr = g.finish();
            const Replay::SessionResult r = Replay::runSession(tr, table, Oval::Config(), &store);

            // The last stretch on the line (M's, by the end) against the
            // distance run over it, and the visit's total against the run.
            const std::vector<SessionTest::LineRun> lr = SessionTest::lineRuns(tr, r);
            const bool   endsOnLine = !lr.empty() && lr.back().to == tr.samples.size() - 1;
            const double lastErr    = lr.empty() ? 0.0 : lr.back().errM;
            const double lostM      = tr.truePhysM.back() - r.finalTotal;
            lastRunErr.push_back(lastErr);
            lost.push_back(lostM);
            const bool distOk = r.decreases == 0 && endsOnLine && std::fabs(lastErr) <= kLostTolM && lostM <= kLostTolM;
            const bool onM = both ? (r.outcomeNumber == mNum
                                     && (r.outcome.kind == Oval::StoreOutcome::Kind::Updated
                                         || r.outcome.kind == Oval::StoreOutcome::Kind::Unchanged))
                                  : (r.outcome.kind == Oval::StoreOutcome::Kind::New && r.outcomeNumber != wNum);
            ++runs;
            right += distOk && onM ? 1 : 0;
            restarted += both && r.trackNumbers.size() >= 2 && r.trackNumbers[1] == mNum ? 1 : 0;
            // W picked at Start, from the first reading; with W only, no other
            // stored track is ever in use.
            ASSERT_FALSE(r.trackNumbers.empty()) << (both ? "both" : "W only") << " seed " << seed;
            EXPECT_EQ(r.trackNumbers[0], wNum) << (both ? "both" : "W only") << " seed " << seed << ": W picked at Start";
            if (!both) {
                for (uint8_t number : r.trackNumbers) {
                    EXPECT_TRUE(number == wNum || number == 0) << "W only, seed " << seed << ": track " << int(number);
                }
            }
            std::string seq;
            for (uint8_t number : r.trackNumbers) {
                seq += " " + std::to_string(number);
            }
            std::printf("[ neighbour] session, %s stored, seed %u: tracks in use%s\n", both ? "W and M" : "W only", seed,
                        seq.c_str());
            std::printf("[ neighbour] session, %s stored, seed %u: %.1f m against %.1f m run, last line stretch "
                        "%+.1f m%s; outcome %d for track %u\n",
                        both ? "W and M" : "W only", seed, r.finalTotal, tr.truePhysM.back(), lastErr,
                        distOk ? "" : " (wrong)", static_cast<int>(r.outcome.kind), r.outcomeNumber);
            EXPECT_EQ(r.decreases, 0u) << (both ? "both" : "W only") << " seed " << seed;
            EXPECT_TRUE(endsOnLine) << (both ? "both" : "W only") << " seed " << seed;
            EXPECT_LE(std::fabs(lastErr), kLostTolM) << (both ? "both" : "W only") << " seed " << seed;
            EXPECT_LE(lostM, kLostTolM) << "distance lost: " << (both ? "both" : "W only") << " seed " << seed;
            EXPECT_TRUE(onM) << (both ? "both" : "W only") << " seed " << seed << ": outcome "
                             << static_cast<int>(r.outcome.kind) << " for track " << int(r.outcomeNumber);
        }
    }
    printStats("session: last line stretch error (m)", lastRunErr);
    printStats("session: distance run less total (m)", lost);
    std::printf("[ neighbour] session: %zu of %zu runs right; with both stored, %zu of 10 started again on M, the "
                "rest matched to it at the end\n",
                right, runs, restarted);
    // Seed sets 0 to 3: 8 or 9 of the 10 started again on M.
    EXPECT_GE(restarted, 6u) << "with both stored, runs started again on M";
}

TEST(NeighbourSweep, UpdateTiming)
{
    // The neighbour checks' work in one Session::update(), timed on this PC (Release):
    // a turn test (every 30 m on an unconfirmed stored track), the drop of a
    // turned neighbour, and the restart on the other stored track with its
    // replay from Start. Compare with the worst of every other reading's
    // update, timed here the same way.
    if (std::getenv("TRACKRUN_BENCH") == nullptr) {
        GTEST_SKIP() << "set TRACKRUN_BENCH=1 (Release build) to time Session::update()";
    }
    double worstTurn = 0.0, worstDrop = 0.0, worstRestart = 0.0, worstPlain = 0.0;
    size_t turns = 0, drops = 0, restarts = 0;
    for (int both = 0; both < 2; ++both) {
        for (uint32_t seed = 1; seed <= 20; ++seed) {
            std::mt19937 rng(PortableRandom::seeded(6000u + seed));
            auto uni = [&](double a, double b) { return PortableRandom::Uniform(a, b)(rng); };
            TraceGen::Track m;
            m.headingDeg = static_cast<float>(uni(0.0, 180.0));
            const double bearing = uni(0.0, 2.0 * 3.14159265358979);
            TraceGen::Track w = movedBy(m, 40.0 * PortableMath::cos(bearing), 40.0 * PortableMath::sin(bearing));
            w.headingDeg = m.headingDeg + (seed % 2 == 0 ? 30.0f : -30.0f);
            Oval::TrackStore store;
            store.saveNew(Replay::truthModel(w), Oval::FitQuality{3.0f, 0.5f}, 1760000000u);
            if (both) {
                store.saveNew(Replay::truthModel(m), Oval::FitQuality{3.0f, 0.5f}, 1760000000u);
            }
            // Start anywhere on M, lane 8: stores where W is picked are the
            // ones timed.
            TraceGen::Generator g(m, noisy(3.0f), 7000u + seed);
            g.begin(static_cast<float>(uni(0.0, 1.0)), 8);
            g.runLaps(4.5, runner(4.5f));
            const TraceGen::Trace tr = g.finish();
            static Oval::Session s;
            s = Oval::Session();
            for (size_t i = 0; i < tr.samples.size(); ++i) {
                if (i < tr.startIndex) {
                    s.prime(tr.samples[i]);
                    continue;
                }
                if (i == tr.startIndex) {
                    s.start(tr.startMs, tr.startLane, Oval::LaneTable::outdoor(), &store);
                }
                const Oval::Tracker::Alignment before = s.tracker().alignment();
                const uint8_t number = s.trackNumber();
                const auto t0 = std::chrono::steady_clock::now();
                (void)s.update(tr.samples[i]);
                const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
                const Oval::Tracker::Alignment& after = s.tracker().alignment();
                if (number != 0 && s.trackNumber() != number && s.trackNumber() != 0) {
                    ++restarts;
                    worstRestart = std::max(worstRestart, us);
                } else if (after.turned && !before.turned) {
                    ++drops;
                    worstDrop = std::max(worstDrop, us);
                } else if (after.turnDeg != before.turnDeg || after.turnSeDeg != before.turnSeDeg) {
                    ++turns;
                    worstTurn = std::max(worstTurn, us);
                } else {
                    worstPlain = std::max(worstPlain, us);
                }
            }
        }
    }
    std::printf("[ timing   ] on this PC: %zu turn tests, worst %.0f us; %zu turned drops, worst %.0f us; "
                "%zu restarts on the other stored track, worst %.0f us; every other reading, worst %.0f us\n",
                turns, worstTurn, drops, worstDrop, restarts, worstRestart, worstPlain);
    EXPECT_GT(turns, 0u);
}
