// Oval::Session: randomised road and track runs (docs/OVAL.md).
//
// Each run is one of: road to a stored track and back (joined and left by
// itself), road to a track not stored and back (the runner sets the lane on
// arriving), a run on a track only (a lane at Start), or road only (no lane,
// with loops that must not look like a track). Lane 1 to 8, noise 2 to 5 m, a
// random day's GPS offset for stored tracks, random speeds, entry points and
// road routes. Each is checked for its segments and their times, for the
// distance on the lane line against the true distance run, and for the road
// and the total against the GPS distance where the run was not on the line.
// The time the Session places each join and exit against the true one and
// the road's error are checked as well (the limits are below). The entry to
// a stored track (how long after the true entry the Session noticed it) is
// printed only: with the day's offset it grows to minutes. TRACKRUN_SESSION_RUNS
// and TRACKRUN_SESSION_SEED change the count and the seed.

#include "SessionTestUtil.hpp"


#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace SessionTest;
using Oval::Session;
using TraceGen::Pt;

namespace {

enum class Kind : uint8_t { Stored, NotStored, TrackOnly, RoadOnly };

const char* kindName(Kind k)
{
    switch (k) {
    case Kind::Stored:    return "stored";
    case Kind::NotStored: return "not stored";
    case Kind::TrackOnly: return "track only";
    case Kind::RoadOnly:  return "road only";
    }
    return "?";
}

uint32_t envU(const char* name, uint32_t dflt)
{
    return OvalTest::envSeed(name, dflt);
}

uint32_t envRuns(const char* name, uint32_t dflt)
{
    return OvalTest::envNumber(name, dflt);
}

struct SweepRun {
    Kind            kind   = Kind::RoadOnly;
    uint8_t         lane   = 1;
    float           noise  = 3.0f;
    double          offE   = 0.0;
    double          offN   = 0.0;
    bool            stored = false; // a stored track for this track
    const char*     loop   = "";    // road only: the loop on the way
    TraceGen::Track tk;
    TraceGen::Trace tr;
};

SweepRun makeRun(uint32_t seed, double maxOffsetM)
{
    std::mt19937 rng(PortableRandom::seeded(seed));
    PortableRandom::Uniform u01(0.0, 1.0);
    SweepRun run;
    const double k = u01(rng);
    run.kind  = k < 0.35 ? Kind::Stored : (k < 0.6 ? Kind::NotStored : (k < 0.8 ? Kind::TrackOnly : Kind::RoadOnly));
    run.lane  = static_cast<uint8_t>(1 + static_cast<int>(8.0 * u01(rng)) % 8);
    run.noise = static_cast<float>(2.0 + 3.0 * u01(rng));
    const double offM = maxOffsetM * u01(rng), offA = 2.0 * kPi * u01(rng);
    run.offE = offM * PortableMath::cos(offA);
    run.offN = offM * PortableMath::sin(offA);
    run.tk   = randomTrack(rng);
    run.stored = run.kind == Kind::Stored || (run.kind == Kind::TrackOnly && u01(rng) < 0.5);

    TraceGen::Generator g(run.tk, OvalTest::noisy(run.noise), seed);
    const float  trackMps = static_cast<float>(3.5 + 2.5 * u01(rng));
    const float  roadMps  = static_cast<float>(2.8 + 1.2 * u01(rng));
    const double laps     = 3.0 + std::floor(5.0 * u01(rng)); // 3 to 7 whole laps, then 120 to 280 m
    const double tail     = 120.0 + 160.0 * u01(rng);
    const double roadIn   = 600.0 + 1900.0 * u01(rng);
    const double roadOut  = 600.0 + 1900.0 * u01(rng);

    switch (run.kind) {
    case Kind::Stored:
    case Kind::NotStored: {
        const double tauIn = 4.0 * u01(rng);
        Pt home;
        const std::vector<Pt> in = routeIn(g, tauIn, run.lane, roadIn, rng, home);
        g.beginAt(home, Session::kNoLane, 1000000u + static_cast<uint32_t>(4.0e9 * u01(rng)));
        g.road(in, jog(roadMps));
        g.joinTrack(tauIn, run.lane);
        if (run.kind == Kind::NotStored) {
            g.setLane(run.lane);
        }
        g.run(laps * g.laneLengthM(run.lane) + tail, OvalTest::runner(trackMps));
        g.leaveToRoad();
        g.road(routeOut(g, run.lane, roadOut, rng), jog(roadMps));
        break;
    }
    case Kind::TrackOnly: {
        // One draw a statement: the order of a call's arguments is the compiler's.
        const float    startAt = static_cast<float>(u01(rng));
        const uint32_t t0      = 1000000u + static_cast<uint32_t>(4.0e9 * u01(rng));
        g.begin(startAt, run.lane, t0);
        g.run((laps + 1.0) * g.laneLengthM(run.lane) + tail, OvalTest::runner(trackMps));
        break;
    }
    case Kind::RoadOnly: {
        const Pt home{-2500.0 + 500.0 * u01(rng), 1500.0 + 500.0 * u01(rng)};
        g.beginAt(home, Session::kNoLane, 1000000u + static_cast<uint32_t>(4.0e9 * u01(rng)));
        std::vector<Pt> route = legsAway(home, 2.0 * kPi * u01(rng), roadIn, rng);
        g.road(route, jog(roadMps));
        // Sometimes a loop on the way that is not a track.
        const double which = u01(rng);
        const int    times = 2 + static_cast<int>(3.0 * u01(rng));
        if (which < 0.25) {
            g.road(loopShape(parkLoop(380.0 + 60.0 * u01(rng)), g.here(), times), jog(roadMps));
            run.loop = "park loop";
        } else if (which < 0.45) {
            g.road(loopShape(circle(15.0 + 15.0 * u01(rng)), g.here(), times + 2), jog(roadMps));
            run.loop = "roundabout";
        } else if (which < 0.6) {
            const double w = 100.0 + 50.0 * u01(rng); // one draw a statement
            const double h = 60.0 + 40.0 * u01(rng);
            g.road(loopShape(carPark(w, h), g.here(), times), jog(roadMps));
            run.loop = "car park";
        } else if (which < 0.7) {
            g.road(loopShape(figureEight(35.0 + 20.0 * u01(rng)), g.here(), times), jog(roadMps));
            run.loop = "figure of eight";
        }
        g.road(legsAway(g.here(), 2.0 * kPi * u01(rng), roadOut, rng), jog(roadMps));
        break;
    }
    }
    run.tr = g.finish();
    return run;
}

// Thresholds, set from the stats print() gives over the default seed and
// TRACKRUN_SEED_SET 1 to 3 (200 runs each, offsets up to 5 and up to 20 m),
// with margin (kTotalSlackM here, the rest in SessionTestUtil.hpp, where the
// other Session tests use them too):
// - each stretch on the line (keptLineRuns()) within lineAllowM(): kLineErrM
//   and kLineErrFrac of its length of the true distance run (seen: stretches
//   of up to 3.8 km, within a metre on average, 95th percentile 8 to 12 m,
//   the worst 23 m);
// - the line in use from at most kLineStartStoredM into a visit to a stored
//   track, from the reading the Session went onto it (lining up ends by
//   alignMaxM, 350 m; seen: worst 338 m) and kLineStartNewM into a track not
//   stored (the first fit, at one to two laps' coverage; seen: worst 867 m);
// - the total within kTotalSlackM of what is expected from the Session's own
//   split (expected()), plus each line stretch's error and replayM (seen:
//   never more than 2.3 m beyond those);
// - the road within kRoadNetM of the GPS distance on the road, less the GPS
//   distance between the Session's joins and exits and the true ones (seen:
//   worst 10.1 m), and within kRoadOnlyM on a run on the road only (seen:
//   worst 2.1 m);
// - each exit placed within kExitS of the true exit (seen: worst 9.1 s);
// - the joins placed from the true entry, 95th percentile of their size,
//   within kJoinP95S (seen: 2.7 to 3.5 s with offsets up to 5 m, 23 to 34 s
//   up to 20 m; the worst, 70 and 148 s, are late entries to a stored track);
// - the road's error as a share of the road, 95th percentile, within
//   kRoadPctP95 (seen: 0.42 to 0.52% with offsets up to 5 m, 2.0 to 3.5% up
//   to 20 m: the GPS distance between a late join and the true entry counts
//   as road).
constexpr double kTotalSlackM = 25.0;
constexpr double kRoadNetM    = 15.0;
constexpr double kRoadOnlyM   = 5.0;
constexpr double kExitS       = 15.0;

struct Limits {
    double joinP95S;
    double roadPctP95;
};
constexpr Limits kSmallOffsets{6.0, 1.0};  // offsets up to 5 m
constexpr Limits kLargeOffsets{50.0, 5.0}; // up to 20 m

struct Totals {
    size_t runs = 0, failed = 0, falseEntries = 0, missedEntries = 0, falseExits = 0;
    size_t neverOnLine = 0, lateLine = 0, lineOff = 0, totalOff = 0, decreases = 0;
    size_t roadOff = 0, exitOff = 0;
    std::vector<double> roadErrPct;   // |road - GPS on the road| / road, %
    std::vector<double> roadErrM;     // the same in metres
    std::vector<double> roadNetM;     // the same, less the GPS distance between the Session's joins and exits and the true ones
    std::vector<double> roadOnlyM;    // road only: |road - GPS distance|, m
    std::vector<double> totalErrM;    // total - expected().total() less the line's error, signed
    std::vector<double> lineErrM;     // each stretch on the line less the true distance run, signed
    std::vector<double> lineLenM;     // and the stretch's true length
    std::vector<double> linePerKm;    // the error a kilometre of the stretch
    std::vector<double> lineStartStoredM; // metres into a visit to a stored track the line started
    std::vector<double> lineStartNewM;    // and to a track not stored
    std::vector<double> entryS[4];    // stored tracks: TrackJoined after the true entry, s, by offset 0-5, 5-10, 10-15, 15-20 m
    std::vector<double> entryM[4];    // and metres run on the track by then
    std::vector<double> exitS;        // exit placed from the true exit, s
    std::vector<double> joinS;        // join point placed from the true entry, s
};

void sweep(uint32_t seed0, uint32_t runs, double maxOffsetM, Totals& t)
{
    for (uint32_t n = 0; n < runs; ++n) {
        const uint32_t seed = seed0 * 100003u + n;
        SweepRun run = makeRun(seed, maxOffsetM);
        Oval::TrackStore store;
        uint8_t number = 0;
        if (run.stored) {
            number = storeTrack(store, run.tk, run.offE, run.offN, run.lane); // the lane last run there
        }
        const Replay::SessionResult r =
            Replay::runSession(run.tr, Oval::LaneTable::outdoor(), Oval::Config(), run.stored ? &store : nullptr);
        const TraceGen::Trace& tr = run.tr;
        ++t.runs;
        bool bad = false;
        std::string why;
        bool   haveExit = false;   // this run's exit against the true one
        double exitS    = 0.0;

        if (r.decreases != 0) {
            ++t.decreases;
            bad = true;
            why += " total went down;";
        }
        // On the line, the true distance run.
        double lineErr = 0.0;
        for (const LineRun& l : keptLineRuns(tr, r)) {
            t.lineErrM.push_back(l.errM);
            t.lineLenM.push_back(tr.truePhysM[l.to] - tr.truePhysM[l.from]);
            t.linePerKm.push_back(1000.0 * l.errM / std::max(1.0, t.lineLenM.back()));
            lineErr += std::fabs(l.errM);
            if (std::fabs(l.errM) > lineAllowM(tr, l)) {
                ++t.lineOff;
                bad = true;
                char b[96];
                std::snprintf(b, sizeof b, " off the truth on the line (%+.1f m over %.0f m);", l.errM, t.lineLenM.back());
                why += b;
            }
        }
        // The line in use early in the visit: from the reading the Session
        // went onto the track (a join it noticed reaches back before it; how
        // late it noticed is entryS and entryM).
        if (run.kind != Kind::RoadOnly) {
            size_t from = tr.startIndex, to = tr.samples.size();
            for (size_t k = 0; k < r.changes.size(); ++k) {
                if (r.changes[k].segment == Session::Segment::Track) {
                    from = r.changeSample[k];
                    to   = k + 1 < r.changes.size() ? r.changeSample[k + 1] : tr.samples.size();
                    break;
                }
            }
            double start = -1.0;
            for (size_t i = from; i < to && start < 0.0; ++i) {
                start = r.onLine[i] ? tr.truePhysM[i] - tr.truePhysM[from] : -1.0;
            }
            if (start < 0.0) {
                ++t.neverOnLine;
                bad = true;
                bool rejected = false;
                for (const Session::Event& ev : r.events) {
                    rejected = rejected
                               || (ev.type == Session::EventType::TrackEvent
                                   && ev.track.type == Oval::Tracker::EventType::CalibrationRejected);
                }
                why += rejected ? " never on the line (calibration rejected the track);" : " never on the line;";
            } else {
                (run.stored ? t.lineStartStoredM : t.lineStartNewM).push_back(start);
                if (start > (run.stored ? kLineStartStoredM : kLineStartNewM)) {
                    ++t.lateLine;
                    bad = true;
                    why += " on the line late;";
                }
            }
        }
        // The total against the Session's own split.
        const Expected e = expected(tr, r);
        const double totalErr = r.finalTotal - e.total();
        const double slack = lineErr + e.replayM;
        t.totalErrM.push_back(totalErr < 0.0 ? std::min(0.0, totalErr + slack) : std::max(0.0, totalErr - slack));
        if (std::fabs(totalErr) > kTotalSlackM + lineErr + e.replayM) {
            ++t.totalOff;
            bad = true;
            why += " total off;";
        }

        if (run.kind == Kind::Stored || run.kind == Kind::NotStored) {
            // Joins noticed: one for a stored track, none for the runner's lane.
            const size_t joins = r.joins.size();
            const size_t wantJoins = run.kind == Kind::Stored ? 1u : 0u;
            if (joins > wantJoins) {
                t.falseEntries += joins - wantJoins;
                bad = true;
                why += " extra entry;";
            }
            if (joins < wantJoins) {
                ++t.missedEntries;
                bad = true;
                why += " never joined;";
            }
            // Road to Track, Track to Road.
            size_t exits = 0, entries = 0;
            for (const Session::Event& c : r.changes) {
                exits   += (c.from == Session::Segment::Track && c.segment == Session::Segment::Road) ? 1u : 0u;
                entries += (c.segment == Session::Segment::Track) ? 1u : 0u;
            }
            if (exits > 1) {
                t.falseExits += exits - 1;
                bad = true;
                why += " extra exit;";
            }
            if (entries == 1 && exits == 1 && r.changes.size() == 2) {
                exitS    = Oval::msDiff(r.changes[1].tMs, tr.visits[0].exitMs) / 1000.0;
                haveExit = true;
                t.exitS.push_back(exitS);
                if (std::fabs(exitS) > kExitS) {
                    ++t.exitOff;
                    bad = true;
                    why += " exit placed late or early;";
                }
                t.joinS.push_back(Oval::msDiff(r.changes[0].tMs, tr.visits[0].joinMs) / 1000.0);
                if (run.kind == Kind::Stored && !r.joinSample.empty()) {
                    const double off = std::hypot(run.offE, run.offN);
                    const int    bin = std::min(3, static_cast<int>(off / 5.0));
                    t.entryS[bin].push_back(Oval::msDiff(tr.samples[r.joinSample[0]].tMs, tr.visits[0].joinMs) / 1000.0);
                    t.entryM[bin].push_back(tr.truePhysM[r.joinSample[0]] - tr.truePhysM[tr.visits[0].joinSample]);
                }
            } else if (!bad) {
                bad = true;
                why += " segments not road, track, road;";
            }
            if (!r.joins.empty() && r.joins[0].trackNumber != number) {
                bad = true;
                why += " wrong track number;";
            }
            const double road = tr.gpsRoadM.back();
            if (road > 0.0) {
                t.roadErrM.push_back(std::fabs(r.finalRoad - road));
                t.roadErrPct.push_back(100.0 * std::fabs(r.finalRoad - road) / road);
                const Allowance a = allowance(tr, r);
                t.roadNetM.push_back(std::max(0.0, std::fabs(r.finalRoad - road) - a.gpsM));
                if (t.roadNetM.back() > kRoadNetM) {
                    ++t.roadOff;
                    bad = true;
                    why += " road off;";
                }
                if (std::fabs(totalErr) > 25.0 || (haveExit && std::fabs(exitS) > 10.0)) {
                    std::printf("[ sweep    ] note: run %u (seed %u, %s, lane %u, noise %.1f, offset %.1f m): total %+.1f m "
                                "(line %.1f m), exit %+.1f s\n",
                                n, seed, kindName(run.kind), run.lane, run.noise, std::hypot(run.offE, run.offN),
                                totalErr, lineErr, haveExit ? exitS : 0.0);
                }
            }
        } else if (run.kind == Kind::TrackOnly) {
            if (!r.joins.empty()) {
                t.falseEntries += r.joins.size();
                bad = true;
                why += " joined while on the track;";
            }
            for (const Session::Event& c : r.changes) {
                if (c.segment == Session::Segment::Road) {
                    ++t.falseExits;
                    bad = true;
                    why += " went to road;";
                }
            }
        } else {
            if (!r.joins.empty()) {
                t.falseEntries += r.joins.size();
                bad = true;
                why += " joined a track that is not there;";
            }
            for (const Session::Event& c : r.changes) {
                if (c.segment == Session::Segment::Track) {
                    ++t.falseEntries;
                    bad = true;
                    why += " a track segment on the road;";
                }
            }
            if (r.finalTrack != 0.0f) {
                bad = true;
                why += " track distance on the road;";
            }
            const double gps = tr.gpsRoadM.back();
            t.roadErrM.push_back(std::fabs(r.finalRoad - gps));
            t.roadErrPct.push_back(gps > 0.0 ? 100.0 * std::fabs(r.finalRoad - gps) / gps : 0.0);
            t.roadOnlyM.push_back(t.roadErrM.back());
            if (t.roadOnlyM.back() > kRoadOnlyM) {
                ++t.roadOff;
                bad = true;
                why += " road off;";
            }
        }
        if (bad) {
            ++t.failed;
            std::printf("[ sweep    ] run %u (seed %u, %s%s%s, lane %u, noise %.1f, offset %.1f m): %s\n", n, seed,
                        kindName(run.kind), run.loop[0] ? ", " : "", run.loop, run.lane, run.noise,
                        std::hypot(run.offE, run.offN), why.c_str());
        }
    }
}

void print(const char* title, const Totals& t)
{
    std::printf("[ sweep    ] %s: %zu runs, %zu failed; false entries %zu, missed entries %zu, false exits %zu, "
                "never on the line %zu, on the line late %zu, line off %zu, total off %zu, decreases %zu, road off "
                "%zu, exit off %zu\n",
                title, t.runs, t.failed, t.falseEntries, t.missedEntries, t.falseExits, t.neverOnLine, t.lateLine,
                t.lineOff, t.totalOff, t.decreases, t.roadOff, t.exitOff);
    OvalTest::printStats("road error, % of road", t.roadErrPct);
    OvalTest::printStats("road error, m", t.roadErrM);
    OvalTest::printStats("  less the GPS between transitions, m", t.roadNetM);
    OvalTest::printStats("  road only, m", t.roadOnlyM);
    OvalTest::printStats("total error beyond the line's, m", t.totalErrM);
    OvalTest::printStats("line error, m", t.lineErrM);
    std::vector<double> absLine;
    for (double x : t.lineErrM) {
        absLine.push_back(std::fabs(x));
    }
    OvalTest::printStats("  its size, m", absLine);
    OvalTest::printStats("  over a stretch of, m", t.lineLenM);
    OvalTest::printStats("  a kilometre of it, m", t.linePerKm);
    OvalTest::printStats("line from, stored, m into the visit", t.lineStartStoredM);
    OvalTest::printStats("line from, not stored, m into it", t.lineStartNewM);
    const char* bins[4] = {"stored entry, offset 0-5 m, s", "stored entry, offset 5-10 m, s",
                           "stored entry, offset 10-15 m, s", "stored entry, offset 15-20 m, s"};
    const char* binsM[4] = {"  and metres on the track, 0-5 m", "  and metres on the track, 5-10 m",
                            "  and metres on the track, 10-15 m", "  and metres on the track, 15-20 m"};
    for (int b = 0; b < 4; ++b) {
        if (!t.entryS[b].empty()) {
            OvalTest::printStats(bins[b], t.entryS[b]);
            OvalTest::printStats(binsM[b], t.entryM[b]);
        }
    }
    OvalTest::printStats("join placed from the true entry, s", t.joinS);
    OvalTest::printStats("exit placed from the true exit, s", t.exitS);
    std::vector<double> absJoin, absExit;
    for (double x : t.joinS) {
        absJoin.push_back(std::fabs(x));
    }
    for (double x : t.exitS) {
        absExit.push_back(std::fabs(x));
    }
    OvalTest::printStats("  |join| s", absJoin);
    OvalTest::printStats("  |exit| s", absExit);
}

void expectClean(const Totals& t, const Limits& lim)
{
    EXPECT_EQ(t.failed, 0u);
    EXPECT_EQ(t.falseEntries, 0u);
    EXPECT_EQ(t.missedEntries, 0u);
    EXPECT_EQ(t.falseExits, 0u);
    EXPECT_EQ(t.neverOnLine, 0u);
    EXPECT_EQ(t.lateLine, 0u);
    EXPECT_EQ(t.lineOff, 0u);
    EXPECT_EQ(t.totalOff, 0u);
    EXPECT_EQ(t.decreases, 0u);
    EXPECT_EQ(t.roadOff, 0u);
    EXPECT_EQ(t.exitOff, 0u);
    std::vector<double> absJoin;
    for (double x : t.joinS) {
        absJoin.push_back(std::fabs(x));
    }
    EXPECT_LE(OvalTest::percentile(absJoin, 0.95), lim.joinP95S) << "join placed from the true entry, 95th percentile";
    EXPECT_LE(OvalTest::percentile(t.roadErrPct, 0.95), lim.roadPctP95) << "road error, % of road, 95th percentile";
}

} // namespace

