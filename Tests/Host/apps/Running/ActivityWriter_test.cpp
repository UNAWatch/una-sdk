/**
 ******************************************************************************
 * @file    ActivityWriter_test.cpp
 * @brief   Host smoke test for the Running ActivityWriter on the native encoder.
 ******************************************************************************
 */

#include "ActivityWriter.hpp"
#include "KernelTestDoubles.hpp"
#include "SDK/Fit/FitProfile.hpp"
#include "SDK/Fit/ActivitySession.hpp"
#include "SDK/Metrics/MonotonicCounter.hpp"
#include "SDK/Metrics/DeltaCounter.hpp"
#include "SDK/Metrics/VariableCounter.hpp"
#include "SDK/TrackMap/TrackMapBuilder.hpp"
#include "SDK/Workout/Intervals.hpp"
#include "fit/FitReader.hpp"

#include <gtest/gtest.h>

#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace fit = SDK::Fit;

namespace {

std::string findFitPath(const SDK::TestSupport::InMemoryFileSystem& fs, const char* suffix = ".fit")
{
    for (const auto& kv : fs.files) {
        const std::string& path = kv.first;
        if (kv.second.exists && path.size() > 4
            && path.compare(path.size() - 4, 4, suffix) == 0) {
            return path;
        }
    }
    return {};
}

std::vector<uint8_t> findFitFile(const SDK::TestSupport::InMemoryFileSystem& fs)
{
    const std::string path = findFitPath(fs);
    if (path.empty()) {
        return {};
    }
    const std::string s = fs.readFile(path);
    return std::vector<uint8_t>(s.begin(), s.end());
}

constexpr const char* kMarkerPath = "Activity/.recording";

}  // namespace

TEST(RunningActivityWriter, ProducesValidFitFile)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "D:");

    ActivityWriter::AppInfo info;
    info.timestamp  = 1782475200;  // 2026-06-26 12:00 UTC
    info.appVersion = 0x00010203;
    info.devID      = "UNA";
    info.appID      = "running";
    w.start(info);

    // Plain record (HR only).
    {
        ActivityWriter::RecordData r;
        r.timestamp = info.timestamp;
        r.set(ActivityWriter::RecordData::Field::HEART_RATE);
        r.heartRate = 120;
        r.set(ActivityWriter::RecordData::Field::CADENCE);
        r.cadenceSpm = 170;
        w.addRecord(r);
    }
    // GPS record.
    {
        ActivityWriter::RecordData r;
        r.timestamp = info.timestamp + 1;
        r.set(ActivityWriter::RecordData::Field::COORDS);
        r.latitude = 51.5074f; r.longitude = -0.1278f;
        r.set(ActivityWriter::RecordData::Field::SPEED);  r.speed = 3.0f;
        r.set(ActivityWriter::RecordData::Field::ALTITUDE); r.altitude = 35.0f;
        r.set(ActivityWriter::RecordData::Field::HEART_RATE); r.heartRate = 130;
        r.hrSource = 1; r.hrOpticalBpm = 130;
        w.addRecord(r);
    }
    // GPS + battery record.
    {
        ActivityWriter::RecordData r;
        r.timestamp = info.timestamp + 2;
        r.set(ActivityWriter::RecordData::Field::COORDS);
        r.latitude = 51.5075f; r.longitude = -0.1278f;
        r.set(ActivityWriter::RecordData::Field::BATTERY);
        r.batteryLevel = 90; r.batteryVoltage = 4100;
        r.set(ActivityWriter::RecordData::Field::HEART_RATE); r.heartRate = 140;
        w.addRecord(r);
    }

    ActivityWriter::LapData lap;
    lap.timestamp = info.timestamp + 2; lap.timeStart = info.timestamp;
    lap.duration = 3; lap.elapsed = 3; lap.distance = 9.0f;
    lap.speedAvg = 3.0f; lap.hrAvg = 130;
    w.addLap(lap);

    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + 2; track.timeStart = info.timestamp;
    track.duration = 3; track.elapsed = 3; track.distance = 9.0f;
    track.speedAvg = 3.0f; track.hrAvg = 130; track.hrMax = 140;
    w.stop(track);

    const std::vector<uint8_t> bytes = findFitFile(fx.fileSystem);
    ASSERT_FALSE(bytes.empty()) << "a .fit file was produced";

    testfit::FitReader r(bytes);
    EXPECT_TRUE(r.ok()) << "records parse cleanly";
    EXPECT_TRUE(r.crcValid()) << "file CRC verifies";

    const auto fileIds = r.withGlobal(fit::mesgNum(fit::MesgNum::FileId));
    ASSERT_EQ(fileIds.size(), 1u);
    EXPECT_EQ(fileIds[0]->fields.at(1).u(), 351u);  // manufacturer = Una
    EXPECT_EQ(fileIds[0]->fields.at(2).u(), 1u);    // product = UnaWatch
    EXPECT_EQ(                                       // product_name (null-terminated string)
        std::string(reinterpret_cast<const char*>(fileIds[0]->fields.at(8).raw.data())),
        "UNA Watch");
    EXPECT_EQ(r.withGlobal(fit::mesgNum(fit::MesgNum::Event)).size(), 1u);  // start only
    EXPECT_EQ(r.withGlobal(fit::mesgNum(fit::MesgNum::Record)).size(), 3u);
    EXPECT_EQ(r.withGlobal(fit::mesgNum(fit::MesgNum::Lap)).size(), 1u);
    EXPECT_EQ(r.withGlobal(fit::mesgNum(fit::MesgNum::Session)).size(), 1u);
    EXPECT_EQ(r.withGlobal(fit::mesgNum(fit::MesgNum::Activity)).size(), 1u);
    // 5 developer field descriptions emitted.
    EXPECT_EQ(r.withGlobal(fit::mesgNum(fit::MesgNum::FieldDescription)).size(), 5u);

    // Records carry the hr_source/optical/external developer fields (4/5/6).
    const auto recs = r.withGlobal(fit::mesgNum(fit::MesgNum::Record));
    ASSERT_EQ(recs.size(), 3u);
    EXPECT_EQ(recs[0]->fields.at(3).u(), 120u);              // heart_rate
    EXPECT_EQ(recs[0]->devFields.count(4), 1u);              // hr_source dev field
    // GPS+battery record carries battery developer fields 2 and 3.
    EXPECT_EQ(recs[2]->devFields.count(2), 1u);              // batteryLevel
    EXPECT_EQ(recs[2]->devFields.at(2).u(), 90u);
    EXPECT_EQ(recs[2]->devFields.at(3).u(), 4100u);          // batteryVoltage

    // session sport = running.
    const auto* ses = r.withGlobal(fit::mesgNum(fit::MesgNum::Session)).front();
    EXPECT_EQ(ses->fields.at(5).u(), static_cast<uint64_t>(fit::Sport::Running));
}

