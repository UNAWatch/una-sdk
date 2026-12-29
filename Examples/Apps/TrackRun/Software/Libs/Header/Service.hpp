#ifndef SERVICE_HPP
#define SERVICE_HPP

#include <ctime>   // std::time_t (mLastCalibUtc, startTrack, ...)
#include <limits>

#include "SDK/Kernel/Kernel.hpp"
#include "SDK/SensorLayer/SensorConnection.hpp"
#include "SDK/SensorLayer/SensorDataBatch.hpp"
#include "SDK/TrackMap/TrackMapBuilder.hpp"
#include "SDK/Metrics/MonotonicTime.hpp"
#include "SDK/Metrics/MonotonicCounter.hpp"
#include "SDK/Metrics/VariableCounter.hpp"
#include "SDK/Metrics/GpsSpeedFilter.hpp"
#include "SDK/Metrics/DeltaCounter.hpp"
#include "SDK/Metrics/ThrottledSample.hpp"
#include "SDK/Filters/SimpleLPF.hpp"

#include "SDK/Calibration/OutdoorStrideCalibrator.hpp"

#include "SDK/Fit/FitWorkoutReader.hpp"
#include "SDK/Workout/Intervals.hpp"
#include "SDK/Workout/ScheduleState.hpp"
#include "SDK/Workout/TargetGauge.hpp"
#include "SDK/Workout/WorkoutAlerts.hpp"
#include "SDK/Workout/WorkoutEngine.hpp"
#include "SDK/Workout/WorkoutLibrary.hpp"
#include "SDK/Workout/WorkoutProgram.hpp"

#include "SettingsSerializer.hpp"
#include "ActivitySummarySerializer.hpp"
#include "ActivityWriter.hpp"
#include "SDK/Fit/ActivitySession.hpp"
#include "Commands.hpp"
#include "RunAlerts.hpp"
#include "WristTiltDetector.hpp"

#include "BuildFlags.hpp"
#include "Oval/Sample.hpp"
#include "Oval/TrackStore.hpp"
#include "Run/SensorClock.hpp"
#include "Run/TimeUnwrap.hpp"
#include "Run/TrackSource.hpp"
#include "Run/WeakGps.hpp"
#include "TrackStoreFile.hpp"
#if TRACKRUN_GPS_TRACE_EN
#include "GpsTraceWriter.hpp"
#endif

namespace SDK::SensorDataParser { class GpsLocation; }

class Service : public WristTiltDetector::IListener
{
public:
    Service(SDK::Kernel &kernel);

    virtual ~Service();

    void run();

private:
    // -- Constants ------------------------------------------------------------

    static constexpr uint32_t skBacklightTimeout     = 5000;
    static constexpr uint32_t skSamplePeriod         = 1000;
    static constexpr uint32_t skSampleLatency        = 1000;
    /// A heart rate older than this no longer counts for the workout's
    /// heart-rate gauge, the range alerts or the FIT records.
    static constexpr uint32_t skHrFreshMs            = 10000;

    static constexpr float    skMapDistanceThreshold = 10.0f; // meters
    static constexpr uint32_t skMapMaxPoints         = 70;

    static constexpr uint32_t skBatteryLogPeriodMs   = 5 * 60 * 1000;
    static constexpr float    skFusionSampleRateHz   = 100.0f;

    /// Geometry of the live-speed filter, in 1 Hz track ticks. The receiver
    /// already averages its speed over 10 s, so the window only bridges a tick
    /// that brings no sample; a longer one would average twice and add lag.
    /// The position chord is 2 s, 5-8 m at running pace: a longer one cuts the
    /// corners of the path and reads the scale low.
    static constexpr std::size_t skSpeedSmoothTicks = 2;
    static constexpr std::size_t skSpeedScaleTau    = 180;
    static constexpr std::size_t skSpeedChordTicks  = 2;

    /// Laps reserved in the summary for a run, plus one per workout step up
    /// to skMaxWorkoutLapReserve, so that a workout's laps do not reallocate
    /// the list mid-run.
    static constexpr std::size_t skLapReserve           = 10;
    static constexpr std::size_t skMaxWorkoutLapReserve = 128;

