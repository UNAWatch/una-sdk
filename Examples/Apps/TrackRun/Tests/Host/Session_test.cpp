// Oval::Session: road and track in one run (docs/OVAL.md).

#include "SessionTestUtil.hpp"

#include <gtest/gtest.h>

#include <cstdio>

using namespace SessionTest;
using Oval::Session;
using TraceGen::Pt;

namespace {

const char* segName(Session::Segment s)
{
    switch (s) {
    case Session::Segment::None:  return "None";
    case Session::Segment::Road:  return "Road";
    case Session::Segment::Track: return "Track";
    }
    return "?";
}

void printEvents(const Replay::SessionResult& r, const TraceGen::Trace& tr)
{
    for (size_t k = 0; k < r.events.size(); ++k) {
        const Session::Event& e = r.events[k];
        const double t = Oval::msDiff(e.tMs, tr.startMs) / 1000.0;
        switch (e.type) {
        case Session::EventType::SegmentChanged:
            std::printf("  %7.1f s  SegmentChanged %s -> %s (track %u) total %.1f\n", t, segName(e.from),
                        segName(e.segment), e.trackNumber, e.totalM);
            break;
        case Session::EventType::TrackJoined:
            std::printf("  %7.1f s  TrackJoined track %u lane %u\n", t, e.trackNumber, e.lane);
            break;
        case Session::EventType::TrackEvent:
            std::printf("  %7.1f s  Tracker event %d, total %.1f\n", t, static_cast<int>(e.track.type), e.totalM);
            break;
        }
    }
}

// The road-and-track session, started with no lane: road to the track, 6
// laps, 4 x 400 m with recoveries standing, and road home. runnerSets: the
// runner sets the lane on arriving at the track (a track that is not stored
// is joined only so); else the run notices a stored track by itself.
TraceGen::Trace roadTrackRoadSession(uint32_t seed, const TraceGen::Track& tk, const TraceGen::Noise& nz, uint8_t lane,
                                     bool runnerSets = false, double roadM = 4000.0)
{
    std::mt19937 rng(PortableRandom::seeded(seed * 7919u + 17u));
    TraceGen::Generator g(tk, nz, seed);
    PortableRandom::Uniform u01(0.0, 1.0);
    const double tauIn = 4.0 * u01(rng);
    Pt home;
    const std::vector<Pt> in = routeIn(g, tauIn, lane, roadM, rng, home);
    g.beginAt(home, Session::kNoLane);
    g.road(in, jog(3.3f));
    g.joinTrack(tauIn, lane);
    if (runnerSets) {
        g.setLane(lane);
    }
    g.runLaps(6.0, OvalTest::runner(4.5f));
    g.run(30.0, jog(3.0f));
    for (int k = 0; k < 4; ++k) {
        g.run(g.laneLengthM(lane), OvalTest::steady(6.0f));
        g.run(20.0, OvalTest::steady(2.0f));
        g.stand(60.0);
    }
    g.run(200.0, jog(3.0f));
    g.leaveToRoad();
    g.road(routeOut(g, lane, roadM, rng), jog(3.3f));
    return g.finish();
}

bool verbose()
{
    return std::getenv("TRACKRUN_SESSION_VERBOSE") != nullptr;
}

// The SegmentChanged events, as from-to pairs.
std::vector<std::pair<Session::Segment, Session::Segment>> changes(const Replay::SessionResult& r)
{
    std::vector<std::pair<Session::Segment, Session::Segment>> c;
    for (const Session::Event& e : r.changes) {
        c.push_back({e.from, e.segment});
    }
    return c;
}

// The kernel's GPS distance after Start as the Session reads it: each step
// cut to maxSpeedMps from the last time the total moved.
double cappedGps(const TraceGen::Trace& tr, float maxSpeedMps = 12.0f)
{
    bool     have = false;
    float    last = 0.0f;
    uint32_t lastT = 0;
    double   sum = 0.0;
    for (size_t i = tr.startIndex; i < tr.samples.size(); ++i) {
        const Oval::Sample& s = tr.samples[i];
        if (!std::isfinite(s.gpsDistM)) {
            have = false;
            continue;
        }
        if (have) {
            const float d = s.gpsDistM - last;
            if (d != 0.0f) {
                const float cap = maxSpeedMps * 0.001f * static_cast<float>(Oval::msDiff(s.tMs, lastT));
                sum += d > 0.0f ? (d < cap ? d : cap) : 0.0f;
                lastT = s.tMs;
            }
        } else {
            lastT = s.tMs;
        }
        have = true;
        last = s.gpsDistM;
    }
    return sum;
}

// The checks every road-track-road run started with no lane must pass.
// autoJoins: each visit was a known track the run joined by itself
// (TrackJoined, on number); else the runner set the lane on arrival.
// joinS and exitS: how far a join the run noticed, and an exit, may be
// from the true one, in seconds.
void checkRoadTrackRoad(const TraceGen::Trace& tr, const Replay::SessionResult& r, uint8_t number, const char* what,
                        bool autoJoins = true, double joinS = 15.0, double exitS = 15.0)
{
    SCOPED_TRACE(what);
    EXPECT_EQ(r.decreases, 0u) << "worst " << r.worstDecrease << " m";
    if (autoJoins) {
        ASSERT_EQ(r.joins.size(), tr.visits.size());
        for (const Session::Event& j : r.joins) {
            EXPECT_EQ(j.trackNumber, number);
        }
    } else {
        EXPECT_TRUE(r.joins.empty()) << "the runner's lane is no join noticed";
    }
    // Road from Start, then Road to Track and back for each visit.
    const auto c = changes(r);
    ASSERT_EQ(c.size(), 2u * tr.visits.size());
    for (size_t v = 0; v < tr.visits.size(); ++v) {
        EXPECT_EQ(c[2 * v].first, Session::Segment::Road);
        EXPECT_EQ(c[2 * v].second, Session::Segment::Track);
        EXPECT_EQ(c[2 * v + 1].second, Session::Segment::Road);
        // The join and the exit are where the runner really came on and
        // left, give or take the GPS (a few seconds).
        const double joinErr = Oval::msDiff(r.changes[2 * v].tMs, tr.visits[v].joinMs) / 1000.0;
        const double exitErr = Oval::msDiff(r.changes[2 * v + 1].tMs, tr.visits[v].exitMs) / 1000.0;
        EXPECT_NEAR(joinErr, 0.0, autoJoins ? joinS : 1.5) << "join of visit " << v;
        EXPECT_NEAR(exitErr, 0.0, exitS) << "exit of visit " << v;
    }
    // Each visit is measured on the line, from early in it.
    const std::vector<double> starts = lineStartM(tr, r);
    for (size_t v = 0; v < starts.size(); ++v) {
        EXPECT_GE(starts[v], 0.0) << "visit " << v << " never measured on the line (calibration stage "
                                  << static_cast<int>(r.finalStage) << ")";
        EXPECT_LE(starts[v], number != 0 ? kLineStartStoredM : kLineStartNewM) << "visit " << v;
    }
    // On the line, the true distance run.
    double lineErr = 0.0;
    for (const LineRun& l : keptLineRuns(tr, r)) {
        EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << "on the line from reading " << l.from << " to " << l.to;
        lineErr += std::fabs(l.errM);
    }

    // Nothing counted twice or lost at a transition. Where the Session puts
    // a join or an exit a few seconds from the true one, the stretch between
    // is road for one and track for the other: road is then off by its GPS
    // distance. Each transition may also lose the few metres run straight
    // across the lanes, which are neither.
    const Allowance a = allowance(tr, r);
    EXPECT_NEAR(r.finalRoad, tr.gpsRoadM.back(), 15.0 + a.gpsM) << "road against the GPS distance on the road";
    // Against the Session's own split: the road is the GPS distance there,
    // the track the GPS distance until the line started and the true
    // distance from then on, and the total their sum. A few metres a
    // transition: the steps either side of it, and the hold at an exit.
    const Expected e = expected(tr, r);
    EXPECT_NEAR(r.finalRoad, e.road, 5.0 + 10.0 * a.transitions) << "road";
    EXPECT_NEAR(r.finalTrack, e.track, 5.0 + 10.0 * a.transitions + lineErr + e.replayM) << "track";
    EXPECT_NEAR(r.finalTotal, e.total(), 5.0 + 10.0 * a.transitions + lineErr + e.replayM) << "total";
    // No jump at a transition beyond the GPS distance run since the time it
    // took effect (an exit credits the road since the runner left, which the
    // display held meanwhile): a double count would add the stretch again.
    for (size_t k = 0; k < r.changes.size(); ++k) {
        const size_t i = r.changeSample[k];
        if (i == 0) {
            continue;
        }
        double since = 0.0;
        for (size_t j = sampleAtOrAfter(tr, r.changes[k].tMs); j <= i; ++j) {
            since += gpsStep(tr, j);
        }
        EXPECT_LE(r.total[i] - r.total[i - 1], since + 10.0) << "the total jumped at change " << k;
    }

    // Elevation held on the track only.
    size_t holdOnRoad = 0;
    for (size_t i = tr.startIndex; i < tr.samples.size(); ++i) {
        if (r.hold[i] && r.segment[i] != static_cast<uint8_t>(Session::Segment::Track)) {
            ++holdOnRoad;
        }
    }
    EXPECT_EQ(holdOnRoad, 0u);
}

void report(const char* what, const TraceGen::Trace& tr, const Replay::SessionResult& r)
{
    const Expected e = expected(tr, r);
    double worstLine = 0.0;
    for (const LineRun& l : keptLineRuns(tr, r)) {
        worstLine = std::fabs(l.errM) > std::fabs(worstLine) ? l.errM : worstLine;
    }
    std::printf("[ session  ] %-30s total %8.1f (expected %8.1f)  road %7.1f (GPS %7.1f, true %7.1f)  "
                "track %7.1f (expected %7.1f, true %7.1f)  line worst %+5.1f m, from",
                what, r.finalTotal, e.total(), r.finalRoad, tr.gpsRoadM.back(), tr.trueRoadM.back(), r.finalTrack,
                e.track, tr.truePhysM.back(), worstLine);
    for (double m : lineStartM(tr, r)) {
        std::printf(" %.0f", m);
    }
    std::printf(" m\n");
    for (const LineRun& l : keptLineRuns(tr, r)) {
        std::printf("[ line     ] %+6.1f m over %6.0f m\n", l.errM, tr.truePhysM[l.to] - tr.truePhysM[l.from]);
    }
    if (verbose()) {
        printEvents(r, tr);
    }
}

} // namespace

