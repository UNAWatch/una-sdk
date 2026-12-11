// Oval::Tracker on a stored track: lining the track up with the
// day's GPS (offsets of 0, 5, 10 and 20 m in eight directions, starts round
// the lap), the running direction, and the visit check (blend, replace, a
// wrong pick, a run that never locks).
//
// The day's offset is made by storing the true track moved by minus the
// offset (Replay::shiftedModel): the same as today's GPS, primed fixes
// included, sitting that far from where the track was stored.
//
// The distance on a stored track is GPS distance (the odometer) while the
// track is lined up, then the way along the lane line from the reading after
// lining up ends. The checks here hold it to that: the odometer before the
// line, then the true distance run since the line started.

#include "OvalTestUtil.hpp"

#include "Oval/LaneTable.hpp"
#include "Oval/Session.hpp"
#include "Oval/TrackStore.hpp"
#include "Oval/Tracker.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace OvalTest;
using Oval::StoreOutcome;
using Oval::Tracker;

namespace {

constexpr double kPi = 3.14159265358979;

// The worst distance error on the line against the truth since the line
// started (Replay::lineErrors), in metres; 0 with no line.
double worstLineError(const TraceGen::Trace& tr, const Replay::TrackerResult& r)
{
    return worstAbs(Replay::lineErrors(tr, r));
}

// A visit on a stored track measured as it should be: the total never went
// down, it was the odometer (GPS distance) until the line started, the line
// started within a reading or two of lining up ending, and from then on it
// stayed within tolM of the true distance run since.
::testing::AssertionResult distanceRight(const TraceGen::Trace& tr, const Replay::TrackerResult& r, double tolM)
{
    if (r.decreases != 0) {
        return ::testing::AssertionFailure() << "total went down " << r.decreases << " times";
    }
    if (r.lineAt == SIZE_MAX) {
        return ::testing::AssertionFailure() << "never measured on the line";
    }
    if (r.alignedAt == SIZE_MAX || r.lineAt > r.alignedAt + 2) {
        return ::testing::AssertionFailure() << "the line started at reading " << r.lineAt
                                             << ", lining up ended at " << r.alignedAt;
    }
    for (size_t i = tr.startIndex; i < r.lineAt; ++i) {
        if (std::fabs(r.total[i] - r.odo[i]) > 0.01f) {
            return ::testing::AssertionFailure() << "reading " << i << " before the line: " << r.total[i]
                                                 << " m, the odometer " << r.odo[i] << " m";
        }
    }
    const double worst = worstLineError(tr, r);
    if (!(worst <= tolM)) {
        return ::testing::AssertionFailure() << "on the line up to " << worst << " m from the truth (allowed " << tolM
                                             << " m)";
    }
    return ::testing::AssertionSuccess();
}

size_t modeChanges(const Replay::TrackerResult& r)
{
    size_t n = 0;
    for (const auto& e : r.events) {
        n += e.type == Tracker::EventType::ModeChanged ? 1 : 0;
    }
    return n;
}

double mean(const std::vector<double>& v)
{
    double s = 0.0;
    for (double x : v) {
        s += x;
    }
    return v.empty() ? 0.0 : s / v.size();
}

} // namespace

// ---------------------------------------------------------------------------
// Lining up with the day's GPS
// ---------------------------------------------------------------------------

// How far the distance on the line may stray from the true distance run
// since the line started, on a stored track lined up with the day's GPS at 2
// to 5 m of noise. What is left of the offset after lining up (a few metres,
// taken out slowly by drift tracking) moves the position along the line one
// way on one side of the track and the other way on the other, and the error
// is counted from the line's first reading, which carries it too: so up to
// twice that, and noise on top. Over the four seed sets the worst run in
// DailyOffsetsAndStartsRoundTheLap came to 30 m, and nineteen runs in twenty
// stay under 19 m (the [ visit ] figures); a run that stops being credited
// for a while misses by far more.
constexpr double kStoredLineTolM = 32.0;