// The .fit is flushed at start, then only when a record crosses a >=30 s
// boundary (and on every lap). Records at +0/+10/+20/+35/+70 s cross the
// boundary twice.
TEST(RunningActivityWriter, FlushCadence)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1000;  // small base keeps the flush deltas obvious
    info.appID     = "running";
    w.start(info);

    const std::string fitPath = findFitPath(fx.fileSystem, ".rsm");
    ASSERT_FALSE(fitPath.empty());
    const size_t afterStart = fx.fileSystem.flushCounts[fitPath];
    EXPECT_EQ(afterStart, 1u) << "start() flushes the .fit once (header + defs)";

    const std::time_t offsets[] = {0, 10, 20, 35, 70};
    for (std::time_t off : offsets) {
        ActivityWriter::RecordData rec;
        rec.timestamp = info.timestamp + off;
        rec.set(ActivityWriter::RecordData::Field::HEART_RATE);
        rec.heartRate = 120;
        w.addRecord(rec);
    }
    EXPECT_EQ(fx.fileSystem.flushCounts[fitPath] - afterStart, 2u)
        << "flush only when crossing the >=30 s boundary (at +35 and +70)";

    const size_t beforeLap = fx.fileSystem.flushCounts[fitPath];
    ActivityWriter::LapData lap;
    lap.timestamp = info.timestamp + 70;
    lap.timeStart = info.timestamp;
    lap.duration  = 70;
    lap.elapsed   = 70;
    w.addLap(lap);
    EXPECT_EQ(fx.fileSystem.flushCounts[fitPath] - beforeLap, 1u) << "each lap flushes";
}

// End-to-end wiring: a crash (no stop()) leaves the marker; a fresh writer's
// recoverInterrupted() finalizes the .fit and clears the marker.
TEST(RunningActivityWriter, RecoverInterruptedThroughApp)
{
    SDK::TestSupport::KernelFixture fx;

    {
        ActivityWriter w(fx.kernel, "Activity");
        ActivityWriter::AppInfo info;
        info.timestamp = 1782475200;  // 2026-06-26 12:00 UTC
        info.appID     = "running";
        w.start(info);

        ActivityWriter::RecordData rec;
        rec.timestamp = info.timestamp;
        rec.set(ActivityWriter::RecordData::Field::HEART_RATE);
        rec.heartRate = 120;
        w.addRecord(rec);
        rec.timestamp = info.timestamp + 1;
        w.addRecord(rec);

        ActivityWriter::LapData lap;  // laps flush -> marker covers all records
        lap.timestamp = info.timestamp + 1;
        lap.timeStart = info.timestamp;
        lap.duration  = 1;
        lap.elapsed   = 1;
        w.addLap(lap);
        // Crash: no stop() -> file left unfinished, marker present.
    }

    ASSERT_TRUE(fx.fileSystem.exist(kMarkerPath));

    ActivityWriter fresh(fx.kernel, "Activity");
    EXPECT_TRUE(fresh.recoverInterrupted());
    EXPECT_FALSE(fx.fileSystem.exist(kMarkerPath)) << "marker cleared after recovery";

    const std::vector<uint8_t> bytes = findFitFile(fx.fileSystem);
    ASSERT_FALSE(bytes.empty());
    testfit::FitReader r(bytes);
    EXPECT_TRUE(r.ok()) << "recovered .fit parses";
    EXPECT_TRUE(r.crcValid()) << "recovered .fit CRC verifies";

    // Second call: no marker left -> nothing to do.
    EXPECT_FALSE(fresh.recoverInterrupted());
}