    /// The lead-in's beep each second near the end of a step: shorter than
    /// the step-change alert's, so the countdown and the change sound apart.
    static constexpr uint16_t skLeadInBeepMs = 80;

    /// The gauge arc's outer thirds: 30 s/km beyond a pace band, 15 bpm
    /// beyond a heart-rate band.
    static constexpr float skArcMarginSecPerKm = 30.0f;
    static constexpr float skArcMarginBpm      = 15.0f;

    // -- Infrastructure -------------------------------------------------------

    SDK::Kernel&          mKernel;
    bool                  mGuiStarted;

    // -- Settings & persistence -----------------------------------------------

    Settings                  mSettings;
    bool                      mIsImperial = false;
    bool                      mTimeFormat12h = false;
    SettingsSerializer        mSettingsSerializer;
    ActivitySummary           mSummary;
    /// The copy of mSummary the GUI was last sent. It changes only when the
    /// next one is sent, so the GUI can copy it while mSummary moves on.
    ActivitySummary           mSummarySent;
    ActivitySummarySerializer mActivitySummarySerializer;
    ActivityWriter            mActivityWriter;
    friend class SDK::Fit::ActivitySession;
    bool mAwaitingResume = false;
    bool mLeaving = false;

    template<class Archive> void sportFields(Archive& a) {
        a(mLapCarryMs);
        a(mRunLane, mLaneMin, mLaneMax, mNotStandard);
        a.list(mSummary.laps, [&](auto& lap) { a(lap.duration, lap.distance, lap.paceAvg); });
        // Older suspended runs end at the lap list.
        if (a.atEnd()) return;
        a(mWorkoutReachedEnd, mWorkoutDate);
        for (char& ch : mWorkoutFile) a(ch);
        if (a.reading) mWorkoutFile[sizeof(mWorkoutFile) - 1] = '\0';
        if (!a.reading) {
            mSavedAscent = mTrackSrc.ascentM();
            mSavedDescent = mTrackSrc.descentM();
        }
        a(mSavedAscent, mSavedDescent, mLapAscentM, mLapDescentM);
        // The summary can be read before the first GPS sample starts the source.
        if (a.reading) mTrackSrc.restoreElevation(mSavedAscent, mSavedDescent);
    }
    SDK::TrackMapBuilder      mTrackMapBuilder;

    // -- Sensors --------------------------------------------------------------

    SDK::Sensor::Connection mSensorGpsLocation;
    SDK::Sensor::Connection mSensorGpsSpeed;
    SDK::Sensor::Connection mSensorGpsDistance;
    SDK::Sensor::Connection mSensorPressure;
    SDK::Sensor::Connection mSensorHr;
    SDK::Sensor::Connection mSensorBatteryLevel;
    SDK::Sensor::Connection mSensorBatteryMetrics;
    SDK::Sensor::Connection mSensorWristMotion;
    SDK::Sensor::Connection mSensorFusion;
    SDK::Sensor::Connection mSensorRunningCadence;
    SDK::Sensor::Connection mSensorGrade;
    bool                    mIsSensorsConnected = false;

    struct {
        float cadenceSpm      = 0.0f;
        bool  cadenceValid    = false;
    } mRunningCadence{};

    // -- Outdoor stride calibration inputs (latched per stream) ---------
    struct {
        float gradePct        = 0.0f;
        bool  gradeValid      = false;
    } mGradeData{};
    float       mGpsSpeedMs       = 0.0f; ///< Latest raw GPS speed (instantaneous source).
    bool        mGpsSpeedValid    = false;
    bool        mGpsSpeedFresh    = false; ///< A speed sample arrived since the last track tick.
    float       mGpsSpeedPeakMs   = 0.0f;  ///< Highest valid speed sample since the last track tick.
    bool        mGpsPosFresh      = false; ///< A position sample arrived since the last track tick.
    bool        mGpsDeadReckoning = false;
    std::time_t mLastCalibUtc     = 0;   ///< For per-tick delta_t.

    // -- Metrics --------------------------------------------------------------

