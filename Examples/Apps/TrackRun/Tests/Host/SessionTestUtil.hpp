// Shared helpers for the Session tests: road routes to and from a
// track, road shapes that must not look like a track, a stored track with a
// day's GPS offset, and checks on a Session replay.
#pragma once

#include "OvalTestUtil.hpp"
#include "Replay.hpp"
#include "TraceGen.hpp"

#include "Oval/Session.hpp"
#include "Oval/TrackStore.hpp"

#include <cmath>
#include <random>
#include <utility>
#include <vector>

namespace SessionTest {

using TraceGen::Pt;

constexpr double kPi = 3.141592653589793;

inline double distOf(Pt a, Pt b)
{
    return PortableMath::hypot(a.u - b.u, a.v - b.v);
}

inline double norm(Pt a)
{
    return PortableMath::hypot(a.u, a.v);
}

// Road legs going away from the track, from `from`, about lengthM long:
// corners every 150 to 450 m, never back within 250 m of the track's centre
// once past it.
inline std::vector<Pt> legsAway(Pt from, double headingRad, double lengthM, std::mt19937& rng)
{
    PortableRandom::Uniform leg(150.0, 450.0), turn(-1.2, 1.2), away(-0.8, 0.8);
    std::vector<Pt> pts;
    Pt     p = from;
    double h = headingRad, done = 0.0;
    while (done < lengthM) {
        const double l = std::min(leg(rng), lengthM - done + 1.0);
        Pt q{p.u + l * PortableMath::cos(h), p.v + l * PortableMath::sin(h)};
        if (norm(q) < 300.0 && !pts.empty()) {
            // Heading back towards the track: turn away from it instead.
            h = PortableMath::atan2(p.v, p.u) + away(rng);
            q = {p.u + l * PortableMath::cos(h), p.v + l * PortableMath::sin(h)};
        }
        pts.push_back(q);
        done += distOf(p, q);
        p = q;
        h += turn(rng);
    }
    return pts;
}

// The outward direction at a station, in track coordinates.
inline double outwardAt(const TraceGen::Generator& g, double tau, uint8_t lane)
{
    const Pt a = g.trackPointAt(tau, lane, 0.0);
    const Pt b = g.trackPointAt(tau, lane, 1.0);
    return PortableMath::atan2(b.v - a.v, b.u - a.u);
}

// A road from home (returned in `home`) to the track, lengthM long, coming
// onto lane's line at station tau from about 20 m outside, slightly before it.
inline std::vector<Pt> routeIn(const TraceGen::Generator& g, double tau, uint8_t lane, double lengthM,
                               std::mt19937& rng, Pt& home, double backM = 12.0, double outM = 22.0)
{
    // The last leg comes from backM before the entry along the lane and outM
    // outside it (12 m and 22 m by default).
    const Pt entry = g.trackPointAt(tau, lane, 0.0);
    const Pt gate  = g.trackPointAt(g.tauAfter(tau, lane, -backM), lane, outM);
    PortableRandom::Uniform wobble(-0.5, 0.5);
    std::vector<Pt> out = legsAway(gate, outwardAt(g, tau, lane) + wobble(rng), lengthM, rng);
    std::vector<Pt> route(out.rbegin(), out.rend());
    home = route.empty() ? gate : route.front();
    if (!route.empty()) {
        route.erase(route.begin());
    }
    route.push_back(gate);
    route.push_back(entry);
    return route;
}

// A road from where the runner is on the track, out across the lanes and
// away, lengthM long.
inline std::vector<Pt> routeOut(const TraceGen::Generator& g, uint8_t lane, double lengthM, std::mt19937& rng)
{
    const double tau = g.tauNow();
    const Pt     off = g.trackPointAt(tau, lane, 25.0);
    PortableRandom::Uniform wobble(-0.5, 0.5);
    std::vector<Pt> route{off};
    const std::vector<Pt> rest = legsAway(off, outwardAt(g, tau, lane) + wobble(rng), lengthM - 25.0, rng);
    route.insert(route.end(), rest.begin(), rest.end());
    return route;
}

// Closed road shapes, as polylines from (and back to) a point, `times` times.
inline std::vector<Pt> loopShape(const std::vector<Pt>& shape, Pt at, int times)
{
    std::vector<Pt> r;
    for (int k = 0; k < times; ++k) {
        for (const Pt& p : shape) {
            r.push_back({at.u + p.u, at.v + p.v});
        }
    }
    r.push_back({at.u + shape.front().u, at.v + shape.front().v});
    return r;
}

// A 400 m irregular park loop (TraceGen::parkLoopTrack), starting at its first point.
inline std::vector<Pt> parkLoop(double lapM = 400.0)
{
    const TraceGen::Track t = TraceGen::parkLoopTrack(lapM);
    std::vector<Pt> r;
    for (size_t i = 0; i < t.pathU.size(); i += 8) {
        r.push_back({t.pathU[i], t.pathV[i]});
    }
    return r;
}

// A circle (a roundabout), radiusM.
inline std::vector<Pt> circle(double radiusM)
{
    std::vector<Pt> r;
    for (int i = 0; i < 36; ++i) {
        const double a = -kPi / 2.0 + 2.0 * kPi * i / 36.0;
        r.push_back({radiusM * PortableMath::cos(a), radiusM + radiusM * PortableMath::sin(a)});
    }
    return r;
}

// A figure of eight: two lobes of radiusM either side of the start.
inline std::vector<Pt> figureEight(double radiusM)
{
    std::vector<Pt> r;
    for (int i = 0; i < 36; ++i) {
        const double a = 2.0 * kPi * i / 36.0;
        r.push_back({radiusM - radiusM * PortableMath::cos(a), radiusM * PortableMath::sin(a)});
    }
    for (int i = 0; i < 36; ++i) {
        const double a = 2.0 * kPi * i / 36.0;
        r.push_back({-radiusM + radiusM * PortableMath::cos(a), radiusM * PortableMath::sin(a)});
    }
    return r;
}

// A car park perimeter: a rectangle with square corners.
inline std::vector<Pt> carPark(double w, double h)
{
    return {{0.0, 0.0}, {w, 0.0}, {w, h}, {0.0, h}};
}

// The true track as stored on another day: today's GPS sits (eastM, northM)
// away from where it was then.
inline uint8_t storeTrack(Oval::TrackStore& store, const TraceGen::Track& tk, double eastM, double northM,
                          uint8_t lane = 0)
{
    const Oval::TrackModel truth  = Replay::truthModel(tk);
    const Oval::TrackModel stored = Replay::shiftedModel(truth, -eastM, -northM);
    Oval::FitQuality q;
    q.scaleM = 2.5f;
    q.shapeM = 0.2f;
    const Oval::TrackStore::SaveResult s = store.saveNew(stored, q, 1760000000u);
    if (lane != 0) {
        Oval::StoreOutcome o;
        o.kind = Oval::StoreOutcome::Kind::Unchanged;
        o.lane = lane;
        store.apply(o, s.number, 1760000001u);
    }
    return s.number;
}

// A track somewhere round Edinburgh, at a random heading and radius.
inline TraceGen::Track randomTrack(std::mt19937& rng)
{
    PortableRandom::Uniform u01(0.0, 1.0);
    TraceGen::Track tk;
    tk.centreLat   = 55.90 + 0.1 * u01(rng);
    tk.centreLon   = -3.30 + 0.2 * u01(rng);
    tk.headingDeg  = static_cast<float>(180.0 * u01(rng));
    tk.kerbRadiusM = static_cast<float>(35.0 + 3.0 * u01(rng));
    return tk;
}

inline TraceGen::Speed jog(float mps)
{
    TraceGen::Speed s = OvalTest::runner(mps);
    s.bendFactor = 1.0f;
    return s;
}

// The reading at (or just after) a time.
inline size_t sampleAtOrAfter(const TraceGen::Trace& tr, uint32_t tMs)
{
    for (size_t i = tr.startIndex; i < tr.samples.size(); ++i) {
        if (Oval::msDiff(tr.samples[i].tMs, tMs) >= 0) {
            return i;
        }
    }
    return tr.samples.size() - 1;
}

// The GPS distance (kernel total) added at reading i.
inline double gpsStep(const TraceGen::Trace& tr, size_t i)
{
    if (i == 0 || !std::isfinite(tr.samples[i].gpsDistM) || !std::isfinite(tr.samples[i - 1].gpsDistM)) {
        return 0.0;
    }
    return static_cast<double>(tr.samples[i].gpsDistM) - static_cast<double>(tr.samples[i - 1].gpsDistM);
}

// Between the Session's transitions and the true ones: the GPS distance and
// the track distance run there, and their difference.
struct Allowance {
    double gpsM        = 0.0;
    double trackM      = 0.0;
    double diffM       = 0.0;
    size_t transitions = 0;
};

inline Allowance allowance(const TraceGen::Trace& tr, const Replay::SessionResult& r)
{
    Allowance a;
    auto between = [&](size_t x, size_t y) {
        const size_t lo = std::min(x, y), hi = std::max(x, y);
        double gps = 0.0;
        for (size_t i = lo + 1; i <= hi; ++i) {
            gps += gpsStep(tr, i);
        }
        const double trk = tr.truePhysM[hi] - tr.truePhysM[lo];
        a.gpsM   += gps;
        a.trackM += trk;
        a.diffM  += std::fabs(gps - trk);
        ++a.transitions;
    };
    // The Session's changes go join, exit, join, exit: visit v's join is
    // change 2v and its exit 2v + 1.
    for (size_t v = 0; v < tr.visits.size() && 2 * v < r.changes.size(); ++v) {
        between(sampleAtOrAfter(tr, r.changes[2 * v].tMs), tr.visits[v].joinSample);
        if (tr.visits[v].exitMs != 0 && 2 * v + 1 < r.changes.size()) {
            between(sampleAtOrAfter(tr, r.changes[2 * v + 1].tMs), tr.visits[v].exitSample);
        }
    }
    return a;
}

// Each stretch the Session measured on the lane line (readings in a row with
// onLine set, in a Track segment): the track distance it added less the true
// distance run over it.
struct LineRun {
    size_t from  = 0;
    size_t to    = 0;
    double errM  = 0.0;
};

inline std::vector<LineRun> lineRuns(const TraceGen::Trace& tr, const Replay::SessionResult& r)
{
    std::vector<LineRun> out;
    size_t i = tr.startIndex;
    while (i < tr.samples.size()) {
        if (!r.onLine[i]) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j + 1 < tr.samples.size() && r.onLine[j + 1]) {
            ++j;
        }
        if (j > i) {
            LineRun lr;
            lr.from = i;
            lr.to   = j;
            lr.errM = (static_cast<double>(r.track[j]) - r.track[i]) - (tr.truePhysM[j] - tr.truePhysM[i]);
            out.push_back(lr);
        }
        i = j + 1;
    }
    return out;
}

