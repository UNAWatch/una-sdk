// The runner's lane during a run (Oval::Session::setLane()), and
// leaving a track judged beyond its lanes (Oval::Tracker).

#include "SessionTestUtil.hpp"
#include "TraceCsv.hpp"

#include "Oval/Odometer.hpp"
#include "Oval/PauseLog.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace SessionTest;
using Oval::Session;
using TraceGen::Pt;

namespace {

// ---------------------------------------------------------------------------
// A Tracker on a supplied track, a reading a second at a chosen offset, with
// the odometer kept as the Session keeps it.
// ---------------------------------------------------------------------------

struct TrackerDriver {
    Oval::LocalFrame f;
    Oval::TrackModel m;   // in f
    Oval::TrackModel geo; // supplied
    Oval::Tracker    t;
    Oval::LaneTable  table = Oval::LaneTable::outdoor();
    Oval::Odometer   odo;
    Oval::PauseLog   pauses;
    uint32_t         tMs   = 1000000u;
    float            tau   = 0.1f;
    double           dist  = 1000.0;
    Oval::Vec2       lastP;
    bool             haveP = false;
    int              offOn = 0, onOff = 0;
    bool             wasOff = false, everLeft = false;

    TrackerDriver()
    {
        const double lat = 51.5, lon = -0.12;
        geo = Oval::TrackModel::fromGeo(lat, lon, 20.0f, 36.5f, false, 50.0f);
        f.setOrigin(lat, lon);
        m = geo;
        m.placeIn(f);
    }
    Oval::Sample sampleAt(Oval::Vec2 p)
    {
        Oval::Sample s;
        s.tMs = tMs;
        f.toLatLon(p, s.lat, s.lon);
        s.fix  = true;
        s.hdop = -1.0f;
        if (haveP) {
            dist += Oval::length(p - lastP);
        }
        lastP = p;
        haveP = true;
        s.gpsDistM = static_cast<float>(dist);
        s.altM     = 50.0f;
        return s;
    }
    void update(const Oval::Sample& s)
    {
        odo.add(s, true, f.toLocal(s.lat, s.lon), pauses, pauses.isPaused(), t.config().maxSpeedMps);
        t.update(s, static_cast<float>(odo.metres()));
    }
    void begin(uint8_t lane)
    {
        t.start(tMs, lane, table, &geo);
        tMs += 500;
        update(sampleAt(m.pointAt(tau, table.lineOffsetM(lane))));
    }
    void pause(uint32_t at)
    {
        pauses.pause(at);
        t.pause(at);
    }
    void resume(uint32_t at)
    {
        pauses.resume(at);
        t.resume(at);
    }
    // One second along the line laneOff (metres from the kerb) at v, lat off it.
    void step(float laneOff, float lat, float v = 5.0f)
    {
        const float len = m.lapLengthM(laneOff);
        tau = m.tauOf(std::fmod(m.sOf(tau, laneOff) + v, len), laneOff);
        tMs += 1000;
        update(sampleAt(m.pointAt(tau, laneOff, lat)));
        onOff += t.isOffTrack() && !wasOff ? 1 : 0;
        offOn += !t.isOffTrack() && wasOff ? 1 : 0;
        wasOff   = t.isOffTrack();
        everLeft = everLeft || t.hasLeft();
    }
};

// The GPS distance over paused readings: what a pause counted would add.
double pausedGps(const TraceGen::Trace& tr)
{
    double m = 0.0;
    for (size_t i = tr.startIndex + 1; i < tr.samples.size(); ++i) {
        m += tr.pausedAt[i] ? gpsStep(tr, i) : 0.0;
    }
    return m;
}

bool everOnLine(const Replay::SessionResult& r)
{
    return std::find(r.onLine.begin(), r.onLine.end(), 1) != r.onLine.end();
}

} // namespace

