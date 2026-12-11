// The GPS precision figure is HDOP, not metres. A run with no HDOP behaves
// as the golden file records; the generator's HDOP is realistic and sets the
// noise; spells of poor HDOP on a straight and on a bend.
//
// The golden file data/hdop_unknown_golden.txt holds the scenarios below with
// every precision figure unknown: the distance at every third reading, where
// the line started, the calibration events, and the Session's segment
// changes. A run with no HDOP at all must keep giving the same results.
// Regenerate it only on purpose, with:
//
//   trackrun-host-tests.exe --gtest_also_run_disabled_tests --gtest_filter=*WriteUnknownHdopGolden*
#include "OvalTestUtil.hpp"
#include "SessionTestUtil.hpp"

#include <cstdarg>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>

using namespace OvalTest;

namespace {

#define TRACKRUN_UNKNOWN_PRECISION(s) ((s).hdop = -1.0f)

std::string goldenPath()
{
    return std::string(TRACE_DATA_DIR) + "/hdop_unknown_golden.txt";
}

void clearPrecision(TraceGen::Trace& tr)
{
    for (auto& s : tr.samples) {
        TRACKRUN_UNKNOWN_PRECISION(s);
    }
}

// Noise with no HDOP, so the white noise is the same at every reading.
TraceGen::Noise metresNoise(float sigmaM)
{
    TraceGen::Noise n = noisy(sigmaM);
    n.hdopModel = TraceGen::HdopModel::Unknown;
    return n;
}

// From scratch: calibration, the line from the first fit, a pause and a
// declared lane change.
TraceGen::Trace scratchScenario()
{
    TraceGen::Track track;
    track.headingDeg = 30.0f;
    TraceGen::Generator g(track, metresNoise(3.0f), 4242u);
    g.begin(0.1f, 3);
    g.runLaps(5.0, runner(5.0f));
    g.pause();
    g.stand(20.0);
    g.resume();
    g.changeLane(5);
    g.runLaps(4.0, runner(4.5f));
    g.run(40.0, runner(4.5f));
    TraceGen::Trace tr = g.finish();
    clearPrecision(tr);
    return tr;
}

// A stored track with a day's offset (lining up, drift tracking), and a
// move of four lanes the runner sets.
TraceGen::Trace storedScenario(TraceGen::Track& track)
{
    track.headingDeg = 110.0f;
    TraceGen::Generator g(track, metresNoise(2.5f), 777u);
    g.begin(0.6f, 1);
    g.runLaps(3.0, runner(5.0f));
    g.changeLane(5, 1.5f, true); // the runner sets lane 5
    g.runLaps(4.0, runner(5.0f));
    g.run(40.0, runner(5.0f));
    TraceGen::Trace tr = g.finish();
    clearPrecision(tr);
    return tr;
}

// Road and track in one run, through the Session: a road start, the runner
// setting a lane on reaching the track, five laps, then away on the road.
TraceGen::Trace sessionScenario()
{
    TraceGen::Track track;
    track.headingDeg = 60.0f;
    TraceGen::Generator g(track, metresNoise(3.0f), 5151u);
    std::mt19937 rng(5151u);
    const uint8_t  lane  = 4;
    const double   tauIn = 1.3;
    TraceGen::Pt   home;
    const std::vector<TraceGen::Pt> in = SessionTest::routeIn(g, tauIn, lane, 600.0, rng, home);
    g.beginAt(home, Oval::Session::kNoLane);
    g.road(in, SessionTest::jog(3.3f));
    g.joinTrack(tauIn, lane);
    g.setLane(lane);
    g.runLaps(5.0, runner(4.5f));
    g.leaveToRoad();
    g.road(SessionTest::routeOut(g, lane, 500.0, rng), SessionTest::jog(3.3f));
    TraceGen::Trace tr = g.finish();
    clearPrecision(tr);
    return tr;
}

void put(std::ostringstream& os, const char* fmt, ...)
{
    char    buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    os << buf;
}

// A Tracker replay: each event (reading, type, time, distance, mode), the
// reading the line started at and the distance there, the distance, mode and
// whether it is on the line at every third reading, and the end.
void writeTracker(std::ostringstream& os, const char* name, const Replay::TrackerResult& r)
{
    for (size_t k = 0; k < r.events.size(); ++k) {
        const auto& e = r.events[k];
        put(os, "%s ev %zu %d %u %.9g %d\n", name, r.eventSample[k], static_cast<int>(e.type), e.tMs, e.totalM,
            static_cast<int>(e.mode));
    }
    if (r.lineAt == SIZE_MAX) {
        put(os, "%s line -1 0\n", name);
    } else {
        put(os, "%s line %zu %.9g\n", name, r.lineAt, r.total[r.lineAt]);
    }
    for (size_t i = 0; i < r.total.size(); i += 3) {
        put(os, "%s tot %zu %.9g %d %d\n", name, i, r.total[i], r.mode[i], r.onLine[i]);
    }
    put(os, "%s end %.9g %d %d\n", name, r.finalTotal, static_cast<int>(r.finalMode), static_cast<int>(r.finalStage));
}

// A Session replay: each segment change (reading, from, to, time, total),
// each join, the total, road, track, segment and line at every third
// reading, and the end.
void writeSession(std::ostringstream& os, const char* name, const Replay::SessionResult& r)
{
    for (size_t k = 0; k < r.changes.size(); ++k) {
        const auto& e = r.changes[k];
        put(os, "%s seg %zu %d %d %u %.9g\n", name, r.changeSample[k], static_cast<int>(e.from),
            static_cast<int>(e.segment), e.tMs, e.totalM);
    }
    for (size_t k = 0; k < r.joins.size(); ++k) {
        const auto& e = r.joins[k];
        put(os, "%s join %zu %d %d %u %.9g\n", name, r.joinSample[k], e.trackNumber, e.lane, e.tMs, e.totalM);
    }
    for (size_t i = 0; i < r.total.size(); i += 3) {
        put(os, "%s stot %zu %.9g %.9g %.9g %d %d\n", name, i, r.total[i], r.road[i], r.track[i], r.segment[i],
            r.onLine[i]);
    }
    put(os, "%s send %.9g %.9g %.9g %d\n", name, r.finalTotal, r.finalRoad, r.finalTrack,
        static_cast<int>(r.finalStage));
}

std::string goldenText()
{
    std::ostringstream os;

    const TraceGen::Trace a = scratchScenario();
    writeTracker(os, "scratch", Replay::runTracker(a));

    TraceGen::Track track;
    const TraceGen::Trace b = storedScenario(track);
    const Oval::TrackModel stored = Replay::shiftedModel(Replay::truthModel(track), 6.0, -4.0);
    const Replay::TrackerResult rb = Replay::runTracker(b, Oval::LaneTable::outdoor(), Oval::Config(), &stored);
    writeTracker(os, "stored", rb);

    writeSession(os, "session", Replay::runSession(sessionScenario()));
    return os.str();
}

std::vector<std::string> fields(const std::string& line)
{
    std::istringstream is(line);
    std::vector<std::string> out;
    std::string f;
    while (is >> f) {
        out.push_back(f);
    }
    return out;
}

// One golden line against the same line now, field by field: the
// indices, event types, modes, segments and stages exactly; metres within
// kGoldenM, times within kGoldenMs. The Oval code's own float maths differs
// in the last digit from one maths library to another (glibc against
// Windows' UCRT: 678.785522 m against 678.785461 m), so a bit-exact file
// would hold only where it was written; any change in behaviour still shows.
constexpr double kGoldenM  = 0.001;
constexpr double kGoldenMs = 1.0;

// What each field after the first two of a line is: e exact, m metres, t
// milliseconds.
const char* fieldKinds(const std::string& kind)
{
    static const std::map<std::string, const char*> kinds = {
        {"ev", "eetme"},   {"line", "em"},       {"tot", "emee"},   {"end", "mee"},
        {"seg", "eeetm"},  {"join", "eeetm"},    {"stot", "emmmee"}, {"send", "mmme"},
    };
    const auto it = kinds.find(kind);
    return it == kinds.end() ? "" : it->second;
}

bool sameLine(const std::string& want, const std::string& got, std::string& why)
{
    const std::vector<std::string> a = fields(want), b = fields(got);
    if (a.size() != b.size() || a.size() < 2 || a[0] != b[0] || a[1] != b[1]) {
        why = "a different line";
        return false;
    }
    const std::string kinds = fieldKinds(a[1]);
    if (kinds.size() != a.size() - 2) {
        why = "an unknown line";
        return false;
    }
    for (size_t i = 2; i < a.size(); ++i) {
        const char k = kinds[i - 2];
        if (k == 'e') {
            if (a[i] != b[i]) {
                why = "field " + std::to_string(i) + " differs";
                return false;
            }
            continue;
        }
        // Both numbers to the end of the field, and finite: "nan" would pass
        // any tolerance.
        char*        endA = nullptr;
        char*        endB = nullptr;
        const double x    = std::strtod(a[i].c_str(), &endA);
        const double y    = std::strtod(b[i].c_str(), &endB);
        if (*endA != '\0' || *endB != '\0' || !std::isfinite(x) || !std::isfinite(y)) {
            why = "field " + std::to_string(i) + " is not a number";
            return false;
        }
        const double d = std::fabs(x - y);
        if (!(d <= (k == 'm' ? kGoldenM : kGoldenMs))) {
            why = "field " + std::to_string(i) + " is " + std::to_string(d) + (k == 'm' ? " m" : " ms") + " out";
            return false;
        }
    }
    return true;
}

} // namespace

