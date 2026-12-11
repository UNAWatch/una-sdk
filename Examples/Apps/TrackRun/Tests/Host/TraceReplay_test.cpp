// The GPS trace CSV (docs/GPS_TRACE_FORMAT.md): reading, writing, and
// replaying a trace file through Oval::Session, as the service runs it.
//
// The fixtures in data/ were made by the trace generator (DISABLED_WriteFixture
// below) and stand in for real traces: three laps of lane 2 and 40 m more.
// Their output columns (track_dist_m, lap, mode) are what the engine recorded
// when they were written, and a running row's mode there is "count", read like
// any mode other than "pre" and "pause". A fixture's replay is checked against
// the distance actually run; RecordsItsOwnColumns checks that output columns
// written from this replay read back and match it.

#include "OvalTestUtil.hpp"
#include "TraceCsv.hpp"

#include "Oval/LaneTable.hpp"
#include "Oval/Session.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>

namespace {

const std::string kFixtureV1 = std::string(TRACE_DATA_DIR) + "/trace_fixture_v1.csv";
const std::string kFixtureV2 = std::string(TRACE_DATA_DIR) + "/trace_fixture_v2.csv";

// A Session replay with the trace's output columns as the service writes
// them for each reading: lap (laps of the track calibration has covered, on a
// track; -1 on the road) and mode ("cal" measured on the lane line, "gps"
// otherwise, "pause" while paused).
struct ColumnReplay {
    Replay::SessionResult    r;
    std::vector<int>         lap;
    std::vector<std::string> mode;
};

ColumnReplay replayColumns(const TraceGen::Trace& tr)
{
    ColumnReplay out;
    out.lap.assign(tr.samples.size(), -1);
    out.mode.assign(tr.samples.size(), "pre");
    out.r = Replay::runSession(tr, Oval::LaneTable::outdoor(), Oval::Config(), nullptr,
                               [&out](size_t i, Oval::Session& s) {
                                   const Oval::Tracker& t = s.tracker();
                                   const bool onTrack =
                                       s.segment() == Oval::Session::Segment::Track && t.isRunning();
                                   out.lap[i]  = onTrack ? static_cast<int>(t.calibrationLaps()) : -1;
                                   out.mode[i] = s.isPaused() ? "pause" : (onTrack && t.onLine() ? "cal" : "gps");
                               });
    return out;
}

TraceCsv::File fixtureFile()
{
    TraceGen::Generator g(TraceGen::Track(), OvalTest::noisy(3.0f), 2026);
    g.begin(0.1f, 2);
    g.runLaps(3, OvalTest::runner());
    g.run(40.0, OvalTest::runner());
    // The outputs come from replaying the file as written, with its rounded
    // inputs, as the watch's would come from the readings it logged.
    std::stringstream ss;
    TraceCsv::write(ss, TraceCsv::fromTrace(g.finish()));
    TraceCsv::File f;
    std::string err;
    EXPECT_TRUE(TraceCsv::parse(ss, f, err)) << "the trace as written does not read back: " << err;
    const TraceGen::Trace tr = TraceCsv::toTrace(f);
    const ColumnReplay    c  = replayColumns(tr);

    f.meta.emplace_back("source", "synthetic: TraceGen seed 2026, lane 2, 3 laps and 40 m at 5 m/s, 3 m noise");
    for (size_t i = tr.startIndex; i < f.rows.size(); ++i) {
        f.rows[i].trackDistM = c.r.total[i];
        f.rows[i].lap        = c.lap[i];
        f.rows[i].mode       = c.mode[i];
    }
    return f;
}

} // namespace

// Writes the version 2 fixture. The version 1 fixture (accuracy_m in metres)
// stays as it is: version 1 files must keep loading.
TEST(TraceReplay, DISABLED_WriteFixture)
{
    ASSERT_TRUE(TraceCsv::write(kFixtureV2, fixtureFile()));
}