TEST(Session, RoadTrackRoadOnAStoredTrack)
{
    // 4 km of road, 6 laps and 4 x 400 m on a stored track, 4 km home, with
    // no input: the track is joined and left by itself.
    for (uint32_t seed : {1u, 2u, 3u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        const TraceGen::Trace tr = roadTrackRoadSession(seed, tk, OvalTest::noisy(2.0f + seed), 1);
        Oval::TrackStore store;
        const uint8_t number = storeTrack(store, tk, 2.0, -1.5);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        char what[64];
        std::snprintf(what, sizeof what, "road-track-road, stored, seed %u", seed);
        report(what, tr, r);
        checkRoadTrackRoad(tr, r, number, what);
        EXPECT_EQ(r.outcomeNumber, number);
        EXPECT_EQ(r.autoJoins, 1u);
        // Road against the route's true length: the GPS model's own over-read.
        const double over = r.finalRoad / tr.trueRoadM.back() - 1.0;
        const double model = tr.gpsRoadM.back() / tr.trueRoadM.back() - 1.0;
        EXPECT_NEAR(over, model, 0.005) << "road distance is the GPS distance";
    }
}

TEST(Session, RoadTrackRoadOnATrackNotStored)
{
    // The same on a track the watch has never stored: the runner sets the
    // lane on arriving. GPS distance from there until the first fit, then
    // the lane line; the track is learnt (locked at its first passing fit, stored as new) and
    // left by itself.
    for (uint32_t seed : {11u, 12u, 13u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        const TraceGen::Trace tr = roadTrackRoadSession(seed, tk, OvalTest::noisy(2.0f + (seed - 10)), 1, true);
        const Replay::SessionResult r = Replay::runSession(tr);
        char what[64];
        std::snprintf(what, sizeof what, "road-track-road, not stored, seed %u", seed);
        report(what, tr, r);
        checkRoadTrackRoad(tr, r, 0, what, false);
        EXPECT_EQ(r.outcome.kind, Oval::StoreOutcome::Kind::New) << "locked and stored as new";
        EXPECT_TRUE(r.outcome.model.isValid() && r.outcome.model.hasGeo());
        EXPECT_EQ(r.outcome.lane, 1u);
    }
}

TEST(Session, ALaneSetOnTheRoadJoinsTheStoredTrackThere)
{
    // A lane set on arriving at a stored track, before the run notices it:
    // the stored track, from there, with the lane given.
    for (uint32_t seed : {4u, 5u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        const TraceGen::Trace tr = roadTrackRoadSession(seed, tk, OvalTest::noisy(3.0f), 3, true);
        Oval::TrackStore store;
        const uint8_t number = storeTrack(store, tk, 2.0, -1.5, 1);
        uint8_t onTrack = 0xFF;
        const Replay::SessionResult r = Replay::runSession(
            tr, Oval::LaneTable::outdoor(), Oval::Config(), &store, [&](size_t, Session& s) {
                if (s.segment() == Session::Segment::Track && onTrack == 0xFF) {
                    onTrack = s.trackNumber();
                    EXPECT_EQ(s.lane(), 3u) << "the runner's lane, not the one stored";
                }
            });
        char what[64];
        std::snprintf(what, sizeof what, "lane set at a stored track, seed %u", seed);
        report(what, tr, r);
        EXPECT_EQ(onTrack, number) << what;
        checkRoadTrackRoad(tr, r, number, what, false);
        EXPECT_EQ(r.outcomeNumber, number);
        EXPECT_EQ(r.outcome.lane, 3u);
    }
}

TEST(Session, NoLaneOnATrackIsTheRoadUntilAway)
{
    // On a stored track, "No lane" mid-lap: the road from there, and 2 more
    // laps on the track (a warm-down) are not joined again: GPS distance, as
    // road. Once away (400 m) and back, the track is joined by itself again.
    for (uint32_t seed : {101u, 102u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(2.5f), seed);
        const uint8_t lane = 2;
        const double  tauIn = 0.6;
        Pt home;
        const std::vector<Pt> in = routeIn(g, tauIn, lane, 1500.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.3f));
        g.joinTrack(tauIn, lane);
        g.runLaps(3.0, OvalTest::runner(4.5f));
        g.run(100.0, OvalTest::runner(4.5f));
        g.setLane(Session::kNoLane);
        g.runLaps(2.0, jog(3.0f));
        g.leaveToRoad();
        const double tauOut = g.tauNow();
        g.road(routeOut(g, lane, 400.0, rng), jog(3.3f));
        g.stand(30.0);
        const double tauRe = g.tauAfter(tauOut, lane, 60.0);
        g.road({g.trackPointAt(tauRe, lane, 60.0), g.trackPointAt(g.tauAfter(tauRe, lane, -12.0), lane, 20.0),
                g.trackPointAt(tauRe, lane, 0.0)},
               jog(3.3f));
        g.joinTrack(tauRe, lane);
        g.runLaps(2.0, OvalTest::runner(4.5f));
        g.run(100.0, OvalTest::runner(4.5f));
        g.leaveToRoad();
        g.road(routeOut(g, lane, 800.0, rng), jog(3.3f));
        const TraceGen::Trace tr = g.finish();

        Oval::TrackStore store;
        const uint8_t number = storeTrack(store, tk, 1.0, -1.0, lane);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        char what[64];
        std::snprintf(what, sizeof what, "no lane on a track, seed %u", seed);
        report(what, tr, r);
        EXPECT_EQ(r.decreases, 0u) << what;
        ASSERT_EQ(r.joins.size(), 2u) << what << ": joined on arrival and on coming back, not in between";
        EXPECT_EQ(r.joins[0].trackNumber, number);
        EXPECT_EQ(r.joins[1].trackNumber, number);
        const auto c = changes(r);
        ASSERT_EQ(c.size(), 4u) << what;
        // The first visit ends at the "No lane", not where the runner left.
        uint32_t noLaneMs = 0;
        for (const TraceGen::Command& cmd : tr.commands) {
            if (cmd.kind == TraceGen::CmdKind::SetLane && cmd.lane == Session::kNoLane) {
                noLaneMs = cmd.tMs;
            }
        }
        EXPECT_NEAR(Oval::msDiff(r.changes[1].tMs, noLaneMs) / 1000.0, 0.0, 1.5) << what;
        // The warm-down is road: the GPS distance from the "No lane" to the
        // second join, none of it track.
        const size_t from = sampleAtOrAfter(tr, r.changes[1].tMs), to = sampleAtOrAfter(tr, r.changes[2].tMs);
        double gps = 0.0;
        for (size_t i = from + 1; i <= to; ++i) {
            gps += tr.pausedAt[i] ? 0.0 : gpsStep(tr, i);
        }
        EXPECT_NEAR(r.road[to] - r.road[from], gps, 10.0) << what << ": the warm-down on the road";
        EXPECT_GT(gps, 2.0 * 400.0) << what << ": two laps and the way out";
        // Each visit measured on the line, the true distance run.
        const std::vector<LineRun> runs = keptLineRuns(tr, r);
        EXPECT_FALSE(runs.empty()) << what << ": on the line at all";
        for (const LineRun& l : runs) {
            EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << what << ": on the line from reading " << l.from;
        }
        const Expected e = expected(tr, r);
        EXPECT_NEAR(r.finalTotal, e.total(), 40.0 + e.replayM) << what;
    }
}

TEST(Session, NoLaneAtStartIsTheRoad)
{
    // Start with no lane on a track that is not stored, and 4 laps: the run
    // never takes the loop for a track by itself. The GPS distance, as road.
    for (uint32_t seed : {25u, 26u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(3.0f), seed);
        g.begin(0.2f, 2);
        g.runLaps(4.0, OvalTest::runner(5.0f));
        TraceGen::Trace tr = g.finish();
        tr.startLane = Session::kNoLane;

        const Replay::SessionResult r = Replay::runSession(tr);
        EXPECT_TRUE(r.changes.empty()) << "seed " << seed;
        EXPECT_EQ(r.finalTrack, 0.0f);
        EXPECT_NEAR(r.finalTotal, cappedGps(tr), 0.05) << "the GPS distance";
        EXPECT_EQ(r.segment.back(), static_cast<uint8_t>(Session::Segment::Road));
    }
}

TEST(Session, StartWithALaneOnATrackNotStoredMatchesTracker)
{
    // No store, a lane at Start: measured exactly as a Tracker on its own,
    // reading for reading, with a pause and a lane change.
    for (uint32_t seed : {21u, 22u, 23u, 24u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(3.0f), seed);
        g.begin(0.1f * static_cast<float>(seed % 10), 2);
        g.runLaps(3.3, OvalTest::runner(5.0f));
        g.pause();
        g.stand(20.0);
        g.resume();
        g.changeLane(4);
        g.runLaps(5.2, OvalTest::runner(4.0f));
        const TraceGen::Trace tr = g.finish();

        const Replay::SessionResult s = Replay::runSession(tr);
        const Replay::TrackerResult t = Replay::runTracker(tr);
        ASSERT_NE(t.lineAt, SIZE_MAX) << "seed " << seed << ": measured on the line";
        size_t differ = 0, onLine = 0;
        for (size_t i = 0; i < tr.samples.size(); ++i) {
            differ += s.total[i] != t.total[i] ? 1u : 0u;
            onLine += s.onLine[i] != t.onLine[i] ? 1u : 0u;
        }
        EXPECT_EQ(differ, 0u) << "seed " << seed << ": the total, reading for reading";
        EXPECT_EQ(onLine, 0u) << "seed " << seed << ": on the line at the same readings";
        EXPECT_TRUE(s.changes.empty()) << "a track from Start";
        EXPECT_TRUE(s.joins.empty());
        EXPECT_EQ(s.finalRoad, 0.0f);
        EXPECT_EQ(s.segment.back(), static_cast<uint8_t>(Session::Segment::Track));
    }
}

TEST(Session, RoadOnlyNeverFindsATrack)
{
    // From home with no lane and no track: a park loop 4 times, laps of a
    // roundabout, a figure of eight, an out-and-back and laps of a car park.
    // Distance is the GPS distance, no track.
    for (uint32_t seed : {31u, 32u, 33u, 34u, 35u, 36u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(2.0f + 0.5f * static_cast<float>(seed - 31)), seed);
        const Pt home{-2500.0, 1800.0};
        g.beginAt(home, Session::kNoLane);
        std::vector<Pt> route{{-2200.0, 1800.0}, {-2200.0, 1450.0}};
        g.road(route, jog(3.3f));
        g.road(loopShape(parkLoop(400.0), g.here(), 4), jog(3.5f));
        g.road({{-1900.0, 1450.0}}, jog(3.3f));
        g.road(loopShape(circle(20.0), g.here(), 5), jog(3.0f));
        g.road({{-1600.0, 1450.0}, {-1600.0, 1150.0}}, jog(3.3f));
        g.road(loopShape(figureEight(45.0), g.here(), 3), jog(3.5f));
        g.road({{-1300.0, 1150.0}}, jog(3.3f));
        for (int k = 0; k < 2; ++k) {
            g.road({{-1000.0, 1150.0}, {-1300.0, 1150.0}}, jog(3.3f));
        }
        g.road({{-1300.0, 850.0}}, jog(3.3f));
        g.road(loopShape(carPark(120.0, 80.0), g.here(), 4), jog(3.5f));
        g.road({{-2500.0, 850.0}, home}, jog(3.3f));
        const TraceGen::Trace tr = g.finish();

        const Replay::SessionResult r = Replay::runSession(tr);
        char what[64];
        std::snprintf(what, sizeof what, "road only, seed %u", seed);
        report(what, tr, r);
        EXPECT_EQ(r.decreases, 0u);
        EXPECT_TRUE(r.joins.empty()) << what;
        EXPECT_TRUE(r.changes.empty()) << what;
        EXPECT_EQ(r.finalTrack, 0.0f) << what;
        EXPECT_NEAR(r.finalTotal, cappedGps(tr), 0.05) << "the GPS distance";
        EXPECT_EQ(r.segment.back(), static_cast<uint8_t>(Session::Segment::Road));
    }
}

TEST(Session, PathAlongsideTheTrackIsNotJoined)
{
    // A path 15 to 25 m outside lane 8's outer edge, past a stored track
    // along a straight and on round a bend: never taken for the track.
    size_t runs = 0;
    for (double outside : {15.0, 20.0, 25.0}) {
        for (uint32_t seed : {41u, 42u, 43u, 44u}) {
            std::mt19937 rng(PortableRandom::seeded(seed));
            TraceGen::Track tk = randomTrack(rng);
            TraceGen::Generator g(tk, OvalTest::noisy(2.0f + 0.75f * static_cast<float>(seed - 41)), seed);
            const double out = 9.76 - 0.30 + outside; // from lane 1's line
            std::vector<Pt> path;
            for (int i = 0; i <= 60; ++i) {
                path.push_back(g.trackPointAt(std::fmod(3.6 + 0.4 * i / 60.0, 4.0), 1, out)); // in along the second bend's end
            }
            for (int i = 0; i <= 40; ++i) {
                path.push_back(g.trackPointAt(std::fmod(0.0 + 2.0 * i / 40.0, 4.0), 1, out)); // straight and bend
            }
            Pt home;
            std::vector<Pt> in = routeIn(g, 3.6, 1, 1500.0, rng, home);
            in.pop_back(); // not onto the track: onto the path instead
            in.pop_back();
            g.beginAt(home, Session::kNoLane);
            g.road(in, jog(3.3f));
            g.road(path, jog(3.5f));
            g.road(legsAway(g.here(), outwardAt(g, 2.0, 1), 1500.0, rng), jog(3.3f));
            const TraceGen::Trace tr = g.finish();

            Oval::TrackStore store;
            storeTrack(store, tk, 0.0, 0.0);
            const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
            EXPECT_TRUE(r.joins.empty()) << outside << " m outside, seed " << seed;
            EXPECT_TRUE(r.changes.empty()) << outside << " m outside, seed " << seed;
            EXPECT_NEAR(r.finalTotal, cappedGps(tr), 0.05) << outside << " m outside, seed " << seed
                                                           << ": the GPS distance";
            EXPECT_EQ(r.decreases, 0u);
            ++runs;
        }
    }
    std::printf("[ session  ] path alongside: %zu runs, none joined\n", runs);
}

TEST(Session, APauseJustOffTheTrackKeepsTheRoadBeforeIt)
{
    // The runner leaves the track, walks 30 m out, pauses there for a
    // minute (before the leave is judged), resumes and runs off along the
    // road. The road starts where they left, before the pause: the walk out
    // is road, not lost between the track and the road.
    for (uint32_t seed : {54u, 55u, 56u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(3.0f), seed);
        const uint8_t lane = 2;
        const double  tauIn = 0.3;
        Pt home;
        const std::vector<Pt> in = routeIn(g, tauIn, lane, 1500.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.3f));
        g.joinTrack(tauIn, lane);
        g.runLaps(3.0, OvalTest::runner(4.5f));
        g.run(150.0, OvalTest::runner(4.5f));
        g.leaveToRoad();
        g.road({g.trackPointAt(g.tauNow(), lane, 30.0)}, OvalTest::steady(1.5f));
        g.pause();
        g.stand(60.0);
        g.resume();
        g.road(routeOut(g, lane, 1500.0, rng), jog(3.3f));
        const TraceGen::Trace tr = g.finish();

        Oval::TrackStore store;
        const uint8_t number = storeTrack(store, tk, -1.0, 2.0, lane);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        char what[64];
        std::snprintf(what, sizeof what, "a pause just off the track, seed %u", seed);
        report(what, tr, r);
        EXPECT_EQ(r.decreases, 0u) << what;
        ASSERT_EQ(r.joins.size(), 1u) << what;
        EXPECT_EQ(r.joins[0].trackNumber, number) << what;
        const auto c = changes(r);
        ASSERT_EQ(c.size(), 2u) << what;
        EXPECT_EQ(c[1].second, Session::Segment::Road) << what;
        // Dated at the last reading counted on the line, before the pause:
        // at the resume would be a minute and more late.
        const double exitErr = Oval::msDiff(r.changes[1].tMs, tr.visits[0].exitMs) / 1000.0;
        EXPECT_NEAR(exitErr, 0.0, 16.0) << what;
        // The kernel's distance in the trace counts while paused, and the
        // Session's road does not, so the road is checked against its own
        // split: road and track add up to the total.
        EXPECT_NEAR(r.finalRoad + r.finalTrack, r.finalTotal, 0.5) << what;
    }
}

TEST(Session, ToiletDetourIsRoadAndTheTrackJoinedAgain)
{
    // A 3 minute, 300 m detour mid-session: road distance, then the track
    // joined again where the runner comes back onto it, and measured on the
    // line from the rejoin.
    for (uint32_t seed : {51u, 52u, 53u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(2.0f + static_cast<float>(seed - 51)), seed);
        const uint8_t lane = 2;
        const double  tauIn = 0.3;
        Pt home;
        const std::vector<Pt> in = routeIn(g, tauIn, lane, 1500.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.3f));
        g.joinTrack(tauIn, lane);
        g.runLaps(3.0, OvalTest::runner(4.5f));
        g.run(150.0, OvalTest::runner(4.5f));
        // Off to the toilet: across the lanes, 150 m away, a minute there,
        // and back onto the track somewhere else.
        g.leaveToRoad();
        const double tauOut = g.tauNow();
        std::vector<Pt> away = routeOut(g, lane, 150.0, rng);
        g.road(away, OvalTest::steady(1.5f));
        g.stand(60.0);
        const double tauRe = g.tauAfter(tauOut, lane, 90.0);
        g.road({g.trackPointAt(tauRe, lane, 30.0), g.trackPointAt(g.tauAfter(tauRe, lane, -12.0), lane, 20.0),
                g.trackPointAt(tauRe, lane, 0.0)},
               OvalTest::steady(1.5f));
        g.joinTrack(tauRe, lane);
        g.runLaps(3.0, OvalTest::runner(4.5f));
        g.run(120.0, OvalTest::runner(4.5f));
        g.leaveToRoad();
        g.road(routeOut(g, lane, 1500.0, rng), jog(3.3f));
        const TraceGen::Trace tr = g.finish();

        Oval::TrackStore store;
        const uint8_t number = storeTrack(store, tk, -1.0, 2.0, lane);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        char what[64];
        std::snprintf(what, sizeof what, "toilet detour, seed %u", seed);
        report(what, tr, r);
        // Walking back on at 1.5 m/s, the GPS error wandering: the rejoin
        // noticed up to 30 s late, the exit up to 15.2 s, over the four
        // seed sets.
        checkRoadTrackRoad(tr, r, number, what, true, 35.0, 16.0);
    }
}