// #40: stop() returns whether the activity was durably saved.
TEST(RunningActivityWriter, StopReturnsTrueOnSuccess)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);

    ActivityWriter::RecordData rec;
    rec.timestamp = info.timestamp;
    rec.set(ActivityWriter::RecordData::Field::HEART_RATE);
    rec.heartRate = 120;
    w.addRecord(rec);

    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + 1;
    track.timeStart = info.timestamp;
    track.duration  = 1;
    track.elapsed   = 1;
    EXPECT_TRUE(w.stop(track));
    EXPECT_FALSE(fx.fileSystem.exist(kMarkerPath)) << "success clears the marker";
}

TEST(RunningActivityWriter, StopReturnsFalseOnWriteFailure)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);

    ActivityWriter::RecordData rec;
    rec.timestamp = info.timestamp;
    rec.set(ActivityWriter::RecordData::Field::HEART_RATE);
    rec.heartRate = 120;
    w.addRecord(rec);

    // Fail every write from here on: the session/activity/finish writes fail.
    fx.fileSystem.failWritesAfterBytes = fx.fileSystem.bytesWritten;

    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + 1;
    track.timeStart = info.timestamp;
    track.duration  = 1;
    track.elapsed   = 1;
    EXPECT_FALSE(w.stop(track));
    EXPECT_TRUE(fx.fileSystem.exist(kMarkerPath))
        << "on failure the marker survives so the next boot recovers the .fit";
}

// Decoupling: the FIT finishes/flushes/closes durably but the auxiliary .json
// summary cannot be persisted. stop() must still report success (FIT durability
// is the save contract -- the kernel registers the .fit on close), clear the
// marker, and leave a valid CRC-good .fit. A summary-only failure must never
// suppress the activity's registration.
TEST(RunningActivityWriter, StopSucceedsWhenOnlySummaryFails)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);

    ActivityWriter::RecordData rec;
    rec.timestamp = info.timestamp;
    rec.set(ActivityWriter::RecordData::Field::HEART_RATE);
    rec.heartRate = 120;
    w.addRecord(rec);

    // Fail ONLY the summary: the .json open() fails, which happens after the
    // .fit has been durably finished, flushed and closed. The FIT writes are
    // untouched.
    fx.fileSystem.failWriteOpenSuffix = ".json";

    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + 1;
    track.timeStart = info.timestamp;
    track.duration  = 1;
    track.elapsed   = 1;

    EXPECT_TRUE(w.stop(track))
        << "FIT durable -> stop() succeeds despite the summary failure";
    EXPECT_FALSE(fx.fileSystem.exist(kMarkerPath)) << "marker cleared: FIT durably saved";

    // No .json persisted, but the .fit is present and CRC-valid.
    const std::vector<uint8_t> fit = findFitFile(fx.fileSystem);
    ASSERT_FALSE(fit.empty()) << ".fit present on disk";
    testfit::FitReader r(fit);
    EXPECT_TRUE(r.ok());
    EXPECT_TRUE(r.crcValid()) << "recovered .fit CRC is valid";
}

// A multi-lap activity must number its laps: message_index is the field a FIT
// consumer keys laps by, so a constant 0 collapses all of them onto one index.
TEST(RunningActivityWriter, LapsGetSequentialMessageIndex)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;  // 2026-06-26 12:00 UTC
    info.appID     = "running";
    w.start(info);

    constexpr uint16_t kLaps = 3;
    for (uint16_t i = 0; i < kLaps; ++i) {
        ActivityWriter::RecordData rec;
        rec.timestamp = info.timestamp + i;
        rec.set(ActivityWriter::RecordData::Field::HEART_RATE);
        rec.heartRate = 130;
        w.addRecord(rec);

        ActivityWriter::LapData lap;
        lap.timestamp = info.timestamp + i + 1;
        lap.timeStart = info.timestamp + i;
        lap.duration  = 1;
        lap.elapsed   = 1;
        w.addLap(lap);
    }

    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + kLaps;
    track.timeStart = info.timestamp;
    track.duration  = kLaps;
    track.elapsed   = kLaps;
    ASSERT_TRUE(w.stop(track));

    const std::vector<uint8_t> bytes = findFitFile(fx.fileSystem);
    ASSERT_FALSE(bytes.empty());
    testfit::FitReader r(bytes);
    ASSERT_TRUE(r.ok());
    EXPECT_TRUE(r.crcValid());

    const auto laps = r.withGlobal(fit::mesgNum(fit::MesgNum::Lap));
    ASSERT_EQ(laps.size(), static_cast<size_t>(kLaps));
    for (uint16_t i = 0; i < kLaps; ++i) {
        EXPECT_EQ(laps[i]->fields.at(fit::field::Lap::MessageIndex.fieldDefNum).u(),
                  static_cast<uint64_t>(i))
            << "lap " << i << " message_index";
    }

    // The session keeps index 0 (one session per file) and counts the laps.
    const auto sessions = r.withGlobal(fit::mesgNum(fit::MesgNum::Session));
    ASSERT_EQ(sessions.size(), 1u);
    EXPECT_EQ(sessions[0]->fields.at(fit::field::Session::MessageIndex.fieldDefNum).u(), 0u);
    EXPECT_EQ(sessions[0]->fields.at(fit::field::Session::NumLaps.fieldDefNum).u(),
              static_cast<uint64_t>(kLaps));
}

