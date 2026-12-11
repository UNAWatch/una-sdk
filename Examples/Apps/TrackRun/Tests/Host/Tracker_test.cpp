// Oval::Tracker: the distance run on one track. GPS distance (the odometer)
// until a model of the track is in use, then the way along the runner's lane
// line; calibration, stored tracks, lane changes, leaving the track, pauses
// and drift tracking. Then Oval::Odometer, the GPS distance it is given.
//
// Every run goes through Replay::runTracker(), which counts readings where
// the total went down. The error after the line starts is the distance less
// what was measured when it started plus the true distance run on the track
// since (Replay::lineErrors()).

#include "OvalTestUtil.hpp"

#include "Oval/Odometer.hpp"
#include "Oval/PauseLog.hpp"
#include "Oval/Tracker.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

// Limits on the error are set from what the engine measures on these
// scenarios over the four seed sets (TRACKRUN_SEED_SET 0 to 3), with some
// margin; each says what it rests on.

using namespace OvalTest;
using Oval::LaneTable;
using Oval::Tracker;
using TraceGen::Generator;
using TraceGen::Trace;

namespace {

constexpr float    kTailM   = 40.0f;
constexpr uint32_t kSeeds[] = {11, 23, 37, 41, 59};

using Mode = Tracker::Mode;

size_t countType(const Replay::TrackerResult& r, Tracker::EventType t)
{
    size_t n = 0;
    for (const auto& e : r.events) {
        n += e.type == t ? 1 : 0;
    }
    return n;
}

// The total equals the odometer at every reading from Start until the line
// starts (to the last reading with no line), the line's first reading
// included: what was measured before the line is kept as it was.
::testing::AssertionResult gpsDistanceBeforeTheLine(const Trace& tr, const Replay::TrackerResult& r)
{
    const size_t end = r.lineAt == SIZE_MAX ? tr.samples.size() : r.lineAt + 1;
    for (size_t i = tr.startIndex; i < end; ++i) {
        if (std::fabs(r.total[i] - r.odo[i]) > 0.05f) {
            return ::testing::AssertionFailure() << "reading " << i << ": total " << r.total[i] << " m, odometer "
                                                 << r.odo[i] << " m";
        }
    }
    return ::testing::AssertionSuccess();
}

// |error| after the line starts, at every reading.
std::vector<double> absLineErrors(const Trace& tr, const Replay::TrackerResult& r)
{
    std::vector<double> e = Replay::lineErrors(tr, r);
    for (double& x : e) {
        x = std::fabs(x);
    }
    return e;
}

// The error at the last reading (0 with no line).
double finalLineError(const Trace& tr, const Replay::TrackerResult& r)
{
    const std::vector<double> e = Replay::lineErrors(tr, r);
    return e.empty() ? 0.0 : e.back();
}

// How far the error after the line moved across an event: its mean over the
// 10 readings from reading `after` + skip, less its mean over the 10 before
// reading `before`. Both stretches must be after the line's first reading and
// within the trace: one that is not fails the test and gives NaN.
double errorMoveAcross(const Trace& tr, const Replay::TrackerResult& r, size_t before, size_t after, size_t skip)
{
    const std::vector<double> e = Replay::lineErrors(tr, r);
    if (r.lineAt == SIZE_MAX || before < r.lineAt + 11u || after + skip + 10u > r.lineAt + 1u + e.size()) {
        ADD_FAILURE() << "errorMoveAcross: readings " << before << " to " << after + skip
                      << " are not inside the line's readings (" << r.lineAt + 1u << " to " << r.lineAt + e.size()
                      << ")";
        return std::nan("");
    }
    auto meanOf = [&](size_t from) {
        double s = 0.0;
        for (size_t i = from; i < from + 10u; ++i) {
            s += e[i - r.lineAt - 1];
        }
        return s / 10.0;
    };
    return meanOf(after + skip) - meanOf(before - 10u);
}

// The first reading at or after this many seconds from Start.
size_t sampleAtS(const Trace& tr, double seconds)
{
    for (size_t i = tr.startIndex; i < tr.samples.size(); ++i) {
        if (Oval::msDiff(tr.samples[i].tMs, tr.startMs) >= static_cast<int32_t>(seconds * 1000.0)) {
            return i;
        }
    }
    return tr.samples.size() - 1;
}

// The reading before which the first command of this kind is applied.
size_t commandSample(const Trace& tr, TraceGen::CmdKind kind)
{
    for (const TraceGen::Command& c : tr.commands) {
        if (c.kind == kind) {
            return c.beforeSample;
        }
    }
    return SIZE_MAX;
}

Oval::Config defaultCfg()
{
    return Oval::Config();
}

// Across a gap in good readings (a dropout, or a spell of HDOP over maxHdop)
// Track Run is held to Run, which counts the odometer: over a stretch of
// readings across the gap, Track Run's error is no worse than Run's, give or
// take kGapTolM for the lane line's own noise.
constexpr double kGapTolM = 15.0;
// The run on after such a stretch, against the true distance.
constexpr double kAfterGapTolM = 15.0;
// Readings after the gap in the stretch: the line settles; more after a turn.
constexpr size_t kGapSettle  = 10;
constexpr size_t kTurnSettle = 20;

// The metres moved between readings a and b by a runner going at mps all the
// way, whichever way round.
double movedAt(const Trace& tr, size_t a, size_t b, double mps)
{
    return mps * 0.001 * static_cast<double>(Oval::msDiff(tr.samples[b].tMs, tr.samples[a].tMs));
}

} // namespace

// ---------------------------------------------------------------------------
// From scratch: GPS distance, then the line from the calibration's fit
// ---------------------------------------------------------------------------

TEST(Tracker, CleanRunCalibratesAndLocks)
{
    TraceGen::Track track;
    track.headingDeg = 40.0f;
    Generator g(track, clean(), 1);
    g.begin(0.1f, 1);
    g.runLaps(6, steady(5.0f));
    g.run(kTailM, steady(5.0f));
    const Trace tr = g.finish();
    const Replay::TrackerResult r = Replay::runTracker(tr);

    EXPECT_EQ(r.decreases, 0u);
    ASSERT_NE(r.lockedAt, SIZE_MAX);
    ASSERT_NE(r.lineAt, SIZE_MAX);
    // The line starts at the fit's reading, or the next on the track.
    EXPECT_GE(r.lineAt, r.lockedAt);
    EXPECT_LE(r.lineAt, r.lockedAt + 2u);
    EXPECT_TRUE(gpsDistanceBeforeTheLine(tr, r));
    EXPECT_EQ(countType(r, Tracker::EventType::ModeChanged), 1u) << "to calibrated, once";
    EXPECT_EQ(r.finalMode, Mode::Calibrated);
    EXPECT_EQ(r.finalStage, Tracker::CalStage::Locked);
    EXPECT_NEAR(r.lockedModel.kerbRadiusM(), 36.5f, 0.1f);
    EXPECT_TRUE(r.lockedModel.hasGeo());
    EXPECT_NEAR(r.lockedModel.centreLat(), track.centreLat, 1e-6);
    EXPECT_NEAR(r.lockedModel.altitudeM(), 50.0f, 0.2f);
    // On a clean trace the line follows the truth to within the fit's small
    // misfit and the rounding of the sensor's float coordinates (a few
    // decimetres a reading, summed step by step): 0.31 m at worst.
    const std::vector<double> e = absLineErrors(tr, r);
    printStats("clean, |error| after the line (m)", e);
    EXPECT_LT(percentile(e, 1.0), 0.4) << "clean error after the line";
}

// ---------------------------------------------------------------------------
// A lane change during the calibration laps
// ---------------------------------------------------------------------------

TEST(Tracker, LaneChangeDuringCalibrationStillLocks)
{
    std::vector<double> all;
    for (uint32_t seed : kSeeds) {
        TraceGen::Track track;
        track.headingDeg  = 11.0f * seed;
        track.kerbRadiusM = 35.5f + 0.05f * seed;
        Generator g(track, noisy(3.0f), seed);
        g.begin(0.2f, 1);
        g.runLaps(1.6, runner());
        g.changeLane(4);
        g.runLaps(5.0, runner());
        g.run(kTailM, runner());
        const Trace tr = g.finish();
        const Replay::TrackerResult r = Replay::runTracker(tr);
        EXPECT_NE(r.lockedAt, SIZE_MAX) << "seed " << seed;
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        EXPECT_NE(r.lineAt, SIZE_MAX) << "seed " << seed;
        EXPECT_TRUE(gpsDistanceBeforeTheLine(tr, r)) << "seed " << seed;
        const std::vector<double> e = absLineErrors(tr, r);
        all.insert(all.end(), e.begin(), e.end());
        // The lane change is measured on lane 4's line from the moment it is
        // set, the drift across included: 14.4 m at worst.
        EXPECT_LT(percentile(e, 1.0), 17.0) << "seed " << seed;
        const Oval::Vec2 c = r.frame.toLocal(track.centreLat, track.centreLon);
        // Where the drifting GPS put the track over the calibration points
        // (Calibrator_test's centreGpsM): reported beside the true centre.
        double offE = 0.0, offN = 0.0;
        size_t offK = 0;
        for (size_t i = tr.startIndex; i < tr.samples.size() && i <= r.lockedAt; ++i, ++offK) {
            offE += tr.offsetE[i];
            offN += tr.offsetN[i];
        }
        const Oval::Vec2 cGps{c.x + static_cast<float>(offK ? offE / offK : 0.0),
                              c.y + static_cast<float>(offK ? offN / offK : 0.0)};
        std::printf("[ lanecal  ] seed %u: locked centre %.2f m from the true centre, %.2f m from where the GPS put it\n",
                    seed, Oval::length(r.lockedModel.centre() - c), Oval::length(r.lockedModel.centre() - cGps));
        // Against where the GPS put the track, as the calibrator's own sweeps
        // measure it: with drift on, no fit can recover a position the GPS
        // drifted away from. One fit, after about a lap: the calibrator's
        // sweeps reach 3.0 m (centre) and 2.4 m (R) at worst.
        EXPECT_LT(Oval::length(r.lockedModel.centre() - cGps), 3.0f) << "seed " << seed;
        EXPECT_LT(std::fabs(r.lockedModel.kerbRadiusM() - track.kerbRadiusM), 2.5f) << "seed " << seed;
    }
    printStats("lane change in calibration, |error|", all);
    // 95th percentile 6.7 to 10.0 m.
    EXPECT_LT(percentile(all, 0.95), 12.0);
}

// ---------------------------------------------------------------------------
// Non-standard shapes: rejected, GPS distance throughout
// ---------------------------------------------------------------------------