TEST(Hdop, DISABLED_WriteUnknownHdopGolden)
{
    // The golden file's inputs are the default seed set's.
    ASSERT_EQ(PortableRandom::seedSet(), 0u) << "unset TRACKRUN_SEED_SET to write the golden file";
    // Written beside it and put in its place only when whole, so a failed
    // write leaves the old one.
    const std::string path = goldenPath();
    const std::string tmp  = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(f.good()) << tmp;
        f << goldenText();
        f.close();
        ASSERT_FALSE(f.fail()) << "writing " << tmp;
    }
    std::remove(path.c_str());
    ASSERT_EQ(std::rename(tmp.c_str(), path.c_str()), 0) << tmp << " to " << path;
}

// A run with no HDOP at all behaves exactly as the golden file records: every
// event and segment change, where the line started, and the distances at
// every third reading, to a millimetre and a millisecond (not to the last
// bit; see sameLine()).
TEST(Hdop, NoHdopAtAllMatchesGolden)
{
    if (PortableRandom::seedSet() != 0u) {
        GTEST_SKIP() << "the golden file's inputs are fixed: not run on another seed set";
    }
    std::ifstream f(goldenPath(), std::ios::binary);
    ASSERT_TRUE(f.good()) << goldenPath();
    std::stringstream want;
    want << f.rdbuf();
    std::istringstream a(want.str()), b(goldenText());
    std::string la, lb;
    size_t line = 0, diffs = 0, inexact = 0;
    std::string why;
    while (std::getline(a, la)) {
        ++line;
        if (!la.empty() && la.back() == '\r') {
            la.pop_back(); // a checkout may have given the file CRLF line endings
        }
        if (!std::getline(b, lb)) {
            ADD_FAILURE() << "the run is shorter than the golden file at line " << line;
            return;
        }
        inexact += la != lb ? 1 : 0;
        if (!sameLine(la, lb, why) && ++diffs <= 10) {
            ADD_FAILURE() << "line " << line << " (" << why << "): golden '" << la << "', now '" << lb << "'";
        }
    }
    std::printf("[ golden   ] %zu lines: %zu not bit for bit, %zu outside 1 mm and 1 ms\n", line, inexact, diffs);
    EXPECT_FALSE(std::getline(b, lb)) << "the run is longer than the golden file";
    EXPECT_EQ(diffs, 0u);
    EXPECT_GT(line, 700u);
}