// ---------------------------------------------------------------------------
TEST(OffLanes, EdgeLanesLeaveOnceOrStay)
{
    // A runner keeping a fixed offset beyond the edge lane (inside lane 1, or
    // outside lane 8) for 4 minutes: within offLanesM the track, beyond it
    // off once and left, never flipping between the two.
    struct Case {
        uint8_t lane;
        float   lat;
        bool    leaves;
    };
    const Case cases[] = {{1, -11.0f, false}, {1, -13.5f, true}, {1, -16.0f, true},
                          {8, 11.0f, false},  {8, 13.5f, true},  {8, 16.0f, true}};
    for (const Case& c : cases) {
        TrackerDriver d;
        d.begin(c.lane);
        const float off = d.table.lineOffsetM(c.lane);
        for (int i = 0; i < 180; ++i) {
            d.step(off, 0.0f);
        }
        // On the track before the offset, so a leave is one made after it.
        ASSERT_TRUE(d.t.onLine()) << "lane " << int(c.lane) << ": measured on the line after lining up";
        ASSERT_FALSE(d.wasOff) << "lane " << int(c.lane) << ": off the track in the warm-up";
        ASSERT_FALSE(d.everLeft) << "lane " << int(c.lane) << ": left in the warm-up";
        d.onOff = d.offOn = 0;
        for (int i = 0; i < 240; ++i) {
            d.step(off, c.lat, 4.0f);
        }
        EXPECT_EQ(d.everLeft, c.leaves) << "lane " << int(c.lane) << " at " << c.lat << " m";
        EXPECT_EQ(d.onOff, c.leaves ? 1 : 0) << "lane " << int(c.lane) << " at " << c.lat << " m";
        EXPECT_EQ(d.offOn, 0) << "lane " << int(c.lane) << " at " << c.lat << " m: no flipping back";
    }
}

TEST(OffLanes, AReadingOffBeforeAPauseIsForgotten)
{
    // One reading off the track, a long pause, then off the track after the
    // resume: the runner left after the resume, not before the pause.
    TrackerDriver d;
    d.begin(1);
    const float line1 = d.table.lineOffsetM(1);
    for (int i = 0; i < 40; ++i) {
        d.step(line1, 0.0f);
    }
    ASSERT_TRUE(d.t.onLine());
    d.step(line1, -40.0f);
    ASSERT_FALSE(d.t.isOffTrack());
    d.pause(d.tMs + 500);
    d.tMs += 600000;
    const uint32_t resumeT = d.tMs + 200;
    d.resume(resumeT);
    for (int i = 0; i < 5 && !d.t.isOffTrack(); ++i) {
        d.step(line1, -40.0f);
    }
    ASSERT_TRUE(d.t.isOffTrack());
    EXPECT_GE(Oval::msDiff(d.t.offTrackFromTMs(), resumeT), 0) << "dated after the resume";
}

TEST(OffLanes, APauseInAShortSpellOffCreditsNothingWalked)
{
    // Off the track, then a long pause in which the runner walks round the
    // outside and back on: the way walked while paused is not credited,
    // whether or not they were already stepping back on at the pause.
    for (int onBefore : {0, 2}) {
        TrackerDriver d;
        d.begin(1);
        const float line1 = d.table.lineOffsetM(1);
        for (int i = 0; i < 40; ++i) {
            d.step(line1, 0.0f);
        }
        ASSERT_TRUE(d.t.onLine());
        for (int i = 0; i < 5 && !d.t.isOffTrack(); ++i) {
            d.step(line1, -40.0f, 1.0f);
        }
        for (int i = 0; i < onBefore; ++i) {
            d.step(line1, 0.0f, 1.0f);
        }
        ASSERT_TRUE(d.t.isOffTrack());
        ASSERT_FALSE(d.t.hasLeft());
        d.pause(d.tMs + 500);
        const float before = d.t.distanceM();
        d.tau = d.m.tauOf(std::fmod(d.m.sOf(d.tau, line1) + 80.0f, d.m.lapLengthM(line1)), line1);
        d.tMs += 120000;
        d.resume(d.tMs + 200);
        for (int i = 0; i < 8; ++i) {
            d.step(line1, 0.0f, 1.0f);
        }
        ASSERT_FALSE(d.t.isOffTrack());
        EXPECT_LT(d.t.distanceM() - before, 30.0f) << "the 80 m walked while paused; on before " << onBefore;
    }
}