TEST(Tracker, NonStandardShapesAreRejected)
{
    struct Case {
        const char*     name;
        TraceGen::Track track;
    };
    const Case cases[] = {{"300 m track", TraceGen::shortTrack(300.0)},
                          {"park loop", TraceGen::parkLoopTrack()},
                          {"400 m circle", TraceGen::circleTrack()},
                          {"double bend", TraceGen::doubleBendTrack()}};
    for (const Case& c : cases) {
        for (uint32_t seed : kSeeds) {
            for (float sigma : {2.0f, 4.0f}) {
                TraceGen::Track track = c.track;
                track.headingDeg = 13.0f * seed;
                Generator g(track, noisy(sigma), seed);
                g.begin(0.05f * seed, 1);
                g.runLaps(8, runner());
                g.run(kTailM, runner());
                const Trace tr = g.finish();
                const Replay::TrackerResult r = Replay::runTracker(tr);
                EXPECT_NE(r.rejectedAt, SIZE_MAX) << c.name << " seed " << seed << " sigma " << sigma;
                EXPECT_EQ(r.finalMode, Mode::NotStandard) << c.name << " seed " << seed;
                EXPECT_EQ(r.finalStage, Tracker::CalStage::Rejected) << c.name;
                EXPECT_EQ(r.decreases, 0u) << c.name;
                // Never measured on a line: the odometer throughout.
                EXPECT_EQ(r.lineAt, SIZE_MAX) << c.name << " seed " << seed << " sigma " << sigma;
                EXPECT_TRUE(gpsDistanceBeforeTheLine(tr, r)) << c.name << " seed " << seed;
                EXPECT_NEAR(r.finalTotal, r.odo.back(), 0.05f) << c.name << " seed " << seed;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Starting anywhere with a stored model
// ---------------------------------------------------------------------------

TEST(Tracker, StartingAnywhereWithASuppliedModel)
{
    TraceGen::Track track;
    track.headingDeg  = 63.0f;
    track.kerbRadiusM = 37.2f;
    const Oval::TrackModel stored = Replay::truthModel(track);
    // 0, 100, 200 and 300 m into the lap, and the middle of the first bend.
    const double starts[] = {0.0, 100.0, 200.0, 300.0, 142.0};
    std::vector<double> finalErr, lineStartM;
    for (double startM : starts) {
        for (uint32_t seed : kSeeds) {
            for (int laneNo : {1, 5}) {
                const uint8_t lane = static_cast<uint8_t>(laneNo);
                Generator g(track, metresAccuracy(noisy(3.0f)), seed);
                g.begin(static_cast<float>(startM / g.laneLengthM(lane)), lane);
                g.runLaps(3, runner());
                g.run(150.0, runner());
                const Trace tr = g.finish();
                const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &stored);
                EXPECT_EQ(r.decreases, 0u);
                EXPECT_EQ(r.finalMode, Mode::Calibrated);
                EXPECT_EQ(r.finalStage, Tracker::CalStage::Supplied);
                EXPECT_EQ(countType(r, Tracker::EventType::ModeChanged), 0u);
                EXPECT_FALSE(r.alignment.abandoned);
                ASSERT_NE(r.alignedAt, SIZE_MAX) << "start " << startM << " seed " << seed << " lane " << int(lane);
                ASSERT_NE(r.lineAt, SIZE_MAX) << "start " << startM << " seed " << seed << " lane " << int(lane);
                // The line starts when lining up ends, at that reading or the next on the track.
                EXPECT_GE(r.lineAt, r.alignedAt);
                EXPECT_LE(r.lineAt, r.alignedAt + 3u);
                EXPECT_TRUE(gpsDistanceBeforeTheLine(tr, r));
                // Lining up takes alignMinM (100 m) of GPS distance or more:
                // the line starts within 330 m of running here (328 m at worst
                // over the four seed sets, the 95th percentile 168 to 249 m).
                lineStartM.push_back(tr.truePhysM[r.lineAt]);
                EXPECT_LT(lineStartM.back(), 350.0) << "start " << startM << " seed " << seed << " lane " << int(lane);
                // Each run's final error is one reading's: 5.8 m at worst,
                // and the runs' 95th percentile 2.8 to 5.3 m.
                const double e = finalLineError(tr, r);
                EXPECT_NEAR(e, 0.0, 13.0) << "start " << startM << " seed " << seed << " lane " << int(lane);
                finalErr.push_back(std::fabs(e));
            }
        }
    }
    printStats("line started after (m run)", lineStartM);
    printStats("final |error| after the line (m), 50 runs", finalErr);
    EXPECT_LE(percentile(finalErr, 0.95), 9.0) << "final error, 95th percentile";
}

// ---------------------------------------------------------------------------
// Accuracy after the line starts, across noise
// ---------------------------------------------------------------------------

// 20 runs at one noise level, each with the true track supplied and from
// scratch: the |error| after the line starts, of both.
static void lineErrorSweep(float sigma, std::vector<double>& supplied, std::vector<double>& scratch)
{
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        TraceGen::Track track;
        track.headingDeg  = 17.0f * seed;
        track.kerbRadiusM = 35.0f + 0.15f * seed;
        const uint8_t lane = static_cast<uint8_t>(1 + seed % 8);
        const Oval::TrackModel stored = Replay::truthModel(track);
        for (int fromScratch = 0; fromScratch < 2; ++fromScratch) {
            Generator g(track, noisy(sigma), seed * 7 + fromScratch);
            g.begin(0.03f * seed, lane);
            g.runLaps(8, runner(3.0f + 0.2f * seed));
            g.run(kTailM, runner());
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                               fromScratch ? nullptr : &stored);
            EXPECT_EQ(r.decreases, 0u) << "sigma " << sigma << " seed " << seed;
            EXPECT_TRUE(gpsDistanceBeforeTheLine(tr, r)) << "sigma " << sigma << " seed " << seed;
            // A standard track is never rejected, so the line always starts.
            EXPECT_EQ(r.rejectedAt, SIZE_MAX) << "sigma " << sigma << " seed " << seed << ": rejected";
            const std::vector<double> e = absLineErrors(tr, r);
            EXPECT_FALSE(e.empty()) << "sigma " << sigma << " seed " << seed << ": the line never started";
            (fromScratch ? scratch : supplied).insert((fromScratch ? scratch : supplied).end(), e.begin(), e.end());
        }
    }
}

TEST(Tracker, ErrorAfterTheLineAcrossNoise)
{
    // The 95th percentile within a limit at each noise. The four seed sets
    // measure, stored model: 4.1 to 5.0, 5.8 to 7.5, 8.5 to 9.7 and 9.7 to
    // 11.9 m; from scratch: 4.6 to 5.6, 6.9 to 7.6, 8.8 to 10.0 and 9.9 to
    // 18.5 m (the last on one set; 12.2 m at most on the others).
    const float  sigmas[]       = {2.0f, 3.0f, 4.0f, 5.0f};
    const double storedLimit[]  = {5.8, 8.6, 11.2, 13.7};
    const double scratchLimit[] = {6.4, 8.8, 11.5, 21.0};
    for (size_t i = 0; i < sizeof(sigmas) / sizeof(sigmas[0]); ++i) {
        const float sigma = sigmas[i];
        std::vector<double> supplied, scratch;
        lineErrorSweep(sigma, supplied, scratch);
        char label[64];
        std::snprintf(label, sizeof label, "after the line, stored model, %.0f m", sigma);
        printStats(label, supplied);
        std::snprintf(label, sizeof label, "after the line, from scratch, %.0f m", sigma);
        printStats(label, scratch);
        EXPECT_LE(percentile(supplied, 0.95), storedLimit[i]) << "stored model, noise " << sigma << " m";
        EXPECT_LE(percentile(scratch, 0.95), scratchLimit[i]) << "from scratch, noise " << sigma << " m";
    }
}

// Targets not yet reached (ctest label "targets", not in the default run;
// docs/OVAL.md): the error after the line within 5 m at the 95th percentile
// at 3 m noise, on the same runs as above, with the stored model and when
// calibrating from scratch. The four seed sets measure 5.8 to 7.5 m and 6.9
// to 7.6 m.
TEST(Targets, ErrorAfterTheLineStoredModelWithin5mAt3mNoise)
{
    std::vector<double> supplied, scratch;
    lineErrorSweep(3.0f, supplied, scratch);
    printStats("after the line, stored model, 3 m", supplied);
    EXPECT_LE(percentile(supplied, 0.95), 5.0) << "95th percentile at 3 m noise, stored model";
}

TEST(Targets, ErrorAfterTheLineFromScratchWithin5mAt3mNoise)
{
    std::vector<double> supplied, scratch;
    lineErrorSweep(3.0f, supplied, scratch);
    printStats("after the line, from scratch, 3 m", scratch);
    EXPECT_LE(percentile(scratch, 0.95), 5.0) << "95th percentile at 3 m noise, from scratch";
}

// ---------------------------------------------------------------------------
// A physical lane change on the line
// ---------------------------------------------------------------------------

TEST(Tracker, LaneChange1To8AtHalfALapCreditsThePhysicalDistance)
{
    TraceGen::Track track;
    track.headingDeg = 101.0f;
    const Oval::TrackModel stored = Replay::truthModel(track);
    std::vector<double> straightErr, bendErr, finalErr;
    for (double startFrac : {0.0, 0.1, 0.3, 0.6}) {
        for (uint32_t seed : kSeeds) {
            Generator g(track, noisy(3.0f), seed);
            g.begin(static_cast<float>(startFrac), 1);
            g.runLaps(1, runner());
            g.runLaps(0.5, runner());
            g.changeLane(8);
            g.runLaps(0.5 * 453.03 / 400.0 + 1.0, runner());
            g.run(kTailM, runner());
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &stored);
            EXPECT_EQ(r.decreases, 0u);
            const size_t change = commandSample(tr, TraceGen::CmdKind::SetLane);
            ASSERT_NE(r.lineAt, SIZE_MAX);
            ASSERT_NE(change, SIZE_MAX);
            ASSERT_LT(r.lineAt + 10u, change) << "the line runs before the change";
            ASSERT_LT(change + 30u, tr.samples.size());
            // The error's move across the lane change: from the 10 readings
            // before it to readings 20 to 30 after it, once the runner is
            // across in lane 8.
            const double step = errorMoveAcross(tr, r, change, change, 20u);
            std::printf("[ lane 1-8 ] start %.1f seed %2u: error moved %+.2f m across the change\n", startFrac, seed,
                        step);
            // Half a lap from a start at 0 or 0.1 is on a straight; from 0.3
            // and 0.6 the change is on a bend, where the runner's drift across
            // is measured on lane 8's line from the moment it is set: reported,
            // not asserted. On a straight the move is the noise of two
            // 10-reading means, 5.4 m at most over the four seed sets (the
            // GPS error wanders between them); crediting lane 1's or the lane
            // formula's distance instead would be biased, which the mean
            // below shows.
            (startFrac < 0.2 ? straightErr : bendErr).push_back(step);
            if (startFrac < 0.2) {
                EXPECT_NEAR(step, 0.0, 6.0) << "start " << startFrac << " seed " << seed;
            }
            finalErr.push_back(std::fabs(finalLineError(tr, r)));
            // One reading's noise and the drift across: 10.4 m at worst.
            EXPECT_LT(finalErr.back(), 15.0) << "start " << startFrac << " seed " << seed;
        }
    }
    printStats("lane 1 to 8, final |error| (m)", finalErr);
    auto mean = [](const std::vector<double>& v) {
        double s = 0.0;
        for (double x : v) {
            s += x;
        }
        return v.empty() ? 0.0 : s / static_cast<double>(v.size());
    };
    std::printf("[ lane 1-8 ] on a straight: error moved %+.2f m on average over %zu runs; on a bend %+.2f m\n",
                mean(straightErr), straightErr.size(), mean(bendErr));
    // The mean over the 10 runs on a straight: +0.17 to +1.63 m over the
    // four seed sets; measuring on the wrong lane's line would move it tens
    // of metres.
    EXPECT_LE(std::fabs(mean(straightErr)), 2.0) << "mean of the error's move on a straight";
}

// ---------------------------------------------------------------------------
// The switch from GPS distance to the line, mid-run
// ---------------------------------------------------------------------------

TEST(Tracker, TheSwitchOntoTheLineNeverDoubleCountsOrGoesBack)
{
    std::vector<double> all, startLaps, firstErr;
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        TraceGen::Track track;
        track.headingDeg  = 9.0f * seed;
        track.kerbRadiusM = 35.0f + 0.075f * seed;
        TraceGen::Noise n = noisy(2.0f + 0.075f * seed);
        n.distScale = 1.0f + 0.005f * static_cast<float>(seed % 20); // GPS distance over-reads up to 10%
        Generator g(track, n, seed);
        const uint8_t lane = static_cast<uint8_t>(1 + seed % 8);
        g.begin(0.025f * seed, lane);
        g.runLaps(6, runner(3.0f + 0.1f * seed));
        g.run(kTailM, runner());
        const Trace tr = g.finish();
        const Replay::TrackerResult r = Replay::runTracker(tr);
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        EXPECT_EQ(r.rejectedAt, SIZE_MAX) << "seed " << seed << ": a standard track rejected";
        EXPECT_NE(r.lineAt, SIZE_MAX) << "seed " << seed;
        EXPECT_TRUE(gpsDistanceBeforeTheLine(tr, r)) << "seed " << seed;
        if (r.lineAt == SIZE_MAX) {
            continue;
        }
        // The line starts from the first fit that passes the checks, after
        // about a lap's coverage; at 5 m noise an early fit can fail and wait
        // for the next lap; a fit passes by lap 3 of coverage, or the track is
        // rejected. 3.12 laps of running at most over the four seed sets.
        const double laps = tr.truePhysM[r.lineAt] / LaneTable::outdoor().lapLengthM(lane);
        startLaps.push_back(laps);
        EXPECT_LT(laps, 4.0) << "seed " << seed;
        const std::vector<double> e = absLineErrors(tr, r);
        all.insert(all.end(), e.begin(), e.end());
        // The first ten readings on the line: no jump at the switch, as
        // crediting the way to the line twice (or taking it back) would make.
        for (size_t k = 0; k < 10 && k < e.size(); ++k) {
            firstErr.push_back(e[k]);
        }
    }
    printStats("line started after (laps)", startLaps);
    printStats("first 10 readings on the line, |error|", firstErr);
    printStats("after the line, |error|, 40 runs", all);
    // Over the four seed sets: 4.7 m at worst in the first ten readings, and
    // the 95th percentile of all the errors 4.7 to 5.4 m.
    EXPECT_LT(percentile(firstErr, 1.0), 7.0) << "a jump at the switch";
    EXPECT_LT(percentile(all, 0.95), 7.0);
}

// ---------------------------------------------------------------------------
// Leaving the track and rejoining it
// ---------------------------------------------------------------------------

TEST(Tracker, LeavingAndRejoiningDoesNotCreditTheDetour)
{
    TraceGen::Track track;
    track.headingDeg = 31.0f;
    const Oval::TrackModel stored = Replay::truthModel(track);
    std::vector<double> err;
    for (uint32_t seed : kSeeds) {
        for (double ahead : {0.0, 60.0}) {
            Generator g(track, metresHdop(noisy(3.0f)), seed);
            g.begin(0.05f, 2);
            g.runLaps(1.3, runner());
            g.leaveTrack(80.0f, 3.0f, ahead); // over 40 s more than 15 m out
            g.runLaps(2.0, runner());
            g.run(kTailM, runner());
            const Trace tr = g.finish();
            bool left = false, offAtEnd = true;
            const Replay::TrackerResult r = Replay::runTracker(
                tr, LaneTable::outdoor(), defaultCfg(), &stored, [&](size_t, Tracker& t) {
                    left     = left || t.hasLeft();
                    offAtEnd = t.isOffTrack();
                });
            EXPECT_EQ(r.decreases, 0u);
            EXPECT_EQ(countType(r, Tracker::EventType::ModeChanged), 0u);
            EXPECT_EQ(r.finalMode, Mode::Calibrated);
            EXPECT_TRUE(left) << "seed " << seed << " ahead " << ahead;
            EXPECT_FALSE(offAtEnd) << "rejoined, seed " << seed << " ahead " << ahead;
            // The detour, and the track it skipped, are not credited: the
            // total follows the metres really run on the track. Leaving is
            // judged beyond the lanes, so a lane 2 runner turning off along
            // the track is credited a little of the way out to their edge.
            // Crediting the detour would be 80 m or more; the four seed sets
            // measure 12.8 m at worst.
            const double e = finalLineError(tr, r);
            err.push_back(std::fabs(e));
            EXPECT_NEAR(e, 0.0, 15.0) << "seed " << seed << " ahead " << ahead;
        }
    }
    printStats("leave and rejoin, final |error| (m)", err);
}

TEST(Tracker, ShortDetourIsFrozenAndNotCredited)
{
    TraceGen::Track track;
    const Oval::TrackModel stored = Replay::truthModel(track);
    std::vector<double> err;
    for (uint32_t seed : kSeeds) {
        Generator g(track, noisy(3.0f), seed);
        g.begin(0.05f, 1);
        g.runLaps(1.3, runner());
        g.detour(40.0f, 3.0f); // about 17 s beyond 15 m: frozen, not left
        g.runLaps(1.0, runner());
        g.run(kTailM, runner());
        const Trace tr = g.finish();
        bool left = false;
        const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &stored,
                                                           [&](size_t, Tracker& t) { left = left || t.hasLeft(); });
        EXPECT_EQ(r.decreases, 0u);
        EXPECT_EQ(countType(r, Tracker::EventType::ModeChanged), 0u);
        EXPECT_FALSE(left) << "seed " << seed;
        // The 80 m out and back is not credited: 9.5 m at worst.
        const double e = finalLineError(tr, r);
        err.push_back(std::fabs(e));
        EXPECT_NEAR(e, 0.0, 12.0) << "seed " << seed;
    }
    printStats("short detour, final |error| (m)", err);
}