TEST(ReturnVisit, DailyOffsetsAndStartsRoundTheLap)
{
    const Oval::LaneTable table = Oval::LaneTable::outdoor();
    const double offsets[] = {0.0, 5.0, 10.0, 20.0};
    const double starts[]  = {0.0, 100.0, 200.0, 300.0, 142.0}; // 142 m: the middle of the first bend
    std::vector<double> endM[4], endS[4], gpsErr[4], worst[4], finalErr[4], residual[4];
    int run = 0;
    for (int oi = 0; oi < 4; ++oi) {
        for (int b = 0; b < 8; ++b) {
            for (double startM : starts) {
                ++run;
                TraceGen::Track track;
                track.headingDeg  = static_cast<float>(37.0 * run);
                track.kerbRadiusM = static_cast<float>(35.0 + 0.1 * (run % 30));
                const uint8_t lane  = static_cast<uint8_t>(1 + run % 8);
                const float   sigma = 2.0f + 0.75f * static_cast<float>(run % 5); // 2 to 5 m
                const double  ang   = b * kPi / 4.0;
                const double  e     = offsets[oi] * PortableMath::cos(ang);
                const double  n     = offsets[oi] * PortableMath::sin(ang);
                const Oval::TrackModel stored = Replay::shiftedModel(Replay::truthModel(track), -e, -n);

                TraceGen::Generator g(track, metresHdop(noisy(sigma)), 1000u + run);
                g.begin(static_cast<float>(startM / g.laneLengthM(lane)), lane);
                g.runLaps(4, runner(3.5f + 0.1f * (run % 20)));
                g.run(40.0, runner());
                const TraceGen::Trace tr = g.finish();
                const Replay::TrackerResult r = Replay::runTracker(tr, table, Oval::Config(), &stored);

                const std::string where = "offset " + std::to_string(offsets[oi]) + " m bearing " +
                                          std::to_string(45 * b) + " start " + std::to_string(startM) + " sigma " +
                                          std::to_string(sigma);
                EXPECT_TRUE(distanceRight(tr, r, kStoredLineTolM)) << where;
                EXPECT_EQ(modeChanges(r), 0u) << "no off-track drop: " << where;
                EXPECT_TRUE(r.alignment.done) << where;
                EXPECT_FALSE(r.alignment.abandoned) << where;

                endM[oi].push_back(r.alignment.endM);
                endS[oi].push_back(Oval::msDiff(r.alignment.endTMs, tr.startMs) / 1000.0);
                if (r.lineAt != SIZE_MAX && r.lineAt > tr.startIndex) {
                    // GPS distance while lining up, against the distance run.
                    gpsErr[oi].push_back(r.total[r.lineAt - 1] - tr.truePhysM[r.lineAt - 1]);
                    const std::vector<double> err = Replay::lineErrors(tr, r);
                    worst[oi].push_back(worstAbs(err));
                    if (!err.empty()) {
                        finalErr[oi].push_back(err.back());
                    }
                }
                // The offset found against the true one (the day's offset plus
                // the GPS drift at the end of lining up).
                if (r.alignedAt != SIZE_MAX) {
                    const double de = r.alignment.offset.x - (e + tr.offsetE[r.alignedAt]);
                    const double dn = r.alignment.offset.y - (n + tr.offsetN[r.alignedAt]);
                    residual[oi].push_back(std::sqrt(de * de + dn * dn));
                }
            }
        }
    }
    std::vector<double> allWorst, allFinal;
    for (int oi = 0; oi < 4; ++oi) {
        allWorst.insert(allWorst.end(), worst[oi].begin(), worst[oi].end());
        for (double x : finalErr[oi]) {
            allFinal.push_back(std::fabs(x));
        }
        char label[80];
        std::printf("[ visit    ] offset %.0f m: lined up after %.0f m (%.0f to %.0f), %.0f s on average\n", offsets[oi],
                    mean(endM[oi]), percentile(endM[oi], 0.0), percentile(endM[oi], 1.0), mean(endS[oi]));
        std::snprintf(label, sizeof label, "offset %.0f m: offset error at end (m)", offsets[oi]);
        printStats(label, residual[oi]);
        std::snprintf(label, sizeof label, "offset %.0f m: GPS dist. lining up (m)", offsets[oi]);
        printStats(label, gpsErr[oi]);
        std::snprintf(label, sizeof label, "offset %.0f m: worst |error| on line (m)", offsets[oi]);
        printStats(label, worst[oi]);
        std::snprintf(label, sizeof label, "offset %.0f m: error on line at end (m)", offsets[oi]);
        printStats(label, finalErr[oi]);
    }
    // Most runs do far better than the worst allowed: over the four seed
    // sets the 95th percentile of the worst error came to 17 to 19 m, and of
    // the error at the end (where the swing round the lap mostly cancels) to
    // 10 to 12 m.
    printStats("all offsets: worst |error| on line (m)", allWorst);
    printStats("all offsets: |error| on line at end (m)", allFinal);
    EXPECT_LE(percentile(allWorst, 0.95), 25.0) << "worst error on the line, 95th percentile";
    EXPECT_LE(percentile(allFinal, 0.95), 14.0) << "error on the line at the end, 95th percentile";
}