    SDK::Metric::MonotonicTime<SDK::Interface::ISystem> mTimeTracker;
    SDK::Metric::MonotonicCounter<std::time_t>          mTimeCounter;
    SDK::Metric::MonotonicCounter<float>                mDistanceCounter;
    SDK::Metric::VariableCounter                        mSpeedCounter;
    /// Corrects the receiver's Doppler speed against the distance its own
    /// position track covers, and smooths it. This is the single source for
    /// everything derived from GPS speed -- the readout, the FIT record series,
    /// the maxima, the implied step length and the stride calibrator -- so that
    /// none of them inherit the receiver's environment-dependent under-read.
    /// The averages are not involved either way: they come from the distance and
    /// time totals, not from a mean of these samples.
    SDK::Metric::GpsSpeedFilter<skSpeedSmoothTicks,
                                skSpeedScaleTau,
                                skSpeedChordTicks>      mSpeedFilter;
    SDK::Metric::VariableCounter                        mHrCounter;
    uint8_t                                             mHrSource = 0;      ///< Latest HR source (HeartRateEx::Source) for the icon + FIT hr_source.
    uint8_t                                             mHrOpticalBpm = 0;  ///< Latest raw optical (PPG) bpm, for the FIT hr_optical series.
    uint8_t                                             mHrExternalBpm = 0; ///< Latest raw external (strap) bpm, for the FIT hr_external series.
    bool                                                mHrSampled = false; ///< A heart-rate sample has arrived
    uint32_t                                            mHrSampleMs = 0;    ///< When the latest one arrived (getTimeMs())
    SDK::Filter::SimpleLPF                              mAltitudeFilter;
    SDK::Metric::DeltaCounter                           mAltitudeCounter;

    // Battery SoC and voltage are sampled independently;
    // a FIT record is written only when both are due.
    SDK::Metric::ThrottledSample<float, SDK::Interface::ISystem> mBatterySoc;     ///< State of charge, percent
    SDK::Metric::ThrottledSample<float, SDK::Interface::ISystem> mBatteryVoltage; ///< Voltage, volts

    // -- GPS state ------------------------------------------------------------

    struct {
        bool     fix;       // Actual GPS fix
        float    latitude;  // degrees
        float    longitude; // degrees
        float    altitude;  // meters
        uint32_t timestamp; // ms

        void reset()
        {
            fix       = false;
            latitude  = 0.0f;
            longitude = 0.0f;
            altitude  = 0.0f;
            timestamp = 0;
        }
    } mGps{};

    float mSeaLevelPressure = 0.0f; // Pa

    // -- Track state ----------------------------------------------------------

    enum class LapDivSource {
        OFF = 0,
        DISTANCE,
        TIME,
    };

    LapDivSource mLapDivSource        = LapDivSource::OFF;
    Track::State mTrackState          = Track::State::INACTIVE;
    bool         mPreviousGpsFixState = false;
    bool         mGpsInitialConnectFailed = false;  ///< GPS_LOCATION subscribe lost the startup ack race; the retry logs the recovery.
    bool         mGpsWanted = false;                 ///< GPS_LOCATION should stay connected (pre-activity + active track); cleared in disconnect() so the retry never re-wakes the GNSS post-activity.
    bool         mSessionNotEmpty     = false;
    bool         mLapNotEmpty         = false;
    uint32_t     mLapCarryMs          = 0;      ///< Time the last lap handed to this one.
    std::time_t  mPausedLapUtc        = 0;      ///< When a lap was taken in this pause; 0 if none.
    std::time_t  mLapPauseCarrySec    = 0;      ///< Pause the last lap handed to this one's elapsed span.
    Track::Data  mTrackData{};

    // -- Interval training state ----------------------------------------------

    bool mIntervalsMode      = false;
    bool mIntervalsCompleted = false; ///< Set after workout completed; blocks further phase processing
    bool mRunWalkMode        = false; ///< The intervals are Run/Walk's (a plain Start with Run/Walk on)

    /// The intervals settings as a workout program, which mEngine runs step
    /// by step. The program is about 15 KB: the Service is statically
    /// allocated, never on a stack.
    SDK::Workout::IntervalsSpec   mIntervalsSpec;
    SDK::Workout::IntervalsLayout mIntervalsLayout;
    SDK::Workout::Program         mProgram;
    SDK::Workout::Engine          mEngine;
    SDK::Workout::LeadInAlert     mLeadIn;

    // -- Wrist tilt -----------------------------------------------------------

