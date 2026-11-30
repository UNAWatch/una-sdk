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
    // On a clean trace the line follows the truth to within the filter's lag
    // at the start and the fit's small misfit: 0.17 m at worst.
    const std::vector<double> e = absLineErrors(tr, r);
    printStats("clean, |error| after the line (m)", e);
    EXPECT_LT(percentile(e, 1.0), 0.3) << "clean error after the line";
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
                // the line starts within 185 m of running here.
                lineStartM.push_back(tr.truePhysM[r.lineAt]);
                EXPECT_LT(lineStartM.back(), 250.0) << "start " << startM << " seed " << seed << " lane " << int(lane);
                // Each run's final error is one reading's: 10.7 m at worst,
                // and the runs' 95th percentile 5.5 to 7.9 m.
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
            // 10-reading means, 3.0 m at most; crediting lane 1's or the lane
            // formula's distance instead would be biased, which the mean
            // below shows.
            (startFrac < 0.2 ? straightErr : bendErr).push_back(step);
            if (startFrac < 0.2) {
                EXPECT_NEAR(step, 0.0, 4.0) << "start " << startFrac << " seed " << seed;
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
    // The mean over the 10 runs on a straight: -0.43 to +0.83 m.
    EXPECT_LE(std::fabs(mean(straightErr)), 1.2) << "mean of the error's move on a straight";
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
    // The filter starts on a single reading: 15.8 m at worst in the first ten
    // readings, and the 95th percentile of all the errors 7.5 to 9.7 m.
    EXPECT_LT(percentile(firstErr, 1.0), 18.0) << "a jump at the switch";
    EXPECT_LT(percentile(all, 0.95), 11.5);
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
// line (movedM). Turning round is judged after alignDirM net the other way,
// and the way back from the turn is credited then; what the smoothed
// direction lags by is not: 14 to 26 m short over the four seed sets.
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
            EXPECT_NEAR(creditM, backM - 20.0, 20.0) << (stored ? "stored" : "new") << " seed " << seed;
        }
    }
}

TEST(Tracker, StandingAndJoggingOnTheSpotAddAlmostNothing)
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
        // Standing adds nothing but what the filter still moves on as the
        // runner stops (5.6 m at most at 4 m noise); jogging 15 m each way
        // adds the 15 m forward once (2.1 m more at most), not 240 m; a rest
        // adds nothing (5.5 m at most).
        standAdd.push_back(r.total[i1] - r.total[i0]);
        shuttleAdd.push_back((r.total[i2] - r.total[i1]) - (tr.truePhysM[i2] - tr.truePhysM[i1]));
        restAdd.push_back(r.total[i4] - r.total[i3]);
        finalErr.push_back(std::fabs(finalLineError(tr, r)));
        EXPECT_LT(standAdd.back(), 7.0) << "seed " << seed;
        EXPECT_LT(restAdd.back(), 7.0) << "seed " << seed;
        EXPECT_LT(shuttleAdd.back(), 5.0) << "seed " << seed;
        // 10.8 m at worst.
        EXPECT_NEAR(finalErr.back(), 0.0, 13.0) << "seed " << seed;
    }
    printStats("standing 2 min, added (m)", standAdd);
    printStats("jogging 15 m each way 2 min, added - truth (m)", shuttleAdd);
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