TEST(RunningActivityWriter, LapsCarryIntensityAndTrigger)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);

    // A workout step ended by its distance, then a lap-button lap after the
    // workout, then the lap that ends the activity.
    ActivityWriter::LapData step;
    step.timestamp    = info.timestamp + 1;
    step.timeStart    = info.timestamp;
    step.wktStepIndex = 3;
    step.intensity    = fit::Intensity::Rest;
    step.trigger      = fit::LapTrigger::Distance;
    w.addLap(step);

    ActivityWriter::LapData free;
    free.timestamp = info.timestamp + 2;
    free.timeStart = info.timestamp + 1;
    w.addLap(free);

    ActivityWriter::LapData last;
    last.timestamp = info.timestamp + 3;
    last.timeStart = info.timestamp + 2;
    last.trigger   = fit::LapTrigger::SessionEnd;
    w.addLap(last);

    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + 3;
    track.timeStart = info.timestamp;
    ASSERT_TRUE(w.stop(track));

    testfit::FitReader r(findFitFile(fx.fileSystem));
    ASSERT_TRUE(r.ok());
    const auto laps = r.withGlobal(fit::mesgNum(fit::MesgNum::Lap));
    ASSERT_EQ(laps.size(), 3u);
    const auto field = [&](size_t lap, const fit::FitWriter::Field& f) {
        return laps[lap]->fields.at(f.fieldDefNum).u();
    };
    EXPECT_EQ(field(0, fit::field::Lap::WktStepIndex), 3u);
    EXPECT_EQ(field(0, fit::field::Lap::Intensity), static_cast<uint64_t>(fit::Intensity::Rest));
    EXPECT_EQ(field(0, fit::field::Lap::LapTrigger), static_cast<uint64_t>(fit::LapTrigger::Distance));
    EXPECT_EQ(field(1, fit::field::Lap::WktStepIndex), fit::kMessageIndexInvalid);
    EXPECT_EQ(field(1, fit::field::Lap::Intensity), static_cast<uint64_t>(fit::Intensity::Invalid));
    EXPECT_EQ(field(1, fit::field::Lap::LapTrigger), static_cast<uint64_t>(fit::LapTrigger::Manual));
    EXPECT_EQ(field(2, fit::field::Lap::LapTrigger), static_cast<uint64_t>(fit::LapTrigger::SessionEnd));
}

TEST(RunningActivityWriter, WritesTheWorkoutFollowed)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);

    // Unlimited repeats: the repeat step cannot be written, so the cool-down
    // after it moves down by one.
    SDK::Workout::IntervalsSpec spec;
    spec.repeats = 0;
    spec.run.end = SDK::Workout::IntervalsSpec::Phase::End::Distance;
    spec.run.distanceCm = 40000;
    spec.rest.end = SDK::Workout::IntervalsSpec::Phase::End::Time;
    spec.rest.timeMs = 60000;
    auto program = std::make_unique<SDK::Workout::Program>();
    SDK::Workout::buildIntervals(spec, *program);
    w.addWorkout(*program);

    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + 1;
    track.timeStart = info.timestamp;
    ASSERT_TRUE(w.stop(track));

    testfit::FitReader r(findFitFile(fx.fileSystem));
    ASSERT_TRUE(r.ok());
    EXPECT_TRUE(r.crcValid());
    const auto workouts = r.withGlobal(fit::mesgNum(fit::MesgNum::Workout));
    ASSERT_EQ(workouts.size(), 1u);
    EXPECT_EQ(workouts[0]->fields.at(fit::field::Workout::NumValidSteps.fieldDefNum).u(), 4u);

    const auto steps = r.withGlobal(fit::mesgNum(fit::MesgNum::WorkoutStep));
    ASSERT_EQ(steps.size(), 4u);  // warm-up, run, rest, cool-down
    const uint8_t intensities[] = {
        static_cast<uint8_t>(fit::Intensity::Warmup), static_cast<uint8_t>(fit::Intensity::Active),
        static_cast<uint8_t>(fit::Intensity::Rest), static_cast<uint8_t>(fit::Intensity::Cooldown)};
    for (size_t i = 0; i < steps.size(); ++i) {
        EXPECT_EQ(steps[i]->fields.at(fit::field::WorkoutStep::MessageIndex.fieldDefNum).u(), i);
        EXPECT_EQ(steps[i]->fields.at(fit::field::WorkoutStep::Intensity.fieldDefNum).u(),
                  intensities[i]);
    }
    EXPECT_EQ(steps[1]->fields.at(fit::field::WorkoutStep::DurationValue.fieldDefNum).u(), 40000u);
}