TEST(OffLanes, AWrongLaneLeavesWhereTheRunnerLeft)
{
    // Lane 8 set, the runner over in lane 1 for two laps, then off into the
    // infield: off once it is clear of the lanes, and left where they left
    // (not at the last reading on lane 8's line, laps back).
    for (int wrong = 0; wrong < 2; ++wrong) {
        TrackerDriver d;
        d.begin(wrong ? 8 : 1);
        const float l8 = d.table.lineOffsetM(8), l1 = d.table.lineOffsetM(1);
        const float first = wrong ? l8 : l1;
        for (int i = 0; i < 120; ++i) {
            d.step(first, 0.0f);
        }
        for (int i = 0; i < 6; ++i) {
            d.step(l1, (first - l1) * (1.0f - static_cast<float>(i + 1) / 6.0f));
        }
        for (int i = 0; i < 170; ++i) {
            d.step(l1, 0.0f);
        }
        const uint32_t leaveT = d.tMs;
        float lat = 0.0f;
        for (int i = 0; i < 60; ++i) {
            lat = lat - 1.5f < -30.0f ? -30.0f : lat - 1.5f;
            d.step(l1, lat, 0.2f);
        }
        EXPECT_TRUE(d.t.isOffTrack() || d.t.hasLeft()) << "wrong " << wrong;
        EXPECT_NEAR(Oval::msDiff(d.t.offTrackFromTMs(), leaveT) / 1000.0, 0.0, 15.0) << "wrong " << wrong;
    }
}

// ---------------------------------------------------------------------------
// The runner's lane in a Session
// ---------------------------------------------------------------------------