TEST(Session, AJoinAfterAPauseOfHoursIsTimedRight)
{
    // A road run paused for two hours 30 m before a stored track, then on
    // onto it: the join is timed from the ring's points either side of the
    // pause, and must be timed where it happened, never after the reading
    // that raised it. The two hours add nothing.
    const uint32_t seed = 71u;
    std::mt19937 rng(PortableRandom::seeded(seed));
    const TraceGen::Track tk = randomTrack(rng);
    TraceGen::Generator g(tk, OvalTest::noisy(2.0f), seed);
    const uint8_t lane = 1;
    const double  tauIn = 0.3;
    Pt home;
    const std::vector<Pt> in = routeIn(g, tauIn, lane, 1200.0, rng, home);
    g.beginAt(home, Session::kNoLane);
    std::vector<Pt> approach(in.begin(), in.end() - 1);
    approach.push_back(g.trackPointAt(tauIn - 0.03, lane, 25.0)); // 25 m out, a little before the entry
    g.road(approach, jog(3.3f));
    g.pause();
    g.stand(2.0 * 3600.0);
    g.resume();
    g.road({g.trackPointAt(tauIn, lane, 0.0)}, jog(3.3f));
    g.joinTrack(tauIn, lane);
    g.runLaps(3.0, OvalTest::runner(4.5f));
    g.leaveToRoad();
    g.road(routeOut(g, lane, 600.0, rng), jog(3.3f));
    const TraceGen::Trace tr = g.finish();

    Oval::TrackStore store;
    storeTrack(store, tk, 1.0, -1.0);
    const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
    report("join after a pause of hours", tr, r);
    ASSERT_FALSE(r.changes.empty());
    ASSERT_FALSE(tr.visits.empty());
    for (size_t k = 0; k < r.changes.size(); ++k) {
        EXPECT_LE(Oval::msDiff(r.changes[k].tMs, tr.samples[r.changeSample[k]].tMs), 0)
            << "change " << k << " timed after the reading that raised it";
    }
    // The join, timed where the runner came onto the track.
    size_t join = r.changes.size();
    for (size_t k = 0; k < r.changes.size() && join == r.changes.size(); ++k) {
        join = r.changes[k].segment == Session::Segment::Track ? k : join;
    }
    ASSERT_LT(join, r.changes.size()) << "joined";
    EXPECT_NEAR(static_cast<double>(Oval::msDiff(r.changes[join].tMs, tr.visits[0].joinMs)), 0.0, 30000.0);
    // Measured on the line after lining up, the true distance run; the
    // pause's two hours of standing are in neither road nor track.
    const std::vector<double> starts = lineStartM(tr, r);
    ASSERT_EQ(starts.size(), 1u);
    EXPECT_GE(starts[0], 0.0) << "measured on the line";
    EXPECT_LE(starts[0], kLineStartStoredM);
    for (const LineRun& l : keptLineRuns(tr, r)) {
        EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << "on the line from reading " << l.from;
    }
    EXPECT_EQ(r.decreases, 0u);
    const Expected e = expected(tr, r);
    EXPECT_NEAR(r.finalTotal, e.total(), 30.0 + e.replayM);
    EXPECT_NEAR(r.finalRoad, e.road, 15.0) << "the road: its GPS distance, the pause's standing left out";
}