// lineRuns(), each stretch cut at the time the Session left the track, if it
// did within it: an exit is placed back where the runner left (the Tracker's
// offTrackFromTMs()), and from there the readings are road, measured as GPS
// distance, though they were recorded on the line. An exit at a stretch's
// first reading leaves none of it.
inline std::vector<LineRun> keptLineRuns(const TraceGen::Trace& tr, const Replay::SessionResult& r)
{
    std::vector<LineRun> out;
    for (LineRun l : lineRuns(tr, r)) {
        for (size_t k = 0; k < r.changes.size(); ++k) {
            const size_t at = sampleAtOrAfter(tr, r.changes[k].tMs);
            if (r.changes[k].from == Oval::Session::Segment::Track && at >= l.from && at <= l.to) {
                l.to = at > l.from ? at - 1 : l.from;
            }
        }
        if (l.to > l.from) {
            l.errM = (static_cast<double>(r.track[l.to]) - r.track[l.from]) - (tr.truePhysM[l.to] - tr.truePhysM[l.from]);
            out.push_back(l);
        }
    }
    return out;
}

// The most a stretch measured on the line may end from the true distance run
// over it: kLineErrM and kLineErrFrac of the stretch. A stretch's error is
// the difference of the errors at its two ends, each a single reading's
// (95th percentile 9 to 11 m, about 28 m at worst in TrackerSweep_test.cpp);
// SessionSweep_test.cpp's 1,600 runs on four seed sets end stretches of up to
// 3.8 km within a metre of the truth on average, 95th percentile 8 to 12 m,
// the worst 23 m. A detour, a pause or a wrong lane counted adds 30 m or more.
constexpr double kLineErrM    = 20.0;
constexpr double kLineErrFrac = 0.01;