namespace {

// The fixtures' run, by the generator's truth for their script: three laps of
// lane 2 from the start point, then 40 m.
constexpr double kFixtureRunM = 1258.1;

void replayFixture(const std::string& path, int version, double overGpsM = 1.0)
{
    TraceCsv::File f;
    std::string err;
    ASSERT_TRUE(TraceCsv::read(path, f, err)) << err;
    EXPECT_EQ(f.version, version);
    EXPECT_FALSE(f.metaValue("start_ms").empty());
    EXPECT_EQ(f.metaValue("lane"), "2");
    ASSERT_GT(f.rows.size(), 200u);

    const TraceGen::Trace tr = TraceCsv::toTrace(f);
    EXPECT_EQ(tr.startLane, 2);
    EXPECT_GT(tr.startIndex, 0u);
    EXPECT_TRUE(tr.commands.empty()) << "no row is paused, whatever a running row's mode says";
    const ColumnReplay           c = replayColumns(tr);
    const Replay::SessionResult& r = c.r;
    EXPECT_EQ(r.decreases, 0u);
    EXPECT_TRUE(r.changes.empty()) << "on the track throughout";

    // On a track from Start, with no stored track: the first fit that
    // passes (after a lap or so of coverage) locks the calibration and puts
    // the distance on the lane line.
    size_t lineAt = SIZE_MAX;
    for (size_t i = tr.startIndex; i < r.onLine.size(); ++i) {
        if (r.onLine[i]) {
            lineAt = i;
            break;
        }
    }
    ASSERT_NE(lineAt, SIZE_MAX) << "never measured on the line";
    ASSERT_GT(lineAt, tr.startIndex);
    EXPECT_GT(r.total[lineAt], 300.0f);
    EXPECT_LT(r.total[lineAt], 800.0f);
    EXPECT_EQ(r.finalStage, Oval::Tracker::CalStage::Locked);
    EXPECT_EQ(c.mode.back(), "cal");
    EXPECT_GE(c.lap.back(), 1); // laps of coverage until the fit

    // The fixtures hold no truth per reading, so the distance is held between
    // the run itself (less a reading at 5 m/s, for where the last reading
    // falls) and the kernel's GPS distance over the run: GPS distance before
    // the line, which over-reads, then the line, which must not add more
    // than GPS distance would have (give or take overGpsM).
    const double gpsRunM = static_cast<double>(f.rows.back().s.gpsDistM) - f.rows[tr.startIndex].s.gpsDistM;
    std::printf("[ fixture  ] v%d: %.2f m (on the line from %.1f m); run %.1f m, GPS distance %.2f m\n", version,
                r.finalTotal, r.total[lineAt], kFixtureRunM, gpsRunM);
    EXPECT_GE(r.finalTotal, kFixtureRunM - 5.0);
    EXPECT_LE(r.finalTotal, gpsRunM + overGpsM);
}


} // namespace

TEST(TraceReplay, ReplaysTheFixture)
{
    // Version 1: accuracy_m (metres) is read as HDOP, divided by uereM. The
    // first row's 3.7 m is HDOP 0.925, an error of 3.7 m again, so the
    // readings' weights, and the replay, match a reading in metres. Its
    // readings carry white noise, 3 m an axis drawn afresh each second, which
    // a receiver's positions do not: the way along the line between them
    // reads over by about as much as GPS distance does, so it is held to GPS
    // distance within 1%.
    replayFixture(kFixtureV1, 1, 0.01 * kFixtureRunM);
    TraceCsv::File f;
    std::string err;
    ASSERT_TRUE(TraceCsv::read(kFixtureV1, f, err)) << err;
    ASSERT_FALSE(f.rows.empty());
    EXPECT_FLOAT_EQ(f.rows[0].s.hdop, 3.7f / 4.0f);
    EXPECT_FLOAT_EQ(Oval::hdopErrorM(f.rows[0].s.hdop, Oval::Config()), 3.7f);
}

TEST(TraceReplay, ReplaysTheVersion2Fixture)
{
    replayFixture(kFixtureV2, 2);
    TraceCsv::File f;
    std::string err;
    ASSERT_TRUE(TraceCsv::read(kFixtureV2, f, err)) << err;
    for (const auto& r : f.rows) {
        EXPECT_GE(r.s.hdop, 0.7f);
        EXPECT_LE(r.s.hdop, 5.0f);
    }
}

// The output columns of a trace written from this replay ("gps" and "cal"
// modes, the calibration's laps) read back as written, and a replay of the
// file read back gives them again.
TEST(TraceReplay, RecordsItsOwnColumns)
{
    const TraceCsv::File written = fixtureFile();
    std::stringstream ss;
    TraceCsv::write(ss, written);
    TraceCsv::File f;
    std::string err;
    ASSERT_TRUE(TraceCsv::parse(ss, f, err)) << err;
    ASSERT_EQ(f.rows.size(), written.rows.size());

    const TraceGen::Trace tr = TraceCsv::toTrace(f);
    EXPECT_TRUE(tr.commands.empty());
    const ColumnReplay c = replayColumns(tr);
    size_t gps = 0, cal = 0;
    for (size_t i = tr.startIndex; i < f.rows.size(); ++i) {
        EXPECT_NEAR(f.rows[i].trackDistM, c.r.total[i], 0.01f) << "row " << i;
        EXPECT_EQ(f.rows[i].lap, c.lap[i]) << "row " << i;
        EXPECT_EQ(f.rows[i].mode, c.mode[i]) << "row " << i;
        gps += f.rows[i].mode == "gps" ? 1u : 0u;
        cal += f.rows[i].mode == "cal" ? 1u : 0u;
    }
    // GPS distance until the first fit, then the lane line to the end.
    EXPECT_GT(gps, 0u);
    EXPECT_GT(cal, 0u);
    EXPECT_EQ(f.rows.back().mode, "cal");
}