TEST(Session, APauseJustAfterArrivingStaysOutOfTheDistance)
{
    // Road onto a stored track, a 5 minute pause 20 m on (before the run has
    // noticed the track), then on. The join is replayed from where the
    // runner came on: the pause's standing adds nothing to the track.
    for (uint32_t seed : {81u, 82u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(2.0f), seed);
        const uint8_t lane = 1;
        const double  tauIn = 0.3;
        Pt home;
        const std::vector<Pt> in = routeIn(g, tauIn, lane, 1200.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.3f));
        g.joinTrack(tauIn, lane);
        g.run(20.0, OvalTest::runner(4.5f));
        g.pause();
        g.stand(300.0);
        g.resume();
        g.runLaps(4.0, OvalTest::runner(4.5f));
        g.leaveToRoad();
        g.road(routeOut(g, lane, 600.0, rng), jog(3.3f));
        const TraceGen::Trace tr = g.finish();
        Oval::TrackStore store;
        storeTrack(store, tk, 1.0, -1.0);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        char what[64];
        std::snprintf(what, sizeof what, "pause after arriving, seed %u", seed);
        report(what, tr, r);
        ASSERT_EQ(r.joins.size(), 1u) << what << ": the track was joined";
        ASSERT_EQ(r.changes.size(), 2u) << what;
        // The search for where the runner came on stops at a gap of over
        // kJoinGapMs between ring points (OVAL.md, arriving at a known track):
        // the pause. So the join is at the resume, and the 20 m before the
        // pause are road at GPS distance. Never before the entry, never long
        // after the resume.
        uint32_t resumeMs = 0;
        for (const TraceGen::Command& c : tr.commands) {
            if (c.kind == TraceGen::CmdKind::Resume) {
                resumeMs = c.tMs;
            }
        }
        EXPECT_GE(Oval::msDiff(r.changes[0].tMs, tr.visits[0].joinMs) / 1000.0, -15.0)
            << what << ": the join, not before the entry";
        EXPECT_LE(Oval::msDiff(r.changes[0].tMs, resumeMs) / 1000.0, 15.0)
            << what << ": the join, at the resume at the latest";
        // GPS distance until the line starts, the true distance from then
        // on, with no standing in it. Five minutes of standing counted would
        // add the GPS distance's jitter over 300 readings, hundreds of metres.
        double standing = 0.0;
        for (size_t i = tr.startIndex + 1; i < tr.samples.size(); ++i) {
            standing += tr.pausedAt[i] ? gpsStep(tr, i) : 0.0;
        }
        ASSERT_GT(standing, 100.0) << what << ": the pause would show if it counted";
        const Expected e = expected(tr, r);
        EXPECT_NEAR(r.finalTotal, e.total(), 20.0 + e.replayM) << what;
        EXPECT_NEAR(r.finalTrack, e.track, 20.0 + e.replayM) << what;
        EXPECT_NEAR(r.finalTrack, tr.truePhysM.back(), 50.0)
            << what << ": four laps and 20 m, the stretch before the line at GPS distance";
        for (const LineRun& l : keptLineRuns(tr, r)) {
            EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << what << ": on the line from reading " << l.from;
        }
        EXPECT_EQ(r.decreases, 0u) << what;
    }
}