TEST(Tracker, WalkingBackWhilePausedIsNotTurningRound)
{
    // On the line near the end of the home straight, the runner pauses and
    // walks back the way they came, resumes, stands 9 s, then runs on 210 m.
    // The walk back (72 m, over alignDirM; 97 m; 135 m, into the bend behind)
    // is not running the track the other way: no direction flip, nothing
    // added across the pause and the stand, and the 210 m credited.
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
                EXPECT_EQ(r.alignment.flips, 0) << what << ": the walk back taken for turning round";
                // Taken for turning round, the walk back would be credited
                // (72 m or more). From the pause to the end of the stand, the
                // resume's reading and the stand's GPS noise (3 m) add up to
                // 14.5 m over the four seed sets (120 runs), 4 m on average.
                added.push_back(r.total[i1] - r.total[p]);
                EXPECT_GE(added.back(), 0.0) << what;
                EXPECT_LT(added.back(), 18.0) << what << ": added across the pause and the stand";
                // The 210 m run on against the truth: -10.1 to +8.3 m.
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

TEST(Tracker, ADetourBackAlongTheTrackIsNotTurningRound)
{
    // On the line, the runner leaves the track 30 m out, comes back to a
    // path 4 m outside lane 8 (on the track again by the rejoin's measure)
    // and jogs 70 m along it the way they came, then steps onto lane 1 and
    // runs on the way they were going. While the rejoin is not yet
    // confirmed the runner is still off the track, and the way back along
    // the path is not running the track the other way round: no flip.
    // rejoinReadings is raised to 40 so that the whole jog back comes before
    // the rejoin.
    Oval::Config cfg = defaultCfg();
    cfg.rejoinReadings = 40;
    std::vector<double> runErr;
    for (uint32_t seed : kSeeds) {
        TraceGen::Track track;
        const Oval::TrackModel model = Replay::truthModel(track);
        Generator g(track, noisy(2.0f), seed);
        g.begin(0.0f, 1);
        g.runLaps(1.6, runner());
        const double tau0  = g.tauNow();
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
        const double s1 = g.secondsSinceStart();
        g.run(250.0, runner(4.5f));
        const double s2 = g.secondsSinceStart();
        g.run(kTailM, runner(4.5f));
        const Trace tr = g.finish();
        const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), cfg, &model);
        ASSERT_NE(r.lineAt, SIZE_MAX);
        char what[16];
        std::snprintf(what, sizeof what, "seed %u", seed);
        EXPECT_EQ(r.alignment.flips, 0) << what << ": the way back along the path taken for turning round";
        EXPECT_EQ(r.decreases, 0u) << what;
        // The 250 m run on from where the runner stepped back on is credited
        // less the 70 m back to where they left (run again, not credited
        // again): -6.0 to +2.9 m from that over the four seed sets.
        const size_t i1 = sampleAtS(tr, s1), i2 = sampleAtS(tr, s2);
        runErr.push_back((r.total[i2] - r.total[i1]) - (tr.truePhysM[i2] - tr.truePhysM[i1] - 70.0));
        EXPECT_NEAR(runErr.back(), 0.0, 12.0) << what << ": the run on";
    }
    printStats("detour back along the track, the run on less 70 m, error (m)", runErr);
}

TEST(Tracker, AGpsDropoutJustAfterTurningRoundIsJudgedByTheOdometer)
{
    // On the line, the runner turns round and runs back the way they came:
    // 9 m, then 20 s with no fix (90 m, over maxCrossGapMs), then 270 m. The
    // reading after the dropout is judged against the odometer both ways
    // round: it is that far back, so the runner turned. The model is
    // reversed there, and the way back is credited: from the turn to the
    // end, the distance moved.
    std::vector<double> creditErr;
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
            EXPECT_EQ(r.alignment.flips, 1) << what << ": turned round once";
            const double backM   = tr.movedM - (tr.truePhysM.back() - tr.truePhysM[tr.startIndex]);
            const double creditM = r.finalTotal - r.total[turnAt];
            ASSERT_NEAR(backM, 369.0, 5.0) << what;
            // -12.8 to +0.7 m over the four seed sets (40 runs).
            creditErr.push_back(creditM - backM);
            EXPECT_NEAR(creditErr.back(), 0.0, 20.0) << what;
        }
    }
    printStats("turned round then a dropout, credited - moved (m)", creditErr);
}

TEST(Tracker, ATurnFoundAcrossAShortGapIsCreditedOnce)
{
    // As above, with 11 to 14 s with no fix (50 to 63 m): just over
    // maxCrossGapMs, so the reading after the gap is judged against the
    // odometer, while the way back the watch counted before it is still
    // short of alignDirM. That reading's turn credits the way back once:
    // from the turn to the end, the distance moved, as after a 20 s gap.
    const double gapsS[] = {11.0, 12.0, 13.0, 14.0, 20.0};
    std::vector<double> creditErr, shortGaps;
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
                EXPECT_EQ(r.alignment.flips, 1) << what << ": turned round once";
                const double backM   = tr.movedM - (tr.truePhysM.back() - tr.truePhysM[tr.startIndex]);
                const double creditM = r.finalTotal - r.total[turnAt];
                // -5.9 to -5.6 m on clean GPS at every gap; -12.4 to -0.4 m
                // at 3 m noise, over the four seed sets (200 runs). Counted
                // again, the way back before the gap would add about 14 m
                // at 11 to 14 s.
                creditErr.push_back(creditM - backM);
                std::printf("[ gap turn ] %s: credited - moved %+.2f m\n", what, creditErr.back());
                EXPECT_GT(creditErr.back(), -16.0) << what;
                EXPECT_LT(creditErr.back(), 4.0) << what;
                if (gapS < 15.0) {
                    shortGaps.push_back(creditErr.back());
                }
            }
        }
    }
    printStats("turned round then a gap, credited - moved (m)", creditErr);
    printStats("turned round then a gap of 11 to 14 s, credited - moved (m)", shortGaps);
    // -6.7 to -5.7 m over the four seed sets (the gaps of 11 to 14 s);
    // with the way back before the gap counted again, +7.1 to +8.6 m.
    double sum = 0.0;
    for (double e : shortGaps) {
        sum += e;
    }
    EXPECT_LT(sum / static_cast<double>(shortGaps.size()), -2.0) << "mean credited - moved, gaps of 11 to 14 s";
}