TEST(TraceReplay, RoundTripsAGeneratedTrace)
{
    // A run with a pause and a lane change, written out and read back.
    TraceGen::Generator g(TraceGen::Track(), OvalTest::noisy(3.0f), 99);
    g.begin(0.3f, 3);
    g.runLaps(1.4, OvalTest::runner());
    g.pause();
    g.stand(20.0);
    g.resume();
    g.changeLane(1);
    g.run(2.6 * 400.0, OvalTest::runner());
    g.run(40.0, OvalTest::runner());
    const TraceGen::Trace tr = g.finish();

    std::stringstream ss;
    TraceCsv::write(ss, TraceCsv::fromTrace(tr));
    TraceCsv::File f;
    std::string err;
    ASSERT_TRUE(TraceCsv::parse(ss, f, err)) << err;
    ASSERT_EQ(f.rows.size(), tr.samples.size());

    for (size_t i = 0; i < tr.samples.size(); ++i) {
        const Oval::Sample& a = tr.samples[i];
        const Oval::Sample& b = f.rows[i].s;
        EXPECT_EQ(a.tMs, b.tMs);
        EXPECT_EQ(a.fix, b.fix);
        EXPECT_NEAR(a.lat, b.lat, 1e-7);
        EXPECT_NEAR(a.lon, b.lon, 1e-7);
        EXPECT_NEAR(a.hdop, b.hdop, 0.005f); // written to 0.01
        EXPECT_EQ(std::isfinite(a.gpsDistM), std::isfinite(b.gpsDistM));
        if (std::isfinite(a.gpsDistM)) {
            EXPECT_NEAR(a.gpsDistM, b.gpsDistM, 0.006f); // written to 0.01 m
        }
    }

    const TraceGen::Trace back = TraceCsv::toTrace(f);
    EXPECT_EQ(back.startIndex, tr.startIndex);
    EXPECT_EQ(back.startMs, tr.startMs);
    EXPECT_EQ(back.startLane, 3);
    ASSERT_EQ(back.commands.size(), 3u); // pause, resume, lane change
    EXPECT_EQ(back.commands[0].kind, TraceGen::CmdKind::Pause);
    EXPECT_EQ(back.commands[1].kind, TraceGen::CmdKind::Resume);
    EXPECT_EQ(back.commands[2].kind, TraceGen::CmdKind::SetLane);
    EXPECT_EQ(back.commands[2].lane, 1);

    // Pause and resume land halfway between readings rather than at the
    // exact moment: half a second at most, 2.5 m at 5 m/s, is all the
    // distances may differ by. Both end on the line.
    const Replay::SessionResult direct = Replay::runSession(tr);
    const Replay::SessionResult viaCsv = Replay::runSession(back);
    ASSERT_FALSE(direct.onLine.empty());
    ASSERT_FALSE(viaCsv.onLine.empty());
    EXPECT_TRUE(direct.onLine.back());
    EXPECT_TRUE(viaCsv.onLine.back());
    std::printf("[ roundtrip] direct %.2f m, through the file %.2f m, run %.2f m\n", direct.finalTotal,
                viaCsv.finalTotal, tr.truePhysM.back());
    EXPECT_NEAR(direct.finalTotal, viaCsv.finalTotal, 2.5f);
    EXPECT_EQ(direct.decreases, 0u);
    EXPECT_EQ(viaCsv.decreases, 0u);
}

TEST(TraceReplay, RejectsOtherFilesAndVersions)
{
    TraceCsv::File f;
    std::string err;
    {
        std::istringstream in("t_ms,fix,lat,lon\n1,1,55.9,-3.1\n");
        EXPECT_FALSE(TraceCsv::parse(in, f, err));
    }
    {
        // Version 2 is known; 3 is newer than this reader.
        std::istringstream in("# trackrun-gps-trace v3\nt_ms,fix,lat,lon\n1,1,55.9,-3.1\n");
        EXPECT_FALSE(TraceCsv::parse(in, f, err));
        EXPECT_NE(err.find("version"), std::string::npos);
    }
    {
        std::istringstream in("# trackrun-gps-trace v1\nt_ms,fix,lat\n1,1,55.9\n");
        EXPECT_FALSE(TraceCsv::parse(in, f, err));
    }
    {
        std::istringstream in("# trackrun-gps-trace v1\nt_ms,fix,lat,lon\nabc,1,55.9,-3.1\n");
        EXPECT_FALSE(TraceCsv::parse(in, f, err));
    }
}