TEST(Session, AShortPauseWithAWalkEndsTheStretchAJoinLooksAt)
{
    // Road onto a stored track, 12 m along it, then a 12 s pause in which
    // the runner walks 15 m on along the track, then on. No ring point is
    // added while paused, and the two either side are about 13 s apart, well
    // within the gap that ends a stretch for an outage: the pause ends it
    // all the same. So the join looks only at the points after the resume:
    // the track is joined there, not back at the entry before the pause.
    for (uint32_t seed : {91u, 92u, 93u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(2.0f), seed);
        const uint8_t lane = 1;
        const double  tauIn = 0.3;
        Pt home;
        const std::vector<Pt> in = routeIn(g, tauIn, lane, 1200.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.3f));
        g.joinTrack(tauIn, lane);
        g.run(12.0, OvalTest::runner(4.5f));
        g.pause();
        g.run(15.0, OvalTest::steady(1.25f));
        g.resume();
        g.runLaps(3.0, OvalTest::runner(4.5f));
        g.leaveToRoad();
        g.road(routeOut(g, lane, 600.0, rng), jog(3.3f));
        const TraceGen::Trace tr = g.finish();
        Oval::TrackStore store;
        storeTrack(store, tk, 1.0, -1.0);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        char what[64];
        std::snprintf(what, sizeof what, "a walk in a short pause, seed %u", seed);
        report(what, tr, r);
        uint32_t pauseMs = 0, resumeMs = 0;
        for (const TraceGen::Command& c : tr.commands) {
            if (c.kind == TraceGen::CmdKind::Pause) {
                pauseMs = c.tMs;
            } else if (c.kind == TraceGen::CmdKind::Resume) {
                resumeMs = c.tMs;
            }
        }
        ASSERT_LT(Oval::msDiff(resumeMs, pauseMs), 20000) << what << ": shorter than an outage that ends a stretch";
        ASSERT_EQ(r.joins.size(), 1u) << what << ": the track was joined";
        ASSERT_FALSE(r.changes.empty()) << what;
        EXPECT_EQ(r.changes[0].segment, Session::Segment::Track) << what;
        // Crossing the pause, the join would reach back to the entry, 12 m
        // (under 3 s) before it.
        EXPECT_GT(Oval::msDiff(r.changes[0].tMs, pauseMs), 0) << what << ": the join, not before the pause";
        EXPECT_LE(Oval::msDiff(r.changes[0].tMs, resumeMs) / 1000.0, 15.0) << what << ": nor long after the resume";
        EXPECT_EQ(r.decreases, 0u) << what;
    }
}

