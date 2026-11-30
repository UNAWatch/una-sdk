// Robustness sweep for Oval::Tracker: 200 seeded randomised runs.
//
// Half calibrate from scratch; half start with the true track supplied as a
// stored model, from a random point on the lap. Each run picks a lane, speed
// (3 to 7 m/s), noise (2 to 5 m white per axis, with drift), GPS distance
// over-read, heading, bend radius (35 to 38 m), location, clock start and lap
// count (8 to 12). Hard assertions on every run: the total never decreases,
// it is the odometer until the line starts, the line starts (from scratch,
// within a few laps; on a stored track, once it is lined up), a standard
// track is never rejected and the runner is never judged off it. The error
// after the line starts (Replay::lineErrors()) is reported by noise band and
// held to limits at the 95th percentile, at its worst and at the last reading.
//
// TRACKRUN_SWEEP_SEED and TRACKRUN_SWEEP_RUNS change the master seed and the
// number of runs.

#include "OvalTestUtil.hpp"

#include "Oval/LaneTable.hpp"
#include "Oval/Tracker.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace OvalTest;

namespace {

// Limits, from what the engine measures on the four seed sets
// (TRACKRUN_SEED_SET 0 to 3), with some margin.
//
// From scratch the line starts at the first fit, after about a lap's
// coverage: 2.55 laps of running at most.
constexpr double kScratchLineLaps = 3.0;
// On a stored track lining up ends by alignMaxM (350 m) of GPS distance, and
// the line starts at that reading or the next on the track: 367 m of running
// at most.
constexpr double kStoredLineM = 450.0;
// The 95th percentile of |error| after the line by noise band, scratch and
// stored runs together: at most 8.2, 10.7 and 13.9 m.
constexpr double kBandP95[3] = {9.5, 12.5, 16.0};
// The worst |error| at any reading: 30.3 m, while a spell judged off the track
// holds the distance; and at the last reading 16.4 m.
constexpr double kAllWorst   = 40.0;
constexpr double kFinalWorst = 20.0;
// With daily offsets: the 95th percentile at most 7.2, 10.4 and 12.6 m; the
// worst at any reading 40.7 m and at the last reading 18.0 m.
constexpr double kOffsetBandP95[3] = {8.5, 12.0, 15.0};
constexpr double kOffsetAllWorst   = 50.0;
constexpr double kOffsetFinalWorst = 22.0;

// The total equals the odometer from Start to the line's first reading.
bool gpsDistanceBeforeTheLine(const TraceGen::Trace& tr, const Replay::TrackerResult& r)
{
    const size_t end = r.lineAt == SIZE_MAX ? tr.samples.size() : r.lineAt + 1;
    for (size_t i = tr.startIndex; i < end; ++i) {
        if (std::fabs(r.total[i] - r.odo[i]) > 0.05f) {
            return false;
        }
    }
    return true;
}

int bandOf(float sigma)
{
    return sigma < 3.0f ? 0 : (sigma < 4.0f ? 1 : 2);
}

const char* const kBands[3] = {"2 to 3 m", "3 to 4 m", "4 to 5 m"};

} // namespace