TEST(SessionSweep, MixedRuns)
{
    const uint32_t runs = envRuns("TRACKRUN_SESSION_RUNS", 200);
    const uint32_t seed = envU("TRACKRUN_SESSION_SEED", 1);
    Totals t;
    sweep(seed, runs, 5.0, t);
    print("mixed runs, daily offsets up to 5 m", t);
    expectClean(t, kSmallOffsets);
}

TEST(SessionSweep, LargeDailyOffsets)
{
    // The same invariants with a day's offset up to 20 m: only the entry
    // to a stored track may come later.
    const uint32_t runs = envRuns("TRACKRUN_SESSION_RUNS", 200);
    const uint32_t seed = envU("TRACKRUN_SESSION_SEED", 1) + 7u;
    Totals t;
    sweep(seed, runs, 20.0, t);
    print("mixed runs, daily offsets up to 20 m", t);
    expectClean(t, kLargeOffsets);
}

// ---------------------------------------------------------------------------
TEST(SessionSweep, DISABLED_One)
{
    const uint32_t seed = envU("TRACKRUN_SESSION_ONE", 100014);
    const double   maxOff = envU("TRACKRUN_SESSION_OFF", 5);
    SweepRun run = makeRun(seed, maxOff);
    Oval::TrackStore store;
    if (run.stored) {
        storeTrack(store, run.tk, run.offE, run.offN, run.lane);
    }
    const bool trace = std::getenv("TRACKRUN_SESSION_TRACE") != nullptr;
    const Replay::SessionResult r = Replay::runSession(
        run.tr, Oval::LaneTable::outdoor(), Oval::Config(), run.stored ? &store : nullptr,
        [&](size_t i, Session& s) {
            if (!trace || s.segment() != Session::Segment::Track) {
                return;
            }
            const Oval::Tracker& t = s.tracker();
            std::printf("  %zu t %.0f mode %d line %d off %d left %d lat %.1f aligning %d done %d drift (%.1f, %.1f) "
                        "distance %.1f (true %.1f)\n",
                        i, Oval::msDiff(run.tr.samples[i].tMs, run.tr.startMs) / 1000.0, static_cast<int>(t.mode()),
                        t.onLine(), t.isOffTrack(), t.hasLeft(), t.lateralOffsetM(), t.alignment().aligning,
                        t.alignment().done, t.driftOffset().x, t.driftOffset().y, t.distanceM(), run.tr.truePhysM[i]);
        });
    const TraceGen::Trace& tr = run.tr;
    std::printf("%s %s lane %u noise %.1f, truth visits %zu\n", kindName(run.kind), run.loop, run.lane, run.noise,
                tr.visits.size());
    for (const TraceGen::TrackVisit& v : tr.visits) {
        std::printf("truth: join %.1f s exit %.1f s, %.1f m on the track\n", Oval::msDiff(v.joinMs, tr.startMs) / 1000.0,
                    Oval::msDiff(v.exitMs, tr.startMs) / 1000.0,
                    tr.truePhysM[v.exitMs != 0 ? v.exitSample : tr.samples.size() - 1] - tr.truePhysM[v.joinSample]);
    }
    for (size_t k = 0; k < r.changes.size(); ++k) {
        const size_t i  = r.changeSample[k];
        const size_t at = sampleAtOrAfter(tr, r.changes[k].tMs);
        std::printf("change %zu at sample %zu (time->sample %zu): road %.1f->%.1f track %.1f->%.1f total %.1f->%.1f | "
                    "truth at time: gpsRoad %.1f track %.1f | truth now: gpsRoad %.1f track %.1f\n",
                    k, i, at, r.road[i - 1], r.road[i], r.track[i - 1], r.track[i], r.total[i - 1], r.total[i],
                    tr.gpsRoadM[at], tr.truePhysM[at], tr.gpsRoadM[i], tr.truePhysM[i]);
    }
    for (const LineRun& l : keptLineRuns(tr, r)) {
        std::printf("on the line from sample %zu to %zu: %+.1f m against %.1f m run\n", l.from, l.to, l.errM,
                    tr.truePhysM[l.to] - tr.truePhysM[l.from]);
    }
    const Expected e = expected(tr, r);
    std::printf("final: road %.1f track %.1f total %.1f | expected road %.1f track %.1f | truth gpsRoad %.1f track %.1f\n",
                r.finalRoad, r.finalTrack, r.finalTotal, e.road, e.track, tr.gpsRoadM.back(), tr.truePhysM.back());
    for (size_t k = 0; k < r.events.size(); ++k) {
        const Session::Event& ev = r.events[k];
        std::printf("  sample %zu  %.1f s type %d trk %d total %.1f from %d to %d\n", r.eventSample[k],
                    Oval::msDiff(ev.tMs, tr.startMs) / 1000.0, static_cast<int>(ev.type),
                    static_cast<int>(ev.track.type), ev.totalM, static_cast<int>(ev.from), static_cast<int>(ev.segment));
    }
}