    WristTiltDetector mWristTiltDetector;

    // -- Outdoor stride calibrator ---------------------------------------

    SDK::Calibration::OutdoorStrideCalibrator mCalibrator;

    // -- Structured workouts --------------------------------------------------

    /// The workout files, listed when the GUI starts and no run is going
    /// (about 10 KB). A run reads its workout into mProgram, and so do the
    /// list and the details screen, which only happen before a run.
    SDK::Workout::Library        mLibrary;
    SDK::Fit::FitWorkoutReader   mReader;
    SDK::Workout::ScheduleState  mSchedule;

    bool              mWorkoutMode       = false; ///< A structured workout is running.
    int16_t           mWorkoutRequested  = CustomMessage::TrackStart::kNoWorkout;
    bool              mWorkoutReachedEnd = false; ///< Completion reached; ending early after it still counts.
    SDK::Workout::Ymd mWorkoutDate       = 0;     ///< The running workout's planned day, 0 if not scheduled.
    char              mWorkoutFile[SDK::Workout::Library::kFileBytes] = {};

    SDK::Workout::SpeedGauge     mSpeedGauge;
    SDK::Workout::GpsCatchUp     mGpsCatchUp;  ///< Holds the speed gauge off until the distance catches up.
    SDK::Workout::HeartRateGauge mHrGauge;
    SDK::Workout::ZoneAlerts     mZoneAlerts;
    /// A zone alert's second playing, until it is sent; see playAlertTwice().
    const SDK::Message::RequestBuzzerPlay::Note* mAlertRepeat        = nullptr;
    uint8_t                                      mAlertRepeatCount   = 0;
    uint32_t                                     mAlertRepeatFromMs  = 0;
    uint32_t                                     mAlertRepeatAfterMs = 0;
    float                        mBandLow  = 0.0f; ///< The step's target band, m/s or bpm.
    float                        mBandHigh = 0.0f;

    /// HR zone thresholds from the system settings; the last is maximum HR.
    uint8_t mHrThresholds[CustomMessage::kHrThresholdsCount] = {};

    // -- Pace and heart-rate range alerts -------------------------------------

    RunAlerts::Monitor   mRunAlerts;  ///< About 1.2 KB: the Service is statically allocated.
    RunAlerts::BuzzClock mBuzzClock;  ///< When the buzzer last started, so alerts never overlap.

    // -- Track Run: distance from the lane --------------------------------------

    /// The run's distance, live speed and altitude (in place of the kernel's
    /// GPS distance and the GPS speed), and the stored tracks.
    Run::TrackSource mTrackSrc;
    Oval::TrackStore mStore;
    TrackStoreFile   mStoreFile;
    Run::SensorClock mClock;          ///< "Now" on the GPS readings' clock
    Run::TimeUnwrap  mGpsUnwrap;
    Run::TimeUnwrap  mSysUnwrap;
    Run::WeakGps     mPreRunWeak;     ///< Weak GPS on the start screen
    float    mLatestGpsDistM = std::numeric_limits<float>::quiet_NaN(); ///< The kernel's cumulative GPS distance
    bool     mSrcStartPending = false; ///< Start pressed before the first GPS reading
    uint32_t mStartSysMs      = 0;     ///< System time of Start
    uint32_t mPauseSysMs      = 0;     ///< System time of the pause in force
    /** Pauses begun and ended while the start waits for its first reading
     *  (system times), applied when it starts; a further one is merged into
     *  the last. */
    static constexpr uint8_t kPendingPauses = 4;
    struct PendingPause {
        uint32_t pauseSysMs;
        uint32_t resumeSysMs;
    };
    PendingPause mPendingPauses[kPendingPauses] = {};
    uint8_t      mPendingPauseCount = 0;
    uint8_t  mRunLane         = 1;     ///< Last accepted lane
    float mSavedAscent = 0, mSavedDescent = 0;
    float    mLapAscentM      = 0.0f;  ///< mTrackSrc's ascent and descent at the lap's start
    float    mLapDescentM     = 0.0f;
    bool     mNotStandard     = false; ///< A track in the run was not a standard one (summary)
    uint8_t  mLaneMin         = 0;     ///< Lanes run on a track (summary)
    uint8_t  mLaneMax         = 0;
    /// The start screen's track as last sent (CustomMessage::PreRunTrack).
    struct PreRunState {
        uint8_t  status      = 0;
        uint8_t  trackNumber = 0;
        uint8_t  lane        = 0;
        bool     weakGps     = false;
        uint16_t uses        = 0;
    };
    PreRunState mPreRunSent;
    bool        mPreRunSentOnce = false;
#if TRACKRUN_GPS_TRACE_EN
    GpsTraceWriter mTrace;
#endif