inline double lineAllowM(const TraceGen::Trace& tr, const LineRun& l)
{
    return kLineErrM + kLineErrFrac * (tr.truePhysM[l.to] - tr.truePhysM[l.from]);
}

// A track whose model is in use measures on the line from at most this far
// into the visit (from the reading the Session went onto it): a stored track
// from the reading after lining up ends (alignMaxM, 350 m, at the most), a
// track not stored from the first fit that passes the checks, at one to two
// laps' coverage. As SessionSweep_test.cpp's stats: worst seen 338 m and
// 867 m.
constexpr double kLineStartStoredM = 400.0;
constexpr double kLineStartNewM    = 1000.0;

// The first reading measured on the line in each Track segment, as metres
// run on the track from the reading the Session went onto it (a join it
// noticed reaches back before that reading); -1 for one never measured on
// it. A track from Start counts from Start.
inline std::vector<double> lineStartM(const TraceGen::Trace& tr, const Replay::SessionResult& r)
{
    std::vector<std::pair<size_t, size_t>> segs;
    if (tr.startLane != Oval::Session::kNoLane) {
        segs.push_back({tr.startIndex, r.changes.empty() ? tr.samples.size() : r.changeSample[0]});
    }
    for (size_t k = 0; k < r.changes.size(); ++k) {
        if (r.changes[k].segment == Oval::Session::Segment::Track) {
            segs.push_back({r.changeSample[k], k + 1 < r.changes.size() ? r.changeSample[k + 1] : tr.samples.size()});
        }
    }
    std::vector<double> out;
    for (const auto& sg : segs) {
        double m = -1.0;
        for (size_t i = sg.first; i < sg.second && m < 0.0; ++i) {
            if (r.onLine[i]) {
                m = tr.truePhysM[i] - tr.truePhysM[sg.first];
            }
        }
        out.push_back(m);
    }
    return out;
}