namespace {

bool isStaged(const std::string& path)
{
    return path.size() > 4 && path.compare(path.size() - 4, 4, ".rsm") == 0;
}

uint32_t markerOffset(SDK::TestSupport::InMemoryFileSystem& fs)
{
    fit::RecordingMarker m(fs, "Activity");
    std::string path;
    uint32_t    offset = 0;
    EXPECT_TRUE(m.read(path, offset)) << "marker present";
    return offset;
}

ActivityWriter::RecordData hrRecord(std::time_t timestamp)
{
    ActivityWriter::RecordData rec;
    rec.timestamp = timestamp;
    rec.set(ActivityWriter::RecordData::Field::HEART_RATE);
    rec.heartRate = 120;
    return rec;
}

ActivityWriter::LapData lapAt(std::time_t timestamp, std::time_t timeStart)
{
    ActivityWriter::LapData lap;
    lap.timestamp = timestamp;
    lap.timeStart = timeStart;
    lap.duration  = static_cast<float>(timestamp - timeStart);
    lap.elapsed   = lap.duration;
    return lap;
}

}  // namespace

// A write that fails part-way leaves a torn record at the end of the .fit. The
// marker must stay at the last checkpoint before it, so recovery cuts the torn
// record off.
TEST(RunningActivityWriter, FailedWriteKeepsMarkerAtLastGoodRecord)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);
    w.addRecord(hrRecord(info.timestamp));
    w.addLap(lapAt(info.timestamp + 1, info.timestamp));  // checkpoint
    const uint32_t goodEnd = markerOffset(fx.fileSystem);

    // The next record's write lands only 5 bytes, then fails.
    fx.fileSystem.failWritesAfterBytes = fx.fileSystem.bytesWritten + 5;
    fx.fileSystem.tornWriteAtFailure   = true;
    w.addRecord(hrRecord(info.timestamp + 2));
    fx.fileSystem.failWritesAfterBytes = static_cast<size_t>(-1);

    w.addLap(lapAt(info.timestamp + 3, info.timestamp + 1));  // would checkpoint
    EXPECT_EQ(markerOffset(fx.fileSystem), goodEnd)
        << "no checkpoint past a failed write";

    ActivityWriter fresh(fx.kernel, "Activity");
    ASSERT_TRUE(fresh.recoverInterrupted());
    testfit::FitReader r(findFitFile(fx.fileSystem));
    EXPECT_TRUE(r.ok()) << "the torn record is cut off";
    EXPECT_TRUE(r.crcValid());
    EXPECT_EQ(r.withGlobal(fit::mesgNum(fit::MesgNum::Record)).size(), 1u);
}

// UNA-83: if the flush at start() fails, the marker is created at the next
// checkpoint instead of never.
TEST(RunningActivityWriter, FailedFirstFlushStillCreatesMarker)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    fx.fileSystem.flushGate = [](const std::string& path) { return !isStaged(path); };
    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);
    EXPECT_FALSE(fx.fileSystem.exist(kMarkerPath)) << "no marker for unflushed data";

    fx.fileSystem.flushGate = nullptr;
    w.addRecord(hrRecord(info.timestamp + 30));  // the first periodic checkpoint
    ASSERT_TRUE(fx.fileSystem.exist(kMarkerPath));

    // Crash, then recover.
    ActivityWriter fresh(fx.kernel, "Activity");
    ASSERT_TRUE(fresh.recoverInterrupted());
    testfit::FitReader r(findFitFile(fx.fileSystem));
    EXPECT_TRUE(r.ok());
    EXPECT_TRUE(r.crcValid());
    EXPECT_EQ(r.withGlobal(fit::mesgNum(fit::MesgNum::Record)).size(), 1u);
}