TEST(Session, OneWildFixFarAwayChangesNothing)
{
    // A single fix 5 km away (the receiver's wild reading) just before a
    // stored track: the run goes on as without it, the track joined and
    // measured the same.
    const uint32_t seed = 2u;
    std::mt19937 rng(PortableRandom::seeded(seed));
    const TraceGen::Track tk = randomTrack(rng);
    TraceGen::Trace tr = roadTrackRoadSession(seed, tk, OvalTest::noisy(2.5f), 1);
    Oval::TrackStore store;
    storeTrack(store, tk, 2.0, -1.5);
    const Replay::SessionResult clean = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
    ASSERT_FALSE(tr.visits.empty());
    // Without the wild fix the track is joined and measured on the line.
    ASSERT_EQ(clean.joins.size(), 1u);
    ASSERT_GE(lineStartM(tr, clean)[0], 0.0);
    const size_t k = tr.visits[0].joinSample > 20 ? tr.visits[0].joinSample - 20 : tr.startIndex + 1;
    tr.samples[k].lat += 0.045; // about 5 km north
    const Replay::SessionResult wild = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
    EXPECT_EQ(wild.joins.size(), clean.joins.size());
    EXPECT_EQ(wild.changes.size(), clean.changes.size());
    EXPECT_EQ(wild.decreases, 0u);
    EXPECT_NEAR(wild.finalTrack, clean.finalTrack, 10.0f);
    EXPECT_NEAR(wild.finalTotal, clean.finalTotal, 30.0f);
}

TEST(Session, WildFixesScatteredFarAwayDoNotMoveTheFrame)
{
    // As above, with three wild fixes in a row, 5 km out to the north, the
    // east and the south: far from the frame's origin, but not where each
    // other are, so not a runner who got there. The frame stays where it
    // was (moved, every ring point would be pulled out to the edge of the
    // frame, decimetres in an int16), and the run goes on as without them.
    const uint32_t seed = 2u;
    std::mt19937 rng(PortableRandom::seeded(seed));
    const TraceGen::Track tk = randomTrack(rng);
    TraceGen::Trace tr = roadTrackRoadSession(seed, tk, OvalTest::noisy(2.5f), 1);
    Oval::TrackStore store;
    storeTrack(store, tk, 2.0, -1.5);
    // Where the frame's origin is at the end.
    auto run = [&](const TraceGen::Trace& t, double& lat, double& lon) {
        return Replay::runSession(t, Oval::LaneTable::outdoor(), Oval::Config(), &store,
                                  [&](size_t, Session& ss) {
                                      lat = ss.frame().originLat();
                                      lon = ss.frame().originLon();
                                  });
    };
    double cLat = 0.0, cLon = 0.0, wLat = 0.0, wLon = 0.0;
    const Replay::SessionResult clean = run(tr, cLat, cLon);
    ASSERT_FALSE(tr.visits.empty());
    ASSERT_EQ(clean.joins.size(), 1u);
    const size_t k = tr.visits[0].joinSample > 20 ? tr.visits[0].joinSample - 20 : tr.startIndex + 1;
    tr.samples[k].lat += 0.045;     // about 5 km north
    tr.samples[k + 1].lon += 0.072; // about 5 km east
    tr.samples[k + 2].lat -= 0.045; // about 5 km south
    const Replay::SessionResult wild = run(tr, wLat, wLon);
    EXPECT_EQ(wLat, cLat) << "the frame moved";
    EXPECT_EQ(wLon, cLon) << "the frame moved";
    EXPECT_EQ(wild.joins.size(), clean.joins.size());
    EXPECT_EQ(wild.changes.size(), clean.changes.size());
    EXPECT_EQ(wild.decreases, 0u);
    EXPECT_NEAR(wild.finalTrack, clean.finalTrack, 10.0f);
    EXPECT_NEAR(wild.finalTotal, clean.finalTotal, 30.0f);
}

TEST(Session, APauseOffTheTrackKeepsTheVisit)
{
    // Paused mid-lap, the runner walks 60 m off to a tap, stands, walks back
    // to where they stopped and resumes. Nothing leaves the track while
    // paused: one visit, and the walk adds nothing.
    for (uint32_t seed : {61u, 62u, 63u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(2.5f), seed);
        const uint8_t lane = 1;
        const double  tauIn = 0.3;
        Pt home;
        const std::vector<Pt> in = routeIn(g, tauIn, lane, 1500.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.3f));
        g.joinTrack(tauIn, lane);
        g.runLaps(2.0, OvalTest::runner(4.5f));
        g.run(150.0, OvalTest::runner(4.5f));
        g.pause();
        g.leaveToRoad();
        const double tauOut = g.tauNow();
        g.road(routeOut(g, lane, 60.0, rng), OvalTest::steady(1.2f));
        g.stand(30.0);
        g.road({g.trackPointAt(tauOut, lane, 20.0), g.trackPointAt(tauOut, lane, 0.0)}, OvalTest::steady(1.2f));
        g.joinTrack(tauOut, lane);
        g.resume();
        g.run(250.0, OvalTest::runner(4.5f));
        g.runLaps(2.0, OvalTest::runner(4.5f));
        g.run(100.0, OvalTest::runner(4.5f));
        g.leaveToRoad();
        g.road(routeOut(g, lane, 1500.0, rng), jog(3.3f));
        const TraceGen::Trace tr = g.finish();

        Oval::TrackStore store;
        storeTrack(store, tk, 1.0, -1.0);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        char what[64];
        std::snprintf(what, sizeof what, "pause off the track, seed %u", seed);
        report(what, tr, r);
        EXPECT_EQ(r.joins.size(), 1u) << what << ": one visit";
        EXPECT_EQ(r.changes.size(), 2u) << what << ": onto the track and off at the end";
        EXPECT_EQ(r.decreases, 0u) << what;
        // The way to the tap and back is no distance: the track is the true
        // distance run from the line's start, all in one stretch.
        const std::vector<LineRun> runs = keptLineRuns(tr, r);
        ASSERT_EQ(runs.size(), 1u) << what << ": on the line through the pause";
        EXPECT_NEAR(runs[0].errM, 0.0, lineAllowM(tr, runs[0])) << what;
        const Expected e = expected(tr, r);
        EXPECT_NEAR(r.finalTrack, e.track, 20.0 + e.replayM) << what;
        EXPECT_NEAR(r.finalTotal, e.total(), 40.0 + e.replayM) << what;
    }
}