TEST(Tracker, AWildFixOnTheLineIsNotCounted)
{
    // On the line of a stored track, one reading is replaced by the one 12
    // readings on (about 54 m further round, still within the lanes): a fix
    // thrown along the track. Counted, it would add the way there and back,
    // over 100 m. It is faster than maxSpeedMps from the last reading
    // counted, so it is not counted, and the next reading measures from the
    // last good one: the total moves by under a metre (0.0 m over the four
    // seed sets). A record placed on the lane line meanwhile takes the last
    // reading counted, not the wild one.
    std::vector<double> moved;
    for (uint32_t seed : kSeeds) {
        TraceGen::Track track;
        track.headingDeg = 23.0f * static_cast<float>(seed);
        const Oval::TrackModel model = Replay::truthModel(track);
        Generator g(track, noisy(3.0f), seed);
        g.begin(0.1f, 2);
        g.runLaps(3.0, steady(4.5f));
        const Trace tr = g.finish();
        const Replay::TrackerResult clean = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &model);
        ASSERT_NE(clean.lineAt, SIZE_MAX) << "seed " << seed;
        const size_t wild = clean.lineAt + 100u;
        ASSERT_LT(wild + 12u, tr.samples.size()) << "seed " << seed;
        Trace thrown = tr;
        thrown.samples[wild].lat = tr.samples[wild + 12u].lat;
        thrown.samples[wild].lon = tr.samples[wild + 12u].lon;
        double beforeLat = 0.0, beforeLon = 0.0, atLat = 0.0, atLon = 0.0;
        bool   haveBefore = false, haveAt = false;
        const Replay::TrackerResult r = Replay::runTracker(
            thrown, LaneTable::outdoor(), defaultCfg(), &model, [&](size_t i, Tracker& t) {
                if (i + 1u == wild) {
                    haveBefore = t.lanePosition(beforeLat, beforeLon);
                } else if (i == wild) {
                    haveAt = t.lanePosition(atLat, atLon);
                }
            });
        ASSERT_TRUE(haveBefore && haveAt) << "seed " << seed;
        EXPECT_EQ(atLat, beforeLat) << "seed " << seed << ": the lane position of the wild fix";
        EXPECT_EQ(atLon, beforeLon) << "seed " << seed;
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        moved.push_back(r.finalTotal - clean.finalTotal);
        std::printf("[ wild fix ] seed %u: total moved %+.2f m\n", seed, moved.back());
        EXPECT_NEAR(moved.back(), 0.0, 1.0) << "seed " << seed;
    }
    printStats("a wild fix on the line, total moved (m)", moved);
}

TEST(Tracker, AWildFirstReadingAfterAResumeIsReplaced)
{
    // Paused on the line, the runner stands a minute and runs on. The first
    // reading after the resume is thrown along the track (the one 4, 7 or
    // 12 readings on: about 18, 32 or 54 m), and becomes the reading the
    // line runs on from, since nothing is checked across a pause. The step
    // from it runs well ahead of the odometer, which the thrown position
    // does not move: the odometer's way is credited, and the line runs on
    // from the next reading. Over the four seed sets the total moves by
    // -3.6 to +6.4 m: the GPS noise at the reading the line runs on from,
    // and up to the check's 10 m for a reading thrown 18 m, which it lets
    // through. Without the check, a reading thrown 32 m adds 11.6 to 15.6 m.
    TraceGen::Track track;
    const Oval::TrackModel stored = Replay::truthModel(track);
    std::vector<double> moved;
    std::vector<std::pair<uint32_t, size_t>> cases; // seed, readings on
    for (uint32_t seed : kSeeds) {
        for (size_t on : {4u, 7u, 12u}) {
            cases.push_back({seed, on});
        }
    }
    for (const auto& c : cases) {
        const uint32_t seed = c.first;
        const size_t   on   = c.second;
        Generator g(track, noisy(3.0f), seed);
        g.begin(0.0f, 1);
        g.runLaps(1.4, runner());
        g.pause();
        g.stand(60.0);
        g.resume();
        g.runLaps(1.0, runner());
        g.run(kTailM, runner());
        const Trace tr = g.finish();
        const Replay::TrackerResult clean = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &stored);
        size_t wild = commandSample(tr, TraceGen::CmdKind::Resume);
        while (wild < tr.samples.size() && !tr.samples[wild].fix) {
            ++wild;
        }
        ASSERT_LT(wild + on, tr.samples.size()) << "seed " << seed;
        Trace thrown = tr;
        thrown.samples[wild].lat = tr.samples[wild + on].lat;
        thrown.samples[wild].lon = tr.samples[wild + on].lon;
        const Replay::TrackerResult r = Replay::runTracker(thrown, LaneTable::outdoor(), defaultCfg(), &stored);
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        moved.push_back(r.finalTotal - clean.finalTotal);
        std::printf("[ wild fix ] after a resume, seed %u, %zu on: total moved %+.2f m\n", seed, on, moved.back());
        EXPECT_NEAR(moved.back(), 0.0, 10.0) << "seed " << seed << ", " << on << " on";
    }
    printStats("a wild fix after a resume, total moved (m)", moved);
}

TEST(Tracker, ASilentSpellOffTheTrackIsLeaving)
{
    // As leaving and rejoining, but from the third reading off the track
    // the GPS gives no fix until the runner is back on it: no good reading
    // off the track says how long they were away. Off offTrackMs by the
    // first reading back, they left: hasLeft() is seen before the line runs
    // on, and the detour is not credited (7.6 m at worst over the four
    // seed sets, against 80 m or more for the detour).
    TraceGen::Track track;
    track.headingDeg = 31.0f;
    const Oval::TrackModel stored = Replay::truthModel(track);
    const Oval::Config cfg = defaultCfg();
    std::vector<double> err;
    for (uint32_t seed : kSeeds) {
        for (double ahead : {0.0, 60.0}) {
            Generator g(track, metresHdop(noisy(3.0f)), seed);
            g.begin(0.05f, 2);
            g.runLaps(1.3, runner());
            g.leaveTrack(80.0f, 3.0f, ahead);
            g.runLaps(2.0, runner());
            g.run(kTailM, runner());
            const Trace tr = g.finish();
            // Where the runner is judged off, and back.
            size_t offAt = SIZE_MAX, backAt = SIZE_MAX;
            Replay::runTracker(tr, LaneTable::outdoor(), cfg, &stored, [&](size_t i, Tracker& t) {
                if (offAt == SIZE_MAX && t.isOffTrack()) {
                    offAt = i;
                } else if (offAt != SIZE_MAX && backAt == SIZE_MAX && !t.isOffTrack()) {
                    backAt = i;
                }
            });
            ASSERT_NE(backAt, SIZE_MAX) << "seed " << seed << " ahead " << ahead;
            Trace silent = tr;
            for (size_t i = offAt + 1; i + cfg.rejoinReadings <= backAt; ++i) {
                silent.samples[i].fix = false;
            }
            bool left = false;
            const Replay::TrackerResult r = Replay::runTracker(
                silent, LaneTable::outdoor(), cfg, &stored, [&](size_t, Tracker& t) { left = left || t.hasLeft(); });
            EXPECT_EQ(r.decreases, 0u);
            EXPECT_TRUE(left) << "seed " << seed << " ahead " << ahead;
            const double e = finalLineError(silent, r);
            err.push_back(std::fabs(e));
            EXPECT_NEAR(e, 0.0, 15.0) << "seed " << seed << " ahead " << ahead;
        }
    }
    printStats("a silent spell off the track, final |error| (m)", err);
}

TEST(Tracker, AGapWithNoReadingsAtAllIsADropout)
{
    // As a long dropout on a stored track, but the readings with no fix
    // never arrive: 240 m of lane 1 with nothing given to the Tracker or
    // the odometer. The reading after it is placed by the odometer the way
    // the runner was going, not the nearer way round (160 m back). Over
    // the gap and 10 readings on: -4.8 to +8.1 m on the four seed sets,
    // Run -159 to -142 m (the chord). The same with one poor reading
    // delivered at the start of the gap: not a poor spell held to the
    // odometer (the chord, 80 m or more short).
    TraceGen::Track track;
    const Oval::TrackModel model = Replay::truthModel(track);
    const Oval::Config cfg = defaultCfg();
    std::vector<double> trackErr;
    std::vector<std::pair<uint32_t, bool>> cases; // seed, a poor reading first
    for (uint32_t seed : kSeeds) {
        cases.push_back({seed, false});
        cases.push_back({seed, true});
    }
    for (const auto& c : cases) {
        const uint32_t seed      = c.first;
        const bool     poorFirst = c.second;
        Generator g(track, noisy(3.0f), seed);
        g.begin(0.1f, 1);
        g.runLaps(2.0, steady(4.5f));
        const double s0 = g.secondsSinceStart();
        g.dropout(true);
        g.run(240.0, steady(4.5f));
        g.dropout(false);
        const double s1 = g.secondsSinceStart();
        g.run(400.0, steady(4.5f));
        Trace tr = g.finish();
        if (poorFirst) {
            size_t k = sampleAtS(tr, s0);
            while (k < tr.samples.size() && tr.samples[k].fix) {
                ++k;
            }
            ASSERT_LT(k, tr.samples.size());
            tr.samples[k]      = tr.samples[k - 1];
            tr.samples[k].tMs  = tr.samples[k - 1].tMs + 1000u;
            tr.samples[k].hdop = 6.0f;
        }
        Oval::Tracker    t(cfg);
        Oval::Odometer   odo;
        Oval::PauseLog   pauses;
        Oval::LocalFrame frame;
        std::vector<double> total, odoAt;
        for (size_t i = 0; i < tr.samples.size(); ++i) {
            if (i == tr.startIndex) {
                t.start(tr.startMs, tr.startLane, LaneTable::outdoor(), &model);
            }
            const Oval::Sample& s = tr.samples[i];
            if (s.fix) {
                const bool good = std::isfinite(s.lat) && std::isfinite(s.lon) && !(s.hdop > cfg.maxHdop);
                if (good && !frame.hasOrigin()) {
                    frame.setOrigin(s.lat, s.lon);
                }
                odo.add(s, good, good ? frame.toLocal(s.lat, s.lon) : Oval::Vec2(), pauses, false, cfg.maxSpeedMps);
                if (i >= tr.startIndex) {
                    t.update(s, static_cast<float>(odo.metres()));
                }
            }
            total.push_back(t.distanceM());
            odoAt.push_back(odo.metres());
        }
        const size_t i0 = sampleAtS(tr, s0), iEnd = sampleAtS(tr, s1) + kGapSettle;
        const double trueM = tr.truePhysM[iEnd] - tr.truePhysM[i0];
        const double eTrack = total[iEnd] - total[i0] - trueM;
        const double eRun   = odoAt[iEnd] - odoAt[i0] - trueM;
        trackErr.push_back(eTrack);
        std::printf("[ no reads ] seed %u%s: Track Run %+.2f m, Run %+.2f m\n", seed, poorFirst ? ", poor first" : "",
                    eTrack, eRun);
        EXPECT_NEAR(eTrack, 0.0, kGapTolM) << "seed " << seed << (poorFirst ? ", poor first" : "");
    }
    printStats("a gap with no readings, Track Run error (m)", trackErr);
}

TEST(Tracker, APauseWithALaneChangeBeforeTheLineKeepsTheDistance)
{
    // From scratch: a lap in lane 1, a pause with a lane change to lane 2
    // from the pause menu, then on. The line starts after the change, on
    // lane 2's line: the distance must not be off by about a lap.
    TraceGen::Track track;
    uint32_t worst = 0;
    double worstErr = 0.0;
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        Generator g(track, noisy(3.0f), 9100u + seed);
        g.begin(0.0f, 1);
        g.runLaps(1.0, runner());
        g.pause();
        g.stand(20.0);
        g.changeLane(2, 1.5f, true);
        g.resume();
        g.runLaps(2.5, runner());
        const Trace tr = g.finish();
        const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), nullptr);
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        EXPECT_NE(r.lineAt, SIZE_MAX) << "seed " << seed;
        const double err = std::fabs(finalLineError(tr, r));
        if (err > worstErr) {
            worstErr = err;
            worst    = seed;
        }
    }
    std::printf("[ pauselane] worst final |error| after the line %.2f m (seed %u)\n", worstErr, worst);
    // About a lap off would be 400 m; the four seed sets measure 12.9 m at worst.
    EXPECT_LT(worstErr, 20.0) << "seed " << worst;
}

// ---------------------------------------------------------------------------
// Drift tracking
// ---------------------------------------------------------------------------

TEST(Tracker, GrowingDriftAfterLockIsTracked)
{
    std::vector<double> early, late;
    for (uint32_t seed : kSeeds) {
        TraceGen::Track track;
        track.headingDeg = 29.0f * seed;
        TraceGen::Noise n = noisy(3.0f, 0.03f);
        // 0.012 m/s: about 18 m in 25 minutes, more than the 15 m off-track limit.
        n.driftRateEMps = 0.010f;
        n.driftRateNMps = -0.0066f;
        Generator g(track, n, seed);
        g.begin(0.1f, 3);
        g.runLaps(20, runner(5.0f)); // about 27 minutes
        const double detourS = g.secondsSinceStart();
        g.leaveTrack(80.0f, 3.0f, 0.0);
        g.runLaps(1.5, runner(5.0f));
        const Trace tr = g.finish();
        std::vector<uint8_t> off(tr.samples.size(), 0);
        const Replay::TrackerResult r = Replay::runTracker(
            tr, LaneTable::outdoor(), defaultCfg(), nullptr,
            [&](size_t i, Tracker& t) { off[i] = t.isOffTrack() ? 1 : 0; });
        ASSERT_NE(r.lockedAt, SIZE_MAX) << "seed " << seed;
        ASSERT_NE(r.lineAt, SIZE_MAX) << "seed " << seed;
        EXPECT_EQ(r.decreases, 0u);
        // Never judged off the track while running round it: the first time
        // off is the deliberate detour at the end.
        size_t firstOff = SIZE_MAX;
        for (size_t i = r.lineAt; i < tr.samples.size(); ++i) {
            if (off[i] != 0) {
                firstOff = i;
                break;
            }
        }
        const double driftAtEnd = std::hypot(tr.offsetE.back(), tr.offsetN.back());
        EXPECT_GT(driftAtEnd, 15.0) << "the drift outgrows the off-track limit";
        ASSERT_NE(firstOff, SIZE_MAX) << "the detour was caught, seed " << seed;
        const size_t detourAt = sampleAtS(tr, detourS);
        std::printf("[ drift    ] seed %u: detour from reading %zu (%.0f s), first off-track at reading %zu\n", seed,
                    detourAt, detourS, firstOff);
        // Seed sets 0 to 3: 6 to 10 readings into the detour (the runner
        // leaves at 3 m/s and is 15 m out after 5 s).
        EXPECT_GE(firstOff, detourAt) << "not before the detour, seed " << seed;
        EXPECT_LE(firstOff, detourAt + 20u) << "caught early in the detour, seed " << seed;
        EXPECT_EQ(off.back(), 0) << "rejoined after the detour, seed " << seed;
        // The error after the line, taken from its value at lock: it stays
        // at its level just after lock.
        const std::vector<double> e = Replay::lineErrors(tr, r);
        const size_t from   = std::max(r.lockedAt, r.lineAt + 1);
        const double atLock = e[from - r.lineAt - 1];
        for (size_t i = from; i < firstOff; ++i) {
            const double x    = std::fabs(e[i - r.lineAt - 1] - atLock);
            const double tSec = Oval::msDiff(tr.samples[i].tMs, tr.samples[from].tMs) / 1000.0;
            (tSec < 600.0 ? early : late).push_back(x);
        }
    }
    printStats("|error| since lock, first 10 min", early);
    printStats("|error| since lock, 10 min on", late);
    // Late less early, 95th percentiles: -0.5 to +0.7 m over the four seed sets.
    EXPECT_LE(percentile(late, 0.95), percentile(early, 0.95) + 1.0);
}