    // -- Lifecycle ------------------------------------------------------------

    void connectGps();
    void connectSensors(); // All except GPS
    void disconnect();
    void onStartGUI();
    void onStopGUI();

    // -- Sensor data dispatch -------------------------------------------------

    void handleSensorsData(uint16_t handle, SDK::Sensor::DataBatch& data);

    // -- Event handlers -------------------------------------------------------

    void handleEvent(const CustomMessage::TrackStart& event);
    void handleEvent(const CustomMessage::TrackStop& event);
    void handleEvent(const CustomMessage::SettingsSave& event);
    void handleEvent(const CustomMessage::TrackPause& event);
    void handleEvent(const CustomMessage::TrackResume& event);
    void handleEvent(const CustomMessage::ManualLap& event);
    void handleEvent(const CustomMessage::IntervalsNextPhase& event);
    void handleEvent(const CustomMessage::WorkoutDetailsRequest& event);
    void handleEvent(const CustomMessage::WorkoutEnd& event);
    void handleEvent(const CustomMessage::SetLane& event);
    void handleEvent(const CustomMessage::TrackListReq& event);
    void handleEvent(const CustomMessage::ForgetTrack& event);

    // -- Track control --------------------------------------------------------

    void sendInitialInfoToGui(bool includeSummary);
    /// Send the GUI a copy of mSummary (see mSummarySent).
    void sendSummary();
    void startTrack(std::time_t utc);
    void processTrack();

    /// What ended a lap, and the workout step it was, for the FIT lap.
    struct LapEnd {
        SDK::Fit::LapTrigger trigger      = SDK::Fit::LapTrigger::Manual;
        uint16_t             wktStepIndex = SDK::Fit::kMessageIndexInvalid;
        SDK::Fit::Intensity  intensity    = SDK::Fit::Intensity::Invalid;
        /// A workout step that ran out (ranOut) ended between two ticks.
        /// carryMs is the time counted beyond its end, for the next lap; stepM
        /// is the distance it covered, the rest of the lap's counted distance
        /// going to the next lap.
        bool                 ranOut       = false;
        uint32_t             carryMs      = 0;
        float                stepM        = 0.0f;
        /// A lap taken while paused ends where it was taken (pausedAtUtc),
        /// splitting the pause; 0 ends it at the pause.
        std::time_t          pausedAtUtc  = 0;
    };
    void saveLap(const LapEnd& end, float autoLapDistanceM = 0.0f);
    void stopTrack(bool discard);
    void pauseTrack(bool pause);
    void buildPartialSummary();
    ActivityWriter::RecordData prepareRecordData();
    LapDivSource getLapDivSource();

    // -- Interval training ----------------------------------------------------

    /// Build the program from the intervals settings and start it.
    void startIntervals();
    /// R2: end the current interval phase or workout step and start the next.
    void nextStep();
    void processIntervals();
    /// A step ended (@p how says why): close its lap, and alert.
    void onIntervalsStepEnded(SDK::Workout::Engine::Change how);
    /// Refresh mTrackData.intervals from the engine's current step.
    void updateIntervalsData();
    void notifyStepChange();
    Track::IntervalsPhase intervalsPhase(uint16_t step) const;

    /// The lap for workout step @p step, ended by @p trigger.
    LapEnd workoutLap(uint16_t step, SDK::Fit::LapTrigger trigger) const;
    /// The lap for the step the engine has just ended, from where it ended.
    LapEnd endedStepLap(SDK::Workout::Engine::Change how) const;
    /// What ended step @p step, as the engine reported it.
    SDK::Fit::LapTrigger lapTrigger(SDK::Workout::Engine::Change how, uint16_t step) const;