// ---------------------------------------------------------------------------
// The generator's HDOP
// ---------------------------------------------------------------------------

// Realistic HDOP: 0.7 to 1.5, changing slowly, with a root mean square of
// 1.0 so the white noise keeps each test's noise band; random spells of 2 to
// 5 when asked for.
TEST(Hdop, GeneratorHdopIsRealistic)
{
    TraceGen::Track track;
    double sumSq = 0.0, maxStep = 0.0, sumStep = 0.0;
    size_t n = 0, inRange = 0;
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        TraceGen::Generator g(track, noisy(3.0f), seed);
        g.begin(0.0f, 1);
        g.runLaps(10.0, runner(5.0f));
        const TraceGen::Trace tr = g.finish();
        for (size_t i = 0; i < tr.samples.size(); ++i) {
            const float h = tr.samples[i].hdop;
            sumSq += static_cast<double>(h) * h;
            ++n;
            inRange += (h >= 0.7f && h <= 1.5f) ? 1 : 0;
            if (i > 0) {
                const double step = std::fabs(h - tr.samples[i - 1].hdop);
                maxStep = std::max(maxStep, step);
                sumStep += step;
            }
        }
    }
    const double rms = std::sqrt(sumSq / n);
    std::printf("[ hdop     ] realistic: %zu readings, root mean square %.3f, %zu outside 0.7 to 1.5; change "
                "a second %.3f on average, at most %.2f\n", n, rms, n - inRange, sumStep / n, maxStep);
    EXPECT_NEAR(rms, 1.0, 0.03);
    EXPECT_EQ(inRange, n);
    // Slow: given to 0.1, it changes by a step about one second in five, and
    // never by more than two steps at once.
    EXPECT_LT(sumStep / n, 0.03);
    EXPECT_LE(maxStep, 0.2 + 1e-5);

    // Random spells.
    TraceGen::Noise sp = noisy(3.0f);
    sp.hdopSpellsPerHour = 6.0f;
    double spellSq = 0.0;
    size_t spellN = 0, spells = 0;
    for (uint32_t seed = 1; seed <= 20; ++seed) {
        TraceGen::Generator g(track, sp, seed);
        g.begin(0.0f, 1);
        g.runLaps(10.0, runner(5.0f));
        const TraceGen::Trace tr = g.finish();
        bool in = false;
        for (size_t i = 0; i < tr.samples.size(); ++i) {
            const float h = tr.samples[i].hdop;
            EXPECT_TRUE(h >= 0.7f && h <= 5.0f) << h;
            const bool spell = h >= 2.0f;
            spells += (spell && !in) ? 1 : 0;
            in = spell;
            if (spell) {
                spellSq += static_cast<double>(h) * h;
                ++spellN;
            }
        }
    }
    std::printf("[ hdop     ] random spells at 6 an hour: %zu in 20 runs of 10 laps, %zu readings, root mean "
                "square HDOP %.2f\n", spells, spellN, std::sqrt(spellSq / spellN));
    EXPECT_GT(spells, 5u);
    EXPECT_GT(std::sqrt(spellSq / spellN), 2.5);
}