// ---------------------------------------------------------------------------
// The everyday cases on the line
// ---------------------------------------------------------------------------

// Laps one way, then the runner turns round and runs laps the other way, on
// a new track whose fit has locked and on a stored track that is confirmed:
// the way back is running too. The generator's physical truth counts forward
// progress only, so the check is against the metres moved along the lane
// line (movedM). Each step counts whichever way it goes, so the way back is
// credited as it is run: 2 to 12 m short over the four seed sets, where the
// turn, between two readings, cuts its corner.
TEST(Tracker, TurningRoundIsCreditedTheOtherWay)
{
    for (int stored = 0; stored < 2; ++stored) {
        for (uint32_t seed : kSeeds) {
            TraceGen::Track track;
            track.headingDeg = 23.0f * static_cast<float>(seed);
            const Oval::TrackModel model = Replay::truthModel(track);
            Generator g(track, noisy(3.0f), seed);
            g.begin(0.1f, 2);
            g.runLaps(4.0, steady(4.5f));
            const double turnM = 3.0 * 407.0;
            g.shuttle(turnM / 4.5, static_cast<float>(turnM), 4.5f, true); // back the way they came
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), Oval::Config(),
                                                               stored ? &model : nullptr);
            ASSERT_NE(r.lineAt, SIZE_MAX) << "seed " << seed;
            EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
            // From the line's start to the end, against the metres moved.
            size_t turnAt = tr.samples.size() - 1;
            while (turnAt > r.lineAt && tr.truePhysM[turnAt] == tr.truePhysM[turnAt - 1]) {
                --turnAt;
            }
            const double backM  = tr.movedM - (tr.truePhysM.back() - tr.truePhysM[tr.startIndex]);
            const double creditM = r.finalTotal - r.total[turnAt];
            std::printf("[ turn     ] %s seed %u: %.1f m run back, %.1f m credited\n", stored ? "stored" : "new",
                        seed, backM, creditM);
            EXPECT_GT(backM, 1000.0) << "seed " << seed << ": the scenario runs back three laps";
            EXPECT_NEAR(creditM, backM, 15.0) << (stored ? "stored" : "new") << " seed " << seed;
        }
    }
}

TEST(Tracker, StandingAddsAlmostNothingAndJoggingCountsBothWays)
{
    TraceGen::Track track;
    const Oval::TrackModel stored = Replay::truthModel(track);
    std::vector<double> standAdd, shuttleAdd, restAdd, finalErr;
    for (uint32_t seed : kSeeds) {
        Generator g(track, noisy(4.0f), seed);
        g.begin(0.0f, 1);
        g.runLaps(1, runner()); // the stored track is lined up and on the line
        const double s0 = g.secondsSinceStart();
        g.stand(120.0);
        const double s1 = g.secondsSinceStart();
        g.shuttle(120.0, 15.0f, 2.0f);
        const double s2 = g.secondsSinceStart();
        g.run(400.0 + 10.0, runner());
        const double s3 = g.secondsSinceStart();
        g.stand(180.0); // a rest between reps
        const double s4 = g.secondsSinceStart();
        g.runLaps(1, runner());
        g.run(kTailM, runner());
        const Trace tr = g.finish();
        const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &stored);
        EXPECT_EQ(r.decreases, 0u);
        ASSERT_NE(r.lineAt, SIZE_MAX);
        const size_t i0 = sampleAtS(tr, s0 + 5.0), i1 = sampleAtS(tr, s1), i2 = sampleAtS(tr, s2);
        const size_t i3 = sampleAtS(tr, s3 + 5.0), i4 = sampleAtS(tr, s4);
        ASSERT_LT(r.lineAt, i0) << "seed " << seed;
        // Standing adds almost nothing: the receiver holds its position.
        // Jogging 15 m each way for 2 minutes is 240 m moved, and all of it
        // counts, whichever way. The truth counts forward progress only, so
        // the jog's way back and forth beyond its 15 m forward is taken off
        // the final error.
        const double jogM  = 2.0 * 120.0;
        const double backM = jogM - (tr.truePhysM[i2] - tr.truePhysM[i1]);
        standAdd.push_back(r.total[i1] - r.total[i0]);
        shuttleAdd.push_back((r.total[i2] - r.total[i1]) - jogM);
        restAdd.push_back(r.total[i4] - r.total[i3]);
        finalErr.push_back(std::fabs(finalLineError(tr, r) - backM));
        // Over the four seed sets: standing 6.1 m at most; the jog -26 to
        // +21 m (a turn between two readings cuts its corner, and the noise
        // adds to each step); the rest 10.4 m at most, all of it at the
        // reading where the runner sets off again, as the receiver lets go
        // of the held position; 33 m at worst at the end.
        EXPECT_LT(standAdd.back(), 7.0) << "seed " << seed;
        EXPECT_LT(restAdd.back(), 12.0) << "seed " << seed;
        EXPECT_NEAR(shuttleAdd.back(), 0.0, 30.0) << "seed " << seed;
        EXPECT_NEAR(finalErr.back(), 0.0, 36.0) << "seed " << seed;
    }
    printStats("standing 2 min, added (m)", standAdd);
    printStats("jogging 15 m each way 2 min, added - moved (m)", shuttleAdd);
    printStats("resting 3 min, added (m)", restAdd);
    printStats("standing and jogging, final |error| (m)", finalErr);
}

TEST(Tracker, PauseMidRunCountsAsInRun)
{
    TraceGen::Track track;
    const Oval::TrackModel stored = Replay::truthModel(track);
    std::vector<double> held, err, move;
    for (uint32_t seed : kSeeds) {
        Generator g(track, noisy(3.0f), seed);
        g.begin(0.0f, 1);
        g.runLaps(1.4, runner());
        g.pause();
        g.stand(60.0);
        g.resume();
        g.runLaps(1.0, runner());
        g.run(kTailM, runner());
        const Trace tr = g.finish();
        const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &stored);
        EXPECT_EQ(r.decreases, 0u);
        const size_t p = commandSample(tr, TraceGen::CmdKind::Pause);
        const size_t q = commandSample(tr, TraceGen::CmdKind::Resume);
        ASSERT_NE(r.lineAt, SIZE_MAX);
        ASSERT_LT(r.lineAt, p);
        ASSERT_LT(p, q);
        // Nothing counts while paused: the readings in the pause add nothing
        // (pause() credits the way from the last reading to the pause).
        held.push_back(r.total[q - 1] - r.total[p]);
        EXPECT_NEAR(held.back(), 0.0, 0.01) << "seed " << seed;
        // Nothing moved in the pause counts, as in Run: the reading at the
        // resume sets where running starts again, so its GPS noise (3 m
        // here) can add a few metres or take a few off. The error's move
        // across the pause (from the 10 readings before it to 5 to 15 after
        // the resume) is within 10 m on 19 of the 20 runs over the four seed
        // sets.
        move.push_back(errorMoveAcross(tr, r, p, q, 5u));
        std::printf("[ pause    ] seed %2u: error moved %+.2f m across the pause\n", seed, move.back());
        EXPECT_NEAR(move.back(), 0.0, 12.0) << "seed " << seed;
        err.push_back(std::fabs(finalLineError(tr, r)));
        EXPECT_NEAR(err.back(), 0.0, 12.0) << "seed " << seed;
    }
    printStats("paused, added (m)", held);
    printStats("pause, error move (m)", move);
    printStats("pause, final |error| (m)", err);
}

TEST(Tracker, WalkingWhilePausedIsNotCounted)
{
    TraceGen::Track track;
    const Oval::TrackModel stored = Replay::truthModel(track);
    std::vector<double> err, move;
    for (uint32_t seed : kSeeds) {
        // Pause, walk 16 m on along the track, resume there: as in Run, the
        // walk is not counted.
        Generator g(track, noisy(3.0f), seed);
        g.begin(0.0f, 1);
        g.run(2 * 400.0 - 8.0, runner());
        g.pause();
        g.run(16.0, steady(1.2f));
        g.resume();
        g.run(2 * 400.0 - 8.0, runner());
        g.run(kTailM, runner());
        const Trace tr = g.finish();
        // The truth leaves the walk out: the run less the walk, up to the last
        // reading (within a second's running of the end).
        ASSERT_LE(tr.truePhysM.back(), 4 * 400.0 - 16.0 + kTailM + 0.01);
        ASSERT_GE(tr.truePhysM.back(), 4 * 400.0 - 16.0 + kTailM - 7.0);
        const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &stored);
        EXPECT_EQ(r.decreases, 0u) << "seed " << seed;
        ASSERT_NE(r.lineAt, SIZE_MAX);
        ASSERT_LT(r.lineAt, commandSample(tr, TraceGen::CmdKind::Pause));
        // Across the pause the error moves by the walk if it were counted
        // (16 m); not counted, by the noise of the readings either side:
        // -7.5 to +5.1 m over the four seed sets.
        const size_t p = commandSample(tr, TraceGen::CmdKind::Pause);
        const size_t q = commandSample(tr, TraceGen::CmdKind::Resume);
        move.push_back(errorMoveAcross(tr, r, p, q, 5u));
        std::printf("[ walk     ] seed %2u: error moved %+.2f m across the pause\n", seed, move.back());
        EXPECT_NEAR(move.back(), 0.0, 10.0) << "seed " << seed;
        // 12.8 m at worst.
        err.push_back(std::fabs(finalLineError(tr, r)));
        EXPECT_NEAR(err.back(), 0.0, 15.0) << "seed " << seed;
    }
    printStats("walk while paused, error move (m)", move);
    printStats("walk while paused, final |error| (m)", err);
}

TEST(Tracker, WalkingBackWhilePausedIsNotCounted)
{
    // On the line near the end of the home straight, the runner pauses and
    // walks back the way they came, resumes, stands 9 s, then runs on 210 m.
    // The walk back (72 m; 97 m; 135 m, into the bend behind) is paused, so
    // not counted: little added across the pause and the stand, and the
    // 210 m credited.
    const double backs[] = {72.0, 97.0, 135.0};
    std::vector<double> added, runErr;
    for (int stored = 1; stored >= 0; --stored) {
        for (double back : backs) {
            for (uint32_t seed : kSeeds) {
                TraceGen::Track track;
                const Oval::TrackModel model = Replay::truthModel(track);
                Generator g(track, noisy(3.0f), seed);
                g.begin(0.0f, 1);
                g.runLaps(stored ? 2.0 : 5.0, runner()); // a new track's fit has locked by then
                g.run(80.0, runner());
                g.pause();
                g.shuttle(back / 1.4, static_cast<float>(back), 1.4f, true);
                g.resume();
                g.stand(9.0);
                const double s1 = g.secondsSinceStart();
                g.run(210.0, runner());
                const double s2 = g.secondsSinceStart();
                g.run(kTailM, runner());
                const Trace tr = g.finish();
                const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                                   stored ? &model : nullptr);
                const size_t p = commandSample(tr, TraceGen::CmdKind::Pause);
                const size_t i1 = sampleAtS(tr, s1), i2 = sampleAtS(tr, s2);
                ASSERT_NE(r.lineAt, SIZE_MAX);
                ASSERT_LT(r.lineAt, p);
                if (!stored) {
                    ASSERT_LT(r.lockedAt, p) << "seed " << seed;
                }
                char what[48];
                std::snprintf(what, sizeof what, "%s, %.0f m back, seed %u", stored ? "stored" : "new", back, seed);
                EXPECT_EQ(r.decreases, 0u) << what;
                // Counted, the walk back would add 72 m or more. From the
                // pause to the end of the stand, the odometer's way to the
                // first reading after the resume and the stand add up to
                // 13.3 m over the four seed sets (120 runs), 5 m on average.
                added.push_back(r.total[i1] - r.total[p]);
                EXPECT_GE(added.back(), 0.0) << what;
                EXPECT_LT(added.back(), 18.0) << what << ": added across the pause and the stand";
                // The 210 m run on against the truth: within 10.7 m.
                runErr.push_back((r.total[i2] - r.total[i1]) - (tr.truePhysM[i2] - tr.truePhysM[i1]));
                EXPECT_NEAR(runErr.back(), 0.0, 13.0) << what << ": the run after the stand";
            }
        }
    }
    printStats("walk back, pause and stand, added (m)", added);
    printStats("walk back, the 210 m run, error (m)", runErr);
}

TEST(Tracker, ReadingsWithNoFixAfterAResumeCreditTheRunOnce)
{
    // On the line, paused 30 s, then resumed: 8 readings that place nothing
    // (HDOP 6, over maxHdop; or no fix), then good ones. The odometer's share
    // from the resume carries over those readings and is credited once, at
    // the first good one: the distance matches the distance run. Counted
    // twice, it would add tens of metres.
    std::vector<double> shortErr, longErr;
    for (int kind = 0; kind < 2; ++kind) {
        for (int stored = 1; stored >= 0; --stored) {
            for (uint32_t seed : kSeeds) {
                TraceGen::Track track;
                const Oval::TrackModel model = Replay::truthModel(track);
                Generator g(track, noisy(3.0f), seed);
                g.begin(0.0f, 1);
                g.runLaps(stored ? 1.5 : 5.5, runner());
                g.pause();
                g.stand(30.0);
                g.resume();
                if (kind == 0) {
                    g.poorHdop(true, 6.0f, 6.0f);
                } else {
                    g.dropout(true);
                }
                g.run(8.0 * 4.5, steady(4.5f));
                if (kind == 0) {
                    g.poorHdop(false);
                } else {
                    g.dropout(false);
                }
                g.run(300.0, runner(4.5f));
                g.run(kTailM, runner(4.5f));
                const Trace tr = g.finish();
                const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                                   stored ? &model : nullptr);
                const size_t p = commandSample(tr, TraceGen::CmdKind::Pause);
                const size_t q = commandSample(tr, TraceGen::CmdKind::Resume);
                ASSERT_NE(r.lineAt, SIZE_MAX);
                ASSERT_LT(r.lineAt, p);
                if (!stored) {
                    ASSERT_LT(r.lockedAt, p) << "seed " << seed;
                }
                size_t k = q;
                while (k + 1 < tr.samples.size() && tr.truePhysM[k] - tr.truePhysM[q] < 112.0) {
                    ++k;
                }
                char what[48];
                std::snprintf(what, sizeof what, "%s, %s, seed %u", kind == 0 ? "HDOP 6" : "no fix",
                              stored ? "stored" : "new", seed);
                size_t placeNothing = 0;
                for (size_t i = q; i < tr.samples.size(); ++i) {
                    placeNothing += (!tr.samples[i].fix || tr.samples[i].hdop > defaultCfg().maxHdop) ? 1 : 0;
                }
                EXPECT_EQ(placeNothing, 8u) << what;
                EXPECT_EQ(r.decreases, 0u) << what;
                // From the pause to 112 m run after the resume, and to the
                // end (about 380 m), against the truth: -9.8 to +12.9 m and
                // -8.1 to +16.5 m over the four seed sets (80 runs).
                shortErr.push_back((r.total[k] - r.total[p]) - (tr.truePhysM[k] - tr.truePhysM[p]));
                longErr.push_back((r.finalTotal - r.total[p]) - (tr.truePhysM.back() - tr.truePhysM[p]));
                EXPECT_NEAR(shortErr.back(), 0.0, 16.0) << what << ": the first 112 m after the resume";
                EXPECT_NEAR(longErr.back(), 0.0, 20.0) << what << ": to the end";
            }
        }
    }
    printStats("after a resume, to 112 m, error (m)", shortErr);
    printStats("after a resume, to the end, error (m)", longErr);
}

