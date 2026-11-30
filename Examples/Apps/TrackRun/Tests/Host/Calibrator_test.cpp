// Oval::Calibrator: the template fit, on several track shapes. The trace is fed straight to the calibrator here, in a
// local frame around the start point as the Tracker does; Tracker_test runs
// the same through the Tracker.

#include "OvalTestUtil.hpp"

#include "Oval/Calibrator.hpp"
#include "Oval/LaneTable.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace OvalTest;
using Oval::Calibrator;
using Oval::LaneTable;
using Oval::TrackModel;
using TraceGen::Generator;
using TraceGen::Trace;

namespace {

struct FitError {
    float centreM  = 0.0f;
    float centreGpsM = 0.0f; // against the truth moved by the mean GPS drift so far
    float headingDeg = 0.0f;
    float radiusM  = 0.0f;
    float radiusSignedM = 0.0f;
};

struct CalRun {
    bool       locked      = false;
    bool       rejected    = false;
    Calibrator::Reject reason = Calibrator::Reject::None;
    uint8_t    lockLaps    = 0;
    FitError   atLock;
    TrackModel lockModel;
    Calibrator::FitInfo lastFit;
    std::vector<Calibrator::FitInfo> fits;
};

FitError errorOf(const TrackModel& m, const TraceGen::Track& truth, const Oval::LocalFrame& f,
                 Oval::Vec2 meanDrift)
{
    FitError e;
    const Oval::Vec2 c = f.toLocal(truth.centreLat, truth.centreLon);
    e.centreM    = Oval::length(m.centre() - c);
    e.centreGpsM = Oval::length(m.centre() - (c + meanDrift));
    float dh = std::fmod(std::fabs(m.headingDeg() - truth.headingDeg), 180.0f);
    if (dh > 90.0f) {
        dh = 180.0f - dh;
    }
    e.headingDeg = dh;
    e.radiusM    = std::fabs(m.kerbRadiusM() - truth.kerbRadiusM);
    e.radiusSignedM = m.kerbRadiusM() - truth.kerbRadiusM;
    return e;
}

// Feeds every good reading after Start to a calibrator, in a frame around the
// true start point, with the lane the runner had set.
CalRun calibrate(const Trace& tr, const TraceGen::Track& truth, const Oval::Config& cfg = Oval::Config())
{
    CalRun out;
    Oval::LocalFrame f;
    f.setOrigin(tr.startLat, tr.startLon);
    Calibrator cal(cfg);
    cal.reset(LaneTable::outdoor());
    uint8_t lane = tr.startLane;
    size_t  nextCmd = 0;
    double  dx = 0.0, dy = 0.0;
    size_t  dn = 0;
    for (size_t i = tr.startIndex; i < tr.samples.size(); ++i) {
        for (; nextCmd < tr.commands.size() && tr.commands[nextCmd].beforeSample <= i; ++nextCmd) {
            if (tr.commands[nextCmd].kind == TraceGen::CmdKind::SetLane) {
                lane = tr.commands[nextCmd].lane;
            }
        }
        const Oval::Sample& s = tr.samples[i];
        if (!s.fix || s.hdop > cfg.maxHdop) {
            continue;
        }
        dx += tr.offsetE[i];
        dy += tr.offsetN[i];
        ++dn;
        const Oval::Vec2 drift{static_cast<float>(dx / dn), static_cast<float>(dy / dn)};
        const Calibrator::Change c = cal.add(f.toLocal(s.lat, s.lon), lane, s.altM, s.hdop);
        // Every fit, passed or failed: a failed one before calRejectLaps
        // changes nothing but the latest fit's figures.
        if (cal.lastFit().valid && (out.fits.empty() || out.fits.back().laps != cal.lastFit().laps)) {
            out.fits.push_back(cal.lastFit());
        }
        if (c == Calibrator::Change::Locked) {
            out.locked   = true;
            out.lockLaps = cal.lapsCovered();
            out.lockModel = cal.model();
            out.atLock   = errorOf(cal.model(), truth, f, drift);
        } else if (c == Calibrator::Change::Rejected) {
            out.rejected = true;
            out.reason   = cal.rejectReason();
        }
    }
    out.lastFit = cal.lastFit();
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// Calibration accuracy
// ---------------------------------------------------------------------------

TEST(Calibrator, CleanTrackLocksOnTheTruth)
{
    TraceGen::Track track;
    track.headingDeg  = 33.0f;
    track.kerbRadiusM = 37.1f;
    Generator g(track, clean(), 3);
    g.begin(0.3f, 1);
    g.runLaps(5.2, steady(5.0f));
    const Trace tr = g.finish();
    const CalRun r = calibrate(tr, track);
    ASSERT_TRUE(r.locked);
    EXPECT_EQ(r.lockLaps, 1); // the first fit passes, and is the calibration
    EXPECT_LT(r.atLock.centreM, 0.1f);
    EXPECT_LT(r.atLock.headingDeg, 0.1f);
    EXPECT_LT(r.atLock.radiusM, 0.1f);
    EXPECT_LT(r.lastFit.shapeM, 0.1f);
}

// 200 random runs: noise 2 to 5 m, a random heading, location, start point,
// lane, speed and bend radius 35 to 38 m. Prints the distributions at lock:
// the first fit that passes, normally after one lap. The centre is measured
// against where the GPS put the track (the true centre moved by the mean GPS
// drift over the points used): no fit can recover a position the GPS has
// drifted away from. The centre and the heading are asserted as rates: their
// 95th percentiles, and runs beyond a limit no more than a Poisson count at
// 0.5% of the runs allows for 99% of seed sets. Check::Radius and
// Check::Heading assert only the targets not yet reached (the "targets"
// run): R within 0.5 m, and the heading within a degree (95th percentile).
enum class Check { Default, Radius, Heading };

// One lap's fit, from measured runs: centre against the GPS 1.5 m and the
// heading 1.65 degrees at the 95th percentile, 2.8 m and 2.9 degrees at
// worst, over 400 runs.
constexpr float kCentreP95M      = 1.9f;
constexpr float kCentreLimitM    = 3.0f;
constexpr float kHeadingP95Deg   = 2.0f;
constexpr float kHeadingLimitDeg = 3.0f;

static void accuracySweep(float driftLo, float driftHi, uint32_t seed, Check check)
{
    std::mt19937 rng(PortableRandom::seeded(seed));
    auto uni = [&](double a, double b) { return PortableRandom::Uniform(a, b)(rng); };
    std::vector<double> c4, h4, r4, g4, shape, scale, rs, rsLo, rsMid, rsHi;
    int runs = 0, locked = 0, overC = 0, overCg = 0, overH = 0, overR = 0, lockLap[8] = {};
    for (int run = 0; run < 200; ++run) {
        TraceGen::Track track;
        track.headingDeg  = static_cast<float>(uni(0.0, 360.0));
        track.kerbRadiusM = static_cast<float>(uni(35.0, 38.0));
        track.centreLat   = uni(-60.0, 65.0);
        track.centreLon   = uni(-180.0, 180.0);
        const float   sigma = static_cast<float>(uni(2.0, 5.0));
        const uint8_t lane  = static_cast<uint8_t>(1 + rng() % 8);
        const float   speed = static_cast<float>(uni(3.0, 7.0));
        // One draw a statement: the order of a call's arguments is the compiler's.
        const float    drift   = static_cast<float>(uni(driftLo, driftHi));
        const uint32_t genSeed = rng();
        Generator g(track, metresHdop(noisy(sigma, drift)), genSeed);
        const float    startAt = static_cast<float>(uni(0.0, 1.0));
        const uint32_t t0      = rng();
        g.begin(startAt, lane, t0);
        g.runLaps(7.0, runner(speed));
        const Trace  tr = g.finish();
        const CalRun r  = calibrate(tr, track);
        ++runs;
        EXPECT_TRUE(r.locked) << "run " << run << " sigma " << sigma << " reason " << int(r.reason)
                              << " shape " << r.lastFit.shapeM << " scale " << r.lastFit.scaleM;
        if (r.locked) {
            ++locked;
            c4.push_back(r.atLock.centreM);
            g4.push_back(r.atLock.centreGpsM);
            h4.push_back(r.atLock.headingDeg);
            r4.push_back(r.atLock.radiusM);
            rs.push_back(r.atLock.radiusSignedM);
            (sigma < 3.0f ? rsLo : (sigma < 4.0f ? rsMid : rsHi)).push_back(r.atLock.radiusM);
            overC += r.atLock.centreM >= kCentreLimitM ? 1 : 0;
            overCg += r.atLock.centreGpsM >= kCentreLimitM ? 1 : 0;
            overH += r.atLock.headingDeg >= kHeadingLimitDeg ? 1 : 0;
            overR += r.atLock.radiusM >= 0.5f ? 1 : 0;
            ++lockLap[std::min<int>(r.lockLaps, 7)];
            if (check == Check::Radius) {
                EXPECT_LT(r.atLock.radiusM, 0.5f) << "run " << run << " sigma " << sigma;
            }
        }
        for (const auto& f : r.fits) {
            shape.push_back(f.shapeM);
            scale.push_back(f.scaleM);
        }
    }
    std::printf("[ calib    ] drift %.2f to %.2f m a reading: %d runs, %d locked\n", driftLo, driftHi, runs, locked);
    printStats("centre at lock (m)", c4);
    printStats("centre at lock, vs GPS (m)", g4);
    printStats("heading at lock (deg)", h4);
    printStats("R at lock (m)", r4);
    printStats("R at lock, signed (m)", rs);
    printStats("R at lock, noise 2 to 3 m", rsLo);
    printStats("R at lock, noise 3 to 4 m", rsMid);
    printStats("R at lock, noise 4 to 5 m", rsHi);
    printStats("shape, every fit (m)", shape);
    printStats("scale, every fit (m)", scale);
    std::printf("[ calib    ] at lock, %.1f m or more from the true centre: %d runs; from where the GPS put it: %d\n",
                kCentreLimitM, overC, overCg);
    std::printf("[ calib    ] at lock, heading %.1f degrees or more: %d runs; R 0.5 m or more: %d; "
                "locked at lap 1: %d, 2: %d, 3: %d\n",
                kHeadingLimitDeg, overH, overR, lockLap[1], lockLap[2], lockLap[3]);
    if (check == Check::Default) {
        const size_t allowed = poissonQuantile(0.005 * locked, 0.99);
        EXPECT_LT(percentile(g4, 0.95), kCentreP95M) << "centre at lock against the GPS, 95th percentile";
        EXPECT_LE(static_cast<size_t>(overCg), allowed) << "runs with the centre far from where the GPS put it";
        EXPECT_LT(percentile(h4, 0.95), kHeadingP95Deg) << "heading at lock, 95th percentile";
        EXPECT_LE(static_cast<size_t>(overH), allowed) << "runs with the heading far off at lock";
    } else if (check == Check::Heading) {
        EXPECT_LE(percentile(h4, 0.95), 1.0) << "heading at lock, 95th percentile (target: within a degree)";
    }
}

// With drift: a random walk of 0.05 to 0.15 m per axis a reading.
TEST(Calibrator, AccuracyAcrossNoiseHeadingsAndRadii)
{
    accuracySweep(0.05f, 0.15f, 20261009u, Check::Default);
}

// The same without drift, to show what the fit itself achieves.
TEST(Calibrator, AccuracyWithoutDrift)
{
    accuracySweep(0.0f, 0.0f, 20261010u, Check::Default);
}

// ---------------------------------------------------------------------------
// Targets not yet reached (ctest label "targets", not in the default run;
// docs/OVAL.md): R within 0.5 m at lock, on the same runs, and the
// heading within a degree at the 95th
// percentile.
// ---------------------------------------------------------------------------

TEST(Targets, CalibrationRadiusWithin0_5mAtLock)
{
    accuracySweep(0.05f, 0.15f, 20261009u, Check::Radius);
}

TEST(Targets, CalibrationRadiusWithin0_5mAtLockWithoutDrift)
{
    accuracySweep(0.0f, 0.0f, 20261010u, Check::Radius);
}

TEST(Targets, CalibrationHeadingWithin1DegreeAtLock)
{
    accuracySweep(0.05f, 0.15f, 20261009u, Check::Heading);
}

TEST(Targets, CalibrationHeadingWithin1DegreeAtLockWithoutDrift)
{
    accuracySweep(0.0f, 0.0f, 20261010u, Check::Heading);
}

// ---------------------------------------------------------------------------
// non-standard shapes are rejected
// ---------------------------------------------------------------------------

namespace {

struct Shape {
    const char*     name;
    TraceGen::Track track;
};

std::vector<Shape> badShapes()
{
    return {{"300 m track", TraceGen::shortTrack(300.0)},
            {"park loop", TraceGen::parkLoopTrack()},
            {"400 m circle", TraceGen::circleTrack()},
            {"double bend", TraceGen::doubleBendTrack()}};
}

const char* reasonName(Calibrator::Reject r)
{
    switch (r) {
    case Calibrator::Reject::None:       return "none";
    case Calibrator::Reject::Shape:      return "shape";
    case Calibrator::Reject::Residual:   return "residual";
    case Calibrator::Reject::RadiusEdge: return "radius edge";
    case Calibrator::Reject::Coverage:   return "coverage";
    }
    return "?";
}

} // namespace

// The four shapes, at 0 to 5 m noise and five starts each: every run is
// rejected and none locks. A fit that fails the checks before calRejectLaps
// (lap 3) waits for more data; from then on it rejects, so the lap printed is
// lap 3's unless an earlier fit passed.
TEST(Calibrator, NonStandardShapesAreRejected)
{
    const float sigmas[] = {0.0f, 2.0f, 3.0f, 5.0f};
    for (const Shape& sh : badShapes()) {
        double minShape = 1e9, minScale = 1e9, maxShape = 0.0;
        int    rejected = 0, runs = 0, atLap[8] = {};
        for (float sigma : sigmas) {
            for (uint32_t seed : {1u, 2u, 3u, 4u, 5u}) {
                TraceGen::Track track = sh.track;
                track.headingDeg = 17.0f * seed;
                Generator g(track, sigma > 0.0f ? noisy(sigma) : clean(), seed);
                g.begin(0.1f * seed, 1);
                g.runLaps(8.0, runner(5.0f));
                const Trace  tr = g.finish();
                const CalRun r  = calibrate(tr, track);
                ++runs;
                EXPECT_TRUE(r.rejected) << sh.name << " sigma " << sigma << " seed " << seed;
                EXPECT_FALSE(r.locked) << sh.name << " sigma " << sigma << " seed " << seed;
                if (r.rejected) {
                    ++rejected;
                    ++atLap[std::min<int>(r.lastFit.laps, 7)];
                }
                for (const auto& f : r.fits) {
                    minShape = std::min<double>(minShape, f.shapeM);
                    maxShape = std::max<double>(maxShape, f.shapeM);
                    minScale = std::min<double>(minScale, f.scaleM);
                }
                std::printf("[ reject   ] %-12s sigma %.0f seed %u: %s at lap %d, shape %.2f m, scale %.2f m, R %.2f m\n",
                            sh.name, sigma, seed, r.rejected ? reasonName(r.reason) : "NOT REJECTED",
                            r.lastFit.laps, r.lastFit.shapeM, r.lastFit.scaleM, r.lastFit.kerbRadiusM);
            }
        }
        std::printf("[ reject   ] %-12s %d of %d rejected; shape %.2f to %.2f m; lowest scale %.2f m\n", sh.name,
                    rejected, runs, minShape, maxShape, minScale);
    }
}

// ---------------------------------------------------------------------------
// A lane change during the calibration laps
// ---------------------------------------------------------------------------

// The same runs with and without a declared change from lane 1 to lane 4
// half way through lap 1, before the fit (the noise is the same reading for reading). The
// points are tagged with the lane the runner had set, so the change should
// move the fit by far less than the accuracy targets: on average under 0.3 m
// for the centre and under 0.1 m for R (a fifth of the targets). The change
// is at the same place on the track in every run, so a bias it causes is
// fixed to the track: each centre shift is taken along and across the true
// heading of the straights before it is averaged (averaged as east and north,
// a bias fixed to the track cancels over the headings, which cover 370
// degrees). The silent change shows that this average sees such a bias.
TEST(Calibrator, LaneChangeDuringCalibrationDoesNotBiasTheFit)
{
    std::vector<double> dCentre, dR, dHeading, silentCentre, silentR;
    double sumDR = 0.0, sumAlong = 0.0, sumAcross = 0.0, silentAlong = 0.0, silentAcross = 0.0;
    int    pairs = 0, silentPairs = 0;
    for (uint32_t seed = 1; seed <= 100; ++seed) {
        TraceGen::Track track;
        track.headingDeg  = 3.7f * seed;
        track.kerbRadiusM = 35.0f + 0.03f * seed;
        const float sigma = 2.0f + 0.03f * seed;
        CalRun runs[3];
        for (int variant = 0; variant < 3; ++variant) {
            Generator g(track, noisy(sigma, 0.0f), seed);
            g.begin(0.0f, 1);
            g.runLaps(0.5, runner());
            if (variant > 0) {
                g.changeLane(4, 1.5f, variant == 1); // 1: declared, 2: silent
            }
            g.runLaps(5.0, runner());
            runs[variant] = calibrate(g.finish(), track);
        }
        ASSERT_TRUE(runs[0].locked) << "seed " << seed;
        EXPECT_TRUE(runs[1].locked) << "declared change, seed " << seed;
        if (!runs[1].locked) {
            continue;
        }
        // The same start point, so the same local frame: centres compare
        // directly. Along and across the straights: the true heading is
        // counterclockwise from east, as the local frame's axes are.
        const double h       = track.headingDeg * 3.14159265358979323846 / 180.0;
        const auto   inTrack = [h](Oval::Vec2 d, double& along, double& across) {
            along  = d.x * std::cos(h) + d.y * std::sin(h);
            across = -d.x * std::sin(h) + d.y * std::cos(h);
        };
        ++pairs;
        const Oval::Vec2 shift = runs[1].lockModel.centre() - runs[0].lockModel.centre();
        const float      rDiff = runs[1].lockModel.kerbRadiusM() - runs[0].lockModel.kerbRadiusM();
        double along = 0.0, across = 0.0;
        inTrack(shift, along, across);
        sumAlong += along;
        sumAcross += across;
        sumDR += rDiff;
        dCentre.push_back(Oval::length(shift));
        dR.push_back(std::fabs(rDiff));
        float dh = std::fabs(runs[1].lockModel.headingDeg() - runs[0].lockModel.headingDeg());
        dHeading.push_back(dh > 90.0f ? 180.0f - dh : dh);
        if (runs[2].locked) {
            const Oval::Vec2 silentShift = runs[2].lockModel.centre() - runs[0].lockModel.centre();
            inTrack(silentShift, along, across);
            silentAlong += along;
            silentAcross += across;
            ++silentPairs;
            silentCentre.push_back(Oval::length(silentShift));
            silentR.push_back(std::fabs(runs[2].lockModel.kerbRadiusM() - runs[0].lockModel.kerbRadiusM()));
        }
    }
    ASSERT_GT(pairs, 90);
    const double meanShift = std::hypot(sumAlong / pairs, sumAcross / pairs);
    std::printf("[ calib    ] lane change 1 to 4 in lap 1: %d pairs; mean centre shift %.3f m (along %+.3f, across "
                "%+.3f), mean R shift %+.3f m\n",
                pairs, meanShift, sumAlong / pairs, sumAcross / pairs, sumDR / pairs);
    ASSERT_GT(silentPairs, 90);
    const double silentShift = std::hypot(silentAlong / silentPairs, silentAcross / silentPairs);
    std::printf("[ calib    ] silent change: %d pairs; mean centre shift %.3f m (along %+.3f, across %+.3f)\n",
                silentPairs, silentShift, silentAlong / silentPairs, silentAcross / silentPairs);
    printStats("declared: centre moved by (m)", dCentre);
    printStats("declared: R moved by (m)", dR);
    printStats("declared: heading moved by (deg)", dHeading);
    printStats("silent: centre moved by (m)", silentCentre);
    printStats("silent: R moved by (m)", silentR);
    // Seed sets 0 to 3: the declared change moves the centre by 0.065 to
    // 0.092 m on average and the silent one by 1.87 to 2.01 m, both 100 pairs.
    EXPECT_LT(meanShift, 0.3) << "mean shift of the centre, along and across the straights";
    EXPECT_LT(std::fabs(sumDR / pairs), 0.1) << "mean shift of R";
    EXPECT_GT(silentShift, 1.0) << "the silent change: the average must see a bias fixed to the track";
}

// ---------------------------------------------------------------------------
// The rejection thresholds, and the margin both ways
// ---------------------------------------------------------------------------

// The quality checks, fit by fit, at laps 1 to calRejectLaps (3) of
// coverage: the calibration is the first fit that passes, and a track whose
// fits all fail by then is rejected. So a standard track must pass at one of
// those laps (normally the first), and a non-standard shape must fail at every
// one. Standard tracks: 100 runs at 2 to 5 m noise, R 35 and 38 m (the edges
// of the allowed range), lanes 1 to 8. Shapes: 5 runs each at 2 to 5 m noise.
// R is fitted with the search range opened up, and every fit is made to fail
// so the calibrator fits again at the next lap, so the figures show where each
// lap's fit would land.
TEST(Calibrator, RejectionMargins)
{
    const Oval::Config def;
    Oval::Config open = def;
    open.fitRadiusMinM = 20.0f;
    open.fitRadiusMaxM = 55.0f;
    open.maxShapeM     = -1.0f; // every fit fails: fit again each lap
    open.maxScaleM     = 100.0f;
    open.calRejectLaps = 99;
    const float rHigh = def.fitRadiusMaxM - 0.05f; // the edge test
    const float rLow  = def.fitRadiusMinM + 0.05f;
    const auto  passes = [&](const Calibrator::FitInfo& f) {
        return f.kerbRadiusM < rHigh && f.kerbRadiusM > rLow && f.shapeM <= def.maxShapeM
            && f.scaleM <= def.maxScaleM;
    };

    // Standard tracks: the lap each first passes at, and how close the first
    // fit comes to each limit.
    float stdMaxShape = 0.0f, stdMaxScale = 0.0f, stdMaxR = 0.0f, stdMinR = 99.0f;
    int   passedAt[5] = {};
    for (uint32_t seed = 1; seed <= 100; ++seed) {
        TraceGen::Track track;
        track.kerbRadiusM = (seed % 2) ? 35.0f : 38.0f;
        track.headingDeg  = 7.0f * seed;
        Generator g(track, noisy(2.0f + 0.03f * seed), seed);
        g.begin(0.01f * seed, static_cast<uint8_t>(1 + seed % 8));
        g.runLaps(4.5, runner(3.0f + 0.04f * seed));
        const CalRun r = calibrate(g.finish(), track, open);
        int first = 0;
        for (const auto& f : r.fits) {
            if (f.laps == 1) {
                stdMaxShape = std::max(stdMaxShape, f.shapeM);
                stdMaxScale = std::max(stdMaxScale, f.scaleM);
                stdMaxR     = std::max(stdMaxR, f.kerbRadiusM);
                stdMinR     = std::min(stdMinR, f.kerbRadiusM);
            }
            if (first == 0 && f.laps <= def.calRejectLaps && passes(f)) {
                first = f.laps;
            }
        }
        ++passedAt[first];
        EXPECT_NE(first, 0) << "seed " << seed << ": no fit passed by lap " << int(def.calRejectLaps);
    }
    std::printf("[ margins  ] standard tracks, first fit: R %.2f to %.2f m (edges %.2f, %.2f), shape up to %.2f m "
                "(limit %.2f), scale up to %.2f m (limit %.2f)\n",
                stdMinR, stdMaxR, rLow, rHigh, stdMaxShape, def.maxShapeM, stdMaxScale, def.maxScaleM);
    std::printf("[ margins  ] standard tracks passed at lap 1: %d, lap 2: %d, lap 3: %d, never: %d\n", passedAt[1],
                passedAt[2], passedAt[3], passedAt[0]);

    // The shapes: every fit to lap calRejectLaps fails. The strongest reason
    // each fails, as a margin beyond its threshold (in metres of R or shape).
    for (const Shape& sh : badShapes()) {
        float worstR = 99.0f, worstShape = 99.0f;
        for (uint32_t seed = 1; seed <= 5; ++seed) {
            TraceGen::Track track = sh.track;
            track.headingDeg = 17.0f * seed;
            Generator g(track, noisy(1.25f + 0.75f * seed), seed);
            g.begin(0.1f * seed, 1);
            g.runLaps(4.5, runner(5.0f));
            const CalRun r = calibrate(g.finish(), track, open);
            size_t eligible = 0;
            for (const auto& f : r.fits) {
                if (f.laps > def.calRejectLaps) {
                    continue;
                }
                ++eligible;
                EXPECT_FALSE(passes(f)) << sh.name << " seed " << seed << ": a fit passed at lap " << int(f.laps);
                worstR     = std::min(worstR, f.kerbRadiusM - rHigh);
                worstShape = std::min(worstShape, f.shapeM - def.maxShapeM);
            }
            EXPECT_GT(eligible, 0u) << sh.name << " seed " << seed;
        }
        std::printf("[ margins  ] %-12s laps 1 to %d: R at least %.2f m beyond the edge; shape %+.2f m against its "
                    "limit\n",
                    sh.name, def.calRejectLaps, worstR, worstShape);
    }
}

// What an error in R costs in distance on the line: the true track, supplied
// with R off by up to 1 m (beyond the 95th percentile at lock), no noise. The
// error is against the true distance run since the line started (after the
// stored track is lined up), so the GPS distance before it is left out.
// Seed sets 0 to 3, mean and worst |error|: R off by 0 m, 0.10 and 0.36 m;
// 0.5 m, 0.21 to 0.24 and 1.24 m; 0.75 m, 0.51 and 1.89 m; 1 m, 0.69 and
// 2.55 m. The limits below are those with margin.
TEST(Calibrator, DistanceCostOfARadiusError)
{
    struct Case {
        float  dR;
        double meanM, worstM;
    };
    for (const Case& c : {Case{0.0f, 0.2, 0.6}, Case{0.5f, 0.4, 2.0}, Case{0.75f, 0.8, 2.5}, Case{1.0f, 1.0, 3.5}}) {
        const float dR = c.dR;
        std::vector<double> err;
        for (uint32_t seed = 1; seed <= 10; ++seed) {
            TraceGen::Track track;
            track.headingDeg  = 31.0f * seed;
            track.kerbRadiusM = 36.5f;
            TraceGen::Track wrong = track;
            wrong.kerbRadiusM = track.kerbRadiusM + ((seed % 2) ? dR : -dR);
            const TrackModel stored = Replay::truthModel(wrong);
            Generator g(track, clean(), seed);
            g.begin(0.07f * seed, static_cast<uint8_t>(1 + seed % 8));
            g.runLaps(3, steady(5.0f));
            g.run(40.0, steady(5.0f));
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), Oval::Config(), &stored);
            ASSERT_NE(r.lineAt, SIZE_MAX) << "R off by " << dR << ", seed " << seed << ": never on the line";
            EXPECT_EQ(r.decreases, 0u) << "R off by " << dR << ", seed " << seed;
            for (double e : Replay::lineErrors(tr, r)) {
                err.push_back(std::fabs(e));
            }
        }
        char label[64];
        std::snprintf(label, sizeof label, "R off by %.2f m: |error| on the line (m)", dR);
        printStats(label, err);
        ASSERT_FALSE(err.empty()) << label;
        double sum = 0.0;
        for (double e : err) {
            sum += e;
        }
        EXPECT_LE(sum / static_cast<double>(err.size()), c.meanM) << label << ", mean";
        EXPECT_LE(percentile(err, 1.0), c.worstM) << label << ", worst";
    }
}
