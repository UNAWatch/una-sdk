/**
 ******************************************************************************
 * @file    ActivityWriter.hpp
 * @brief   Serializes activity data to a FIT file (native SDK::Fit encoder).
 ******************************************************************************
 */

#ifndef ACTIVITY_WRITER_HPP
#define ACTIVITY_WRITER_HPP

#include <cstdint>
#include <ctime>
#include <memory>
#include <string>

#include "SDK/Kernel/Kernel.hpp"
#include "SDK/Fit/FitProfile.hpp"
#include "SDK/Fit/FitRecordCadence.hpp"
#include "SDK/Fit/FitWriter.hpp"
#include "SDK/Fit/RecordingMarker.hpp"
#include "SDK/Workout/WorkoutProgram.hpp"

/**
 * @class ActivityWriter
 * @brief Serializes activity data to a FIT file.
 */
namespace SDK::Fit { class ActivitySession; }
class ActivityWriter {
    friend class SDK::Fit::ActivitySession;
public:
    struct AppInfo {
        std::time_t timestamp  = 0;  // UTC
        uint32_t    appVersion = 0;  // Application version 4 bytes LE [patch, minor, major, 0]
        std::string devID;           // Developer ID (max len 16)
        std::string appID;           // Application ID (max len 16)
    };

    struct RecordData {
        enum class Field : uint8_t {
            COORDS     = 1u << 0, // lat/long valid as a group
            SPEED      = 1u << 1,
            ALTITUDE   = 1u << 2,
            HEART_RATE   = 1u << 3,
            BATTERY      = 1u << 4,
            CADENCE      = 1u << 5,
            STEP_LENGTH  = 1u << 6,
        };

        void set(Field f)                 { mFlags |= mask(f); }
        void clear(Field f)               { mFlags &= static_cast<uint8_t>(~mask(f)); }
        void set(Field f, bool state)     { state ? set(f) : clear(f); }
        bool has(Field f) const           { return (mFlags & mask(f)) != 0; }
        void clearAll()                   { mFlags = 0; }

        std::time_t timestamp      = 0;     // UTC
        float       latitude       = 0.0f;  // degrees
        float       longitude      = 0.0f;  // degrees
        float       speed          = 0.0f;  // m/s
        float       altitude       = 0.0f;  // m
        float       heartRate      = 0.0f;  // bpm (arbitrated)
        uint8_t     hrSource       = 0;     // HeartRateEx::Source (0=none,1=optical,2=external)
        uint8_t     hrOpticalBpm   = 0;     // raw wrist-optical (PPG) bpm (0 = none)
        uint8_t     hrExternalBpm  = 0;     // raw external strap bpm (0 = none)
        uint8_t     batteryLevel   = 0;     // %
        uint16_t    batteryVoltage = 0;     // mV
        float       cadenceSpm     = 0.0f;  // steps/min
        float       stepLengthM    = 0.0f;  // single-step distance, m

    private:
        static constexpr uint8_t mask(Field f)
        {
            return static_cast<uint8_t>(f);
        }

        uint8_t mFlags = 0;
    };

    struct LapData {
        std::time_t timestamp = 0;      // UTC
        std::time_t timeStart = 0;      // UTC
        float       duration  = 0.0f;   // seconds; a workout step ends between seconds
        float       elapsed   = 0.0f;   // seconds
        float       distance  = 0.0f;   // m
        float       speedAvg  = 0.0f;   // m/s
        float       speedMax  = 0.0f;   // m/s
        float       hrAvg     = 0.0f;   // bpm
        float       hrMax     = 0.0f;   // bpm
        float       ascent    = 0.0f;   // m
        float       descent   = 0.0f;   // m
        // workout_step this lap belongs to (kMessageIndexInvalid = none)
        uint16_t    wktStepIndex = SDK::Fit::kMessageIndexInvalid;
        // The workout step's intensity (Invalid outside a workout)
        SDK::Fit::Intensity  intensity = SDK::Fit::Intensity::Invalid;
        // What ended the lap
        SDK::Fit::LapTrigger trigger   = SDK::Fit::LapTrigger::Manual;
    };

    struct TrackData {
        std::time_t timestamp = 0;      // UTC
        std::time_t timeStart = 0;      // UTC
        std::time_t duration  = 0;      // seconds
        std::time_t elapsed   = 0;      // seconds
        float       distance  = 0.0f;   // m
        float       speedAvg  = 0.0f;   // m/s
        float       speedMax  = 0.0f;   // m/s
        float       hrAvg     = 0.0f;   // bpm
        float       hrMax     = 0.0f;   // bpm
        float       ascent    = 0.0f;   // m
        float       descent   = 0.0f;   // m
    };