TEST(Tracker, ASecondPauseBeforeTheLineRestartsCreditsTheRunBetweenOnce)
{
    // On the line, paused 30 s, then resumed into 12 readings with no fix
    // while running 54 m (so the line cannot restart), the GPS distance
    // counting on through them, then paused again for 30 s and resumed into
    // 8 more such readings (36 m), then good ones. The odometer's share run
    // between the resume and the second pause is credited once, by that
    // pause, and the share after the second resume where the line restarts:
    // the distance matches the distance run. Lost, or counted again where
    // the line restarts, it would be 54 m out.
    std::vector<double> shortErr, longErr;
    for (int stored = 1; stored >= 0; --stored) {
        for (uint32_t seed : kSeeds) {
            TraceGen::Track track;
            const Oval::TrackModel model = Replay::truthModel(track);
            TraceGen::Noise nz = noisy(3.0f);
            nz.dropoutDistance = true;
            Generator g(track, nz, seed);
            g.begin(0.0f, 1);
            g.runLaps(stored ? 1.5 : 5.5, runner());
            g.pause();
            g.stand(30.0);
            g.resume();
            g.dropout(true);
            g.run(12.0 * 4.5, steady(4.5f));
            g.pause();
            g.stand(30.0);
            g.resume();
            g.run(8.0 * 4.5, steady(4.5f));
            g.dropout(false);
            g.run(300.0, runner(4.5f));
            g.run(kTailM, runner(4.5f));
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                               stored ? &model : nullptr);
            std::vector<size_t> pauses, resumes;
            for (const TraceGen::Command& c : tr.commands) {
                if (c.kind == TraceGen::CmdKind::Pause) {
                    pauses.push_back(c.beforeSample);
                } else if (c.kind == TraceGen::CmdKind::Resume) {
                    resumes.push_back(c.beforeSample);
                }
            }
            ASSERT_EQ(pauses.size(), 2u);
            ASSERT_EQ(resumes.size(), 2u);
            const size_t p = pauses[0], q = resumes[1];
            ASSERT_NE(r.lineAt, SIZE_MAX);
            ASSERT_LT(r.lineAt, p);
            if (!stored) {
                ASSERT_LT(r.lockedAt, p) << "seed " << seed;
            }
            size_t k = q;
            while (k + 1 < tr.samples.size() && tr.truePhysM[k] - tr.truePhysM[q] < 112.0) {
                ++k;
            }
            char what[32];
            std::snprintf(what, sizeof what, "%s, seed %u", stored ? "stored" : "new", seed);
            ASSERT_NEAR(tr.truePhysM[q] - tr.truePhysM[p], 54.0, 5.0) << what << ": the run between the pauses";
            EXPECT_EQ(r.decreases, 0u) << what;
            // From the first pause to 112 m after the second resume, and to
            // the end (about 490 m), against the truth: -18.4 to +0.5 m and
            // -18.1 to -1.0 m over the four seed sets (40 runs), the readings
            // at the two resumes setting where running starts again.
            shortErr.push_back((r.total[k] - r.total[p]) - (tr.truePhysM[k] - tr.truePhysM[p]));
            longErr.push_back((r.finalTotal - r.total[p]) - (tr.truePhysM.back() - tr.truePhysM[p]));
            EXPECT_NEAR(shortErr.back(), 0.0, 25.0) << what << ": to 112 m after the second resume";
            EXPECT_NEAR(longErr.back(), 0.0, 25.0) << what << ": to the end";
        }
    }
    printStats("two pauses, to 112 m, error (m)", shortErr);
    printStats("two pauses, to the end, error (m)", longErr);
}

TEST(Tracker, AResumeAfterStandingWithAFixCreditsTheRunAfterIt)
{
    // On the line, the runner stands 20 s with a fix, pauses, stands 30 s,
    // resumes and runs into 3 readings with no fix, then runs on. The GPS
    // distance does not move while they stand (no jitter or drift in it
    // here), so each reading with a fix dates the odometer's next step: the
    // step at the first fix after the resume began at the last reading in
    // the pause, and its share after the resume is the run since. Dated from
    // where the distance last moved, before the stand, most of that step
    // would be taken as run before the pause and the run after the resume
    // lost.
    std::vector<double> shortErr;
    for (int stored = 1; stored >= 0; --stored) {
        for (uint32_t seed : kSeeds) {
            TraceGen::Track track;
            const Oval::TrackModel model = Replay::truthModel(track);
            Generator g(track, noisy(2.0f, 0.0f, 0.0f), seed);
            g.begin(0.0f, 1);
            g.runLaps(stored ? 1.5 : 5.5, runner(4.5f));
            g.stand(20.0);
            g.pause();
            g.stand(30.0);
            g.resume();
            g.dropout(true);
            g.run(3.0 * 4.5, steady(4.5f));
            g.dropout(false);
            g.run(100.0, runner(4.5f));
            g.run(kTailM, runner(4.5f));
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                               stored ? &model : nullptr);
            char what[32];
            std::snprintf(what, sizeof what, "%s, seed %u", stored ? "stored" : "new", seed);
            const size_t p = commandSample(tr, TraceGen::CmdKind::Pause);
            const size_t q = commandSample(tr, TraceGen::CmdKind::Resume);
            ASSERT_NE(r.lineAt, SIZE_MAX) << what;
            ASSERT_LT(r.lineAt, p) << what;
            if (!stored) {
                ASSERT_LT(r.lockedAt, p) << what;
            }
            EXPECT_EQ(r.decreases, 0u) << what;
            const size_t k = q + 3u + 5u;
            ASSERT_LT(k, tr.samples.size()) << what;
            // From the pause to 5 readings after the first fix, against the
            // truth: -8.7 to +3.0 m over the four seed sets (40 runs), the
            // reading at the resume setting where running starts again.
            shortErr.push_back((r.total[k] - r.total[p]) - (tr.truePhysM[k] - tr.truePhysM[p]));
            std::printf("[ stand/resume] %s: %+.2f m to 5 readings after the first fix\n", what, shortErr.back());
            EXPECT_NEAR(shortErr.back(), 0.0, 12.0) << what;
        }
    }
    printStats("standing with a fix, pause and resume, error (m)", shortErr);
    // -3.8 to -1.9 m over the four seed sets; with the step dated from the
    // stand, -15.3 to -13.9 m.
    double sum = 0.0;
    for (double e : shortErr) {
        sum += e;
    }
    EXPECT_GT(sum / static_cast<double>(shortErr.size()), -7.0) << "mean error to 5 readings after the first fix";
}

TEST(Tracker, AResumeAfterASpellOffTheTrackCreditsOnlyItsOwnRun)
{
    // On the line, the runner goes 40 m off the track and walks back: paused
    // on the track and resumed 40 m off it, or paused and resumed while off
    // it. They step back onto lane 1 where they left it and run 200 m on,
    // then pause 20 s and resume into 2 readings with no fix, then run on.
    // The share of the walk back the odometer kept after the resume off the
    // track is not the run after the later resume: that resume credits what
    // was run after it, and the walk back adds nothing.
    std::vector<double> shortErr, longErr;
    for (int variant = 0; variant < 2; ++variant) {
        for (int stored = 1; stored >= 0; --stored) {
            for (uint32_t seed : kSeeds) {
                TraceGen::Track track;
                const Oval::TrackModel model = Replay::truthModel(track);
                Generator g(track, noisy(2.0f), seed);
                g.begin(0.0f, 1);
                g.runLaps(stored ? 1.5 : 5.5, runner());
                const double     tau0 = g.tauNow();
                const TraceGen::Pt out  = g.trackPointAt(tau0, 1, 40.0);
                const TraceGen::Pt back = g.trackPointAt(tau0, 1, 0.0);
                if (variant == 0) {
                    g.pause();
                    g.leaveToRoad();
                    g.road({out}, steady(2.0f));
                    g.resume();
                } else {
                    g.leaveToRoad();
                    g.road({out}, steady(2.0f));
                    g.pause();
                    g.stand(10.0);
                    g.resume();
                }
                g.road({back}, steady(2.0f));
                g.joinTrack(tau0, 1);
                g.run(200.0, runner(4.5f));
                g.pause();
                g.stand(20.0);
                g.resume();
                g.dropout(true);
                g.run(2.0 * 4.5, steady(4.5f));
                g.dropout(false);
                g.run(100.0, runner(4.5f));
                g.run(kTailM, runner(4.5f));
                const Trace tr = g.finish();
                const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                                   stored ? &model : nullptr);
                std::vector<size_t> pauses, resumes;
                for (const TraceGen::Command& c : tr.commands) {
                    if (c.kind == TraceGen::CmdKind::Pause) {
                        pauses.push_back(c.beforeSample);
                    } else if (c.kind == TraceGen::CmdKind::Resume) {
                        resumes.push_back(c.beforeSample);
                    }
                }
                char what[64];
                std::snprintf(what, sizeof what, "%s, %s, seed %u",
                              variant == 0 ? "resumed off the track" : "paused off the track",
                              stored ? "stored" : "new", seed);
                ASSERT_EQ(pauses.size(), 2u) << what;
                ASSERT_EQ(resumes.size(), 2u) << what;
                const size_t p = pauses[1], q = resumes[1];
                ASSERT_NE(r.lineAt, SIZE_MAX) << what;
                ASSERT_LT(r.lineAt, pauses[0]) << what;
                if (!stored) {
                    ASSERT_LT(r.lockedAt, pauses[0]) << what;
                }
                EXPECT_EQ(r.decreases, 0u) << what;
                // From the later pause to 5 readings after the first good
                // one, and to the end (about 150 m), against the truth: -12.7
                // to +5.1 m and -12.1 to +8.2 m over the four seed sets (80
                // runs). Carried through, the walk back (40 m, as far as the
                // cap since the resume allows) would add 10 to 28 m.
                const size_t k = q + 2u + 5u;
                ASSERT_LT(k, tr.samples.size()) << what;
                shortErr.push_back((r.total[k] - r.total[p]) - (tr.truePhysM[k] - tr.truePhysM[p]));
                longErr.push_back((r.finalTotal - r.total[p]) - (tr.truePhysM.back() - tr.truePhysM[p]));
                std::printf("[ off/resume] %s: %+.2f m to 5 readings on, %+.2f m to the end\n", what,
                            shortErr.back(), longErr.back());
                EXPECT_GT(shortErr.back(), -16.0) << what << ": to 5 readings after the later resume";
                EXPECT_LT(shortErr.back(), 8.0) << what << ": to 5 readings after the later resume";
                EXPECT_NEAR(longErr.back(), 0.0, 16.0) << what << ": to the end";
            }
        }
    }
    // -3.9 to -1.8 m over the four seed sets; carried through, +16.8 to
    // +18.0 m.
    double sum = 0.0;
    for (double e : shortErr) {
        sum += e;
    }
    EXPECT_LT(sum / static_cast<double>(shortErr.size()), 4.0) << "mean error to 5 readings after the later resume";
    printStats("a resume after a spell off, to 5 readings on, error (m)", shortErr);
    printStats("a resume after a spell off, to the end, error (m)", longErr);
}

TEST(Tracker, AJogBackBesideTheTrackCountsButTheDetourOffItDoesNot)
{
    // On the line, the runner leaves the track 30 m out, comes back to a
    // path 4 m outside lane 8 and jogs 70 m along it the way they came, then
    // steps onto lane 1 and runs on the way they were going. The 70 m back
    // beside the track is way moved along it, and counts, as the way run
    // after it does; the way out and back, off the track, does not. From
    // where the runner left to 250 m after stepping back on, against the
    // way run on the track and the 70 m back, over the four seed sets: Track
    // Run -2.4 to +13 m; Run, which counts the way out and back as well, +115
    // to +159 m.
    const Oval::Config cfg = defaultCfg();
    std::vector<double> trackErr, runErr;
    for (uint32_t seed : kSeeds) {
        TraceGen::Track track;
        const Oval::TrackModel model = Replay::truthModel(track);
        Generator g(track, noisy(2.0f), seed);
        g.begin(0.0f, 1);
        g.runLaps(1.6, runner());
        const double tau0  = g.tauNow();
        const double s0    = g.secondsSinceStart();
        const double pathM = 9.5 + 4.0; // from lane 1's line: lane 8's outer edge, then 4 m
        g.leaveToRoad();
        std::vector<TraceGen::Pt> route;
        route.push_back(g.trackPointAt(tau0, 1, 30.0));
        route.push_back(g.trackPointAt(g.tauAfter(tau0, 1, -5.0), 1, 30.0));
        for (double m = 10.0; m <= 70.0; m += 5.0) {
            route.push_back(g.trackPointAt(g.tauAfter(tau0, 1, -m), 1, pathM));
        }
        const double tau1 = g.tauAfter(tau0, 1, -70.0);
        route.push_back(g.trackPointAt(tau1, 1, 0.0));
        g.road(route, steady(3.0f));
        g.joinTrack(tau1, 1);
        g.run(250.0, runner(4.5f));
        const double s2 = g.secondsSinceStart();
        g.run(kTailM, runner(4.5f));
        const Trace tr = g.finish();
        const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), cfg, &model);
        ASSERT_NE(r.lineAt, SIZE_MAX);
        char what[16];
        std::snprintf(what, sizeof what, "seed %u", seed);
        EXPECT_EQ(r.decreases, 0u) << what;
        // The truth counts the way run on the track after stepping back on;
        // the jog back beside it is 70 m more.
        const size_t i0 = sampleAtS(tr, s0), i2 = sampleAtS(tr, s2);
        const StretchErrors e = stretchErrors(r, i0, i2, tr.truePhysM[i2] - tr.truePhysM[i0] + 70.0);
        trackErr.push_back(e.track);
        runErr.push_back(e.run);
        std::printf("[ detour   ] %s: Track Run %+.2f m, Run %+.2f m\n", what, e.track, e.run);
        EXPECT_NEAR(e.track, 0.0, kGapTolM) << what;
    }
    printStats("jog back beside the track, Track Run error (m)", trackErr);
    printStats("jog back beside the track, Run error (m)", runErr);
}