TEST(Tracker, ALongGpsDropoutRunningOnIsNotTurningRound)
{
    // On the line, the runner runs on through 215 to 265 m with no fix, the
    // GPS distance staying put and adding the chord at the next fix. The
    // chord fits the reading after the gap taken the short way back as well
    // as running on, but running on to it is within half as fast again as
    // the speed before the gap: it is not taken for turning round. No flip,
    // and across the gap the distance moves by the way run.
    const double gaps[] = {215.0, 240.0, 265.0};
    std::vector<double> move;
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
                    const size_t i0 = sampleAtS(tr, s0), i1 = sampleAtS(tr, s1);
                    ASSERT_NE(r.lineAt, SIZE_MAX) << what;
                    ASSERT_LT(r.lineAt, i0) << what;
                    if (!stored) {
                        ASSERT_LT(r.lockedAt, i0) << what;
                    }
                    EXPECT_EQ(r.decreases, 0u) << what;
                    EXPECT_EQ(r.alignment.flips, 0) << what << ": the gap taken for turning round";
                    // -0.2 to +0.1 m on clean GPS; -4.9 to +5.9 m at 3 m
                    // noise, over the four seed sets (240 runs). Taken for
                    // turning round, the way run is not credited.
                    move.push_back(errorMoveAcross(tr, r, i0, i1, 5u));
                    std::printf("[ dropout  ] %s: error moved %+.2f m across the gap\n", what, move.back());
                    EXPECT_NEAR(move.back(), 0.0, 15.0) << what;
                }
            }
        }
    }
    printStats("a long dropout running on, error move (m)", move);
}

TEST(Tracker, StandingThroughAPoorSpellIsNotTurningRound)
{
    // On a stored track, the runner stands 15 to 50 s through a spell of HDOP
    // 4.5 to 6 (no reading good), then 20 s more at HDOP 3 to 3.9 (good, but
    // noisy), then runs on 400 m. The first good reading can be 10 m or more
    // behind where the runner stopped: the gap's turn test needs a turn's
    // worth of way back (alignDirM, widened by the reading's HDOP), so it is
    // not taken for turning round. No flip, and from the stand to the end
    // the way run is credited.
    std::vector<double> err;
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
            g.run(400.0, steady(4.5f));
            const Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(), &model);
            char what[48];
            std::snprintf(what, sizeof what, "stood %.0f s, seed %u", standS, seed);
            const size_t i0 = sampleAtS(tr, s0);
            EXPECT_EQ(r.decreases, 0u) << what;
            EXPECT_EQ(r.alignment.flips, 0u) << what;
            err.push_back((r.finalTotal - r.total[i0]) - (tr.truePhysM.back() - tr.truePhysM[i0]));
            EXPECT_NEAR(err.back(), 0.0, 15.0) << what;
        }
    }
    printStats("standing through a poor spell, credited - moved (m)", err);
}