TEST(TrackerSweep, TwoHundredRandomisedRuns)
{
    const Oval::LaneTable table   = Oval::LaneTable::outdoor();
    const int             total   = static_cast<int>(envNumber("TRACKRUN_SWEEP_RUNS", 200));
    std::mt19937 rng(PortableRandom::seeded(envSeed("TRACKRUN_SWEEP_SEED", 20261009u)));
    auto uni  = [&](double a, double b) { return PortableRandom::Uniform(a, b)(rng); };
    auto pick = [&](int a, int b) { return PortableRandom::UniformInt(a, b)(rng); };

    std::vector<double> err[2][3], errAll, lineLaps, lineM, finalErr;
    size_t failedRuns = 0, locked = 0, rejected = 0, offTrack = 0;

    for (int run = 0; run < total; ++run) {
        TraceGen::Track track;
        track.headingDeg  = static_cast<float>(uni(0.0, 360.0));
        track.kerbRadiusM = static_cast<float>(uni(35.0, 38.0));
        track.centreLat   = uni(-60.0, 65.0);
        track.centreLon   = uni(-180.0, 180.0);

        const bool    supplied = (run % 2) == 1;
        const uint8_t lane     = static_cast<uint8_t>(pick(1, 8));
        const float   speed    = static_cast<float>(uni(3.0, 7.0));
        const float   sigma    = static_cast<float>(uni(2.0, 5.0));
        const int     lapCount = pick(8, 12);

        TraceGen::Noise n = noisy(sigma, static_cast<float>(uni(0.05, 0.15)));
        n.distJitterM = static_cast<float>(speed * std::sqrt(uni(0.0, 0.15)));
        n.distScale   = static_cast<float>(uni(0.95, 1.10));

        const uint32_t seed = rng();
        TraceGen::Generator g(track, n, seed);
        const uint32_t t0 = rng();
        g.begin(static_cast<float>(uni(0.0, 1.0)), lane, t0);
        g.runLaps(lapCount, runner(speed));
        g.run(40.0, runner(speed));
        const TraceGen::Trace tr = g.finish();

        const Oval::TrackModel      stored = Replay::truthModel(track);
        bool                        wasOff = false;
        const Replay::TrackerResult r      = Replay::runTracker(
            tr, table, Oval::Config(), supplied ? &stored : nullptr,
            [&](size_t, Oval::Tracker& t) { wasOff = wasOff || t.isOffTrack(); });

        const double laps = r.lineAt == SIZE_MAX ? 0.0 : tr.truePhysM[r.lineAt] / table.lapLengthM(lane);
        bool ok = r.decreases == 0 && r.lineAt != SIZE_MAX && gpsDistanceBeforeTheLine(tr, r);
        if (ok && supplied) {
            ok = r.alignedAt != SIZE_MAX && r.lineAt >= r.alignedAt && !r.alignment.abandoned
                && tr.truePhysM[r.lineAt] <= kStoredLineM;
        } else if (ok) {
            ok = laps <= kScratchLineLaps;
        }
        EXPECT_TRUE(ok) << "run " << run << (supplied ? " stored" : " scratch") << " lane " << int(lane) << " speed "
                        << speed << " sigma " << sigma << ": decreases " << r.decreases << ", line at reading "
                        << r.lineAt << " (" << laps << " laps), lined up at " << r.alignedAt;
        locked += r.lockedAt != SIZE_MAX ? 1 : 0;
        rejected += r.rejectedAt != SIZE_MAX ? 1 : 0;
        offTrack += wasOff ? 1 : 0;
        if (!ok) {
            ++failedRuns;
            continue;
        }
        (supplied ? lineM : lineLaps).push_back(supplied ? tr.truePhysM[r.lineAt] : laps);
        const std::vector<double> errs = Replay::lineErrors(tr, r);
        for (double e : errs) {
            err[supplied ? 1 : 0][bandOf(sigma)].push_back(std::fabs(e));
            errAll.push_back(std::fabs(e));
        }
        finalErr.push_back(errs.empty() ? 0.0 : std::fabs(errs.back()));
        if (worstAbs(errs) > 25.0) {
            std::printf("[ tsweep   ] run %d %s lane %d speed %.1f noise %.1f m: worst |error| %.1f m, final %.1f m\n",
                        run, supplied ? "stored" : "scratch", int(lane), speed, sigma, worstAbs(errs),
                        finalErr.back());
        }
    }

    std::printf("[ tsweep   ] %d runs, %zu failed; %zu locked from scratch, %zu rejected, %zu judged off the track\n",
                total, failedRuns, locked, rejected, offTrack);
    printStats("from scratch: line started (laps)", lineLaps);
    printStats("stored: line started (m run)", lineM);
    printStats("|error| after the line (m), all", errAll);
    printStats("final |error| (m)", finalErr);
    char label[64];
    for (int b = 0; b < 3; ++b) {
        std::vector<double> both = err[0][b];
        both.insert(both.end(), err[1][b].begin(), err[1][b].end());
        std::snprintf(label, sizeof label, "|error| (m), scratch, %s", kBands[b]);
        printStats(label, err[0][b]);
        std::snprintf(label, sizeof label, "|error| (m), stored, %s", kBands[b]);
        printStats(label, err[1][b]);
        EXPECT_LE(percentile(both, 0.95), kBandP95[b]) << "noise " << kBands[b];
    }
    EXPECT_LE(percentile(errAll, 1.0), kAllWorst);
    EXPECT_LE(percentile(finalErr, 1.0), kFinalWorst);
    EXPECT_EQ(failedRuns, 0u);
    EXPECT_EQ(offTrack, 0u) << "the runner never leaves the track in these runs";
    EXPECT_EQ(rejected, 0u) << "standard tracks are never rejected";
}