// The distances the Session should end with, given where it put its
// segments (its SegmentChanged times, which can be in the past): over each
// step it measured on the lane line (that reading and the one before both on
// the line, in a Track segment) the true distance run, and over every other
// step the GPS distance, paused readings left out. Road and track split as
// the segments do. The Session's own figures differ from these by the line's
// error (keptLineRuns()) and a few metres at each transition and pause. A
// join the Session noticed is replayed from where the runner came on, and the
// replay can reach the line; the readings it covers were recorded on the
// road, so they count here as GPS distance: replayM is the GPS distance less
// the true distance over them, by which the Session's figures can differ.
struct Expected {
    double road    = 0.0;
    double track   = 0.0;
    double replayM = 0.0;
    double total() const { return road + track; }
};

inline Expected expected(const TraceGen::Trace& tr, const Replay::SessionResult& r)
{
    using Seg = Oval::Session::Segment;
    // The Track segments, from each change onto a track to the next change,
    // and one from Start if the Session began on a track.
    std::vector<std::pair<uint32_t, uint32_t>> spans;
    for (size_t k = 0; k < r.changes.size(); ++k) {
        if (r.changes[k].segment == Seg::Track) {
            const uint32_t to = k + 1 < r.changes.size() ? r.changes[k + 1].tMs : 0xFFFFFFFFu;
            spans.push_back({r.changes[k].tMs, to});
        }
    }
    const bool fromStart = !r.segment.empty() && r.changes.empty()
                           && r.segment.back() == static_cast<uint8_t>(Seg::Track);
    if (fromStart || (!r.changes.empty() && r.changes[0].from == Seg::Track)) {
        spans.insert(spans.begin(), {tr.startMs, r.changes.empty() ? 0xFFFFFFFFu : r.changes[0].tMs});
    }
    auto onTrack = [&](uint32_t t) {
        for (const auto& s : spans) {
            if (Oval::msDiff(t, s.first) >= 0 && (s.second == 0xFFFFFFFFu || Oval::msDiff(s.second, t) > 0)) {
                return true;
            }
        }
        return false;
    };
    Expected e;
    for (size_t i = tr.startIndex + 1; i < tr.samples.size(); ++i) {
        const bool track = onTrack(tr.samples[i].tMs);
        double     step  = 0.0;
        if (track && r.onLine[i - 1] && r.onLine[i] && onTrack(tr.samples[i - 1].tMs)) {
            step = tr.truePhysM[i] - tr.truePhysM[i - 1];
        } else if (!tr.pausedAt[i]) {
            step = gpsStep(tr, i);
        }
        (track ? e.track : e.road) += step;
    }
    for (size_t k = 0; k < r.changes.size(); ++k) {
        if (r.changes[k].segment != Seg::Track) {
            continue;
        }
        const size_t from = sampleAtOrAfter(tr, r.changes[k].tMs);
        double       gps  = 0.0;
        for (size_t i = from + 1; i <= r.changeSample[k]; ++i) {
            gps += tr.pausedAt[i] ? 0.0 : gpsStep(tr, i);
        }
        e.replayM += std::fabs(gps - (tr.truePhysM[r.changeSample[k]] - tr.truePhysM[from]));
    }
    return e;
}

} // namespace SessionTest