    ActivityWriter(const SDK::Kernel& kernel, const char* pathToDir);

    /// Create the activity's .fit and write its header and definitions.
    /// False if the file could not be created or written; the file is then
    /// deleted, and nothing should be recorded.
    bool start(const AppInfo& info);
    void pause(std::time_t timestamp);
    void resume(std::time_t timestamp);
    void addRecord(const RecordData& record);
    void addLap(const LapData& lap);
    /// Emit the workout, workout_step and memo_glob messages describing the
    /// structured workout being followed (see SDK::Fit::writeWorkout()).
    void addWorkout(const SDK::Workout::Program& program);
    /// Finalize the current activity. The return value is the FIT-durability
    /// contract: true iff the FIT stream + its finish()/flush/close succeeded, so
    /// the .fit is safely on disk (the kernel auto-registers it on close, and
    /// recoverInterrupted() re-registers after a crash). The auxiliary .json
    /// summary is best-effort — a summary-only failure is logged but does NOT
    /// flip the result, so it can never suppress the activity's registration.
    bool stop(const TrackData& track);
    /// Delete the current activity's .fit. If the delete fails, the recovery
    /// marker records the file, and the next recoverInterrupted() deletes it.
    void discard();

    /// Finalize an activity that a previous boot left unfinished (power loss /
    /// crash mid-recording). If the recovery marker exists it names the torn
    /// .fit and the last record-complete data-end offset; the file is finalized
    /// via SDK::Fit::FitWriter::recover() and the marker is removed. Returns true
    /// only when an interrupted activity was recovered into a valid FIT file.
    /// Safe (returns false, no side effects) when no marker is present. Must run
    /// before any new activity is started.
    bool recoverInterrupted();
    void closePending() {
        mFit.reset();
        if (mFile && mFile->isOpen()) mFile->close();
    }

    /// The .fit being written (between start() and stop()), else nullptr. The
    /// GPS trace takes its stamp from it, so the two files pair.
    const char* fitPath() const;

private:
    /// Local message types (FIT record header, 0-15).
    enum Local : uint8_t {
        L_FILE_ID = 0,
        L_DEV_ID,
        L_FIELD_DESC,   // reused for each field_description (redefined per string size)
        L_EVENT,
        L_RECORD,       // no GPS, no battery
        L_RECORD_G,     // + GPS
        L_RECORD_B,     // + battery
        L_RECORD_GB,    // + GPS + battery
        L_LAP,
        L_SESSION,
        L_ACTIVITY,
        L_WORKOUT,
        L_WORKOUT_STEP,
        L_MEMO_GLOB,
    };

    /// Developer field definition numbers (UNA-assigned).
    enum DevField : uint8_t {
        DF_BATTERY_LEVEL   = 2,
        DF_BATTERY_VOLTAGE = 3,
        DF_HR_SOURCE       = 4,
        DF_HR_OPTICAL      = 5,
        DF_HR_EXTERNAL     = 6,
    };

    /// Flush + marker-refresh cadence during recording (seconds of record time).
    static constexpr std::time_t skFlushIntervalSec = 30;

    const SDK::Kernel& mKernel;
    const char*        mPath = nullptr;

    std::unique_ptr<SDK::Interface::IFile> mFile = nullptr;
    std::unique_ptr<SDK::Fit::FitWriter>   mFit  = nullptr;
    SDK::Fit::RecordingMarker              mMarker;   ///< Shared crash-recovery marker.
    uint16_t    mLapCounter   = 0;
    std::time_t mLastFlushUtc = 0;   ///< Record timestamp of the last durability flush.

    void defineRecordMessages();
    void writeFieldDescription(uint8_t devFieldNum, const char* name,
                               const char* units, SDK::Fit::BaseType baseType);
    /// Flush, and move the recovery marker to the end of the data, if every
    /// write so far succeeded. @p utc is the time of the last data written.
    void checkpoint(std::time_t utc);
    void addMessageEvent(std::time_t t, SDK::Fit::EventType type);

    bool createAndOpenFile(std::time_t utc);
    bool saveSummary(const TrackData& track);

    static std::time_t tm2epoch(const struct tm* tm);
    static std::time_t epochToLocal(std::time_t utc);
    static uint32_t unixToFitTimestamp(std::time_t unixTimestamp);
    static int32_t  degreesToSemicircles(float degrees);
};

#endif // ACTIVITY_WRITER_HPP