// The same randomised runs, all on a stored track, each with a day's GPS
// offset of up to 20 m in a random direction (the stored model is the true
// track moved by minus the offset). Every run must be lined up (never
// mistaken for a wrong pick, never reversed), the line must start soon
// after, and the runner is never judged off the track. TRACKRUN_SWEEP_RUNS
// and TRACKRUN_SWEEP_SEED as above.
TEST(TrackerSweep, StoredTracksWithDailyOffsets)
{
    const Oval::LaneTable table   = Oval::LaneTable::outdoor();
    const int             total   = static_cast<int>(envNumber("TRACKRUN_SWEEP_RUNS", 200));
    const char*           seedEnv = std::getenv("TRACKRUN_SWEEP_SEED");
    std::mt19937 rng(PortableRandom::seeded(seedEnv ? envSeed("TRACKRUN_SWEEP_SEED", 0u) + 4u : 20261013u));
    auto uni  = [&](double a, double b) { return PortableRandom::Uniform(a, b)(rng); };
    auto pick = [&](int a, int b) { return PortableRandom::UniformInt(a, b)(rng); };

    std::vector<double> err[3], errAll, alignM, lineM, offErr, finalErr;
    size_t failedRuns = 0, offTrack = 0, abandoned = 0, flips = 0;
    for (int run = 0; run < total; ++run) {
        TraceGen::Track track;
        track.headingDeg  = static_cast<float>(uni(0.0, 360.0));
        track.kerbRadiusM = static_cast<float>(uni(35.0, 38.0));
        track.centreLat   = uni(-60.0, 65.0);
        track.centreLon   = uni(-180.0, 180.0);

        const uint8_t lane     = static_cast<uint8_t>(pick(1, 8));
        const float   speed    = static_cast<float>(uni(3.0, 7.0));
        const float   sigma    = static_cast<float>(uni(2.0, 5.0));
        const int     lapCount = pick(8, 12);
        const double  offset   = uni(0.0, 20.0);
        const double  ang      = uni(0.0, 6.283185307179586);

        TraceGen::Noise n = noisy(sigma, static_cast<float>(uni(0.05, 0.15)));
        n.distJitterM = static_cast<float>(speed * std::sqrt(uni(0.0, 0.15)));
        n.distScale   = static_cast<float>(uni(0.95, 1.10));

        const uint32_t seed = rng();
        TraceGen::Generator g(track, n, seed);
        const uint32_t t0 = rng();
        g.begin(static_cast<float>(uni(0.0, 1.0)), lane, t0);
        g.runLaps(lapCount, runner(speed));
        g.run(40.0, runner(speed));
        const TraceGen::Trace tr = g.finish();

        const double e = offset * PortableMath::cos(ang), nn = offset * PortableMath::sin(ang);
        const Oval::TrackModel stored = Replay::shiftedModel(Replay::truthModel(track), -e, -nn);
        size_t                      firstOff = SIZE_MAX;
        const Replay::TrackerResult r        = Replay::runTracker(
            tr, table, Oval::Config(), &stored, [&](size_t i, Oval::Tracker& t) {
                if (firstOff == SIZE_MAX && t.isOffTrack()) {
                    firstOff = i;
                }
            });

        const bool ok = r.decreases == 0 && r.alignedAt != SIZE_MAX && r.lineAt != SIZE_MAX
            && r.lineAt >= r.alignedAt && tr.truePhysM[r.lineAt] <= kStoredLineM && gpsDistanceBeforeTheLine(tr, r);
        EXPECT_TRUE(ok) << "run " << run << " offset " << offset << " m lane " << int(lane) << " speed " << speed
                        << " sigma " << sigma << ": decreases " << r.decreases << ", lined up at reading "
                        << r.alignedAt << ", line at " << r.lineAt;
        abandoned += r.alignment.abandoned ? 1 : 0;
        flips += r.alignment.flips;
        offTrack += firstOff != SIZE_MAX ? 1 : 0;
        const std::vector<double> errs = Replay::lineErrors(tr, r);
        if (r.alignment.abandoned || r.alignment.flips > 0 || firstOff != SIZE_MAX || worstAbs(errs) > 25.0) {
            const size_t at = r.alignedAt != SIZE_MAX ? r.alignedAt : tr.samples.size() - 1;
            std::printf("[ tsweep4  ] run %d: offset %.1f m at %.0f deg, lane %d, noise %.1f m, speed %.1f: %s, %d "
                        "flip(s), lined up after %.0f m with offset %.1f, %.1f (truth %.1f, %.1f; scale %.1f), "
                        "off the track from reading %zu (line from %zu), worst |error| %.1f m, final %.1f m\n",
                        run, offset, ang * 57.29578, int(lane), sigma, speed,
                        r.alignment.abandoned ? "abandoned" : "kept", r.alignment.flips, r.alignment.endM,
                        r.alignment.offset.x, r.alignment.offset.y, e + tr.offsetE[at], nn + tr.offsetN[at],
                        r.alignment.scaleM, firstOff, r.lineAt, worstAbs(errs),
                        errs.empty() ? 0.0 : std::fabs(errs.back()));
        }
        if (!ok) {
            ++failedRuns;
            continue;
        }
        alignM.push_back(r.alignment.endM);
        lineM.push_back(tr.truePhysM[r.lineAt]);
        offErr.push_back(std::hypot(r.alignment.offset.x - (e + tr.offsetE[r.alignedAt]),
                                    r.alignment.offset.y - (nn + tr.offsetN[r.alignedAt])));
        for (double x : errs) {
            err[bandOf(sigma)].push_back(std::fabs(x));
            errAll.push_back(std::fabs(x));
        }
        finalErr.push_back(errs.empty() ? 0.0 : std::fabs(errs.back()));
    }
    std::printf("[ tsweep4  ] %d stored-track runs with offsets up to 20 m: %zu failed, %zu wrongly abandoned, %zu "
                "direction flips, %zu judged off the track\n",
                total, failedRuns, abandoned, flips, offTrack);
    printStats("lined up after (m, GPS distance)", alignM);
    printStats("line started after (m run)", lineM);
    printStats("offset error when lined up (m)", offErr);
    printStats("|error| after the line (m), all", errAll);
    printStats("final |error| (m)", finalErr);
    char label[64];
    for (int b = 0; b < 3; ++b) {
        std::snprintf(label, sizeof label, "|error| after the line (m), %s", kBands[b]);
        printStats(label, err[b]);
        EXPECT_LE(percentile(err[b], 0.95), kOffsetBandP95[b]) << "noise " << kBands[b];
    }
    EXPECT_LE(percentile(errAll, 1.0), kOffsetAllWorst);
    EXPECT_LE(percentile(finalErr, 1.0), kOffsetFinalWorst);
    EXPECT_EQ(failedRuns, 0u);
    EXPECT_EQ(abandoned, 0u);
    EXPECT_EQ(flips, 0u);
    EXPECT_EQ(offTrack, 0u);
}