TEST(Tracker, AGpsDropoutJustAfterTurningRoundIsJudgedByTheOdometer)
{
    // On the line, the runner turns round and runs back the way they came:
    // 9 m, then 20 s with no fix (90 m, over maxCrossGapMs), then 270 m. The
    // steps back before the dropout say which way the runner is going, so
    // the reading after it is placed that way round, as far as the odometer
    // says, and the way back is credited. From the turn to 20 readings after
    // the gap, against the metres moved, over the four seed sets: Track Run
    // -6.8 to +6.5 m, Run -9.0 to +8.0 m.
    std::vector<double> trackErr, runErr;
    for (int stored = 1; stored >= 0; --stored) {
        for (uint32_t seed : kSeeds) {
            TraceGen::Track track;
            track.headingDeg = 23.0f * static_cast<float>(seed);
            const Oval::TrackModel model = Replay::truthModel(track);
            Generator g(track, noisy(3.0f), seed);
            g.begin(0.1f, 2);
            g.runLaps(stored ? 2.0 : 5.0, steady(4.5f));
            const double sTurn = g.secondsSinceStart();
            g.shuttle(2.0, 1000.0f, 4.5f, true);
            g.dropout(true);
            g.shuttle(20.0, 1000.0f, 4.5f, true);
            g.dropout(false);
            const double sBack = g.secondsSinceStart();
            g.shuttle(60.0, 1000.0f, 4.5f, true);
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                               stored ? &model : nullptr);
            char what[32];
            std::snprintf(what, sizeof what, "%s, seed %u", stored ? "stored" : "new", seed);
            const size_t turnAt = sampleAtS(tr, sTurn);
            ASSERT_NE(r.lineAt, SIZE_MAX) << what;
            ASSERT_LT(r.lineAt, turnAt) << what;
            EXPECT_EQ(r.decreases, 0u) << what;
            const double backM = tr.movedM - (tr.truePhysM.back() - tr.truePhysM[tr.startIndex]);
            ASSERT_NEAR(backM, 369.0, 5.0) << what;
            const size_t iEnd = sampleAtS(tr, sBack) + kTurnSettle;
            const StretchErrors e = stretchErrors(r, turnAt, iEnd, movedAt(tr, turnAt, iEnd, 4.5));
            trackErr.push_back(e.track);
            runErr.push_back(e.run);
            std::printf("[ turn+gap ] %s: Track Run %+.2f m, Run %+.2f m\n", what, e.track, e.run);
            EXPECT_LE(std::fabs(e.track), std::fabs(e.run) + kGapTolM) << what << ": worse than Run";
        }
    }
    printStats("turned round then a dropout, Track Run error (m)", trackErr);
    printStats("turned round then a dropout, Run error (m)", runErr);
}

TEST(Tracker, ATurnFoundAcrossAShortGapIsCreditedOnce)
{
    // As above on a stored track, with 11 to 14 s with no fix (50 to 63 m):
    // just over maxCrossGapMs, so the reading after the gap is placed by the
    // odometer, the way the runner was last going, and the way back is
    // credited once, as after a 20 s gap. From the turn to 20 readings after
    // the gap, against the metres moved, over the four seed sets: on clean
    // GPS Track Run -0.3 to +0.2 m, Run -13 to -0.8 m; at 3 m noise Track Run
    // -9.1 to +5.5 m, Run -8.5 to +20 m.
    const double gapsS[] = {11.0, 12.0, 13.0, 14.0, 20.0};
    std::vector<double> trackErr, runErr;
    for (int noise = 0; noise < 2; ++noise) {
        for (double gapS : gapsS) {
            for (uint32_t seed : kSeeds) {
                TraceGen::Track track;
                track.headingDeg = 23.0f * static_cast<float>(seed);
                const Oval::TrackModel model = Replay::truthModel(track);
                Generator g(track, noise ? noisy(3.0f) : clean(), seed);
                g.begin(0.1f, 2);
                g.runLaps(2.0, steady(4.5f));
                const double sTurn = g.secondsSinceStart();
                g.shuttle(2.0, 1000.0f, 4.5f, true);
                g.dropout(true);
                g.shuttle(gapS, 1000.0f, 4.5f, true);
                g.dropout(false);
                const double sBack = g.secondsSinceStart();
                g.shuttle(60.0, 1000.0f, 4.5f, true);
                const Trace tr = g.finish();
                const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &model);
                char what[48];
                std::snprintf(what, sizeof what, "%s, %.0f s gap, seed %u", noise ? "3 m noise" : "clean", gapS,
                              seed);
                const size_t turnAt = sampleAtS(tr, sTurn);
                ASSERT_NE(r.lineAt, SIZE_MAX) << what;
                ASSERT_LT(r.lineAt, turnAt) << what;
                EXPECT_EQ(r.decreases, 0u) << what;
                const double backM = tr.movedM - (tr.truePhysM.back() - tr.truePhysM[tr.startIndex]);
                ASSERT_NEAR(backM, 4.5 * (62.0 + gapS), 5.0) << what;
                const size_t iEnd = sampleAtS(tr, sBack) + kTurnSettle;
                const StretchErrors e = stretchErrors(r, turnAt, iEnd, movedAt(tr, turnAt, iEnd, 4.5));
                trackErr.push_back(e.track);
                runErr.push_back(e.run);
                std::printf("[ gap turn ] %s: Track Run %+.2f m, Run %+.2f m\n", what, e.track, e.run);
                EXPECT_LE(std::fabs(e.track), std::fabs(e.run) + kGapTolM) << what << ": worse than Run";
            }
        }
    }
    printStats("turned round then a gap, Track Run error (m)", trackErr);
    printStats("turned round then a gap, Run error (m)", runErr);
}

TEST(Tracker, ALongGpsDropoutRunningOnIsNotTurningRound)
{
    // On the line, the runner runs on through 215 to 265 m with no fix, the
    // GPS distance staying put and adding the chord at the next fix. The
    // chord fits the reading after the gap taken the short way back as well
    // as running on; the reading is placed the way the runner was last
    // going, so across the gap the distance moves by the way run, capped at
    // maxSpeedMps over the gap. From the reading before the gap to 10 after
    // it, over the four seed sets: Track Run -2.6 to +11.6 m, Run (the chord)
    // -179 to -128 m. The run on after that is credited within 5 m.
    const double gaps[] = {215.0, 240.0, 265.0};
    std::vector<double> trackErr, runErr, after;
    for (int stored = 1; stored >= 0; --stored) {
        for (int noise = 0; noise < 2; ++noise) {
            for (double gapM : gaps) {
                for (uint32_t seed : kSeeds) {
                    TraceGen::Track track;
                    track.headingDeg = 23.0f * static_cast<float>(seed);
                    const Oval::TrackModel model = Replay::truthModel(track);
                    TraceGen::Noise nz = noise ? noisy(3.0f) : clean();
                    nz.dropoutDistance = false;
                    Generator g(track, nz, seed);
                    g.begin(0.1f, 1);
                    g.runLaps(stored ? 2.0 : 5.0, steady(4.5f));
                    const double s0 = g.secondsSinceStart();
                    g.dropout(true);
                    g.run(gapM, steady(4.5f));
                    g.dropout(false);
                    const double s1 = g.secondsSinceStart();
                    g.run(400.0, steady(4.5f));
                    const Trace tr = g.finish();
                    const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                                       stored ? &model : nullptr);
                    char what[64];
                    std::snprintf(what, sizeof what, "%s, %s, %.0f m gap, seed %u", stored ? "stored" : "new",
                                  noise ? "3 m noise" : "clean", gapM, seed);
                    const size_t i0 = sampleAtS(tr, s0), i1 = sampleAtS(tr, s1), end = tr.samples.size() - 1;
                    ASSERT_NE(r.lineAt, SIZE_MAX) << what;
                    ASSERT_LT(r.lineAt, i0) << what;
                    if (!stored) {
                        ASSERT_LT(r.lockedAt, i0) << what;
                    }
                    EXPECT_EQ(r.decreases, 0u) << what;
                    const size_t iEnd = i1 + kGapSettle;
                    const StretchErrors e = stretchErrors(r, i0, iEnd, tr.truePhysM[iEnd] - tr.truePhysM[i0]);
                    trackErr.push_back(e.track);
                    runErr.push_back(e.run);
                    std::printf("[ dropout  ] %s: Track Run %+.2f m, Run %+.2f m\n", what, e.track, e.run);
                    EXPECT_LE(std::fabs(e.track), std::fabs(e.run) + kGapTolM) << what << ": worse than Run";
                    if (!noise) {
                        // The way round the gap, not the nearer way back:
                        // the shorter arc loses 80 m or more. +4.3 to
                        // +4.8 m over the four seed sets.
                        EXPECT_NEAR(e.track, 0.0, kGapTolM) << what;
                    }
                    // The run on after the stretch.
                    after.push_back(stretchErrors(r, iEnd, end, tr.truePhysM[end] - tr.truePhysM[iEnd]).track);
                    EXPECT_NEAR(after.back(), 0.0, kAfterGapTolM) << what << ": the run on after the gap";
                }
            }
        }
    }
    printStats("a long dropout running on, Track Run error (m)", trackErr);
    printStats("a long dropout running on, Run error (m)", runErr);
    printStats("a long dropout running on, the run on after it, error (m)", after);
}

TEST(Tracker, StandingThroughAPoorSpellIsNotTurningRound)
{
    // On a stored track, the runner stands 15 to 50 s through a spell of HDOP
    // 4.5 to 6 (no reading good), then 20 s more at HDOP 3 to 3.9 (good, but
    // noisy), then runs on 400 m. The first good reading can be 10 m or more
    // behind where the runner stopped: across the poor spell the step is
    // capped at the odometer's distance, and the good readings after it each
    // count the little they move. From the stand to 10 readings into the
    // run, over the four seed sets: Run +18 to +61 m (the jitter of the poor
    // readings); Track Run -3.5 to +5.3 m. The run on after that is credited
    // within 5.1 m.
    std::vector<double> trackErr, runErr, after;
    for (double standS : {15.0, 30.0, 50.0}) {
        for (uint32_t seed = 1; seed <= 20; ++seed) {
            TraceGen::Track track;
            const Oval::TrackModel model = Replay::truthModel(track);
            Generator g(track, noisy(3.0f, 0.1f, 0.4f), seed);
            g.begin(0.1f, 1);
            g.runLaps(2.0, steady(4.5f));
            g.stand(5.0);
            const double s0 = g.secondsSinceStart();
            g.poorHdop(true, 4.5f, 6.0f);
            g.stand(standS);
            g.poorHdop(true, 3.0f, 3.9f);
            g.stand(20.0);
            g.poorHdop(false);
            const double s1 = g.secondsSinceStart();
            g.run(400.0, steady(4.5f));
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &model);
            char what[48];
            std::snprintf(what, sizeof what, "stood %.0f s, seed %u", standS, seed);
            const size_t i0 = sampleAtS(tr, s0), end = tr.samples.size() - 1;
            EXPECT_EQ(r.decreases, 0u) << what;
            const size_t iEnd = sampleAtS(tr, s1) + kGapSettle;
            const StretchErrors e = stretchErrors(r, i0, iEnd, tr.truePhysM[iEnd] - tr.truePhysM[i0]);
            trackErr.push_back(e.track);
            runErr.push_back(e.run);
            after.push_back(stretchErrors(r, iEnd, end, tr.truePhysM[end] - tr.truePhysM[iEnd]).track);
            std::printf("[ stand    ] %s: Track Run %+.2f m, Run %+.2f m\n", what, e.track, e.run);
            EXPECT_LE(std::fabs(e.track), std::fabs(e.run) + kGapTolM) << what << ": worse than Run";
            EXPECT_NEAR(after.back(), 0.0, kAfterGapTolM) << what << ": the run on after the spell";
        }
    }
    printStats("standing through a poor spell, Track Run error (m)", trackErr);
    printStats("standing through a poor spell, Run error (m)", runErr);
    printStats("standing through a poor spell, the run on after it, error (m)", after);
}

TEST(Tracker, ADropoutAsTheRunnerSetsOffIsNotTurningRound)
{
    // As ALongGpsDropoutRunningOnIsNotTurningRound, with the runner slow or
    // still just before the gap: after standing 25 s, after a pause, a
    // resume and 3 s standing, or after jogging at 2.8 m/s; then 215 to
    // 265 m with no fix at 4.5 m/s (5.5 m/s after the jog). The reading
    // after the gap is placed the way the runner was last going (or, had
    // they not moved yet, whichever way fits the odometer best), and the way
    // run is credited. From the reading before the gap to 10 after it, over
    // the four seed sets: Track Run -9.1 to +11.3 m, Run (the chord) -181 to
    // -54 m. The run on after that is credited within 7.7 m.
    const double gaps[] = {215.0, 240.0, 265.0};
    const char*  kinds[] = {"standing", "paused", "jogging"};
    std::vector<double> trackErr, runErr, after;
    for (int stored = 1; stored >= 0; --stored) {
        for (int kind = 0; kind < 3; ++kind) {
            for (int noise = 0; noise < 2; ++noise) {
                for (double gapM : gaps) {
                    for (uint32_t seed : kSeeds) {
                        TraceGen::Track track;
                        track.headingDeg = 23.0f * static_cast<float>(seed);
                        const Oval::TrackModel model = Replay::truthModel(track);
                        TraceGen::Noise nz = noise ? noisy(3.0f) : clean();
                        nz.dropoutDistance = false;
                        Generator g(track, nz, seed);
                        g.begin(0.1f, 1);
                        g.runLaps(stored ? 2.0 : 5.0, steady(4.5f));
                        const double s0 = g.secondsSinceStart();
                        if (kind == 0) {
                            g.stand(25.0);
                        } else if (kind == 1) {
                            g.pause();
                            g.stand(30.0);
                            g.resume();
                            g.stand(3.0);
                        } else {
                            g.run(120.0, steady(2.8f));
                        }
                        const double sGap = g.secondsSinceStart();
                        g.dropout(true);
                        g.run(gapM, steady(kind == 2 ? 5.5f : 4.5f));
                        g.dropout(false);
                        const double s1 = g.secondsSinceStart();
                        g.run(600.0, steady(4.5f));
                        const Trace tr = g.finish();
                        const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                                           stored ? &model : nullptr);
                        char what[80];
                        std::snprintf(what, sizeof what, "%s, %s, %s, %.0f m gap, seed %u", stored ? "stored" : "new",
                                      kinds[kind], noise ? "3 m noise" : "clean", gapM, seed);
                        const size_t i0 = sampleAtS(tr, s0), i1 = sampleAtS(tr, s1), end = tr.samples.size() - 1;
                        ASSERT_NE(r.lineAt, SIZE_MAX) << what;
                        ASSERT_LT(r.lineAt, i0) << what;
                        if (!stored) {
                            ASSERT_LT(r.lockedAt, i0) << what;
                        }
                        EXPECT_EQ(r.decreases, 0u) << what;
                        const size_t iGap = sampleAtS(tr, sGap), iEnd = i1 + kGapSettle;
                        const StretchErrors e =
                            stretchErrors(r, iGap, iEnd, tr.truePhysM[iEnd] - tr.truePhysM[iGap]);
                        trackErr.push_back(e.track);
                        runErr.push_back(e.run);
                        std::printf("[ set off  ] %s: Track Run %+.2f m, Run %+.2f m\n", what, e.track, e.run);
                        EXPECT_LE(std::fabs(e.track), std::fabs(e.run) + kGapTolM)
                            << what << ": worse than Run";
                        after.push_back(
                            stretchErrors(r, iEnd, end, tr.truePhysM[end] - tr.truePhysM[iEnd]).track);
                        EXPECT_NEAR(after.back(), 0.0, kAfterGapTolM) << what << ": the run on after the gap";
                    }
                }
            }
        }
    }
    printStats("a dropout as the runner sets off, Track Run error (m)", trackErr);
    printStats("a dropout as the runner sets off, Run error (m)", runErr);
    printStats("a dropout as the runner sets off, the run on after it, error (m)", after);
}