// A reading's white noise is the noise at HDOP 1 times its HDOP, so poor
// spells really are noisier.
TEST(Hdop, GeneratorNoiseFollowsTheHdop)
{
    // Standing still with no drift, the noise drawn afresh each reading (no
    // wander) and not held: every reading's error is its white noise.
    TraceGen::Track track;
    TraceGen::Noise white = noisy(3.0f, 0.0f);
    white.posSigmaM   = 3.0f;
    white.posTauS     = 0.0f;
    white.whiteSigmaM = 0.0f;
    white.staticHold  = false;
    double sq[2] = {0.0, 0.0}, hsq[2] = {0.0, 0.0};
    size_t cnt[2] = {0, 0};
    for (uint32_t seed = 1; seed <= 10; ++seed) {
        TraceGen::Generator g(track, white, seed);
        g.begin(0.0f, 1);
        g.stand(120.0);
        g.poorHdop(true, 3.0f, 5.0f);
        g.stand(120.0);
        g.poorHdop(false);
        const TraceGen::Trace tr = g.finish();
        Oval::LocalFrame f;
        f.setOrigin(tr.startLat, tr.startLon);
        for (size_t i = tr.startIndex; i < tr.samples.size(); ++i) {
            const Oval::Vec2 p = f.toLocal(tr.samples[i].lat, tr.samples[i].lon);
            const int k = tr.samples[i].hdop >= 3.0f ? 1 : 0;
            sq[k] += 0.5 * (static_cast<double>(p.x) * p.x + static_cast<double>(p.y) * p.y);
            hsq[k] += static_cast<double>(tr.samples[i].hdop) * tr.samples[i].hdop;
            ++cnt[k];
        }
    }
    for (int k = 0; k < 2; ++k) {
        const double perAxis = std::sqrt(sq[k] / cnt[k]);
        const double hdopRms = std::sqrt(hsq[k] / cnt[k]);
        std::printf("[ hdop     ] %s: HDOP %.2f, white noise %.2f m an axis (3 m x HDOP: %.2f m)\n",
                    k ? "poor spell" : "normal", hdopRms, perAxis, 3.0 * hdopRms);
        EXPECT_NEAR(perAxis / (3.0 * hdopRms), 1.0, 0.1);
    }
}