// After a failed save, the service recovers the unfinished activity before it
// starts the next run, so the new run's marker doesn't replace it.
TEST(RunningActivityWriter, RecoveryBeforeNextStartKeepsFailedSave)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);
    w.addRecord(hrRecord(info.timestamp));
    w.addLap(lapAt(info.timestamp + 1, info.timestamp));
    const std::string firstFit = findFitPath(fx.fileSystem, ".rsm");

    fx.fileSystem.failWritesAfterBytes = fx.fileSystem.bytesWritten;
    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + 1;
    track.timeStart = info.timestamp;
    ASSERT_FALSE(w.stop(track));
    fx.fileSystem.failWritesAfterBytes = static_cast<size_t>(-1);

    // The next run, as Service::startTrack() does it.
    ASSERT_TRUE(w.recoverInterrupted()) << "the failed save is finished first";
    info.timestamp += 600;
    w.start(info);

    const std::vector<uint8_t> first = [&] {
        const std::string s = fx.fileSystem.readFile(firstFit.substr(0, firstFit.size() - 4) + ".fit");
        return std::vector<uint8_t>(s.begin(), s.end());
    }();
    testfit::FitReader r(first);
    EXPECT_TRUE(r.ok());
    EXPECT_TRUE(r.crcValid()) << "the first run was finalized";

    fit::RecordingMarker m(fx.fileSystem, "Activity");
    std::string markerFit;
    uint32_t    offset = 0;
    ASSERT_TRUE(m.read(markerFit, offset));
    EXPECT_NE(markerFit, firstFit) << "the marker now belongs to the new run";
}

// A save that failed on close() leaves the writer's handle open. Recovery
// before the next run closes it first, then finishes the file.
TEST(RunningActivityWriter, RecoveryClosesTheHandleAFailedSaveLeftOpen)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);
    w.addRecord(hrRecord(info.timestamp));
    w.addLap(lapAt(info.timestamp + 1, info.timestamp));
    const std::string fitPath = findFitPath(fx.fileSystem, ".rsm");

    // Fail stop()'s own close of the finished .fit, once. finish() closes the
    // file internally too, but before it is CRC-complete.
    bool failed = false;
    auto& fs    = fx.fileSystem;
    fs.closeGate = [&failed, &fs](const std::string& path) {
        if (failed || !isStaged(path)) {
            return true;
        }
        const std::string s = fs.readFile(path);
        testfit::FitReader r(std::vector<uint8_t>(s.begin(), s.end()));
        failed = r.ok() && r.crcValid();
        return !failed;
    };
    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + 1;
    track.timeStart = info.timestamp;
    ASSERT_FALSE(w.stop(track));
    ASSERT_EQ(fx.fileSystem.openHandles[fitPath], 1u) << "the handle is still open";

    ASSERT_TRUE(w.recoverInterrupted());
    EXPECT_EQ(fx.fileSystem.openHandles[fitPath], 0u);
    EXPECT_FALSE(fx.fileSystem.exist(kMarkerPath));
    testfit::FitReader r(findFitFile(fx.fileSystem));
    EXPECT_TRUE(r.ok());
    EXPECT_TRUE(r.crcValid());
}

TEST(RunningActivityWriter, DiscardDeletesFitAndMarker)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);
    w.addRecord(hrRecord(info.timestamp));
    const std::string fitPath = findFitPath(fx.fileSystem, ".rsm");

    w.discard();
    EXPECT_FALSE(fx.fileSystem.exist(fitPath.c_str()));
    EXPECT_FALSE(fx.fileSystem.exist(kMarkerPath));
}

TEST(RunningActivityWriter, StartReturnsFalseWhenTheFileCannotBeCreated)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    fx.fileSystem.failWriteOpenSuffix = ".rsm";
    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    EXPECT_FALSE(w.start(info));
    EXPECT_TRUE(findFitPath(fx.fileSystem, ".rsm").empty());
    EXPECT_FALSE(fx.fileSystem.exist(kMarkerPath));
}

// The file opens but its header can't be written: start() fails and the file
// is deleted, so no empty activity is left behind.
TEST(RunningActivityWriter, StartReturnsFalseAndDeletesTheFileWhenTheHeaderFails)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    fx.fileSystem.failWritesAfterBytes = 0;
    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    EXPECT_FALSE(w.start(info));
    EXPECT_TRUE(findFitPath(fx.fileSystem, ".rsm").empty()) << "the unwritten .fit is deleted";
    EXPECT_FALSE(fx.fileSystem.exist(kMarkerPath));

    // Storage works again: the next start succeeds.
    fx.fileSystem.failWritesAfterBytes = static_cast<size_t>(-1);
    EXPECT_TRUE(w.start(info));
    EXPECT_FALSE(findFitPath(fx.fileSystem, ".rsm").empty());
}

// A discarded run whose delete fails is deleted at the next recovery, not
// recovered as an activity.
TEST(RunningActivityWriter, DiscardWithFailedDeleteRetriesAtNextRecovery)
{
    SDK::TestSupport::KernelFixture fx;
    {
        ActivityWriter w(fx.kernel, "Activity");
        ActivityWriter::AppInfo info;
        info.timestamp = 1782475200;
        info.appID     = "running";
        w.start(info);
        w.addRecord(hrRecord(info.timestamp));

        fx.fileSystem.removeGate = [](const std::string& path) { return !isStaged(path); };
        w.discard();
    }
    const std::string fitPath = findFitPath(fx.fileSystem, ".rsm");
    ASSERT_FALSE(fitPath.empty()) << "the delete failed";
    ASSERT_TRUE(fx.fileSystem.exist(kMarkerPath));

    fx.fileSystem.removeGate = nullptr;
    ActivityWriter fresh(fx.kernel, "Activity");
    EXPECT_FALSE(fresh.recoverInterrupted()) << "nothing is recovered";
    EXPECT_FALSE(fx.fileSystem.exist(fitPath.c_str())) << "the discarded run is deleted";
    EXPECT_FALSE(fx.fileSystem.exist(kMarkerPath));
}