TEST(LaneSetting, ALaneGivenAgainEndsTheNoLaneBlock)
{
    // "No lane" and the lane again at once (a mis-tap put right), then a
    // detour 60 m off: the track is joined again by itself on coming back,
    // and measured on the line there too.
    for (uint32_t seed : {51u, 52u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(2.5f), seed);
        const uint8_t lane = 2;
        const double  tauIn = 0.3;
        Pt home;
        const std::vector<Pt> in = routeIn(g, tauIn, lane, 1500.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(in, jog(3.3f));
        g.joinTrack(tauIn, lane);
        g.runLaps(2.0, OvalTest::runner(4.5f));
        g.run(150.0, OvalTest::runner(4.5f));
        g.setLane(Session::kNoLane);
        g.setLane(lane);
        g.run(250.0, OvalTest::runner(4.5f));
        g.runLaps(1.0, OvalTest::runner(4.5f));
        g.leaveToRoad();
        const double tauOut = g.tauNow();
        g.road({g.trackPointAt(tauOut, lane, 60.0)}, OvalTest::steady(1.5f));
        g.stand(60.0);
        const double tauRe = g.tauAfter(tauOut, lane, 40.0);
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
        storeTrack(store, tk, -1.0, 2.0, lane);
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        EXPECT_EQ(r.joins.size(), 2u) << "seed " << seed << ": joined on arrival and after the detour";
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        ASSERT_FALSE(r.joins.empty());
        const size_t rejoin = r.joinSample.back();
        EXPECT_TRUE(std::find(r.onLine.begin() + rejoin, r.onLine.end(), 1) != r.onLine.end())
            << "seed " << seed << ": measured on the line after the rejoin";
        for (const LineRun& l : keptLineRuns(tr, r)) {
            EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << "seed " << seed << ": on the line from reading " << l.from;
        }
        const Expected e = expected(tr, r);
        EXPECT_NEAR(r.finalTotal, e.total(), 40.0 + e.replayM) << "seed " << seed;
    }
}

TEST(LaneSetting, NoLaneAfterWalkingOffKeepsTheWayOff)
{
    // "No lane" set after the runner has gone off the track, before the
    // exit is confirmed: the road starts where they left, so its GPS
    // distance is the same as with no press.
    for (uint32_t seed : {61u, 62u}) {
        double road[2] = {0.0, 0.0};
        for (int press = 0; press < 2; ++press) {
            std::mt19937 rng(PortableRandom::seeded(seed));
            const TraceGen::Track tk = randomTrack(rng);
            TraceGen::Generator g(tk, OvalTest::noisy(2.5f), seed);
            const uint8_t lane = 3;
            g.begin(0.2f, lane);
            g.runLaps(4.3, OvalTest::runner(4.5f));
            g.leaveToRoad();
            const std::vector<Pt> away = routeOut(g, lane, 1000.0, rng);
            g.road({away.front()}, jog(3.3f));
            const Pt here = g.here();
            const Pt a1   = away.size() > 1 ? away[1] : Pt{here.u * 2, here.v * 2};
            const double dx = a1.u - here.u, dy = a1.v - here.v, len = std::sqrt(dx * dx + dy * dy);
            g.road({{here.u + dx / len * 50.0, here.v + dy / len * 15.0}}, jog(3.3f));
            if (press) {
                g.setLane(Session::kNoLane);
            }
            g.road(std::vector<Pt>(away.begin() + 1, away.end()), jog(3.3f));
            const TraceGen::Trace tr = g.finish();
            const Replay::SessionResult r = Replay::runSession(tr);
            road[press] = r.finalRoad;
            EXPECT_NEAR(r.finalRoad, tr.gpsRoadM.back(), 30.0) << "seed " << seed << " press " << press;
            EXPECT_EQ(r.decreases, 0u) << "seed " << seed << " press " << press;
        }
        EXPECT_NEAR(road[1], road[0], 10.0) << "seed " << seed << ": the press costs no road";
    }
}

TEST(LaneSetting, ALaneAfterPoorGpsWaitsForAGoodReading)
{
    // A lane set on arriving at a track that is not stored, after the last
    // stretch of road had only poor readings: the visit begins at the next
    // good reading, not at the last good one hundreds of metres back.
    for (uint32_t seed : {71u, 72u, 73u}) {
        std::mt19937 rng(PortableRandom::seeded(seed));
        const TraceGen::Track tk = randomTrack(rng);
        TraceGen::Generator g(tk, OvalTest::noisy(2.5f), seed);
        const uint8_t lane = 2;
        const double  tauIn = 0.4;
        Pt home;
        const std::vector<Pt> in = routeIn(g, tauIn, lane, 1500.0, rng, home);
        g.beginAt(home, Session::kNoLane);
        g.road(std::vector<Pt>(in.begin(), in.end() - 3), jog(3.3f));
        g.poorHdop(true, 5.0f, 6.0f);
        g.road(std::vector<Pt>(in.end() - 3, in.end()), jog(3.3f));
        g.joinTrack(tauIn, lane);
        g.run(5.0, OvalTest::runner(4.5f));
        g.setLane(lane);
        g.run(20.0, OvalTest::runner(4.5f));
        g.poorHdop(false);
        g.runLaps(4.0, OvalTest::runner(4.5f));
        const TraceGen::Trace tr = g.finish();
        const Replay::SessionResult r = Replay::runSession(tr);
        EXPECT_EQ(r.changes.size(), 1u) << "seed " << seed << ": onto the track and staying there";
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        // Learnt from the visit: measured on the line once the first fit
        // passes, the true distance from then on.
        EXPECT_TRUE(everOnLine(r)) << "seed " << seed << " (calibration stage " << static_cast<int>(r.finalStage) << ")";
        for (const LineRun& l : keptLineRuns(tr, r)) {
            EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << "seed " << seed << ": on the line from reading " << l.from;
        }
        // The first good reading after the lane was set.
        size_t laneAt = tr.samples.size();
        for (const TraceGen::Command& c : tr.commands) {
            if (c.kind == TraceGen::CmdKind::SetLane) {
                laneAt = c.beforeSample;
            }
        }
        size_t good = laneAt;
        while (good < tr.samples.size()
               && !(tr.samples[good].fix && tr.samples[good].hdop >= 0.0f && tr.samples[good].hdop <= Oval::Config().maxHdop)) {
            ++good;
        }
        ASSERT_LT(good, tr.samples.size()) << "seed " << seed;
        ASSERT_GT(good, laneAt) << "seed " << seed << ": poor readings after the lane was set";
        for (size_t i = laneAt; i < good; ++i) {
            EXPECT_EQ(r.segment[i], static_cast<uint8_t>(Session::Segment::Road))
                << "seed " << seed << ": on the road until a good reading, reading " << i;
        }
        ASSERT_FALSE(r.changes.empty()) << "seed " << seed;
        EXPECT_EQ(r.changes[0].tMs, tr.samples[good].tMs) << "seed " << seed << ": the visit begins at it";
    }
}

namespace {
TraceGen::Track movedBy(const TraceGen::Track& t, double e, double n)
{
    Oval::LocalFrame f;
    f.setOrigin(t.centreLat, t.centreLon);
    TraceGen::Track m = t;
    f.toLatLon(Oval::Vec2{static_cast<float>(e), static_cast<float>(n)}, m.centreLat, m.centreLon);
    return m;
}

// The run picked the neighbour first and started again on the right track,
// and ended on it.
bool restartedOn(const Replay::SessionResult& r, uint8_t neighbour, uint8_t right)
{
    const auto w = std::find(r.trackNumbers.begin(), r.trackNumbers.end(), neighbour);
    return w != r.trackNumbers.end() && std::find(w, r.trackNumbers.end(), right) != r.trackNumbers.end()
           && r.trackNumbers.back() == right;
}

// Two stored tracks 40 m apart, the neighbour turned 30 degrees, and where
// on the right one a start is nearer the neighbour's centre.
struct Neighbours {
    TraceGen::Track  m;
    Oval::TrackModel wm;
    Oval::TrackModel mm;
    uint8_t          lane  = 1;
    float            speed = 4.5f;
    TraceGen::Noise  n;
    float            from  = -1.0f;
};

Neighbours neighbours(uint32_t seed)
{
    Neighbours nb;
    std::mt19937 rng(PortableRandom::seeded(4000u + seed));
    auto uni = [&](double a, double b) { return PortableRandom::Uniform(a, b)(rng); };
    nb.m.headingDeg = static_cast<float>(uni(0.0, 180.0));
    const double bearing = uni(0.0, 2.0 * 3.14159265358979);
    TraceGen::Track w = movedBy(nb.m, 40.0 * PortableMath::cos(bearing), 40.0 * PortableMath::sin(bearing));
    w.headingDeg = nb.m.headingDeg + (seed % 2 == 0 ? 30.0f : -30.0f);
    nb.wm    = Replay::truthModel(w);
    nb.mm    = Replay::truthModel(nb.m);
    nb.lane  = static_cast<uint8_t>(1 + seed % 8);
    nb.speed = static_cast<float>(uni(3.5, 5.5));
    nb.n     = OvalTest::noisy(static_cast<float>(uni(2.0, 4.0)));
    for (int k = 0; k < 40 && nb.from < 0.0f; ++k) {
        TraceGen::Generator probe(nb.m, nb.n, seed);
        probe.begin(0.025f * static_cast<float>(k), nb.lane);
        const TraceGen::Trace pt = probe.finish();
        Oval::LocalFrame f;
        f.setOrigin(pt.startLat, pt.startLon);
        if (Oval::length(f.toLocal(nb.wm.centreLat(), nb.wm.centreLon()))
            < Oval::length(f.toLocal(nb.mm.centreLat(), nb.mm.centreLon())) - 5.0f) {
            nb.from = 0.025f * static_cast<float>(k);
        }
    }
    return nb;
}
} // namespace

TEST(LaneSetting, APausedJoinRestartedOnANeighbourKeepsThePauseOut)
{
    // A lane set while paused near two stored tracks: the nearer (a turned
    // neighbour) is dropped and the visit starts again on the right one.
    // The restart replays the pause too: the standing in it adds nothing.
    // In odd seeds the runner sets the lane 40 times more while paused, more
    // changes than the Session keeps: the pause still stays out.
    int restarted = 0;
    for (uint32_t seed = 1; seed <= 6; ++seed) {
        const Neighbours nb = neighbours(seed);
        ASSERT_GE(nb.from, 0.0f);
        Oval::TrackStore store;
        const uint8_t wNum = store.saveNew(nb.wm, Oval::FitQuality{3.0f, 0.5f}, 1760000000u).number;
        const uint8_t mNum = store.saveNew(nb.mm, Oval::FitQuality{3.0f, 0.5f}, 1760000000u).number;
        const uint8_t other = static_cast<uint8_t>(nb.lane == 1 ? 2 : 1);
        TraceGen::Generator g(nb.m, nb.n, 5000u + seed);
        g.begin(nb.from, nb.lane);
        g.stand(2.0);
        g.pause();
        g.setLane(nb.lane);
        g.stand(20.0);
        if (seed % 2 == 1) {
            for (int k = 0; k < 40; ++k) {
                g.setLane(k % 2 == 0 ? other : nb.lane);
            }
        }
        g.stand(40.0);
        g.resume();
        g.runLaps(4.5, OvalTest::runner(nb.speed));
        TraceGen::Trace tr = g.finish();
        tr.startLane = Session::kNoLane;
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        const bool again = restartedOn(r, wNum, mNum);
        std::printf("[ lane set ] paused join, seed %u: %s\n", seed, again ? "restarted on the right track" : "no restart");
        if (!again) {
            continue;
        }
        ++restarted;
        // A minute of standing counted would add the GPS distance's jitter
        // over 60 readings.
        EXPECT_GT(pausedGps(tr), 40.0) << "seed " << seed << ": the pause would show if it counted";
        const Expected e = expected(tr, r);
        EXPECT_NEAR(r.finalTotal, e.total(), 20.0 + e.replayM) << "seed " << seed;
        EXPECT_TRUE(everOnLine(r)) << "seed " << seed << " (calibration stage " << static_cast<int>(r.finalStage) << ")";
        for (const LineRun& l : keptLineRuns(tr, r)) {
            EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << "seed " << seed << ": on the line from reading " << l.from;
        }
    }
    // Not every seed restarts; seed sets 0 to 3: 6, 5, 6 and 4 of the 6.
    EXPECT_GE(restarted, 3) << "runs restarted on the right track";
}

TEST(LaneSetting, ARestartOnANeighbourKeepsTheLaneChanges)
{
    // As above, with the lane changed soon into the visit: restarted on the
    // right track, each stretch is measured on the lane run then. Measured
    // on the first lane after the change, a lap would be about 30 m out.
    int restarted = 0;
    for (uint32_t seed = 1; seed <= 16; ++seed) {
        const Neighbours nb = neighbours(seed);
        ASSERT_GE(nb.from, 0.0f);
        Oval::TrackStore store;
        const uint8_t wNum = store.saveNew(nb.wm, Oval::FitQuality{3.0f, 0.5f}, 1760000000u).number;
        const uint8_t mNum = store.saveNew(nb.mm, Oval::FitQuality{3.0f, 0.5f}, 1760000000u).number;
        const uint8_t lane2 = static_cast<uint8_t>(nb.lane <= 4 ? nb.lane + 4 : nb.lane - 4);
        TraceGen::Generator g(nb.m, nb.n, 5000u + seed);
        g.begin(nb.from, nb.lane);
        g.stand(2.0);
        g.setLane(nb.lane);
        g.run(150.0, OvalTest::runner(nb.speed));
        g.changeLane(lane2);
        g.runLaps(4.5, OvalTest::runner(nb.speed));
        TraceGen::Trace tr = g.finish();
        tr.startLane = Session::kNoLane;
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        const bool again = restartedOn(r, wNum, mNum);
        std::printf("[ lane set ] lane changes, seed %u: %s\n", seed, again ? "restarted on the right track" : "no restart");
        if (!again) {
            continue;
        }
        ++restarted;
        EXPECT_TRUE(everOnLine(r)) << "seed " << seed << " (calibration stage " << static_cast<int>(r.finalStage) << ")";
        for (const LineRun& l : keptLineRuns(tr, r)) {
            EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << "seed " << seed << ": on the line from reading " << l.from;
        }
        const Expected e = expected(tr, r);
        EXPECT_NEAR(r.finalTotal, e.total(), 20.0 + e.replayM) << "seed " << seed;
    }
    // Not every seed restarts; seed sets 0 to 3: 13, 12, 13 and 12 of the 16.
    EXPECT_GE(restarted, 10) << "runs restarted on the right track";
}

TEST(LaneSetting, ALaneFarBeyondAStoredTrackIsAWrongPick)
{
    // The runner on a track that is not stored, a stored one 120 m away:
    // a lane at Start where the stored one is the nearest within
    // storeNearM, but the runner is far beyond its lanes and never on them.
    // A wrong pick: the run carries on as a track that is not stored, learnt
    // from Start and measured on its own fit's line, and never goes to the
    // road.
    //
    // The pick is made at Start, from the start point's distance to the
    // stored track's centre: 39 to 147 m for 13 of the 20 starts (all
    // picked), 165 to 201 m for the other 7 (none), the same on seed sets 0
    // to 3. A start within kEdgeM of storeNearM is left to the reading's
    // noise (3 m) and not checked either way.
    constexpr double kEdgeM = 10.0;
    const double     nearM  = Oval::Config().storeNearM;
    int wrongPicks = 0;
    for (int k = 0; k < 20; ++k) {
        TraceGen::Track m;
        const TraceGen::Track a = movedBy(m, 120.0, 0.0);
        Oval::TrackStore store;
        store.saveNew(Replay::truthModel(a), Oval::FitQuality{3.0f, 0.5f}, 1760000000u);
        TraceGen::Generator g(m, OvalTest::noisy(3.0f), 7000u + static_cast<uint32_t>(k));
        g.begin(0.05f * static_cast<float>(k), 3);
        g.runLaps(3.0, OvalTest::runner(4.5f));
        const TraceGen::Trace tr = g.finish();
        const Replay::SessionResult r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), &store);
        Oval::LocalFrame f;
        f.setOrigin(a.centreLat, a.centreLon);
        const Oval::Vec2 p     = f.toLocal(tr.startLat, tr.startLon);
        const double     fromM = std::hypot(static_cast<double>(p.x), static_cast<double>(p.y));
        ASSERT_FALSE(r.trackNumbers.empty()) << "start " << k;
        if (fromM <= nearM - kEdgeM) {
            EXPECT_NE(r.trackNumbers.front(), 0u) << "start " << k << ", " << fromM << " m from the stored track: picked";
        } else if (fromM >= nearM + kEdgeM) {
            EXPECT_EQ(r.trackNumbers.front(), 0u) << "start " << k << ", " << fromM << " m from the stored track: not picked";
        }
        wrongPicks += r.trackNumbers.front() != 0u ? 1 : 0;
        bool road = false;
        for (uint8_t sg : r.segment) {
            road = road || sg == static_cast<uint8_t>(Session::Segment::Road);
        }
        EXPECT_FALSE(road) << "start " << k;
        EXPECT_EQ(r.trackNumbers.back(), 0u) << "start " << k << ": a track that is not stored";
        EXPECT_EQ(r.decreases, 0u) << "start " << k;
        EXPECT_TRUE(everOnLine(r)) << "start " << k << ": its own fit in use (calibration stage "
                                    << static_cast<int>(r.finalStage) << ")";
        for (const LineRun& l : keptLineRuns(tr, r)) {
            EXPECT_NEAR(l.errM, 0.0, lineAllowM(tr, l)) << "start " << k << ": on the line from reading " << l.from;
        }
        const Expected e = expected(tr, r);
        EXPECT_NEAR(r.finalTotal, e.total(), 20.0 + e.replayM) << "start " << k;
    }
    // 13 wrong picks on seed sets 0 to 3, 11 of them clear of kEdgeM.
    EXPECT_GE(wrongPicks, 11) << "starts where the stored track was picked, then dropped";
}

// ---------------------------------------------------------------------------