TEST(TraceReplay, ReadsColumnsByNameWithBlanksAndExtras)
{
    // Version 1: accuracy_m is metres, read as HDOP by dividing by uereM
    // (4 m), so 3.5 m is HDOP 0.875.
    std::istringstream in(
        "# trackrun-gps-trace v1\n"
        "# lane=4\n"
        "# note = written by hand\n"
        "lon,lat,t_ms,extra,fix,gps_dist_m,accuracy_m,mode\n"
        "-3.19,55.95,4294966000,x,1,,3.5,pre\n"
        "-3.19001,55.95001,4294966999,y,0,12.25,,count\n");
    TraceCsv::File f;
    std::string err;
    ASSERT_TRUE(TraceCsv::parse(in, f, err)) << err;
    EXPECT_EQ(f.metaValue("lane"), "4");
    EXPECT_EQ(f.metaValue("note"), "written by hand");
    ASSERT_EQ(f.rows.size(), 2u);
    EXPECT_EQ(f.rows[0].s.tMs, 4294966000u);
    EXPECT_TRUE(f.rows[0].s.fix);
    EXPECT_DOUBLE_EQ(f.rows[0].s.lat, 55.95);
    EXPECT_DOUBLE_EQ(f.rows[0].s.lon, -3.19);
    EXPECT_TRUE(std::isnan(f.rows[0].s.gpsDistM));
    EXPECT_FLOAT_EQ(f.rows[0].s.hdop, 3.5f / 4.0f);
    EXPECT_FALSE(f.rows[1].s.fix);
    EXPECT_FLOAT_EQ(f.rows[1].s.gpsDistM, 12.25f);
    EXPECT_FLOAT_EQ(f.rows[1].s.hdop, -1.0f); // blank: unknown
    EXPECT_TRUE(std::isnan(f.rows[1].trackDistM));
    EXPECT_EQ(f.rows[1].lap, -1);
    EXPECT_EQ(f.rows[1].mode, "count"); // a running row: any mode but "pre" and "pause"

    const TraceGen::Trace tr = TraceCsv::toTrace(f);
    EXPECT_EQ(tr.startIndex, 1u);
    EXPECT_EQ(tr.startLane, 4);
    EXPECT_EQ(tr.startMs, 4294966000u + 499u); // halfway between the pre row and the next

    // The same converted with another uereM.
    std::istringstream again(
        "# trackrun-gps-trace v1\nt_ms,fix,lat,lon,accuracy_m\n1000,1,55.95,-3.19,3.5\n");
    ASSERT_TRUE(TraceCsv::parse(again, f, err, 5.0f)) << err;
    EXPECT_FLOAT_EQ(f.rows[0].s.hdop, 0.7f);
}

TEST(TraceReplay, Version2ReadsHdopAsItIs)
{
    // Version 2: the hdop column, as it is. accuracy_m is not a column
    // of this version, so it is ignored like any unknown column.
    std::istringstream in(
        "# trackrun-gps-trace v2\n"
        "t_ms,fix,lat,lon,hdop,accuracy_m\n"
        "1000,1,55.95,-3.19,1.30,9.9\n"
        "2000,1,55.95,-3.19,,9.9\n"
        "3000,1,55.95,-3.19,4.75,\n");
    TraceCsv::File f;
    std::string err;
    ASSERT_TRUE(TraceCsv::parse(in, f, err)) << err;
    EXPECT_EQ(f.version, 2);
    ASSERT_EQ(f.rows.size(), 3u);
    EXPECT_FLOAT_EQ(f.rows[0].s.hdop, 1.3f);
    EXPECT_FLOAT_EQ(f.rows[1].s.hdop, -1.0f); // blank: unknown
    EXPECT_FLOAT_EQ(f.rows[2].s.hdop, 4.75f);

    // The writer leaves an unknown HDOP blank, and writes version 2.
    std::stringstream ss;
    TraceCsv::write(ss, f);
    const std::string text = ss.str();
    EXPECT_EQ(text.rfind("# trackrun-gps-trace v2\n", 0), 0u);
    EXPECT_NE(text.find("t_ms,fix,lat,lon,alt_m,hdop,gps_dist_m"), std::string::npos);
    EXPECT_NE(text.find("2000,1,55.9500000,-3.1900000,,,"), std::string::npos);
    EXPECT_NE(text.find(",4.75,"), std::string::npos);
}