    // -- Structured workouts --------------------------------------------------

    /// List the workouts, unless a run is going.
    void scanWorkouts();
    /// Send the list, with today's workout unless it was completed.
    void sendWorkoutList();
    /// Read entry @p index of the list into mProgram.
    bool readWorkout(uint16_t index);
    bool startWorkout(uint16_t index);
    void processWorkout();
    void onWorkoutStepEnded(SDK::Workout::Engine::Change how);
    /// Set the gauges and alerts up for the engine's current step.
    void startWorkoutStep();
    void endWorkout();
    void sendWorkoutData();
    void sendWorkoutSteps();
    void sendWorkoutStep(const SDK::Workout::Step* step, bool next);
    /// A target zone alert. @p twice false plays the pattern once (range alerts).
    void playZoneAlert(SDK::Workout::ZoneAlerts::Alert alert, bool twice = true);
    void playAlertTwice(const SDK::Message::RequestBuzzerPlay::Note notes[], uint8_t count);
    void sendAlertRepeat();
    /// The zone of the current step's target, Unknown with none.
    SDK::Workout::Zone targetZone() const;
    /// A heart-rate target as a bpm band, from the watch's HR thresholds.
    bool hrBand(const SDK::Workout::Step& step, float& low, float& high) const;
    bool hasTrustedHr() const;
    /// A heart-rate sample arrived under skHrFreshMs ago.
    bool hasFreshHrSample() const;
    /// hasTrustedHr(), and the reading is under skHrFreshMs old: a sensor that
    /// has gone quiet leaves its last value behind, which no alert may act on.
    bool hasFreshTrustedHr() const;
    /// The watch's local date, or 0 if its clock is not set.
    SDK::Workout::Ymd localDate();

    /// The run's active time and distance, as the workout engine counts them.
    uint32_t activeTimeMs() const;
    uint32_t activeDistanceCm() const;

    // -- Pace and heart-rate range alerts -------------------------------------

    /// One active second of the range alerts; plays one if due.
    void processRunAlerts();
    void playRunAlert(const RunAlerts::Alert& alert);

    // -- Track Run --------------------------------------------------------------

    /// The system millisecond clock, carried on modulo 2^32 across its wrap
    /// (Run::TimeUnwrap), as the GPS readings' clock is.
    uint32_t sysMs() { return mSysUnwrap(mKernel.sys.getTimeMs()); }
    uint32_t sensorNow() { return mClock.now(sysMs()); }
    /// A GPS reading: the start screen's track, or the run's distance.
    void onGpsReading(const SDK::SensorDataParser::GpsLocation& parser);
    void startTrackSource(uint32_t startMs);
    /// The track distance into the distance counter, up to now.
    void commitDistance();
    /// The live speed from the track distance, and whether it can be used.
    float liveSpeed() const { return mTrackSrc.speedMps(); }
    bool  liveSpeedValid() const;
    /// The track's state into mTrackData, each tick.
    void updateOnTrack();
    /// At the end of a run: the store's tracks updated, and the summary's
    /// track page.
    void finishStore();
    void updatePreRun(bool force = false);
    void sendTrackList();
    void traceRow(const Oval::Sample& s, float rawPrecision, bool preRun);

    // -- Notifications --------------------------------------------------------

    void setCapabilities();
    void requestAccessoryPrepare();   // opt in to external HR (pre-warm at GUI start)
    void requestAccessoryRelease();
    void notifyFirstFix();
    void notifyLapEnd();
    /// Tells the GUI about the lap saveLap() has just saved.
    void sendLapEnded();
    void notifyNewActivity();
    void backlightOn(uint32_t timeoutMs = skBacklightTimeout);
    void playBuzzerPattern(uint16_t beepMs, uint8_t count = 1, uint16_t silenceMs = 100, uint8_t volume = 100);
    void playBuzzerNotes(const SDK::Message::RequestBuzzerPlay::Note notes[], uint8_t count);
    void playVibroPattern(SDK::Message::RequestVibroPlay::Effect effect, uint8_t count = 1, uint16_t silenceMs = 100);

    // -- WristTilt callback ---------------------------------------------------

    virtual void onWristTilt(uint32_t timestampMs) override;
};

#endif // SERVICE_HPP