// A large offset is found as soon as it can be: across the first bend.
// Settling by noise level, for the report.
TEST(ReturnVisit, AlignmentSettling)
{
    const Oval::LaneTable table = Oval::LaneTable::outdoor();
    for (float sigma : {2.0f, 3.5f, 5.0f}) {
        for (double offset : {0.0, 5.0, 10.0, 20.0}) {
            std::vector<double> settleM, err;
            for (int b = 0; b < 8; ++b) {
                TraceGen::Track track;
                track.headingDeg = static_cast<float>(23.0 * b + offset);
                const double ang = b * kPi / 4.0 + 0.3;
                const double e = offset * PortableMath::cos(ang), n = offset * PortableMath::sin(ang);
                const Oval::TrackModel stored = Replay::shiftedModel(Replay::truthModel(track), -e, -n);
                TraceGen::Generator g(track, noisy(sigma), 77u + b);
                g.begin(0.05f * b, 3);
                g.runLaps(2, runner(4.5f));
                const TraceGen::Trace tr = g.finish();
                // Settled: the offset in use within 1.5 m of the true one, and staying so.
                size_t settled = SIZE_MAX;
                const Replay::TrackerResult r = Replay::runTracker(tr, table, Oval::Config(), &stored,
                    [&](size_t i, Tracker& t) {
                        const double de = t.driftOffset().x - (e + tr.offsetE[i]);
                        const double dn = t.driftOffset().y - (n + tr.offsetN[i]);
                        const bool   ok = std::sqrt(de * de + dn * dn) <= 1.5;
                        if (ok && settled == SIZE_MAX) {
                            settled = i;
                        } else if (!ok) {
                            settled = SIZE_MAX; // not staying so: from the next time within
                        }
                    });
                EXPECT_EQ(modeChanges(r), 0u);
                EXPECT_EQ(r.decreases, 0u);
                if (settled != SIZE_MAX) {
                    settleM.push_back(tr.truePhysM[settled]);
                }
                ASSERT_NE(r.alignedAt, SIZE_MAX) << "lining up finished";
                err.push_back(std::sqrt(std::pow(r.alignment.offset.x - (e + tr.offsetE[r.alignedAt]), 2.0)
                                        + std::pow(r.alignment.offset.y - (n + tr.offsetN[r.alignedAt]), 2.0)));
            }
            std::printf("[ settle   ] noise %.1f m, offset %4.1f m: within 1.5 m after %5.0f m (worst %5.0f m, %zu of 8); error at the end of lining up: mean %.2f m, worst %.2f m\n",
                        sigma, offset, mean(settleM), percentile(settleM, 1.0), settleM.size(), mean(err),
                        percentile(err, 1.0));
            // Seed sets 0 to 3: the error at the end of lining up is at most
            // 0.67 of the noise on average and 1.56 of it at worst (2.39, 5.11
            // and 7.80 m at 2, 3.5 and 5 m), whatever the offset; at 2 m noise
            // 4 to 8 of the 8 runs settle within 1.5 m and stay so. At 3.5 and
            // 5 m noise 1.5 m is inside the noise: 1 to 8 settle, printed only.
            EXPECT_LE(mean(err), sigma) << "noise " << sigma << ", offset " << offset << ": mean error after lining up";
            EXPECT_LE(percentile(err, 1.0), 2.0 * sigma)
                << "noise " << sigma << ", offset " << offset << ": worst error after lining up";
            if (sigma == 2.0f) {
                EXPECT_GE(settleM.size(), 3u) << "offset " << offset << ": runs settled within 1.5 m";
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Running direction
// ---------------------------------------------------------------------------

TEST(ReturnVisit, StoredTrackRunTheOtherWayRound)
{
    // The generator runs anticlockwise: storing the track as clockwise is
    // the same as the runner going round the other way on the day. The
    // distance on the line is as on a track stored the right way round.
    const Oval::LaneTable table = Oval::LaneTable::outdoor();
    for (uint32_t seed : {3u, 5u, 8u, 13u}) {
        for (int runUp = 0; runUp < 2; ++runUp) {
            TraceGen::Track track;
            track.headingDeg = 30.0f * seed;
            const Oval::TrackModel stored = Replay::shiftedModel(Replay::truthModel(track), 3.0, -4.0).reversed();
            TraceGen::Generator g(track, noisy(3.0f), seed);
            g.begin(0.1f * seed, 2);
            if (runUp) {
                // Jog 35 m back behind the start point first, then run the laps.
                g.shuttle(20.0, 35.0f, 3.5f, true);
            }
            g.runLaps(4, runner());
            g.run(40.0, runner());
            const TraceGen::Trace tr = g.finish();
            const Replay::TrackerResult r = Replay::runTracker(tr, table, Oval::Config(), &stored);
            EXPECT_TRUE(distanceRight(tr, r, kStoredLineTolM)) << "seed " << seed << " run-up " << runUp;
            EXPECT_TRUE(r.alignment.done) << "seed " << seed;
            EXPECT_EQ(modeChanges(r), 0u) << "seed " << seed;
            std::printf("[ reverse  ] seed %u%s: on the line from %.0f m, worst error there %.1f m; "
                        "final %.1f m against %.1f m run\n",
                        seed, runUp ? " with a 35 m run-up" : "",
                        r.lineAt == SIZE_MAX ? -1.0 : r.total[r.lineAt], worstLineError(tr, r), r.finalTotal,
                        tr.truePhysM.back());
        }
    }
}

// ---------------------------------------------------------------------------
// The visit check
// ---------------------------------------------------------------------------

namespace {

// One visit: laps of the track as the GPS sees it that day, with a stored
// model or none; returns what the tracker made of it, and the trace in tr if
// given.
Replay::TrackerResult visit(const TraceGen::Track& seen, const Oval::TrackModel* stored, float sigma, uint32_t seed,
                            double laps = 6.0, TraceGen::Trace* trOut = nullptr)
{
    TraceGen::Generator g(seen, noisy(sigma), seed);
    g.begin(0.1f + 0.07f * (seed % 10), static_cast<uint8_t>(1 + seed % 4));
    g.runLaps(laps, runner());
    g.run(40.0, runner());
    const TraceGen::Trace tr = g.finish();
    if (trOut != nullptr) {
        *trOut = tr;
    }
    return Replay::runTracker(tr, Oval::LaneTable::outdoor(), Oval::Config(), stored);
}

// The day's offset is applied by moving the track the GPS sees: a visit on a
// day with offset (e, n) is a run on the true track moved by (e, n), and the
// store keeps what each visit fitted.
TraceGen::Track movedTrack(const TraceGen::Track& t, double e, double n)
{
    Oval::LocalFrame f;
    f.setOrigin(t.centreLat, t.centreLon);
    TraceGen::Track m = t;
    f.toLatLon(Oval::Vec2{static_cast<float>(e), static_cast<float>(n)}, m.centreLat, m.centreLon);
    return m;
}

} // namespace

TEST(ReturnVisit, SameTrackOnLaterVisitsBlendsInAndSettles)
{
    // Ten sequences of eight visits, each day with its own GPS offset (drawn
    // from a normal distribution of 3 m per axis). The first locks and saves; each later
    // one agrees and is blended in. The stored centre's error against the
    // true track shrinks, and so does its spread across the sequences. Each
    // visit is measured on the line: the first on its own fit, the later
    // ones on the stored track.
    std::mt19937 rng(PortableRandom::seeded(99));
    PortableRandom::Normal day(0.0, 3.0);
    const int kVisits = 8;
    std::vector<double> centreErr[kVisits], headErr[kVisits], rErr[kVisits], worst;
    int updated = 0, unchanged = 0, replaced = 0;
    for (int sq = 0; sq < 10; ++sq) {
        TraceGen::Track truth;
        truth.headingDeg  = 11.0f + 17.0f * sq;
        truth.kerbRadiusM = 35.5f + 0.25f * sq;
        Oval::TrackStore store;
        uint8_t number = 0;
        for (int v = 0; v < kVisits; ++v) {
            const double e = day(rng), n = day(rng);
            const TraceGen::Track seen = movedTrack(truth, e, n);
            const Oval::TrackRecord* rec = number ? store.find(number) : nullptr;
            const Oval::TrackModel stored = rec ? rec->model() : Oval::TrackModel();
            TraceGen::Trace tr;
            const Replay::TrackerResult r =
                visit(seen, rec ? &stored : nullptr, 2.5f + 0.25f * (v % 4), 300u + 31u * sq + v, 6.0, &tr);
            EXPECT_EQ(r.decreases, 0u) << "sequence " << sq << " visit " << v + 1;
            EXPECT_NE(r.lineAt, SIZE_MAX) << "sequence " << sq << " visit " << v + 1;
            worst.push_back(worstLineError(tr, r));
            const Oval::TrackStore::Applied a = store.apply(r.outcome, number, 1760000000u + 86400u * v);
            if (v == 0) {
                ASSERT_EQ(r.outcome.kind, StoreOutcome::Kind::New) << "sequence " << sq;
                number = a.number;
            } else {
                updated += r.outcome.kind == StoreOutcome::Kind::Updated ? 1 : 0;
                unchanged += r.outcome.kind == StoreOutcome::Kind::Unchanged ? 1 : 0;
                replaced += r.outcome.kind == StoreOutcome::Kind::Replaced ? 1 : 0;
                if (r.outcome.kind == StoreOutcome::Kind::Replaced) {
                    std::printf("[ blend    ] replaced: sequence %d visit %d: heading %.2f R %.2f centre %.2f scale "
                                "ratio %.2f\n",
                                sq, v + 1, r.visit.headingDeg, r.visit.radiusM, r.visit.centreM, r.visit.scaleRatio);
                }
                EXPECT_NE(r.outcome.kind, StoreOutcome::Kind::New);
            }
            rec = store.find(number);
            ASSERT_NE(rec, nullptr);
            Oval::LocalFrame f;
            f.setOrigin(truth.centreLat, truth.centreLon);
            centreErr[v].push_back(Oval::length(f.toLocal(rec->lat, rec->lon)));
            double dh = std::fmod(std::fabs(rec->headingDeg - std::fmod(truth.headingDeg, 180.0f)), 180.0);
            headErr[v].push_back(dh > 90.0 ? 180.0 - dh : dh);
            rErr[v].push_back(std::fabs(rec->kerbRadiusM - truth.kerbRadiusM));
        }
    }
    std::printf("[ blend    ] later visits: %d updated, %d unchanged, %d replaced\n", updated, unchanged, replaced);
    for (int v = 0; v < kVisits; ++v) {
        std::printf("[ blend    ] after visit %d: centre error mean %.2f m (worst %.2f), heading %.2f deg, R %.2f m\n",
                    v + 1, mean(centreErr[v]), percentile(centreErr[v], 1.0), mean(headErr[v]), mean(rErr[v]));
    }
    printStats("visits: worst |error| on the line (m)", worst);
    // Over the four seed sets: 49 to 64 of the 70 updated, and 1 to 5
    // replaced, each with the visit's fit spread over half as wide again as
    // the stored one's (its scale ratio) though the track is the same.
    EXPECT_GE(updated, 45) << "most later visits agree and are blended in";
    EXPECT_LE(replaced, 6) << "later visits that replaced the same track";
    EXPECT_LT(mean(centreErr[kVisits - 1]), mean(centreErr[0])) << "the stored centre settles";
    EXPECT_LT(percentile(centreErr[kVisits - 1], 1.0), percentile(centreErr[0], 1.0));
    EXPECT_LT(mean(rErr[kVisits - 1]), mean(rErr[0]) + 0.05);
    EXPECT_LE(percentile(worst, 1.0), kStoredLineTolM);
}

TEST(ReturnVisit, ChangedTrackReplacesTheStoredOne)
{
    // Resurfacing with a different bend radius, or a poor first calibration
    // (heading 6 degrees out): the visit's locked fit replaces the stored
    // one, keeping its number, and the rest of the run uses the new fit.
    for (int c = 0; c < 2; ++c) {
        for (uint32_t seed : {41u, 42u, 43u}) {
            TraceGen::Track truth;
            truth.headingDeg  = 20.0f + 10.0f * seed;
            truth.kerbRadiusM = c == 0 ? 38.0f : 36.5f;
            Oval::TrackModel stored = Replay::truthModel(truth);
            stored = c == 0 ? Oval::TrackModel::fromGeo(stored.centreLat(), stored.centreLon(), stored.headingDeg(),
                                                        35.0f, false, 50.0f)
                            : Oval::TrackModel::fromGeo(stored.centreLat(), stored.centreLon(),
                                                        stored.headingDeg() + 6.0f, 36.5f, false, 50.0f);
            TraceGen::Trace tr;
            const Replay::TrackerResult r = visit(truth, &stored, 3.0f, seed, 6.0, &tr);
            EXPECT_EQ(r.outcome.kind, StoreOutcome::Kind::Replaced)
                << (c == 0 ? "R changed" : "heading out") << " seed " << seed << ": heading " << r.visit.headingDeg
                << " R " << r.visit.radiusM << " centre " << r.visit.centreM << " scale " << r.visit.scaleRatio;
            EXPECT_TRUE(r.outcome.model.hasGeo());
            EXPECT_NEAR(r.outcome.model.kerbRadiusM(), truth.kerbRadiusM, 1.2f);
            // The heading the track is replaced with, against the truth (a
            // track's heading is the same turned half round): seed sets 0
            // to 3, up to 0.95 degrees out where the stored one was 6 out,
            // 0.98 where the radius changed.
            double dh = std::fmod(std::fabs(r.outcome.model.headingDeg() - Replay::truthModel(truth).headingDeg()), 180.0);
            dh = dh > 90.0 ? 180.0 - dh : dh;
            EXPECT_LT(dh, 1.5) << (c == 0 ? "R changed" : "heading out") << " seed " << seed << ": the new heading";
            EXPECT_EQ(r.decreases, 0u);
            EXPECT_NE(r.lineAt, SIZE_MAX);
            std::printf("[ replace  ] %s seed %u: heading %.2f deg, R %.2f m, centre %.2f m, scale ratio %.2f; "
                        "worst error on the line %.1f m, final %.1f m against %.1f m expected\n",
                        c == 0 ? "R 35 stored, 38 real" : "heading 6 deg out", seed, r.visit.headingDeg,
                        r.visit.radiusM, r.visit.centreM, r.visit.scaleRatio, worstLineError(tr, r), r.finalTotal,
                        Replay::expectedTotal(tr, r, tr.samples.size() - 1));

            // The store keeps the number.
            Oval::TrackStore st;
            const uint8_t n = st.saveNew(stored, Oval::FitQuality{3.0f, 0.5f}, 1u).number;
            const auto a = st.apply(r.outcome, n, 2u);
            EXPECT_EQ(a.kind, StoreOutcome::Kind::Replaced);
            EXPECT_EQ(a.number, n);
            EXPECT_EQ(st.count(), 1);
        }
    }
}

TEST(ReturnVisit, WrongPickOfANearbyTrack)
{
    // Two tracks whose centres are within 150 m: the stored one is picked,
    // but the runner is on the other. It is dropped (lining up fails, or it
    // is found turned from the track run), the run calibrates from scratch,
    // and its locked fit is a new track. 40 m apart and turned 50 degrees it
    // is another track beside it (a warm-up track beside the main one), not
    // the picked one badly stored, and both are kept. The distance: what was
    // measured while the wrong track was in use stays, then GPS distance
    // until the run's own first fit, then that fit's line, so nothing run is
    // lost: the total is at least the distance run, less what the line may
    // miss by.
    for (double apart : {120.0, 40.0}) {
        for (uint32_t seed : {7u, 8u, 9u}) {
            TraceGen::Track real;
            real.headingDeg = 15.0f * seed;
            TraceGen::Track other = movedTrack(real, apart * PortableMath::cos(0.7 * seed), apart * PortableMath::sin(0.7 * seed));
            other.headingDeg = real.headingDeg + 50.0f;
            const Oval::TrackModel stored = Replay::truthModel(other);
            TraceGen::Trace tr;
            const Replay::TrackerResult r = visit(real, &stored, 3.0f, seed, 6.0, &tr);
            const std::string where = std::to_string(static_cast<int>(apart)) + " m seed " + std::to_string(seed);
            EXPECT_TRUE(r.alignment.abandoned) << where;
            EXPECT_EQ(r.finalStage, Tracker::CalStage::Locked) << where;
            EXPECT_EQ(r.outcome.kind, StoreOutcome::Kind::New) << where;
            EXPECT_EQ(r.decreases, 0u) << where;
            ASSERT_NE(r.lockedAt, SIZE_MAX) << where;
            // The run's own line, from the first reading on it after its
            // fit, against the distance run since.
            size_t own = r.lockedAt;
            while (own < tr.samples.size() && !r.onLine[own]) {
                ++own;
            }
            ASSERT_LT(own, tr.samples.size()) << "never on the run's own line: " << where;
            double ownWorst = 0.0;
            for (size_t i = own + 1; i < tr.samples.size(); ++i) {
                const double e = (static_cast<double>(r.total[i]) - r.total[own]) - (tr.truePhysM[i] - tr.truePhysM[own]);
                ownWorst = std::max(ownWorst, std::fabs(e));
            }
            EXPECT_LE(ownWorst, kStoredLineTolM) << "on the run's own line: " << where;
            const double lostM = tr.truePhysM.back() - r.finalTotal;
            EXPECT_LE(lostM, kStoredLineTolM) << "distance lost: " << where << ", on the line from reading "
                                              << r.lineAt << ", the wrong track dropped "
                                              << (r.alignment.turned ? "as turned" : "lining up") << " at "
                                              << (r.alignment.turned ? r.alignment.dropM : r.alignment.endM) << " m";
            std::printf("[ wrongpick] %.0f m apart, seed %u: dropped %s after %.0f m (offset %.1f m, scale %.1f m), "
                        "own line from %.0f m, worst error there %.1f m; final %.1f m against %.1f m run\n",
                        apart, seed, r.alignment.turned ? "as turned" : "lining up",
                        r.alignment.turned ? r.alignment.dropM : r.alignment.endM, Oval::length(r.alignment.offset),
                        r.alignment.scaleM, r.total[own], ownWorst, r.finalTotal, tr.truePhysM.back());
        }
    }
}

TEST(ReturnVisit, RunThatNeverLocksChangesNothing)
{
    TraceGen::Track truth;
    truth.headingDeg = 70.0f;
    const Oval::TrackModel stored = Replay::shiftedModel(Replay::truthModel(truth), 4.0, 2.0);
    // Two laps: lined up and used, but the visit check fits only at lap 3
    // (calVisitLaps), so the visit's calibration never locks.
    TraceGen::Trace tr;
    Replay::TrackerResult r = visit(truth, &stored, 3.0f, 5u, 2.0, &tr);
    EXPECT_TRUE(r.alignment.done);
    EXPECT_FALSE(r.visit.done);
    EXPECT_TRUE(distanceRight(tr, r, kStoredLineTolM));
    EXPECT_EQ(r.outcome.kind, StoreOutcome::Kind::Unchanged);
    EXPECT_FALSE(r.outcome.model.isValid());

    Oval::TrackStore st;
    const uint8_t n = st.saveNew(stored, Oval::FitQuality{3.0f, 0.5f}, 100u).number;
    const Oval::TrackRecord* was = st.find(n);
    ASSERT_NE(was, nullptr);
    const Oval::TrackRecord before = *was;
    const auto a = st.apply(r.outcome, n, 200u);
    EXPECT_EQ(a.kind, StoreOutcome::Kind::Unchanged);
    const Oval::TrackRecord* now = st.find(n);
    ASSERT_NE(now, nullptr);
    const Oval::TrackRecord& after = *now;
    EXPECT_EQ(after.lat, before.lat);
    EXPECT_EQ(after.lon, before.lon);
    EXPECT_EQ(after.headingDeg, before.headingDeg);
    EXPECT_EQ(after.kerbRadiusM, before.kerbRadiusM);
    EXPECT_EQ(after.fits, before.fits);
    EXPECT_EQ(after.uses, before.uses + 1);
    EXPECT_EQ(after.lastUsedS, 200u);

    // A wrong pick, and under a lap: no fit, so nothing at all.
    TraceGen::Track other = movedTrack(truth, 120.0, 0.0);
    const Oval::TrackModel far = Replay::truthModel(other);
    r = visit(truth, &far, 3.0f, 6u, 0.8);
    EXPECT_TRUE(r.alignment.abandoned);
    EXPECT_EQ(r.outcome.kind, StoreOutcome::Kind::None);

    // No stored track, under a lap: nothing either.
    r = visit(truth, nullptr, 3.0f, 7u, 0.8);
    EXPECT_EQ(r.outcome.kind, StoreOutcome::Kind::None);
}

TEST(ReturnVisit, PrimedPositionFindsTheStoredTrack)
{
    // Recognition uses the averaged pre-run position (Session::prime).
    TraceGen::Track truth;
    TraceGen::Generator g(truth, noisy(3.0f), 12);
    g.begin(0.3f, 1);
    g.runLaps(0.2, runner());
    const TraceGen::Trace tr = g.finish();
    Oval::Session s;
    double lat = 0.0, lon = 0.0;
    EXPECT_FALSE(s.primedPosition(lat, lon));
    for (size_t i = 0; i < tr.startIndex; ++i) {
        s.prime(tr.samples[i]);
    }
    ASSERT_TRUE(s.primedPosition(lat, lon));
    Oval::LocalFrame f;
    f.setOrigin(tr.startLat, tr.startLon);
    EXPECT_LT(Oval::length(f.toLocal(lat, lon)), 6.0f) << "the averaged primed fixes sit near the start point";

    Oval::TrackStore st;
    st.saveNew(Replay::truthModel(truth), Oval::FitQuality(), 1u);
    st.saveNew(Replay::truthModel(movedTrack(truth, 2000.0, 0.0)), Oval::FitQuality(), 2u);
    const Oval::TrackRecord* rec = st.findNear(lat, lon);
    ASSERT_NE(rec, nullptr);
    EXPECT_EQ(rec->number, 1);

    // And the Session started there picks it.
    Oval::Session run;
    for (size_t i = 0; i < tr.startIndex; ++i) {
        run.prime(tr.samples[i]);
    }
    ASSERT_TRUE(run.start(tr.startMs, 1, Oval::LaneTable::outdoor(), &st));
    EXPECT_EQ(run.segment(), Oval::Session::Segment::Track);
    EXPECT_EQ(run.trackNumber(), 1);
}