TEST(Tracker, ARepEndingInAPoorSpellIsCreditedAtAPauseOrTheEnd)
{
    // On a stored track, the runner runs 270 m through a spell of HDOP 4.5 to
    // 6 (no reading good) and stands 9 s in it; then either pauses, rests
    // 30 s, the spell ends, and they resume and run on 400 m, or the run ends
    // there (the service pauses the track source at the stop of a running
    // run). No reading places the runner after the spell's start, so the gap
    // still open at the pause is credited by the odometer over it, as Run
    // counts it. From the spell's start to 10 readings after the resume (or
    // to the end), over the four seed sets: Run +35 to +80 m; Track Run +37
    // to +76 m, at most 9 m worse than Run.
    const char*         endings[] = {"pause", "end"};
    std::vector<double> trackErr, runErr;
    for (int ending = 0; ending < 2; ++ending) {
        for (uint32_t seed = 1; seed <= 10; ++seed) {
            TraceGen::Track track;
            const Oval::TrackModel model = Replay::truthModel(track);
            Generator g(track, noisy(3.0f), seed);
            g.begin(0.1f, 1);
            g.runLaps(2.0 + 0.05 * static_cast<double>(seed % 10), steady(4.5f));
            const double s0 = g.secondsSinceStart();
            g.poorHdop(true, 4.5f, 6.0f);
            g.run(270.0, steady(4.5f));
            g.stand(9.0);
            double sBack = 0.0;
            if (ending == 0) {
                g.pause();
                g.stand(30.0);
                g.poorHdop(false);
                g.stand(3.0);
                g.resume();
                sBack = g.secondsSinceStart();
                g.run(400.0, steady(4.5f));
            } else {
                g.pause(); // the stop
            }
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &model);
            char what[32];
            std::snprintf(what, sizeof what, "%s, seed %u", endings[ending], seed);
            const size_t i0   = sampleAtS(tr, s0);
            const size_t iEnd = ending == 0 ? sampleAtS(tr, sBack) + kGapSettle : tr.samples.size() - 1;
            EXPECT_EQ(r.decreases, 0u) << what;
            StretchErrors e = stretchErrors(r, i0, iEnd, tr.truePhysM[iEnd] - tr.truePhysM[i0]);
            if (ending == 1) {
                // The stop's credit comes after the last reading.
                e.track = (r.finalTotal - r.total[i0]) - (tr.truePhysM[iEnd] - tr.truePhysM[i0]);
            }
            trackErr.push_back(e.track);
            runErr.push_back(e.run);
            std::printf("[ rep end  ] %s: Track Run %+.2f m, Run %+.2f m\n", what, e.track, e.run);
            EXPECT_LE(std::fabs(e.track), std::fabs(e.run) + kGapTolM) << what << ": worse than Run";
        }
    }
    printStats("a rep ending in a poor spell, Track Run error (m)", trackErr);
    printStats("a rep ending in a poor spell, Run error (m)", runErr);
}

TEST(Tracker, ASpellRunningIntoADropoutOrALongRestInOneIsNoWorseThanRun)
{
    // On a stored track, the runner runs 30 or 150 s through a spell of HDOP
    // 4.5 to 6 that runs straight into 15 s with no fix, or stands 60 or
    // 300 s through such a spell; then runs on 400 m. Either is one gap in
    // good readings. Over the dropout the odometer adds the chord, short of
    // the way run, and the reading after the gap is placed next to where it
    // puts the runner. Standing, the odometer counts the jitter of the poor
    // readings, and the line credits no more than it: over 300 s that is
    // more than a lap, and the reading after the gap is placed a lap on, as
    // Run counts it. From the spell's start to 10 readings after it ends,
    // over the four seed sets: Run 0 to +866 m; Track Run -11 to +802 m, at
    // most 5.2 m worse than Run. The run on after that is credited within
    // 10 m.
    std::vector<double> trackErr, runErr, after;
    for (int kind = 0; kind < 2; ++kind) {
        for (double spellS : {30.0, 150.0}) {
            for (uint32_t seed = 1; seed <= 10; ++seed) {
                TraceGen::Track track;
                const Oval::TrackModel model = Replay::truthModel(track);
                Generator g(track, noisy(3.0f), seed);
                g.begin(0.1f, 1);
                g.runLaps(2.0 + 0.05 * static_cast<double>(seed % 10), steady(4.5f));
                if (kind == 1) {
                    g.stand(5.0);
                }
                const double s0 = g.secondsSinceStart();
                g.poorHdop(true, 4.5f, 6.0f);
                if (kind == 0) {
                    g.run(4.5 * spellS, steady(4.5f));
                    g.poorHdop(false);
                    g.dropout(true);
                    g.run(4.5 * 15.0, steady(4.5f));
                    g.dropout(false);
                } else {
                    g.stand(2.0 * spellS);
                    g.poorHdop(false);
                }
                const double s1 = g.secondsSinceStart();
                g.run(400.0, steady(4.5f));
                const Trace tr = g.finish();
                const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &model);
                char what[64];
                std::snprintf(what, sizeof what, "%s %.0f s, seed %u", kind ? "rest in a spell" : "spell then dropout",
                              kind ? 2.0 * spellS : spellS, seed);
                const size_t i0 = sampleAtS(tr, s0), iEnd = sampleAtS(tr, s1) + kGapSettle;
                const size_t end = tr.samples.size() - 1;
                EXPECT_EQ(r.decreases, 0u) << what;
                const StretchErrors e = stretchErrors(r, i0, iEnd, tr.truePhysM[iEnd] - tr.truePhysM[i0]);
                trackErr.push_back(e.track);
                runErr.push_back(e.run);
                std::printf("[ spell+   ] %s: Track Run %+.2f m, Run %+.2f m\n", what, e.track, e.run);
                EXPECT_LE(std::fabs(e.track), std::fabs(e.run) + kGapTolM) << what << ": worse than Run";
                after.push_back(stretchErrors(r, iEnd, end, tr.truePhysM[end] - tr.truePhysM[iEnd]).track);
                EXPECT_NEAR(after.back(), 0.0, kAfterGapTolM) << what << ": the run on after it";
            }
        }
    }
    printStats("a spell into a dropout or a rest in one, Track Run error (m)", trackErr);
    printStats("a spell into a dropout or a rest in one, Run error (m)", runErr);
    printStats("a spell into a dropout or a rest in one, the run on after it, error (m)", after);
}

TEST(Tracker, ARestInAPoorSpellReplayedFromGoodReadingsIsHeldToTheGpsDistance)
{
    // The Session replays a run from its ring, which holds good readings
    // only, with the GPS distance as it came; the readings left out are
    // given to the Tracker with gapReadings(). Here, on a stored track, the
    // runner stands 90 s at HDOP 4.5 to 6 and runs on 400 m, replayed so.
    // The GPS distance over the rest sums the poor readings' jitter to more
    // than half a lap; held to it, as live, the rest counts as Run counts
    // it. From the rest's start to 10 readings after it, over the four seed
    // sets: Run +212 to +278 m, Track Run within 3 m of it.
    std::vector<double> trackErr, runErr;
    for (uint32_t seed = 1; seed <= 10; ++seed) {
        TraceGen::Track track;
        const Oval::TrackModel model = Replay::truthModel(track);
        Generator g(track, noisy(3.0f), seed);
        g.begin(0.1f, 1);
        g.runLaps(2.0 + 0.05 * static_cast<double>(seed % 10), steady(4.5f));
        g.stand(5.0);
        const double s0 = g.secondsSinceStart();
        g.poorHdop(true, 4.5f, 6.0f);
        g.stand(90.0);
        g.poorHdop(false);
        const double s1 = g.secondsSinceStart();
        g.run(400.0, steady(4.5f));
        const Trace tr = g.finish();
        const Oval::Config cfg = defaultCfg();
        Oval::Tracker    t(cfg);
        Oval::Odometer   odo;
        Oval::PauseLog   pauses;
        Oval::LocalFrame frame;
        std::vector<double> total, odoAt;
        bool poor = false, noFix = false;
        for (size_t i = 0; i < tr.samples.size(); ++i) {
            if (i == tr.startIndex) {
                t.start(tr.startMs, tr.startLane, LaneTable::outdoor(), &model);
            }
            const Oval::Sample& s = tr.samples[i];
            const bool good = s.fix && std::isfinite(s.lat) && std::isfinite(s.lon) && !(s.hdop > cfg.maxHdop);
            if (good && !frame.hasOrigin()) {
                frame.setOrigin(s.lat, s.lon);
            }
            odo.add(s, good, good ? frame.toLocal(s.lat, s.lon) : Oval::Vec2(), pauses, false, cfg.maxSpeedMps);
            if (i >= tr.startIndex) {
                if (good) {
                    t.gapReadings(poor, noFix);
                    poor = noFix = false;
                    t.update(s, static_cast<float>(odo.metres()));
                } else {
                    (s.fix ? poor : noFix) = true;
                }
            }
            total.push_back(t.distanceM());
            odoAt.push_back(odo.metres());
        }
        const size_t i0 = sampleAtS(tr, s0), iEnd = sampleAtS(tr, s1) + kGapSettle;
        const double trueM = tr.truePhysM[iEnd] - tr.truePhysM[i0];
        const double eTrack = total[iEnd] - total[i0] - trueM;
        const double eRun   = odoAt[iEnd] - odoAt[i0] - trueM;
        trackErr.push_back(eTrack);
        runErr.push_back(eRun);
        char what[16];
        std::snprintf(what, sizeof what, "seed %u", seed);
        std::printf("[ replayed ] %s: Track Run %+.2f m, Run %+.2f m\n", what, eTrack, eRun);
        EXPECT_LE(std::fabs(eTrack), std::fabs(eRun) + kGapTolM) << what << ": worse than Run";
    }
    printStats("a poor rest replayed from good readings, Track Run error (m)", trackErr);
    printStats("a poor rest replayed from good readings, Run error (m)", runErr);
}

TEST(Tracker, AResumeOffTheTrackRunsOnFromWhereTheRunnerStepsBackOn)
{
    // Paused on the line, the runner walks 30 m into the infield, resumes
    // there, walks back onto the track 30 to 100 m behind where they paused
    // and runs 300 m. Resumed before coming back, the line runs on from
    // where they step back on, as at a resume on the track: the 300 m is
    // credited, though it starts behind the furthest point reached. (With no
    // pause, the way back along the track is run, and counted:
    // AJogBackBesideTheTrackCountsButTheDetourOffItDoesNot.)
    const double behinds[] = {30.0, 60.0, 100.0};
    std::vector<double> err;
    for (int resumeOff = 1; resumeOff >= 0; --resumeOff) {
        for (double behindM : behinds) {
            for (uint32_t seed : kSeeds) {
                TraceGen::Track track;
                const Oval::TrackModel model = Replay::truthModel(track);
                Generator g(track, noisy(2.0f), seed);
                g.begin(0.0f, 1);
                g.runLaps(1.6, steady(4.5f));
                const double tauB = g.tauAfter(g.tauNow(), 1, -behindM);
                g.pause();
                g.leaveToRoad();
                g.road({g.trackPointAt(tauB, 1, -30.0)}, steady(1.5f));
                if (resumeOff) {
                    g.resume();
                }
                g.road({g.trackPointAt(tauB, 1, 0.0)}, steady(1.5f));
                g.joinTrack(tauB, 1);
                if (!resumeOff) {
                    g.resume();
                }
                const double s1 = g.secondsSinceStart();
                g.run(300.0, steady(4.5f));
                const double s2 = g.secondsSinceStart();
                g.run(kTailM, steady(4.5f));
                const Trace tr = g.finish();
                const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &model);
                char what[64];
                std::snprintf(what, sizeof what, "resumed %s, %.0f m behind, seed %u",
                              resumeOff ? "off the track" : "on the track", behindM, seed);
                ASSERT_NE(r.lineAt, SIZE_MAX) << what;
                ASSERT_LT(r.lineAt, commandSample(tr, TraceGen::CmdKind::Pause)) << what;
                EXPECT_EQ(r.decreases, 0u) << what;
                const size_t i1 = sampleAtS(tr, s1), i2 = sampleAtS(tr, s2);
                err.push_back((r.total[i2] - r.total[i1]) - (tr.truePhysM[i2] - tr.truePhysM[i1]));
                std::printf("[ off pause] %s: the run on credited %+.2f m from the way run\n", what, err.back());
                // Resumed off the track, -5.1 to +10.8 m; on the track,
                // -5.7 to +7.9 m, over the four seed sets (120 runs). Held
                // at the furthest point reached, the run on would be short
                // by the way behind it.
                EXPECT_NEAR(err.back(), 0.0, 15.0) << what;
            }
        }
    }
    printStats("resumed off the track, stepped back on behind, the run on error (m)", err);
}

TEST(Tracker, RejectsInvalidLanesAndIdlesBeforeStart)
{
    Tracker t;
    EXPECT_FALSE(t.start(1000, 0, LaneTable::outdoor()));
    EXPECT_FALSE(t.start(1000, 9, LaneTable::outdoor()));
    EXPECT_FALSE(t.isRunning());
    Oval::Sample s;
    s.tMs = 2000;
    s.fix = true;
    s.lat = 55.95;
    s.lon = -3.19;
    EXPECT_EQ(t.update(s, 25.0f).count, 0);
    EXPECT_EQ(t.distanceM(), 0.0f);
    EXPECT_TRUE(t.start(1000, 3, LaneTable::outdoor()));
    EXPECT_EQ(t.mode(), Mode::Calibrating);
    EXPECT_FALSE(t.onLine());
    EXPECT_FALSE(t.setLane(9));
    EXPECT_TRUE(t.setLane(2));
    EXPECT_EQ(t.lane(), 2);
}