TEST(Session, LaneOnArrival)
{
    std::mt19937 rng(PortableRandom::seeded(61));
    const TraceGen::Track tk = randomTrack(rng);
    // Road with no lane onto the track in trackLane; changeTo, if not 0, is
    // set 80 m after arriving (after the notice).
    auto build = [&](uint32_t seed, uint8_t trackLane, uint8_t changeTo) {
        std::mt19937 r2(PortableRandom::seeded(seed));
        TraceGen::Generator g(tk, OvalTest::noisy(3.0f), seed);
        Pt home;
        const std::vector<Pt> in = routeIn(g, 1.5, trackLane, 1500.0, r2, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.3f));
        g.joinTrack(1.5, trackLane);
        if (changeTo != 0) {
            g.run(80.0, OvalTest::runner(4.5f));
            g.setLane(changeTo);
            g.runLaps(5.0, OvalTest::runner(4.5f));
        } else {
            g.runLaps(5.0, OvalTest::runner(4.5f));
        }
        g.run(200.0, OvalTest::runner(4.5f));
        g.leaveToRoad();
        g.road(routeOut(g, trackLane, 500.0, r2), jog(3.3f));
        return g.finish();
    };

    // A stored track last run in lane 3, run in lane 3: joined on lane 3
    // with no input.
    {
        const TraceGen::Trace tr = build(62, 3, 0);
        Oval::TrackStore store;
        const uint8_t number = storeTrack(store, tk, 1.0, 1.0, 3);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        report("stored lane 3, run in lane 3", tr, r);
        ASSERT_EQ(r.joins.size(), 1u);
        EXPECT_EQ(r.joins[0].lane, 3u) << "the lane last run there";
        checkRoadTrackRoad(tr, r, number, "lane 3, no input");
        EXPECT_EQ(r.outcome.lane, 3u);
    }
    // A stored track last run in lane 1; today lane 5: joined on lane 1, the
    // runner sets lane 5 after the notice, and it stands from there: lane
    // 5's line is measured from then on.
    {
        const TraceGen::Trace tr = build(63, 5, 5);
        Oval::TrackStore store;
        const uint8_t number = storeTrack(store, tk, 1.0, 1.0, 1);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        report("stored lane 1, lane 5 set after", tr, r);
        ASSERT_EQ(r.joins.size(), 1u);
        EXPECT_EQ(r.joins[0].lane, 1u) << "joined on the lane last run there";
        EXPECT_EQ(r.outcome.lane, 5u) << "the runner's lane from there on";
        checkRoadTrackRoad(tr, r, number, "lane 5 set after the notice");
    }
    // A stored track last run in lane 1, run today in lane 8 with the day's
    // GPS 5 m outward, and no lane set: lane 8 is on the track, so it is one
    // visit. Leaving is placed later than on the runner's own lane (no
    // reading is close to lane 1's line), within 30 s. Measured on lane 1's
    // line, the distance is short by the lanes' difference (about 53 m a
    // lap): the runner's lane is theirs to set.
    for (uint32_t seed : {65u, 66u, 67u}) {
        const TraceGen::Trace tr = build(seed, 8, 0);
        Oval::TrackStore store;
        storeTrack(store, tk, 3.5, 3.5, 1);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        report("stored lane 1, run in lane 8", tr, r);
        ASSERT_EQ(r.joins.size(), 1u) << "seed " << seed << ": one visit";
        EXPECT_EQ(r.joins[0].lane, 1u);
        ASSERT_EQ(r.changes.size(), 2u) << "seed " << seed << ": no exit until the runner leaves";
        EXPECT_NEAR(Oval::msDiff(r.changes[1].tMs, tr.visits[0].exitMs) / 1000.0, 0.0, 30.0) << "seed " << seed;
        EXPECT_EQ(r.decreases, 0u);
        // Each stretch on the line: lane 1's share of the true lane 8
        // distance (lane 1 is 400 m a lap, lane 8 453 m), whole laps; the
        // lanes differ only on the bends, so a part lap's share is up to
        // half a lap's difference either way.
        const Oval::LaneTable lanes = Oval::LaneTable::outdoor();
        const double ratio = lanes.lapLengthM(1) / lanes.lapLengthM(8);
        const std::vector<LineRun> runs = keptLineRuns(tr, r);
        EXPECT_FALSE(runs.empty()) << "seed " << seed << ": on the line at all";
        for (const LineRun& l : runs) {
            const double truth = tr.truePhysM[l.to] - tr.truePhysM[l.from];
            const double got   = l.errM + truth;
            EXPECT_LT(got, truth) << "seed " << seed << ": on lane 1's line";
            EXPECT_NEAR(got, ratio * truth, lineAllowM(tr, l) + 0.5 * (lanes.lapLengthM(8) - lanes.lapLengthM(1)))
                << "seed " << seed << ": on lane 1's line";
        }
    }
}

TEST(Session, TrackNotStoredInLane8WithGpsDistanceOver)
{
    // Lane 8 (453 m) with GPS distance 12% over, jogged slowly, set on
    // arrival at a track that is not stored: the over-read stays in what was
    // measured before the first fit; on the line, the true distance. Left by
    // itself.
    for (uint32_t seed : {81u, 82u, 83u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Noise n = OvalTest::noisy(3.0f, 0.1f, 0.3f);
        n.distScale = 1.12f;
        TraceGen::Generator g(tk, n, seed);
        Pt home;
        const std::vector<Pt> in = routeIn(g, 2.5, 8, 1200.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.0f));
        g.joinTrack(2.5, 8);
        g.setLane(8);
        g.runLaps(4.0, jog(2.6f));
        g.run(150.0, jog(2.6f));
        g.leaveToRoad();
        g.road(routeOut(g, 8, 400.0, rng), jog(3.0f));
        const TraceGen::Trace tr = g.finish();
        const double over = (tr.gpsDistM / (tr.trueRoadM.back() + 4.0 * 453.03 + 150.0)) - 1.0;

        const Replay::SessionResult r = Replay::runSession(tr);
        char what[64];
        std::snprintf(what, sizeof what, "lane 8, GPS %+.0f%%, seed %u", 100.0 * over, seed);
        report(what, tr, r);
        checkRoadTrackRoad(tr, r, 0, what, false);
        // The track: no more than the over-read on the stretch before the
        // line above the truth.
        const std::vector<double> starts = lineStartM(tr, r);
        ASSERT_FALSE(starts.empty()) << what << ": on the line at all";
        const double before = starts[0];
        EXPECT_NEAR(r.finalTrack, tr.truePhysM.back() + 0.12 * before, 20.0 + 0.05 * before) << what;
    }
}

TEST(Session, NoLaneFromACarParkThenALaneOnTheTrack)
{
    // Start pressed with no lane in a car park about 100 m from a track that
    // is not stored, a jog onto the track, the lane set there, then 6 laps.
    for (uint32_t seed : {91u, 92u, 93u, 94u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(2.0f + 0.75f * static_cast<float>(seed - 91)), seed);
        const double tauIn = 0.2;
        const Pt carPark = g.trackPointAt(0.5, 1, 100.0);
        g.beginAt(carPark, Session::kNoLane);
        g.stand(20.0);
        g.road({g.trackPointAt(0.1, 1, 30.0), g.trackPointAt(g.tauAfter(tauIn, 1, -12.0), 1, 20.0),
                g.trackPointAt(tauIn, 1, 0.0)},
               jog(2.5f));
        g.joinTrack(tauIn, 1);
        g.setLane(1);
        g.runLaps(6.0, OvalTest::runner(4.5f));
        g.run(150.0, OvalTest::runner(4.0f));
        const TraceGen::Trace tr = g.finish();

        const Replay::SessionResult r = Replay::runSession(tr);
        char what[64];
        std::snprintf(what, sizeof what, "car park, no lane, seed %u", seed);
        report(what, tr, r);
        EXPECT_EQ(r.decreases, 0u);
        EXPECT_EQ(r.segment.back(), static_cast<uint8_t>(Session::Segment::Track)) << what;
        ASSERT_EQ(r.changes.size(), 1u);
        const Session::Event& toTrack = r.changes.back();
        ASSERT_EQ(toTrack.segment, Session::Segment::Track);
        EXPECT_NEAR(Oval::msDiff(toTrack.tMs, tr.visits[0].joinMs) / 1000.0, 0.0, 1.5) << what;
        const double start = lineStartM(tr, r)[0];
        EXPECT_GE(start, 0.0) << what << ": measured on the line (calibration stage "
                              << static_cast<int>(r.finalStage) << ")";
        EXPECT_LE(start, kLineStartNewM) << what;
        double lineErr = 0.0;
        for (const LineRun& l : keptLineRuns(tr, r)) {
            EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << what << ": on the line from reading " << l.from;
            lineErr += std::fabs(l.errM);
        }
        const Expected e = expected(tr, r);
        EXPECT_NEAR(r.finalTrack, e.track, 10.0 + lineErr + e.replayM) << what;
        EXPECT_NEAR(r.finalTotal, e.total(), 10.0 + lineErr + e.replayM) << what;
    }
}