TEST(Tracker, ADropoutAsTheRunnerSetsOffIsNotTurningRound)
{
    // As ALongGpsDropoutRunningOnIsNotTurningRound, with the runner slow or
    // still just before the gap: after standing 25 s, after a pause, a
    // resume and 3 s standing, or after jogging at 2.8 m/s; then 215 to
    // 265 m with no fix at 4.5 m/s (5.5 m/s after the jog). Running on is
    // paced against at least kTurnMinMps, not the slow speed before the gap,
    // so the reading after it is not taken for turning round: no flip, and
    // the way run is credited.
    const double gaps[] = {215.0, 240.0, 265.0};
    const char*  kinds[] = {"standing", "paused", "jogging"};
    std::vector<double> err;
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
                        g.dropout(true);
                        g.run(gapM, steady(kind == 2 ? 5.5f : 4.5f));
                        g.dropout(false);
                        g.run(600.0, steady(4.5f));
                        const Trace tr = g.finish();
                        const Replay::TrackerResult r = Replay::runTracker(tr, LaneTable::outdoor(), defaultCfg(),
                                                                           stored ? &model : nullptr);
                        char what[80];
                        std::snprintf(what, sizeof what, "%s, %s, %s, %.0f m gap, seed %u", stored ? "stored" : "new",
                                      kinds[kind], noise ? "3 m noise" : "clean", gapM, seed);
                        const size_t i0 = sampleAtS(tr, s0);
                        ASSERT_NE(r.lineAt, SIZE_MAX) << what;
                        ASSERT_LT(r.lineAt, i0) << what;
                        if (!stored) {
                            ASSERT_LT(r.lockedAt, i0) << what;
                        }
                        EXPECT_EQ(r.decreases, 0u) << what;
                        EXPECT_EQ(r.alignment.flips, 0) << what << ": the gap taken for turning round";
                        err.push_back((r.finalTotal - r.total[i0]) - (tr.truePhysM.back() - tr.truePhysM[i0]));
                        std::printf("[ set off  ] %s: error %+.2f m from before the gap\n", what, err.back());
                        // -1.9 to +0.2 m on clean GPS; -7.1 to +14.0 m at
                        // 3 m noise, over the four seed sets (720 runs).
                        // Taken for turning round, the way run is not
                        // credited: up to 190 m short.
                        EXPECT_NEAR(err.back(), 0.0, 20.0) << what;
                    }
                }
            }
        }
    }
    printStats("a dropout as the runner sets off, error (m)", err);
}

TEST(Tracker, AResumeOffTheTrackRunsOnFromWhereTheRunnerStepsBackOn)
{
    // Paused on the line, the runner walks 30 m into the infield, resumes
    // there, walks back onto the track 30 to 100 m behind where they paused
    // and runs 300 m. Resumed before coming back, the line runs on from
    // where they step back on, as at a resume on the track: the 300 m is
    // credited, though it starts behind the furthest point reached. (With no
    // pause, a detour that comes back behind is not credited again:
    // ADetourBackAlongTheTrackIsNotTurningRound.)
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
                EXPECT_EQ(r.alignment.flips, 0) << what;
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

// ---------------------------------------------------------------------------
// Tuning aid, not part of the suite: the error after the line against the
// alpha-beta constants, with and without the random-walk drift. Run with
//   --gtest_also_run_disabled_tests --gtest_filter=*TuneFilter*
// ---------------------------------------------------------------------------

TEST(Tracker, DISABLED_TuneFilter)
{
    const float alphas[] = {0.3f, 0.4f, 0.5f, 0.6f};
    const float betas[]  = {0.05f, 0.12f, 0.2f};
    for (float drift : {0.1f, 0.0f}) {
        for (float a : alphas) {
            for (float b : betas) {
                Oval::Config cfg;
                cfg.abAlpha = a;
                cfg.abBeta  = b;
                std::vector<double> sup, scr;
                for (uint32_t seed = 1; seed <= 20; ++seed) {
                    TraceGen::Track track;
                    track.headingDeg  = 17.0f * seed;
                    track.kerbRadiusM = 35.0f + 0.15f * seed;
                    const Oval::TrackModel stored = Replay::truthModel(track);
                    for (int fromScratch = 0; fromScratch < 2; ++fromScratch) {
                        Generator g(track, noisy(3.0f, drift), seed * 7 + fromScratch);
                        g.begin(0.03f * seed, static_cast<uint8_t>(1 + seed % 8));
                        g.runLaps(8, runner(3.0f + 0.2f * seed));
                        g.run(kTailM, runner());
                        const Trace tr = g.finish();
                        const Replay::TrackerResult r =
                            Replay::runTracker(tr, LaneTable::outdoor(), cfg, fromScratch ? nullptr : &stored);
                        const std::vector<double> e = absLineErrors(tr, r);
                        (fromScratch ? scr : sup).insert((fromScratch ? scr : sup).end(), e.begin(), e.end());
                    }
                }
                std::printf("[ tune     ] drift %.1f alpha %.2f beta %.2f: error after the line p95 stored %.2f m, "
                            "scratch %.2f m\n",
                            drift, a, b, percentile(sup, 0.95), percentile(scr, 0.95));
            }
        }
    }
}