// If the marker can't be pointed at the deletion, discard() removes it before
// closing the file: a crash from then on must not finish the discarded run.
TEST(RunningActivityWriter, DiscardWithFailedMarkRemovesMarkerBeforeClose)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");
    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);
    w.addRecord(hrRecord(info.timestamp));
    ASSERT_TRUE(fx.fileSystem.exist(kMarkerPath));

    auto& fs            = fx.fileSystem;
    bool  markerAtClose = true;
    fs.failRenames      = true;   // the marker's rotate-and-rename fails
    fs.closeGate        = [&markerAtClose, &fs](const std::string& path) {
        if (isStaged(path)) {
            fit::RecordingMarker m(fs, "Activity");
            std::string p;
            uint32_t    offset = 0;
            markerAtClose      = m.read(p, offset);
        }
        return true;
    };
    w.discard();

    EXPECT_FALSE(markerAtClose) << "no readable marker while the .fit closes";
    EXPECT_TRUE(findFitPath(fs, ".rsm").empty()) << "the discarded run is deleted";
}

// +180 degrees is one past INT32_MAX semicircles; it is written as -180, the
// same meridian.
TEST(RunningActivityWriter, Longitude180IsWrittenAsMinus180)
{
    SDK::TestSupport::KernelFixture fx;
    ActivityWriter w(fx.kernel, "Activity");

    ActivityWriter::AppInfo info;
    info.timestamp = 1782475200;
    info.appID     = "running";
    w.start(info);

    const float longitudes[] = {180.0f, -180.0f, 179.5f};
    for (size_t i = 0; i < 3; ++i) {
        ActivityWriter::RecordData rec;
        rec.timestamp = info.timestamp + static_cast<std::time_t>(i);
        rec.set(ActivityWriter::RecordData::Field::COORDS);
        rec.latitude  = 0.0f;
        rec.longitude = longitudes[i];
        w.addRecord(rec);
    }
    ActivityWriter::TrackData track;
    track.timestamp = info.timestamp + 3;
    track.timeStart = info.timestamp;
    ASSERT_TRUE(w.stop(track));

    testfit::FitReader r(findFitFile(fx.fileSystem));
    ASSERT_TRUE(r.ok());
    const auto recs = r.withGlobal(fit::mesgNum(fit::MesgNum::Record));
    ASSERT_EQ(recs.size(), 3u);
    const auto lon = [&](size_t i) {
        return static_cast<int32_t>(static_cast<uint32_t>(
            recs[i]->fields.at(fit::field::Record::PositionLong.fieldDefNum).u()));
    };
    EXPECT_EQ(lon(0), std::numeric_limits<int32_t>::min());
    EXPECT_EQ(lon(1), std::numeric_limits<int32_t>::min());
    EXPECT_EQ(lon(2), static_cast<int32_t>(179.5 * (2147483648.0 / 180.0)));
}

namespace {
struct SessionHarness {
    SDK::Kernel& mKernel;
    ActivityWriter mActivityWriter;
    SDK::Metric::MonotonicCounter<std::time_t> mTimeCounter;
    SDK::Metric::MonotonicCounter<float> mDistanceCounter;
    SDK::Metric::DeltaCounter mAltitudeCounter;
    SDK::Metric::VariableCounter mSpeedCounter, mHrCounter;
    SDK::TrackMapBuilder mTrackMapBuilder;
    bool mSessionNotEmpty = true, mLapNotEmpty = true;
    std::time_t mPausedLapUtc = 0, mLapPauseCarrySec = 0;
    struct { uint32_t lapNum = 0; } mTrackData;
    explicit SessionHarness(SDK::Kernel& kernel)
        : mKernel(kernel), mActivityWriter(kernel, "Activity") {}
    template<class A> void sportFields(A&) {}
    void start() {
        ActivityWriter::AppInfo info{};
        info.timestamp = 1782475200;
        info.appID = "running";
        ASSERT_TRUE(mActivityWriter.start(info));
        mActivityWriter.addRecord(hrRecord(info.timestamp));
        mActivityWriter.pause(info.timestamp + 10);
        mTimeCounter.init();
        mTimeCounter.add(info.timestamp);
        mTimeCounter.add(info.timestamp + 10);
        mTimeCounter.pause();
        mDistanceCounter.init();
        mDistanceCounter.add(500);
        mDistanceCounter.add(590);
        mDistanceCounter.pause();
    }
};
}