TEST(Session, TwoNewTracksInARunAreCountedAsEachVisitCloses)
{
    // From the road onto a track that is not stored (lane 1 set there, five
    // laps to learn it), out to the road with "No lane", on 700 m east to a
    // second one (learnt the same way) and out again. newTracksSoFar()
    // counts the visits closed with a new track's fit: none on the first
    // track, one from leaving it, two from leaving the second.
    for (uint32_t seed : {101u, 102u, 103u}) {
        TraceGen::Track a; // heading 0: track coordinates are east and north
        TraceGen::Track b = a;
        Oval::LocalFrame f;
        f.setOrigin(a.centreLat, a.centreLon);
        f.toLatLon(Oval::Vec2{700.0f, 0.0f}, b.centreLat, b.centreLon);
        const TraceGen::Noise nz = OvalTest::noisy(3.0f);

        // A visit from where the runner is (from, in the track's
        // coordinates) to the middle of the back straight, five laps, and
        // out to `to`.
        auto visit = [](TraceGen::Generator& g, Pt from, Pt to, uint32_t t0Ms, int prime) {
            const Pt entry = g.trackPointAt(2.5, 1);
            const Pt gate  = g.trackPointAt(g.tauAfter(2.5, 1, -12.0), 1, 22.0);
            g.beginAt(from, Session::kNoLane, t0Ms, prime);
            g.road({{-120.0, 100.0}, gate, entry}, jog(3.3f));
            g.joinTrack(2.5, 1);
            g.setLane(1);
            g.runLaps(5.0, OvalTest::runner(4.5f));
            g.leaveToRoad();
            g.road({g.trackPointAt(g.tauNow(), 1, 25.0)}, jog(3.0f));
            g.setLane(Session::kNoLane);
            g.road({{150.0, 100.0}, to}, jog(3.3f));
        };
        TraceGen::Generator ga(a, nz, seed);
        visit(ga, {-300.0, 120.0}, {350.0, 100.0}, 1000000u, 6);
        TraceGen::Trace tr = ga.finish();
        // The second track's run carries on from the first's last reading:
        // the same place (700 m west of its centre), the clock and the GPS
        // distance going on.
        TraceGen::Noise nzb = nz;
        nzb.gpsDistStartM = tr.samples.back().gpsDistM;
        TraceGen::Generator gb(b, nzb, seed + 1000u);
        visit(gb, {-350.0, 100.0}, {300.0, 100.0}, tr.samples.back().tMs, 0);
        const TraceGen::Trace tb = gb.finish();
        const size_t firstB = tr.samples.size();
        tr.samples.insert(tr.samples.end(), tb.samples.begin(), tb.samples.end());
        for (TraceGen::Command c : tb.commands) {
            c.beforeSample += firstB;
            tr.commands.push_back(c);
        }

        std::vector<uint8_t> soFar(tr.samples.size(), 0);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), nullptr,
                                                           [&](size_t i, Session& s) { soFar[i] = s.newTracksSoFar(); });
        char what[48];
        std::snprintf(what, sizeof what, "two new tracks, seed %u", seed);
        std::vector<size_t> noLane;
        for (const TraceGen::Command& c : tr.commands) {
            if (c.kind == TraceGen::CmdKind::SetLane && c.lane == Session::kNoLane) {
                noLane.push_back(c.beforeSample);
            }
        }
        ASSERT_EQ(noLane.size(), 2u);
        ASSERT_LT(noLane[0], firstB);
        ASSERT_GT(noLane[1], firstB);
        ASSERT_LT(noLane[1], soFar.size());
        EXPECT_EQ(r.visited, 2u) << what;
        EXPECT_EQ(r.outcome.kind, Oval::StoreOutcome::Kind::New) << what;
        // Seed sets 0 to 3: the count goes up at each "No lane", and only there.
        EXPECT_EQ(soFar[noLane[0] - 1], 0u) << what << ": on the first track";
        EXPECT_EQ(soFar[noLane[0]], 1u) << what << ": the first track left";
        EXPECT_EQ(soFar[noLane[1] - 1], 1u) << what << ": on the second track";
        EXPECT_EQ(soFar[noLane[1]], 2u) << what << ": the second track left";
        EXPECT_EQ(soFar.back(), 2u) << what;
    }
}

TEST(Session, ALanePositionOnlyOnTheLineWithAGoodReading)
{
    // From the road onto a stored track, lane 3 set there, two laps, then
    // 3 readings at HDOP 6 (over maxHdop), 3 with no fix, half a lap more,
    // and out to the road. A position on the lane line is given for a
    // reading on the line that is good, and none for a reading that is not
    // (it has no position), nor before the line starts or on the road.
    std::vector<double> errM;
    for (uint32_t seed : {111u, 112u, 113u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        TraceGen::Track tk; // heading 0: track coordinates are east and north
        Oval::TrackStore store;
        storeTrack(store, tk, 0.0, 0.0);
        TraceGen::Generator g(tk, OvalTest::noisy(3.0f), seed);
        Pt home;
        const std::vector<Pt> in = routeIn(g, 0.5, 3, 300.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.3f));
        g.joinTrack(0.5, 3);
        g.setLane(3);
        g.runLaps(2.0, OvalTest::runner(4.5f));
        g.poorHdop(true, 6.0f, 6.0f);
        g.run(3.0 * 4.5, OvalTest::steady(4.5f));
        g.poorHdop(false);
        g.run(20.0, OvalTest::steady(4.5f));
        g.dropout(true);
        g.run(3.0 * 4.5, OvalTest::steady(4.5f));
        g.dropout(false);
        g.runLaps(0.5, OvalTest::runner(4.5f));
        g.leaveToRoad();
        g.road(routeOut(g, 3, 300.0, rng), jog(3.3f));
        const TraceGen::Trace tr = g.finish();

        Oval::LocalFrame f;
        f.setOrigin(tk.centreLat, tk.centreLon);
        const Oval::Config cfg;
        size_t given = 0, notGood = 0, beforeLine = 0, road = 0;
        char what[48];
        std::snprintf(what, sizeof what, "lane positions, seed %u", seed);
        const Replay::SessionResult r = Replay::runSession(
            tr, Oval::LaneTable::outdoor(), cfg, &store, [&](size_t i, Session& s) {
                double lat = 0.0, lon = 0.0;
                const bool onLine = s.lanePositions();
                const bool placed = s.lanePosition(lat, lon);
                const Oval::Sample& x = tr.samples[i];
                const bool good = x.fix && x.hdop >= 0.0f && x.hdop <= cfg.maxHdop;
                const bool line = s.segment() == Session::Segment::Track && s.tracker().onLine();
                if (tr.onTrack[i] == 0 && s.segment() == Session::Segment::Road) {
                    ++road;
                    EXPECT_FALSE(onLine) << what << ": reading " << i << " on the road";
                    EXPECT_FALSE(placed) << what << ": reading " << i << " on the road";
                } else if (s.segment() == Session::Segment::Track && !line) {
                    ++beforeLine;
                    EXPECT_FALSE(onLine) << what << ": reading " << i << " not on the line";
                } else if (line && !good) {
                    ++notGood;
                    EXPECT_FALSE(placed) << what << ": reading " << i << (x.fix ? " at HDOP " : " with no fix")
                                         << x.hdop;
                } else if (line && tr.onTrack[i] != 0) {
                    ++given;
                    EXPECT_TRUE(onLine && placed) << what << ": reading " << i << " on the line";
                    if (placed && tr.trueTau[i] >= 0.0) {
                        // Against the runner's place on lane 3's line, with
                        // the day's GPS offset the drift tracking follows:
                        // the reading's noise along the line (3 m) stays.
                        // Seed sets 0 to 3: 2.3 to 2.9 m on average, 11.0 m
                        // at worst.
                        const Pt truth = g.trackPointAt(tr.trueTau[i], 3);
                        const Oval::Vec2 p = f.toLocal(lat, lon);
                        errM.push_back(std::hypot(p.x - (truth.u + tr.offsetE[i]), p.y - (truth.v + tr.offsetN[i])));
                        EXPECT_LT(errM.back(), 14.0) << what << ": reading " << i;
                    }
                }
            });
        // Seed sets 0 to 3: 207 to 218 readings given, 20 to 31 on the
        // track before the line, 168 to 173 on the road.
        EXPECT_GT(given, 150u) << what;
        EXPECT_EQ(notGood, 6u) << what;
        EXPECT_GT(beforeLine, 0u) << what;
        EXPECT_GT(road, 100u) << what;
    }
    OvalTest::printStats("lane position against the truth (m)", errM);
}