// ---------------------------------------------------------------------------
// Poor-HDOP spells
// ---------------------------------------------------------------------------

namespace {

enum class Place { Straight, Bend };

const char* placeName(Place p)
{
    return p == Place::Straight ? "straight" : "bend";
}

struct SpellRun {
    TraceGen::Track track;
    TraceGen::Trace trace;
    size_t          spellFrom = 0; // readings in the spell
    size_t          spellTo   = 0;
};

// Seven laps from Start 20 m into the home straight, with a spell of HDOP 3
// to 5 lasting durS centred on the back straight or the second bend, in lap
// spellLap.
SpellRun spellRun(Place place, double durS, int spellLap, uint8_t lane, float sigma, uint32_t seed)
{
    SpellRun out;
    TraceGen::Track& track = out.track;
    track.headingDeg  = 17.0f * static_cast<float>(seed % 20);
    track.kerbRadiusM = 35.5f + 0.25f * static_cast<float>(seed % 9);
    TraceGen::Generator g(track, noisy(sigma), seed);
    const double L = g.laneLengthM(lane);
    // The straights are the same in every lane; the bends take the rest.
    const double S = (400.0 - 2.0 * 3.141592653589793 * (track.kerbRadiusM + 0.30)) / 2.0;
    const double B = (L - 2.0 * S) / 2.0;
    const double startArc = 20.0;
    const double toCentre = place == Place::Straight ? S + B + 0.5 * S - startArc + (spellLap - 1) * L
                                                     : 2.0 * S + B + 0.5 * B - startArc + (spellLap - 1) * L;
    const float  mps  = 5.0f;
    const double half = 0.5 * durS * mps;

    g.begin(static_cast<float>(startArc / L), lane);
    g.run(toCentre - half, runner(mps));
    out.spellFrom = g.finish().samples.size(); // finish() copies; the run carries on
    g.poorHdop(true, 3.0f, 5.0f);
    g.run(2.0 * half, runner(mps));
    g.poorHdop(false);
    out.spellTo = g.finish().samples.size();
    g.run(7.0 * L - toCentre - half + 40.0, runner(mps));
    out.trace = g.finish();
    return out;
}

// How far the distance on the line may stray from the true distance run:
// before a spell of poor HDOP, since the line started; from 10 readings
// after it, since then. In the spell about half the readings have an HDOP
// over maxHdop and are not used, so nothing can be credited across a run of
// them until the next good one; over more than maxCrossGapMs the way is the
// odometer's. Over the four seed sets every run stayed under 16 m.
constexpr double kSpellLineTolM = 25.0;
// Over the spell, to 10 readings after it, Track Run's error against Run's
// (the odometer over the same readings): no worse, give or take the lane
// line's own noise.
constexpr double kSpellRunTolM = 15.0;

} // namespace