TEST(ResumeLater, ReopenTwiceAndPublishOneValidFile)
{
    SDK::TestSupport::KernelFixture fx;
    {
        SessionHarness s(fx.kernel);
        s.start();
        ASSERT_TRUE(fit::ActivitySession::suspend(s));
    }
    EXPECT_TRUE(findFitPath(fx.fileSystem).empty());
    ASSERT_TRUE(fit::ActivitySession::pending(fx.fileSystem));
    {
        SessionHarness s(fx.kernel);
        ASSERT_TRUE(fit::ActivitySession::restore(s));
        s.mActivityWriter.closePending();
    }
    SessionHarness s(fx.kernel);
    ASSERT_TRUE(fit::ActivitySession::restore(s));
    ASSERT_TRUE(fit::ActivitySession::consume(fx.fileSystem));
    s.mTimeCounter.add(1782475300);
    s.mTimeCounter.resume();
    s.mTimeCounter.add(1782475310);
    EXPECT_EQ(s.mTimeCounter.getValueActive(), 20);
    EXPECT_EQ(s.mTimeCounter.getValueTotal(), 110);
    s.mDistanceCounter.rebaseNextSample();
    s.mDistanceCounter.resume();
    s.mDistanceCounter.add(1);
    s.mDistanceCounter.add(11);
    EXPECT_FLOAT_EQ(s.mDistanceCounter.getValueActive(), 100);
    s.mActivityWriter.resume(1782475300);
    s.mActivityWriter.addRecord(hrRecord(1782475301));
    s.mActivityWriter.pause(1782475310);
    ActivityWriter::TrackData track{};
    track.timeStart = 1782475200;
    track.timestamp = 1782475310;
    track.duration = 20;
    track.elapsed = 110;
    ASSERT_TRUE(s.mActivityWriter.stop(track));
    testfit::FitReader r(findFitFile(fx.fileSystem));
    ASSERT_TRUE(r.ok());
    EXPECT_TRUE(r.crcValid());
    EXPECT_EQ(r.withGlobal(20).size(), 2u);
    EXPECT_EQ(r.withGlobal(18).size(), 1u);
    EXPECT_EQ(r.withGlobal(0).size(), 1u);
    EXPECT_FALSE(fit::ActivitySession::pending(fx.fileSystem));
    EXPECT_TRUE(findFitPath(fx.fileSystem, ".rsm").empty());
}

TEST(ResumeLater, FailedCheckpointCanRetryAndCorruptionCannotAppend)
{
    SDK::TestSupport::KernelFixture fx;
    SessionHarness s(fx.kernel);
    s.start();
    fx.fileSystem.failWriteOpenSuffix = ".suspending";
    EXPECT_FALSE(fit::ActivitySession::suspend(s));
    EXPECT_FALSE(fit::ActivitySession::pending(fx.fileSystem));
    fx.fileSystem.failWriteOpenSuffix = "";
    ASSERT_TRUE(fit::ActivitySession::suspend(s));
    auto path = findFitPath(fx.fileSystem, ".rsm");
    auto before = fx.fileSystem.readFile(path);
    ASSERT_TRUE(fx.fileSystem.remove(kMarkerPath));
    fx.fileSystem.remove("Activity/.recording.bak");
    SessionHarness restored(fx.kernel);
    EXPECT_FALSE(fit::ActivitySession::restore(restored));
    EXPECT_EQ(before, fx.fileSystem.readFile(path));
    EXPECT_FALSE(fit::ActivitySession::pending(fx.fileSystem));
}

TEST(ResumeLater, FailedReopenPreservesSlotButBadChecksumHandsOffToRecovery)
{
    SDK::TestSupport::KernelFixture fx;
    SessionHarness s(fx.kernel);
    s.start();
    ASSERT_TRUE(fit::ActivitySession::suspend(s));
    const auto path = findFitPath(fx.fileSystem, ".rsm");
    const auto before = fx.fileSystem.readFile(path);
    fx.fileSystem.failWriteOpenSuffix = ".rsm";
    SessionHarness retry(fx.kernel);
    EXPECT_FALSE(fit::ActivitySession::restore(retry));
    EXPECT_TRUE(fit::ActivitySession::pending(fx.fileSystem));
    fx.fileSystem.failWriteOpenSuffix = "";
    auto bytes = fx.fileSystem.readFile(SDK::Session::checkpoint);
    ASSERT_FALSE(bytes.empty());
    bytes.back() ^= 1;
    ASSERT_TRUE(fx.fileSystem.seedFile(SDK::Session::checkpoint, bytes));
    SessionHarness rejected(fx.kernel);
    EXPECT_FALSE(fit::ActivitySession::restore(rejected));
    EXPECT_FALSE(fit::ActivitySession::pending(fx.fileSystem));
    EXPECT_EQ(before, fx.fileSystem.readFile(path));
    EXPECT_TRUE(rejected.mActivityWriter.recoverInterrupted());
    EXPECT_FALSE(findFitPath(fx.fileSystem, ".fit").empty());
}