// ---------------------------------------------------------------------------
// Oval::Odometer: the GPS distance the tracker is given
// ---------------------------------------------------------------------------

namespace {

// Readings a second apart, with the kernel's GPS distance; the position is
// not used while the distance is there.
struct OdoFeed {
    Oval::Odometer odo;
    Oval::PauseLog pauses;
    Oval::Sample   s;
    float          distM = 0.0f;

    OdoFeed()
    {
        s.tMs  = 1000000u;
        s.lat  = 52.0;
        s.lon  = 0.0;
        s.hdop = 1.0f;
    }

    // A second on, the distance moved by stepM: a reading with a fix or not.
    void reading(float stepM, bool fix = true)
    {
        s.tMs += 1000u;
        distM += stepM;
        s.fix      = fix;
        s.gpsDistM = distM;
        odo.add(s, fix, Oval::Vec2(), pauses, pauses.isPaused(), Oval::Config().maxSpeedMps);
    }
};

} // namespace

TEST(Odometer, AReadingThatOnlyStartsTheDistanceKeepsThePositionStep)
{
    // Two good fixes 10 m apart, with no kernel distance at the first: the
    // step between them is the positions'. Readings between them that are
    // not good, the first bringing the kernel distance's first value (500 m;
    // a second one with it still at 500 m, or moved on 3 m) count nothing
    // themselves, so the step from the first fix still counts at the second,
    // whether that one has the kernel's distance (still where it was, or
    // moved on) or not: the positions span the whole step, the distance
    // only its end.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    struct Case {
        int   between;  // readings between that are not good
        float atSecond; // the kernel's distance at the second fix
    };
    const Case cases[] = {{1, nan}, {1, 500.0f}, {1, 504.0f}, {2, 500.0f}, {2, 503.0f}, {2, 505.0f}};
    for (const Case& c : cases) {
        const float atSecond = c.atSecond;
        Oval::Odometer odo;
        Oval::PauseLog pauses;
        const float    maxMps = Oval::Config().maxSpeedMps;
        Oval::Sample   s;
        s.tMs      = 1000000u;
        s.fix      = true;
        s.hdop     = 1.0f;
        s.gpsDistM = nan;
        odo.add(s, true, Oval::Vec2{0.0f, 0.0f}, pauses, false, maxMps);
        for (int k = 0; k < c.between; ++k) {
            s.tMs += 1000u;
            s.fix      = false;
            s.gpsDistM = k == 0 ? 500.0f : (atSecond == 503.0f ? 503.0f : 500.0f); // first seen, then on or not
            odo.add(s, false, Oval::Vec2(), pauses, false, maxMps);
        }
        s.tMs += 1000u;
        s.fix      = true;
        s.gpsDistM = atSecond;
        odo.add(s, true, Oval::Vec2{10.0f, 0.0f}, pauses, false, maxMps);
        EXPECT_NEAR(odo.metres(), 10.0, 0.01) << c.between << " between, kernel distance at the second fix "
                                              << atSecond;
        // After that the kernel's distance counts, from where it was.
        s.tMs += 1000u;
        s.gpsDistM = (std::isfinite(atSecond) ? atSecond : 500.0f) + 5.0f;
        odo.add(s, true, Oval::Vec2{15.0f, 0.0f}, pauses, false, maxMps);
        if (std::isfinite(atSecond)) {
            EXPECT_NEAR(odo.metres(), 15.0, 0.01) << c.between << " between, kernel distance at the second fix "
                                                  << atSecond;
        }
    }
}

TEST(Odometer, AFixWithNoMoveDatesTheNextStep)
{
    // The runner runs, stands 20 s with a fix (the distance does not move),
    // pauses half a second after the last reading and walks 14 m while
    // paused. The step that ends in the pause began at the reading before
    // it, so half of it (0.7 m) counts. Dated from the run before the stand,
    // 20.5 s of its 21 s would be before the pause (1.37 m).
    OdoFeed f;
    for (int i = 0; i < 10; ++i) {
        f.reading(4.0f);
    }
    for (int i = 0; i < 20; ++i) {
        f.reading(0.0f);
    }
    const double before = f.odo.metres();
    f.pauses.pause(f.s.tMs + 500u);
    for (int i = 0; i < 10; ++i) {
        f.reading(1.4f);
    }
    for (int i = 0; i < 5; ++i) {
        f.reading(0.0f);
    }
    f.pauses.resume(f.s.tMs + 500u);
    const double walked = f.odo.metres() - before;
    EXPECT_NEAR(walked, 0.7, 0.05);
    EXPECT_LT(walked, 1.0);
}

TEST(Odometer, AResumeAfterAStandingPauseCountsTheRunAfterIt)
{
    // The runner pauses at a reading and stands 60 s, the distance not
    // moving, then resumes half a second before the next reading and runs
    // 22 m (2 m in that half second). The step across the resume began at
    // the reading before it and counts its half after the resume (1 m): 21 m
    // in all. Dated from the run before the pause, almost none of it would
    // count.
    OdoFeed f;
    for (int i = 0; i < 10; ++i) {
        f.reading(4.0f);
    }
    f.pauses.pause(f.s.tMs);
    for (int i = 0; i < 60; ++i) {
        f.reading(0.0f);
    }
    f.pauses.resume(f.s.tMs + 500u);
    const double before = f.odo.metres();
    f.reading(2.0f);
    for (int i = 0; i < 5; ++i) {
        f.reading(4.0f);
    }
    EXPECT_NEAR(f.odo.metres() - before, 21.0, 0.05);
}

TEST(Odometer, ReadingsWithNoFixCarryTheStepBack)
{
    // Through 5 readings with no fix the kernel's distance stays put while
    // the runner runs on; the next fix adds the 27 m run since the last fix.
    // The step is dated from that fix (6 s, well within maxSpeedMps), so all
    // of it counts. Dated from the reading before, it would be cut to
    // maxSpeedMps over 1 s (12 m).
    OdoFeed f;
    for (int i = 0; i < 10; ++i) {
        f.reading(4.5f);
    }
    const double before = f.odo.metres();
    for (int i = 0; i < 5; ++i) {
        f.reading(0.0f, false);
    }
    f.reading(27.0f);
    EXPECT_NEAR(f.odo.metres() - before, 27.0, 0.01);
}

TEST(Odometer, AStepCarriedToTheNextReadingIsNotCut)
{
    // The kernel's distance comes on a tick of its own: now and then a
    // reading with a fix comes before its tick and sees no move, and the
    // next carries two steps. The cap runs over the time since the distance
    // last moved (2 s), so at 7 to 9.5 m/s nothing is cut. Capped over the
    // second since the reading before (12 m at maxSpeedMps), the two steps
    // would be.
    for (float v : {7.0f, 8.0f, 9.5f}) {
        OdoFeed f;
        f.reading(v);
        const double before = f.odo.metres();
        for (int i = 0; i < 6; ++i) {
            for (int j = 0; j < 4; ++j) {
                f.reading(v);
            }
            f.reading(0.0f);
            f.reading(2.0f * v);
        }
        EXPECT_NEAR(f.odo.metres() - before, 36.0 * v, 0.01) << v << " m/s";
    }
}

TEST(Odometer, AJumpAfterStandingStillIsCut)
{
    // The runner stands 20 s with a fix (the distance does not move), then
    // the distance jumps 100 m at the next reading. The cap runs over the
    // time since the distance last moved, but no more than kCapSlackMs
    // before the step's start: maxSpeedMps over 3 s (36 m), not 21 s.
    OdoFeed f;
    for (int i = 0; i < 10; ++i) {
        f.reading(4.0f);
    }
    for (int i = 0; i < 20; ++i) {
        f.reading(0.0f);
    }
    const double before = f.odo.metres();
    f.reading(100.0f);
    const float capS = 0.001f * static_cast<float>(1000 + Oval::Odometer::kCapSlackMs);
    EXPECT_NEAR(f.odo.metres() - before, Oval::Config().maxSpeedMps * capS, 0.01);
}

TEST(Tracker, StandingAtTheLineAfterStartIsNotTakenForLaps)
{
    // The runner presses Start and waits at the line for five minutes. The
    // noise of the readings goes every way round where they stand and would
    // sweep round the calibration's centre like laps, each fit failing,
    // until the track was rejected: only readings taken moving on count.
    // Walking laps still calibrate.
    struct Case {
        float  sigmaM;
        double standS;
        float  mps;
        double laps;
    };
    const Case cases[] = {{3.0f, 300.0, 5.0f, 6.0}, {4.0f, 300.0, 5.0f, 6.0}, {5.0f, 600.0, 5.0f, 6.0},
                          {4.0f, 0.0, 1.4f, 3.0}, {4.0f, 300.0, 1.4f, 3.0}};
    for (const Case& c : cases) {
        for (uint32_t seed = 1; seed <= 10; ++seed) {
            Generator g(TraceGen::Track(), noisy(c.sigmaM), seed);
            g.begin(0.1f, 1);
            if (c.standS > 0.0) {
                g.stand(c.standS);
            }
            g.runLaps(c.laps, steady(c.mps));
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr);
            EXPECT_EQ(r.finalStage, Tracker::CalStage::Locked)
                << "noise " << c.sigmaM << " m, standing " << c.standS << " s, " << c.mps << " m/s, seed " << seed;
            // Locked by the running, not during the stand.
            EXPECT_GT(r.lockedAt, sampleAtS(tr, c.standS))
                << "noise " << c.sigmaM << " m, standing " << c.standS << " s, " << c.mps << " m/s, seed " << seed;
        }
    }
}

TEST(Tracker, StandingAtTheLineOfAStoredTrackKeepsIt)
{
    // As above on a stored track: the readings standing at the line neither
    // line it up nor turn it, and the visit keeps it, all but once in the
    // 40 runs (the visit's own fit is then judged a changed track: one run in
    // each of two of the four seed sets). They are rarely collected, in the
    // first readings after Start too, where a mean of few readings would
    // leave much of the noise in: lined up on them, the line could be placed
    // far from the runner.
    int standsCollected = 0;
    int replaced        = 0;
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        const TraceGen::Track track;
        const Oval::TrackModel stored = Replay::truthModel(track);
        Generator g(track, noisy(3.0f), 100u + seed);
        g.begin(0.1f, 1);
        const double standS = 120.0 + 7.0 * static_cast<double>(seed);
        g.stand(standS);
        g.runLaps(6.0, steady(5.0f));
        const Trace tr = g.finish();
        const size_t standEnd = sampleAtS(tr, standS);
        uint16_t standPoints = 0;
        const Replay::TrackerResult r =
            Replay::runTracker(tr, LaneTable::outdoor(), Oval::Config(), &stored, [&](size_t i, Tracker& t) {
                if (i < standEnd) {
                    standPoints = t.calibrator().pointCount();
                }
            });
        if (standPoints > 0u) {
            ++standsCollected;
            std::printf("[ stand    ] seed %u: %u points of the stand collected\n", seed, standPoints);
        }
        replaced += r.outcome.kind == Oval::StoreOutcome::Kind::Replaced ? 1 : 0;
        EXPECT_TRUE(r.outcome.kind == Oval::StoreOutcome::Kind::Unchanged ||
                    r.outcome.kind == Oval::StoreOutcome::Kind::Updated ||
                    r.outcome.kind == Oval::StoreOutcome::Kind::Replaced)
            << "seed " << seed;
        EXPECT_NEAR(finalLineError(tr, r), 0.0, 25.0) << "seed " << seed;
    }
    EXPECT_LE(standsCollected, 2) << "runs that collected readings of the stand";
    EXPECT_LE(replaced, 1) << "runs whose visit replaced the stored track";
}

TEST(Tracker, ReadingsOffTheLineOfAConfirmedTrackAreNotCollectedOnTheWayBack)
{
    // On a stored track the visit has confirmed, readings taken off its line
    // are not collected. They stay among the recent readings, and the
    // runner moving on when back on the line collects those not yet taken:
    // not the ones from off the line, so each reading adds one point at most.
    const TraceGen::Track track;
    const Oval::TrackModel stored = Replay::truthModel(track);
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        Generator g(track, noisy(3.0f), seed);
        g.begin(0.05f, 1);
        g.runLaps(2.3, steady(4.0f));
        const double detourS = g.secondsSinceStart();
        g.detour(40.0f, 3.0f);
        g.runLaps(1.0, steady(4.0f));
        const Trace tr = g.finish();
        const size_t detourAt = sampleAtS(tr, detourS);
        bool confirmed = false;
        bool wasOff    = false;
        int  points    = 0;
        int  mostAdded = 0;
        Replay::runTracker(tr, LaneTable::outdoor(), Oval::Config(), &stored, [&](size_t i, Tracker& t) {
            const int now = t.calibrator().pointCount();
            if (i == detourAt) {
                confirmed = !t.storedUnconfirmed();
            }
            if (i > detourAt) {
                mostAdded = std::max(mostAdded, now - points);
            }
            wasOff = wasOff || t.isOffTrack();
            points = now;
        });
        ASSERT_TRUE(confirmed) << "the visit confirmed the track before the detour, seed " << seed;
        ASSERT_TRUE(wasOff) << "the detour took the runner off the line, seed " << seed;
        EXPECT_LE(mostAdded, 1) << "seed " << seed;
    }
}

TEST(Tracker, ReadingsCollectedLateKeepTheLaneTheyWereTakenIn)
{
    // The runner sets lane 3 a few seconds after Start, before the
    // readings show them moving on. The readings taken before that,
    // collected with the window when they do, are on lane 1's line.
    for (uint32_t seed = 1; seed <= 10; ++seed) {
        Generator g(TraceGen::Track(), noisy(3.0f), seed);
        g.begin(0.1f, 1);
        g.run(12.0, steady(4.0f));
        g.changeLane(3);
        g.runLaps(3.0, steady(4.0f));
        const Trace tr = g.finish();
        int  lane1   = -1;
        bool changed = false;
        Replay::runTracker(tr, LaneTable::outdoor(), Oval::Config(), nullptr, [&](size_t, Tracker& t) {
            const Oval::Calibrator& c = t.calibrator();
            if (lane1 < 0 && c.pointCount() > 0) {
                changed = t.lane() == 3;
                lane1   = 0;
                for (uint16_t k = 0; k < c.pointCount(); ++k) {
                    lane1 += c.pointLane(k) == 1;
                }
            }
        });
        ASSERT_TRUE(changed) << "lane 3 was set before the first collecting, seed " << seed;
        EXPECT_GT(lane1, 0) << "seed " << seed;
    }
}