// Spells of HDOP 3 to 5 for 20 to 60 s on a straight and on a bend, in lap 2
// (while calibrating) and lap 5 (calibrated), from scratch and on a stored
// track: the distance never goes down, over the spell is no worse than Run's,
// stays with the distance run away from it, and calibration still locks (or
// the stored track stays lined up). A spell of 60 s at 5 m/s with every
// reading unusable is a gap of 300 m, more than half a lap. Over the spell,
// across the four seed sets: Run +7 to +50 m; Track Run -12 to +36 m, never
// more than 4 m worse than Run.
TEST(Hdop, PoorSpellsOnAStraightAndABend)
{
    const Oval::LaneTable table = Oval::LaneTable::outdoor();
    size_t runs = 0, dropped = 0, spellReadings = 0;
    std::vector<double> away, inSpell, worst, finalErr, spellTrackErr, spellRunErr;
    for (Place place : {Place::Straight, Place::Bend}) {
        for (double durS : {20.0, 40.0, 60.0}) {
            for (int spellLap : {2, 5}) {
                for (uint32_t seed = 1; seed <= 6; ++seed) {
                    const uint8_t lane  = static_cast<uint8_t>(1 + (seed * 3) % 8);
                    const float   sigma = 2.0f + 0.5f * static_cast<float>(seed % 5); // 2 to 4 m at HDOP 1
                    const SpellRun s = spellRun(place, durS, spellLap, lane, sigma, 9000u + seed);
                    const TraceGen::Trace& tr = s.trace;
                    for (size_t i = s.spellFrom; i < s.spellTo; ++i) {
                        dropped += tr.samples[i].hdop > Oval::Config().maxHdop ? 1 : 0;
                        ++spellReadings;
                    }
                    for (int stored = 0; stored <= 1; ++stored) {
                        char what[160];
                        std::snprintf(what, sizeof what, "%s, %d s in lap %d, %s, seed %u, lane %d, noise %.1f m",
                                      placeName(place), static_cast<int>(durS), spellLap,
                                      stored ? "stored track" : "from scratch", seed, lane, sigma);
                        const Oval::TrackModel model = Replay::truthModel(s.track);
                        const Replay::TrackerResult r =
                            Replay::runTracker(tr, table, Oval::Config(), stored ? &model : nullptr);
                        EXPECT_EQ(r.decreases, 0u) << what;
                        EXPECT_EQ(r.finalMode, Oval::Tracker::Mode::Calibrated) << what;
                        ASSERT_NE(r.lineAt, SIZE_MAX) << "never on the line: " << what;
                        if (stored) {
                            EXPECT_EQ(r.finalStage, Oval::Tracker::CalStage::Supplied) << what;
                            EXPECT_TRUE(r.alignment.done && !r.alignment.abandoned) << what;
                        } else {
                            EXPECT_NE(r.lockedAt, SIZE_MAX) << "calibration did not lock: " << what;
                            EXPECT_EQ(r.finalStage, Oval::Tracker::CalStage::Locked) << what;
                        }
                        const std::vector<double> err = Replay::lineErrors(tr, r);
                        // Over the spell, to 10 readings after it: Track Run
                        // against Run.
                        const size_t settled = s.spellTo + 10;
                        const StretchErrors e =
                            stretchErrors(r, s.spellFrom - 1, settled,
                                          tr.truePhysM[settled] - tr.truePhysM[s.spellFrom - 1]);
                        spellTrackErr.push_back(e.track);
                        spellRunErr.push_back(e.run);
                        std::printf("[ spell    ] %s: Track Run %+.2f m, Run %+.2f m\n", what, e.track, e.run);
                        EXPECT_LE(std::fabs(e.track), std::fabs(e.run) + kSpellRunTolM)
                            << what << ": over the spell, worse than Run";
                        // Away from the spell: before it, the error since the
                        // line started; after it, the error since `settled`
                        // (what the spell brought is judged above).
                        const double base = settled > r.lineAt ? err[settled - r.lineAt - 1] : 0.0;
                        double worstAway = 0.0;
                        size_t worstAt   = 0;
                        for (size_t k = 0; k < err.size(); ++k) {
                            const size_t i = r.lineAt + 1 + k;
                            const bool   in = i >= s.spellFrom && i < settled;
                            const double x  = std::fabs(i < s.spellFrom ? err[k] : err[k] - base);
                            (in ? inSpell : away).push_back(x);
                            if (!in && x > worstAway) {
                                worstAway = x;
                                worstAt   = i;
                            }
                        }
                        worst.push_back(worstAway);
                        if (!err.empty()) {
                            finalErr.push_back(err.back());
                        }
                        EXPECT_LE(worstAway, kSpellLineTolM)
                            << what << ": at reading " << worstAt << ", the spell " << s.spellFrom << " to "
                            << s.spellTo << ", the line from " << r.lineAt;
                        ++runs;
                    }
                }
            }
        }
    }
    std::printf("[ spells   ] %zu Tracker runs (HDOP 3 to 5 for 20 to 60 s): %zu of %zu spell readings over "
                "HDOP 4 dropped\n",
                runs, dropped, spellReadings);
    // The spells test what they say only if about half their readings are
    // over maxHdop (44 to 48% over the four seed sets).
    ASSERT_GT(spellReadings, 0u);
    const double droppedFrac = static_cast<double>(dropped) / static_cast<double>(spellReadings);
    EXPECT_GT(droppedFrac, 0.35) << "too few spell readings over maxHdop";
    EXPECT_LT(droppedFrac, 0.65) << "too many spell readings over maxHdop";
    printStats("over a spell, Track Run error (m)", spellTrackErr);
    printStats("over a spell, Run error (m)", spellRunErr);
    printStats("|error| on the line, away from spells", away);
    printStats("|error| on the line, in spells + 10 s", inSpell);
    printStats("worst |error| on the line, a run", worst);
    printStats("error on the line at the end", finalErr);
}
