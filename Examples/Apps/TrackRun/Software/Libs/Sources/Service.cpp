
#include "Service.hpp"

#include <algorithm>
#include <ctime>
#include <cmath>
#include <memory>
#include <cstring>
#include <utility>

#include "Settings.hpp"
#include "ActivitySummary.hpp"
#include "Track.hpp"
#include "SDK/Tools/FirmwareVersion.hpp"
#include "SDK/Messages/SensorLayerMessages.hpp"
#include "SDK/Messages/AccessoryMessages.hpp"
#include "SDK/Messages/MessageGuard.hpp"
#include "SDK/Utils/Utils.hpp"
#include "SDK/Timer/Timer.hpp"

#include "SDK/SensorLayer/DataParsers/SensorDataParserGpsLocation.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserGpsSpeed.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserGpsDistance.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserPressure.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserHeartRateEx.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserBatteryLevel.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserBatteryMetrics.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserWristMotion.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserFusionRaw.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserRunningCadence.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserGrade.hpp"

#include "SDK/Calibration/StrideMath.hpp"
#include "SDK/Workout/StepLabel.hpp"

#include "Oval/LaneTable.hpp"

#if defined(SIMULATOR)
#include "Oval/Config.hpp"
#endif

#define LOG_MODULE_PRX      "Service"
#define LOG_MODULE_LEVEL    LOG_LEVEL_INFO
#include "SDK/UnaLogger/Logger.h"

namespace {

/** @brief Convert speed (m/s) to pace (s/m). Returns 0 if speed is below threshold. */
static float getPace(float speed, float threshold)
{
    return (speed > threshold) ? (1.0f / speed) : 0.0f;
}

// Average speed per the FIT definition: total distance / active timer time.
// This is NOT the mean of the instantaneous speed samples -- a sample mean
// drifts away from distance/time because sub-threshold samples are dropped
// from the average while their seconds still count toward the duration. Using
// the totals keeps distance, duration and the reported average pace mutually
// consistent on every lap and session.
static float speedFromTotals(float distanceM, float activeTimeS)
{
    return (activeTimeS > 0.0f) ? (distanceM / activeTimeS) : 0.0f;
}

// Days from 1970-01-01 to a civil date (proleptic Gregorian).
static int64_t daysFromCivil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2 ? 1 : 0;
    const int64_t  era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

} // namespace

Service::Service(SDK::Kernel &kernel)
        : mKernel(kernel)
        , mGuiStarted(false)
        , mSettings{}
        , mSettingsSerializer(mKernel, "settings.json")
        , mSummary{}
        , mSummarySent{}
        , mActivitySummarySerializer(mKernel, "Activity/summary.json")
        , mActivityWriter(mKernel, "Activity")
        , mTrackMapBuilder{}
        , mSensorGpsLocation(SDK::Sensor::Type::GPS_LOCATION, skSamplePeriod, skSampleLatency)
        , mSensorGpsSpeed(SDK::Sensor::Type::GPS_SPEED, skSamplePeriod, skSampleLatency)
        , mSensorGpsDistance(SDK::Sensor::Type::GPS_DISTANCE, skSamplePeriod, skSampleLatency)
        , mSensorPressure(SDK::Sensor::Type::PRESSURE, skSamplePeriod, skSampleLatency)
        , mSensorHr(SDK::Sensor::Type::HEART_RATE_EX, skSamplePeriod, skSampleLatency)
        , mSensorBatteryLevel(SDK::Sensor::Type::BATTERY_LEVEL)
        , mSensorBatteryMetrics(SDK::Sensor::Type::BATTERY_METRICS, skSamplePeriod, skSampleLatency)
        , mSensorWristMotion(SDK::Sensor::Type::WRIST_MOTION)
        , mSensorFusion(SDK::Sensor::Type::FUSION_RAW, 1000.0f / skFusionSampleRateHz, 100)
        , mSensorRunningCadence(SDK::Sensor::Type::RUNNING_CADENCE, skSamplePeriod, skSampleLatency)
        , mSensorGrade(SDK::Sensor::Type::GRADE, skSamplePeriod, skSampleLatency)
        , mTimeTracker(kernel.sys)
        , mAltitudeFilter(0.8f)
        , mAltitudeCounter()
        , mBatterySoc(kernel.sys)
        , mBatteryVoltage(kernel.sys)
        , mWristTiltDetector()
        , mCalibrator(mKernel.fs)
        , mSchedule(mKernel.fs)
        , mStoreFile(kernel)
#if TRACKRUN_GPS_TRACE_EN
        , mTrace(kernel)
#endif
{
    mTimeCounter.init();
    mDistanceCounter.init();
    mSpeedCounter.init(0.5f, 300.0f);
    mSpeedFilter.init(0.5f, 300.0f);    // same valid range as the raw counter
    mHrCounter.init(20.0f, 300.0f);
    mAltitudeCounter.init(2.0f);

    WristTiltDetector::Config config{};
    config.sampleRateHz = skFusionSampleRateHz;
    mWristTiltDetector.setConfig(config);

    mWristTiltDetector.setListener(this);

    std::memcpy(mHrThresholds, CustomMessage::kHrThresholdsDefault, sizeof(mHrThresholds));
}

Service::~Service()
{
    disconnect();   // Cleanup resources
}

using SessionStore = SDK::Fit::ActivitySession;

void Service::run()
{
    LOG_INFO("Started\n");

    // Initialize time
    mTimeTracker.init();

    // Get settings
    if (!mSettingsSerializer.load(mSettings)) {
        LOG_WARNING("Failed to load settings\n");
    }

    // Get summary
    if (!mActivitySummarySerializer.load(mSummary)) {
        LOG_WARNING("Failed to load activity summary\n");
    }

    // The stored tracks
    mStoreFile.load(mStore);
    LOG_INFO("%u stored tracks\n", mStore.count());

    // Recover any activity a previous boot left unfinished (power loss /
    // crash mid-recording), before any new track can start.
    if (!SessionStore::pending(mKernel.fs) && mActivityWriter.recoverInterrupted()) {
        LOG_INFO("Recovered an interrupted activity\n");
        notifyNewActivity();
    }

    SDK::Timer guiInitTimeout(TIMER_SECONDS(5));
    guiInitTimeout.start();

    bool firstFix = false;

    std::time_t processedUtc = 0;

    while (true) {
        SDK::MessageBase *msg;
        if (mKernel.comm.getMessage(msg, 500)) {
            // Command handling
            switch (msg->getType()) {

                // Kernel messages
                case SDK::MessageType::COMMAND_APP_STOP:
                    LOG_INFO("Force exit from the application\n");
                    disconnect();   // Cleanup resources
                    if (mTrackState != Track::State::INACTIVE) {
                        if (mAwaitingResume) mActivityWriter.closePending();
                        else stopTrack(false);
                    }
                    // We must release message because this is the last event.
                    mKernel.comm.releaseMessage(msg);
                    return;

                case SDK::MessageType::COMMAND_APP_NOTIF_GUI_RUN:
                    LOG_INFO("GUI is now running\n");
                    onStartGUI();
                    break;

                case SDK::MessageType::COMMAND_APP_NOTIF_GUI_STOP:
                    LOG_INFO("GUI has stopped\n");
                    onStopGUI();
                    break;

                // Custom messages
                case CustomMessage::SETTINGS_SAVE:  {
                    LOG_DEBUG("SETTINGS_SAVE\n");
                    handleEvent(*static_cast<CustomMessage::SettingsSave*>(msg));
                } break;

                case SDK::Session::Suspend:
                    SessionStore::park(*this, !mIntervalsMode && !mWorkoutMode);
                    break;

                case CustomMessage::TRACK_START:
                    if (mLeaving || mAwaitingResume || SessionStore::pending(mKernel.fs)) break;
                    LOG_DEBUG("TRACK_START\n");
                    handleEvent(*static_cast<CustomMessage::TrackStart*>(msg));
                    break;

                case CustomMessage::TRACK_STOP:
                    if (!SessionStore::claim(*this)) break;
                    LOG_DEBUG("TRACK_STOP\n");
                    handleEvent(*static_cast<CustomMessage::TrackStop*>(msg));
                    break;

                case CustomMessage::TRACK_PAUSE:  {
                    LOG_DEBUG("TRACK_PAUSE\n");
                    handleEvent(*static_cast<CustomMessage::TrackPause*>(msg));
                } break;

                case CustomMessage::TRACK_RESUME:
                    if (!SessionStore::claim(*this)) break;
                    LOG_DEBUG("TRACK_RESUME\n");
                    handleEvent(*static_cast<CustomMessage::TrackResume*>(msg));
                    break;

                case CustomMessage::MANUAL_LAP:
                    if (mAwaitingResume || mLeaving) break;
                    LOG_DEBUG("MANUAL_LAP\n");
                    handleEvent(*static_cast<CustomMessage::ManualLap*>(msg));
                    break;

                case CustomMessage::INTERVALS_NEXT_PHASE:  {
                    LOG_DEBUG("INTERVALS_NEXT_PHASE\n");
                    handleEvent(*static_cast<CustomMessage::IntervalsNextPhase*>(msg));
                } break;

                case CustomMessage::WORKOUT_DETAILS_REQUEST:  {
                    LOG_DEBUG("WORKOUT_DETAILS_REQUEST\n");
                    handleEvent(*static_cast<CustomMessage::WorkoutDetailsRequest*>(msg));
                } break;

                case CustomMessage::WORKOUT_END:  {
                    LOG_DEBUG("WORKOUT_END\n");
                    handleEvent(*static_cast<CustomMessage::WorkoutEnd*>(msg));
                } break;

                case CustomMessage::SET_LANE:  {
                    handleEvent(*static_cast<CustomMessage::SetLane*>(msg));
                } break;

                case CustomMessage::TRACK_LIST_REQ:  {
                    handleEvent(*static_cast<CustomMessage::TrackListReq*>(msg));
                } break;

                case CustomMessage::FORGET_TRACK:  {
                    handleEvent(*static_cast<CustomMessage::ForgetTrack*>(msg));
                } break;

                // Sensors messages
                case SDK::MessageType::EVENT_SENSOR_LAYER_DATA: {
                    auto event = static_cast<SDK::Message::Sensor::EventData*>(msg);
                    SDK::Sensor::DataBatch batch(event->data, event->count, event->stride);
                    handleSensorsData(event->handle, batch);
                } break;

                // External accessory link status (WP-S4) -> forward to GUI for
                // the pre-activity HR indicator.
                case SDK::MessageType::EVENT_ACCESSORY_STATUS: {
                    auto* evt = static_cast<SDK::Message::Accessory::EventStatus*>(msg);
                    LOG_INFO("Accessory status: state %u\n", evt->state);
                    SDK::send_msg<CustomMessage::AccessoryStatusUpd>(mKernel, evt->state, evt->name);
                } break;

                default:
                    break;
            }
            // Release message after processing
            mKernel.comm.releaseMessage(msg);
        }


        // Periodic process
        if (mGuiStarted) {
            // Update time every second
            std::time_t utc = mTimeTracker.getExpectedUTC();

            if (processedUtc != utc) {
                processedUtc = utc;

                // GPS_LOCATION is subscribed once at GUI start so acquisition
                // begins on the pre-activity screen. That first attempt can lose
                // a ~100 ms connect race during app startup, which would strand
                // position logging for the entire session (distance/speed still
                // record via the kernel's own GPS_LOCATION listener, so the run
                // looks complete but has no map). Retry until it takes.
                if (mGpsWanted && !mSensorGpsLocation.isConnected()) {
                    connectGps();
                    if (mGpsInitialConnectFailed && mSensorGpsLocation.isConnected()) {
                        mGpsInitialConnectFailed = false;
                        LOG_INFO("GPS location subscription recovered after a lost startup connect\n");
                    }
                }

                // Send to GUI real "local time" to display
                std::tm tmNow = mTimeTracker.getLocalTime(std::time(nullptr));
                SDK::send_msg<CustomMessage::Time>(mKernel, tmNow);

                SDK::send_msg<CustomMessage::Battery>(mKernel, static_cast<uint8_t>(mBatterySoc.get()));

                // The start screen's weak GPS goes on with no readings too.
                updatePreRun();

                // Update GPS fix
                if (mPreviousGpsFixState != mGps.fix) {
                    mPreviousGpsFixState = mGps.fix;

                    if (!firstFix) {
                        notifyFirstFix();
                        firstFix = true;
                    }
                    SDK::send_msg<CustomMessage::GpsFix>(mKernel, mGps.fix);
                }

                if (mTrackState != Track::State::INACTIVE) {
                    mTimeCounter.add(utc);
                    processTrack();
                }
            }
        } else if (mTrackState != Track::State::INACTIVE) {
            // The kernel stopped the GUI mid-run: it exited, crashed or stopped
            // responding. Nothing can stop the run now, so save it, as on
            // COMMAND_APP_STOP, and exit.
            LOG_WARNING("GUI stopped during a track; saving it and exiting\n");
            if (mAwaitingResume) mActivityWriter.closePending();
            else stopTrack(false);
            return;
        } else {
            // Just wait some time to see if GUI starts
            if (guiInitTimeout.expired()) {
                LOG_INFO("No activities, exiting service\n");
                return; // Exit app
            }
        }

        // After the periodic update, so a step that changed on this pass has
        // already dropped the last step's repeat.
        sendAlertRepeat();
    }
}

void Service::connectGps()
{
    if (!mSensorGpsLocation.isConnected()) {
        LOG_DEBUG("Connect to GPS sensor...\n");
        mSensorGpsLocation.connect();
    }
}

void Service::connectSensors()
{
    // Idempotent + self-healing: connect only sensors not already connected,
    // so a subscribe that lost the ~100 ms ack race at track start is retried
    // (pumped from processTrack each tick) instead of dropped for the whole
    // session. Already-connected sensors are skipped, so there is no churn.
    if (!mSensorBatteryLevel.isConnected())   { mSensorBatteryLevel.connect(); }
    if (!mSensorBatteryMetrics.isConnected()) { mSensorBatteryMetrics.connect(); }
    if (!mSensorGpsSpeed.isConnected())       { mSensorGpsSpeed.connect(); }
    if (!mSensorGpsDistance.isConnected())    { mSensorGpsDistance.connect(); }
    if (!mSensorPressure.isConnected())       { mSensorPressure.connect(); }
    if (!mSensorHr.isConnected())             { mSensorHr.connect(); }
    if (!mSensorFusion.isConnected())         { mSensorFusion.connect(); }
    if (!mSensorRunningCadence.isConnected()) { mSensorRunningCadence.connect(); }
    if (!mSensorGrade.isConnected())          { mSensorGrade.connect(); }

    mIsSensorsConnected = true;
}

void Service::disconnect()
{
    if (mIsSensorsConnected) {
        LOG_DEBUG("Disconnect from sensors...\n");

        mSensorGrade.disconnect();
        mSensorFusion.disconnect();
        mSensorRunningCadence.disconnect();
        mSensorHr.disconnect();
        mSensorPressure.disconnect();
        mSensorGpsSpeed.disconnect();
        mSensorGpsDistance.disconnect();
        mSensorBatteryLevel.disconnect();
        mSensorBatteryMetrics.disconnect();

        mIsSensorsConnected = false;
    }

    // The activity is over (stopTrack) or the app is stopping: GPS is no longer
    // wanted, so the run() retry must not re-wake it. Release unconditionally --
    // disconnect() is a no-op if never subscribed, and firing it whenever a
    // handle is held is what releases a listener whose connect-ack timed out
    // (isConnected() would be false in exactly that case).
    mGpsWanted = false;
    LOG_DEBUG("Disconnect from GPS sensor...\n");
    mSensorGpsLocation.disconnect();
}


void Service::handleSensorsData(uint16_t handle, SDK::Sensor::DataBatch& data)
{
    if (mSensorGpsLocation.matchesDriver(handle)) {
        SDK::SensorDataParser::GpsLocation parser(data[0]);
        if (parser.isDataValid()) {
            mGps.timestamp = parser.getTimestamp();
            mGps.fix = parser.isCoordinatesValid();

            if (mGps.fix) { // Do not change position if no fix
                parser.getCoordinates(mGps.latitude, mGps.longitude, mGps.altitude);
                mGpsPosFresh = true;    // consumed by the speed filter each tick
            }
            mGpsCatchUp.onLocation(mGps.fix, parser.getTimestamp());
            LOG_DEBUG("Location: fix %u, lat %f, lon %f\n", mGps.fix, mGps.latitude, mGps.longitude);
            onGpsReading(parser);
        }
    } else if (mSensorGpsSpeed.matchesDriver(handle)) {
        SDK::SensorDataParser::GpsSpeed parser(data[0]);
        if (parser.isDataValid()) {
            mGpsSpeedMs       = parser.getSpeed();  // raw instantaneous speed
            mGpsSpeedValid    = parser.isSpeedValid();
            mGpsDeadReckoning = parser.isDeadReckoning();
            mGpsSpeedFresh    = true;   // consumed by the speed filter each tick
            if (mGpsSpeedValid && mGpsSpeedMs > mGpsSpeedPeakMs &&
                mGpsSpeedMs <= mSpeedCounter.getMaxValid()) {
                mGpsSpeedPeakMs = mGpsSpeedMs;   // for the maxima; see processTrack()
            }
            LOG_DEBUG("Speed:    %.2f m/s (valid %u, dr %u)\n",
                      mGpsSpeedMs, mGpsSpeedValid, mGpsDeadReckoning);
        }
    } else if (mSensorGrade.matchesDriver(handle)) {
        SDK::SensorDataParser::Grade parser(data[0]);
        if (parser.isDataValid()) {
            mGradeData.gradePct   = parser.getGradePct();
            mGradeData.gradeValid = parser.isGradeValid();
            LOG_DEBUG("Grade:    %.2f %% (valid %u)\n",
                      mGradeData.gradePct, mGradeData.gradeValid);
        }
    } else if (mSensorGpsDistance.matchesDriver(handle)) {
        SDK::SensorDataParser::GpsDistance parser(data[0]);
        if (parser.isDataValid()) {
            // The road's distance, through the Session (onGpsReading()): the
            // run's distance comes from mTrackSrc.
            mLatestGpsDistM = parser.getDistance();
            mGpsCatchUp.onDistance(parser.getTimestamp());
            LOG_DEBUG("Distance: %.2f m\n", parser.getDistance());
        }
    } else if (mSensorPressure.matchesDriver(handle)) {
        SDK::SensorDataParser::Pressure parser(data[0]);
        if (parser.isDataValid()) {
            if (!mAltitudeCounter.isValid()) {
                mSeaLevelPressure = parser.getP0();
            }
            float altitude = parser.getAltitude(parser.getPressure(), mSeaLevelPressure);
            float filtered = mAltitudeFilter.execute(altitude);
            mAltitudeCounter.add(filtered);

            LOG_DEBUG("Altitude %.2f (Filtered %.2f) (P0 %f, Pa %f)\n", altitude, filtered, mSeaLevelPressure, parser.getPressure());
        }
    } else if (mSensorHr.matchesDriver(handle)) {
        SDK::SensorDataParser::HeartRateEx parser(data[0]);
        if (parser.isDataValid()) {
            mHrCounter.add(parser.getBpm());           // arbitrated (kernel's choice)
            mTrackData.hrTrustLevel = parser.getTrustLevel();
            mHrSampled   = true;
            mHrSampleMs  = mKernel.sys.getTimeMs();
            mHrSource     = static_cast<uint8_t>(parser.getSource());
            mHrOpticalBpm = static_cast<uint8_t>(parser.getOpticalBpm());
            mHrExternalBpm= static_cast<uint8_t>(parser.getExternalBpm());
            LOG_DEBUG("HR %.1f trust %.1f src %u (opt %u ext %u)\n",
                      parser.getBpm(), parser.getTrustLevel(), mHrSource,
                      mHrOpticalBpm, mHrExternalBpm);
        }
    } else if (mSensorBatteryLevel.matchesDriver(handle)) {
        SDK::SensorDataParser::BatteryLevel parser(data[0]);
        if (parser.isDataValid()) {
            mBatterySoc.set(parser.getCharge());
            LOG_DEBUG("Battery %.1f %%\n", mBatterySoc.get());
        }
    } else if (mSensorBatteryMetrics.matchesDriver(handle)) {
        SDK::SensorDataParser::BatteryMetrics parser(data[0]);
        if (parser.isDataValid()) {
            mBatteryVoltage.set(parser.getVoltage());
            LOG_DEBUG("Battery voltage %.1f V\n", mBatteryVoltage.get());
        }
    } else if (mSensorWristMotion.matchesDriver(handle)) {
        SDK::SensorDataParser::WristMotion parser(data[0]);
        if (parser.isDataValid()) {
            LOG_DEBUG("Wrist Motion detected\n");
            backlightOn();
        }
    } else if (mSensorRunningCadence.matchesDriver(handle)) {
        SDK::SensorDataParser::RunningCadence parser(data[0]);
        if (parser.isDataValid()) {
            mRunningCadence.cadenceSpm   = parser.getCadenceSpm();
            mRunningCadence.cadenceValid = parser.isCadenceValid();
        }
    } else if (mSensorFusion.matchesDriver(handle)) {
        static constexpr uint16_t kBatchSize = 10u;
        TiltImuSample batch[kBatchSize];
        uint16_t batchLen = 0;

        for (uint16_t i = 0; i < data.size(); i++) {
            SDK::SensorDataParser::FusionRaw parser(data[i]);
            if (parser.isDataValid()) {
                SDK::SensorDataParser::FusionRaw::Data sample{};
                parser.getData(sample);
                batch[batchLen].ayLsb = sample.accel.y;
                batch[batchLen].azLsb = sample.accel.z;
                batch[batchLen].gxLsb = sample.gyro.x;
                batch[batchLen].timestampMs = parser.getTimestamp();
                //LOG_DEBUG("AY: %d, GX: %d\n", sample.accel.y, sample.gyro.x);
                ++batchLen;

                if (batchLen == kBatchSize) {
                    mWristTiltDetector.addBatch(batch, kBatchSize);
                    batchLen = 0;
                }
            }
        }

        if (batchLen > 0u) {
            mWristTiltDetector.addBatch(batch, batchLen);
        }
    }
}


void Service::onStartGUI()
{
    mGuiStarted = true;

    setCapabilities();
    requestAccessoryPrepare();   // pre-warm external HR while on the pre-activity screen

    // GPS stays wanted from the pre-activity screen until the activity ends
    // (cleared in disconnect()), so the run() loop keeps it connected during the
    // activity but never re-wakes the GNSS on the post-activity summary screen.
    mGpsWanted = true;

    // Subscribe to GPS to get fix. If this first attempt loses the ~100 ms
    // startup ack race, the run() loop retries; track the outcome so the retry
    // logs the recovery (and field logs reveal how often the race fires).
    connectGps();
    mGpsInitialConnectFailed = !mSensorGpsLocation.isConnected();
    if (mGpsInitialConnectFailed) {
        LOG_WARNING("GPS location subscribe lost the startup race; will retry\n");
    }

    mSensorWristMotion.connect();

    const bool reopen = !mLeaving && mTrackState == Track::State::INACTIVE && SessionStore::pending(mKernel.fs);
    sendInitialInfoToGui(!reopen);
    scanWorkouts();
    sendWorkoutList();
    updatePreRun(true);
    if (reopen) {
        startTrack(mTimeTracker.getExpectedUTC());
    }
}

void Service::onStopGUI()
{
    mGuiStarted = false;

    requestAccessoryRelease();
    mSensorWristMotion.disconnect();
}

void Service::handleEvent(const CustomMessage::TrackStart& event)
{
    // A second start would open a new activity over the running one. The
    // state goes back so the GUI stops waiting for the start.
    if (mTrackState != Track::State::INACTIVE) {
        LOG_WARNING("Start ignored: a track is already on\n");
        SDK::send_msg<CustomMessage::TrackStateUpd>(mKernel, mTrackState);
        return;
    }

    // We can synchronize the time because we haven't started the track yet,
    // and the GPS could have already updated the current time.
    mTimeTracker.init();

    // A workout from the list replaces any armed intervals, and Run/Walk
    // applies only to a plain Start. Run/Walk runs on the intervals engine.
    static_assert(RunAlerts::kNoWorkout == CustomMessage::TrackStart::kNoWorkout, "same no-workout value");
    const RunAlerts::StartMode mode = RunAlerts::startMode(event.intervalsMode, event.workout, mSettings.runAlerts);
    mWorkoutRequested = event.workout;
    mRunWalkMode      = mode == RunAlerts::StartMode::RunWalk;
    mIntervalsMode    = mode == RunAlerts::StartMode::Intervals || mRunWalkMode;

    startTrack(mTimeTracker.getExpectedUTC());
}

void Service::handleEvent(const CustomMessage::TrackStop& event)
{
    stopTrack(event.discard);
    // After a run, a completed workout is no longer today's to offer. The
    // list itself is left as it is: the GUI may be reading it.
    sendWorkoutList();
}

void Service::handleEvent(const CustomMessage::SettingsSave& event)
{
    bool updCaps = mSettings.phoneNotifEn != event.settings.phoneNotifEn;
    // The lane is the service's own (SetLane): the GUI's copy of the
    // settings can hold an older one.
    const uint8_t lane = mSettings.lastLane;
    mSettings = event.settings;
    mSettings.lastLane = lane;
    if (!mSettingsSerializer.save(mSettings)) {
        // They apply until the app closes; the GUI says so.
        LOG_ERROR("Settings not saved\n");
        SDK::send_msg<CustomMessage::SettingsSaveFailed>(mKernel);
    }

    if (updCaps) {
        setCapabilities();
    }
}

void Service::handleEvent(const CustomMessage::TrackPause& /*event*/)
{
    pauseTrack(true);
}

void Service::handleEvent(const CustomMessage::TrackResume& /*event*/)
{
    pauseTrack(false);
}

void Service::handleEvent(const CustomMessage::ManualLap& /*event*/)
{
    // A lap taken while paused is held until the run resumes, then ends where
    // it was taken; a run saved without resuming ends at the pause, as if it
    // had not been taken. Free runs only -- a paused workout does not move to
    // its next step -- one per pause, and only with something in it.
    if (mTrackState == Track::State::PAUSED) {
        if (mIntervalsMode || mWorkoutMode || !mLapNotEmpty || mPausedLapUtc != 0) {
            return;
        }
        mPausedLapUtc = mTimeCounter.getCurrent();
        // Not saved until the run resumes: the lap so far, from the counters
        // as saveLap() reads them -- the track data is the last tick's.
        const uint32_t lapMs   = static_cast<uint32_t>(mTimeCounter.getLapValueActive()) * 1000u + mLapCarryMs;
        const float    lapM    = mDistanceCounter.getLapValueActive();
        const float    lapPace = getPace(speedFromTotals(lapM, static_cast<float>(lapMs) / 1000.0f),
                                         mSpeedCounter.getMinValid());
        SDK::send_msg<CustomMessage::LapEnded>(
            mKernel, mTrackData.lapNum + 1, mTrackData.lapNum,
            LapSummary{static_cast<std::time_t>((lapMs + 500u) / 1000u), lapM, lapPace});
        notifyLapEnd();
        return;
    }
    // In a workout each step is a lap: the lap button moves to the next.
    if (mWorkoutMode) {
        nextStep();
        return;
    }
    saveLap(LapEnd{});
    sendLapEnded();
    notifyLapEnd();
}

void Service::setCapabilities()
{
    auto *msg = mKernel.comm.allocateMessage<SDK::Message::RequestSetCapabilities>();
    if (msg) {
        msg->enPhoneNotification = mSettings.phoneNotifEn;
        msg->enUsbChargingScreen = false;
        msg->enMusicControl = true;
        mKernel.comm.sendMessage(msg);
        mKernel.comm.releaseMessage(msg);
    }
}

void Service::requestAccessoryPrepare()
{
    // Pre-acquire an external HR strap at the pre-activity screen (sent at
    // onStartGUI). No-op kernel-side unless external HR is enabled in Settings.
    auto *msg = mKernel.comm.allocateMessage<SDK::Message::Accessory::RequestPrepare>();
    if (msg) {
        msg->kinds = SDK::Accessory::Kind::HRM;
        mKernel.comm.sendMessage(msg);
        mKernel.comm.releaseMessage(msg);
    }
}

void Service::requestAccessoryRelease()
{
    auto *msg = mKernel.comm.allocateMessage<SDK::Message::Accessory::RequestRelease>();
    if (msg) {
        msg->kinds = 0;   // release everything we acquired
        mKernel.comm.sendMessage(msg);
        mKernel.comm.releaseMessage(msg);
    }
}


void Service::notifyFirstFix()
{
    backlightOn();
    playBuzzerPattern(150, 3);
    playVibroPattern(SDK::Message::RequestVibroPlay::Effect::STRONG_CLICK_100);
}

void Service::sendLapEnded()
{
    // The lap as saved, so the lap pop-up agrees with the summary: the track
    // data the GUI last had holds the figures of the tick before.
    if (mSummary.laps.empty()) {
        return;
    }
    SDK::send_msg<CustomMessage::LapEnded>(mKernel, mTrackData.lapNum, mTrackData.lapNum - 1,
                                           mSummary.laps.back());
}

void Service::notifyLapEnd()
{
    backlightOn();
    playBuzzerPattern(150, 3);
    playVibroPattern(SDK::Message::RequestVibroPlay::Effect::ALERT_750MS_100);
}

void Service::notifyNewActivity()
{
    auto *msg = mKernel.comm.allocateMessage<SDK::Message::CommandAppNewActivity>();
    if (msg) {
        mKernel.comm.sendMessage(msg);
        mKernel.comm.releaseMessage(msg);
    }
}

void Service::backlightOn(uint32_t timeoutMs)
{
    auto bl = SDK::make_msg<SDK::Message::RequestBacklightSet>(mKernel);
    if (bl) {
        bl->brightness       = 100;
        bl->autoOffTimeoutMs = timeoutMs;
        bl.send();
    }
}

void Service::playBuzzerPattern(uint16_t beepMs, uint8_t count, uint16_t silenceMs, uint8_t volume)
{
    if (count == 0) {
        return;
    }
    mBuzzClock.started(mKernel.sys.getTimeMs());

    // A series of N beeps needs 2*N-1 notes (beeps + silences between them).
    // Cap to what fits in skMaxNotes: max count = (skMaxNotes + 1) / 2 = 5.
    const uint8_t maxCount = (SDK::Message::RequestBuzzerPlay::skMaxNotes + 1u) / 2u;
    if (count > maxCount) {
        count = maxCount;
    }

    auto* msg = mKernel.comm.allocateMessage<SDK::Message::RequestBuzzerPlay>();
    if (msg) {
        uint8_t n = 0;
        for (uint8_t i = 0; i < count; ++i) {
            msg->notes[n].volume = volume;
            msg->notes[n].time = beepMs;
            ++n;
            if (i < count - 1u) {
                msg->notes[n].volume = 0;
                msg->notes[n].time = silenceMs;
                ++n;
            }
        }
        msg->notesCount = n;
        mKernel.comm.sendMessage(msg);
        mKernel.comm.releaseMessage(msg);
    }
}

void Service::playBuzzerNotes(const SDK::Message::RequestBuzzerPlay::Note notes[], uint8_t count)
{
    if (count > SDK::Message::RequestBuzzerPlay::skMaxNotes) {
        count = SDK::Message::RequestBuzzerPlay::skMaxNotes;
    }
    mBuzzClock.started(mKernel.sys.getTimeMs());

    auto* msg = mKernel.comm.allocateMessage<SDK::Message::RequestBuzzerPlay>();
    if (msg) {
        for (uint8_t i = 0; i < count; ++i) {
            msg->notes[i] = notes[i];
        }
        msg->notesCount = count;
        mKernel.comm.sendMessage(msg);
        mKernel.comm.releaseMessage(msg);
    }
}

void Service::playVibroPattern(SDK::Message::RequestVibroPlay::Effect effect, uint8_t count, uint16_t silenceMs)
{
    if (count == 0) {
        return;
    }

    // A series of N effects needs 2*N-1 notes (effects + silences between them).
    // Cap to what fits in skMaxNotes: max count = (skMaxNotes + 1) / 2 = 4.
    const uint8_t maxCount = (SDK::Message::RequestVibroPlay::skMaxNotes + 1u) / 2u;
    if (count > maxCount) {
        count = maxCount;
    }

    auto* msg = mKernel.comm.allocateMessage<SDK::Message::RequestVibroPlay>();
    if (msg) {
        uint8_t n = 0;
        for (uint8_t i = 0; i < count; ++i) {
            msg->notes[n].effect = static_cast<uint8_t>(effect);
            msg->notes[n].pause = 0;
            ++n;
            if (i < count - 1u) {
                msg->notes[n].effect = static_cast<uint8_t>(SDK::Message::RequestVibroPlay::Effect::NO_EFFECT);
                msg->notes[n].pause = silenceMs;
                ++n;
            }
        }
        msg->notesCount = n;
        mKernel.comm.sendMessage(msg);
        mKernel.comm.releaseMessage(msg);
    }
}


ActivityWriter::RecordData Service::prepareRecordData()
{
    ActivityWriter::RecordData fitRecord{};

    fitRecord.timestamp    = mTimeCounter.getCurrent();

    // On a calibrated track the position is on the runner's lane line.
    double laneLat = 0.0, laneLon = 0.0;
    if (mTrackSrc.lanePosition(laneLat, laneLon)) {
        fitRecord.set(ActivityWriter::RecordData::Field::COORDS, true);
        fitRecord.latitude  = static_cast<float>(laneLat);
        fitRecord.longitude = static_cast<float>(laneLon);
    } else {
        fitRecord.set(ActivityWriter::RecordData::Field::COORDS, mGps.fix);
        fitRecord.latitude  = mGps.latitude;
        fitRecord.longitude = mGps.longitude;
    }

    // The live speed from the run's distance, as the display has it, so the
    // records agree with max_speed.
    fitRecord.set(ActivityWriter::RecordData::Field::SPEED, mTrackSrc.speedReady());
    fitRecord.speed        = liveSpeed();

    // Held on a track at the altitude where the runner joined it.
    float altM = 0.0f;
    fitRecord.set(ActivityWriter::RecordData::Field::ALTITUDE, mTrackSrc.altitude(altM));
    fitRecord.altitude     = altM;

    // A sensor that has gone quiet leaves its last readings behind: leave
    // them out.
    const bool hrFresh      = hasFreshHrSample();
    const bool hasHeartRate = hasFreshTrustedHr();
    fitRecord.set(ActivityWriter::RecordData::Field::HEART_RATE, hasHeartRate);
    fitRecord.heartRate    = mHrCounter.getCurrent();
    // Tag each record with where the HR came from (none when no valid HR).
    fitRecord.hrSource     = hasHeartRate ? mHrSource : 0;
    fitRecord.hrOpticalBpm = hrFresh ? mHrOpticalBpm : 0;
    fitRecord.hrExternalBpm= hrFresh ? mHrExternalBpm : 0;

    // Both samples must be checked every call; evaluate separately to avoid short-circuit.
    const bool socReady     = mBatterySoc.isDue();
    const bool voltReady    = mBatteryVoltage.isDue();
    const bool batteryReady = socReady && voltReady;
    if (batteryReady) {
        mBatterySoc.consume();
        mBatteryVoltage.consume();
    }
    fitRecord.set(ActivityWriter::RecordData::Field::BATTERY, batteryReady);
    fitRecord.batteryLevel   = static_cast<uint8_t>(mBatterySoc.get());
    fitRecord.batteryVoltage = static_cast<uint16_t>(mBatteryVoltage.get() * 1000);

    fitRecord.set(ActivityWriter::RecordData::Field::CADENCE, mRunningCadence.cadenceValid);
    fitRecord.cadenceSpm = mRunningCadence.cadenceSpm;

    // Implied step length is derived SDK-side from GPS speed + cadence (the
    // kernel no longer emits it). Gated to 0.15-2.50 m, preserving the prior
    // record.step_length values.
    const SDK::Calibration::StrideMath::StepLength stepLen =
        SDK::Calibration::StrideMath::impliedStepLengthM(
            mSpeedFilter.getInstantSpeed(),
            mSpeedFilter.hasCurrentSample() && !mGpsDeadReckoning,
            mRunningCadence.cadenceSpm, mRunningCadence.cadenceValid);
    fitRecord.set(ActivityWriter::RecordData::Field::STEP_LENGTH, stepLen.valid);
    fitRecord.stepLengthM = stepLen.meters;

    return fitRecord;
}

void Service::sendInitialInfoToGui(bool includeSummary)
{
    // Settings
    uint8_t hrThresholds[CustomMessage::kHrThresholdsCount];
    memcpy(hrThresholds, CustomMessage::kHrThresholdsDefault, sizeof(hrThresholds));

    if (auto msg = SDK::make_msg<SDK::Message::RequestSystemSettings>(mKernel)) {
        if (msg.send(100) && msg.ok()) {
            mIsImperial = msg->imperialUnits;
            mTimeFormat12h = msg->timeFormat;

            if (msg->heartRateCount > CustomMessage::kHrThresholdsCount) {
                msg->heartRateCount = CustomMessage::kHrThresholdsCount;
            }

            if (msg->heartRateCount > 0) {
                // Copy received elements
                uint8_t i = 0;
                for (; i < msg->heartRateCount; ++i) {
                    hrThresholds[i] = msg->heartRateTh[i];
                }

                // Complete the array elements to the full number
                for (; i < CustomMessage::kHrThresholdsCount; ++i) {
                    if (i > 0) {
                        hrThresholds[i] = hrThresholds[i - 1] + 20;
                    } else {
                        hrThresholds[i] = CustomMessage::kHrThresholdsDefault[0];
                    }
                }
            }
        }
    }

    std::memcpy(mHrThresholds, hrThresholds, sizeof(mHrThresholds));
    SDK::send_msg<CustomMessage::SettingsUpd>(mKernel, mSettings, mIsImperial, mTimeFormat12h, hrThresholds, CustomMessage::kHrThresholdsCount);
    if (includeSummary) sendSummary();
    SDK::send_msg<CustomMessage::Battery>(mKernel, static_cast<uint8_t>(mBatterySoc.get()));
}

void Service::sendSummary()
{
    mSummarySent = mSummary;
    SDK::send_msg<CustomMessage::Summary>(mKernel, &mSummarySent);
}

void Service::startTrack(std::time_t utc)
{
    // Create the activity file first: a track that can't be recorded is not
    // started, and leaves everything as it was. A run whose save failed earlier
    // in this session left its recovery marker; finish that activity first, as
    // at launch, before the new run's marker replaces it.
    if (!SessionStore::pending(mKernel.fs) && mActivityWriter.recoverInterrupted()) {
        LOG_INFO("Recovered an unfinished activity\n");
        notifyNewActivity();
    }
    ActivityWriter::AppInfo info{};
    info.timestamp = utc;
    info.appVersion = SDK::ParseVersion(BUILD_VERSION).u32;
    info.devID = DEV_ID;
    info.appID = APP_ID;
    const bool restoring = SessionStore::pending(mKernel.fs);
    if (!restoring && !mActivityWriter.start(info)) {
        LOG_ERROR("Can't create the activity file; the track is not started\n");
        SDK::send_msg<CustomMessage::TrackStartFailed>(mKernel);
        return;
    }

    // Reset data
    mTrackData = {};

    mTimeCounter.reset();
    mTimeCounter.add(utc);

    mDistanceCounter.reset();
    mDistanceCounter.add(0.0f); // from 0, however soon the first readings come
    mSpeedCounter.reset();
    mSpeedFilter.reset();
    mHrCounter.reset();
    mHrSource = 0;  // don't carry a prior track's HR source/readings into the new session
    mHrOpticalBpm = 0;
    mHrExternalBpm = 0;
    mAltitudeFilter.reset();
    mAltitudeCounter.reset();
    mBatterySoc.reset(skBatteryLogPeriodMs);
    mBatteryVoltage.reset(skBatteryLogPeriodMs);
    mGps.reset();
    mRunningCadence = {};

    // Outdoor stride calibrator: reset latched inputs and load the stored LUT
    // for this session.
    mGradeData = {};
    mGpsSpeedValid    = false;
    mGpsSpeedFresh    = false;
    mGpsPosFresh      = false;
    mGpsSpeedPeakMs   = 0.0f;
    mGpsDeadReckoning = false;
    mGpsCatchUp.reset();
    mLastCalibUtc     = 0;
    mCalibrator.load();
    if (mSettings.calibTraceEn) {
        // Debug: per-tick CSV trace pulled over USB mass storage.
        mCalibrator.enableTrace("../SharedData/stride_trace.csv");
    }

    mSessionNotEmpty = false;
    mLapNotEmpty = false;
    mSavedAscent = mSavedDescent = 0.0f;
    mTrackSrc.restoreElevation(0, 0);
    mLapAscentM  = 0.0f;
    mLapDescentM = 0.0f;
    mLapCarryMs = 0;
    mPausedLapUtc = 0;
    mLapPauseCarrySec = 0;

    // Pace and heart-rate range alerts, with the settings at the start. Before
    // the workout starts: its first step sets the alerts' first segment.
    mRunAlerts.configure(mSettings.runAlerts);

    // Intervals mode initialization
    mIntervalsCompleted = false;
    mTrackData.intervalsMode = mIntervalsMode;
    if (mIntervalsMode) {
        startIntervals();
    }

    // A structured workout from the list
    mWorkoutMode       = false;
    mWorkoutReachedEnd = false;
    mWorkoutDate       = 0;
    mWorkoutFile[0]    = '\0';
    if (!mIntervalsMode && mWorkoutRequested >= 0) {
        mWorkoutMode = startWorkout(static_cast<uint16_t>(mWorkoutRequested));
    }
    mTrackData.workoutMode = mWorkoutMode;
    if (mWorkoutMode) {
        sendWorkoutSteps();
    }
    if (mIntervalsMode) {
        mRunAlerts.startSegment(RunAlerts::forPhase(mTrackData.intervals.phase), activeDistanceCm());
    } else if (!mWorkoutMode) {
        mRunAlerts.startSegment(RunAlerts::kFreeRun, activeDistanceCm());
    }

    // Each workout step is a lap: reserve them all up front.
    std::size_t lapReserve = skLapReserve;
    if (mIntervalsMode || mWorkoutMode) {
        const uint64_t steps = SDK::Workout::totals(mProgram).stepsRun;
        lapReserve += static_cast<std::size_t>(
            std::min<uint64_t>(steps, skMaxWorkoutLapReserve));
    }
    mSummary = ActivitySummary{};
    mSummary.laps.reserve(lapReserve);

    // Configure TrackMapBuilder
    mTrackMapBuilder.reset();
    SDK::TrackMapBuilder::GpsPoint startGpsPoint{ mGps.latitude, mGps.longitude };
    mTrackMapBuilder.setDistanceThreshold(startGpsPoint, skMapDistanceThreshold);

    // Determine lap split source. In intervals mode each phase (warm up / run /
    // rest / cool down), and in a workout each step, is recorded as its own lap,
    // so the alert-based auto-lap is disabled to avoid splitting one across laps.
    mLapDivSource = (mIntervalsMode || mWorkoutMode) ? LapDivSource::OFF : getLapDivSource();

    mWristTiltDetector.reset();

    if (restoring && !SessionStore::reopenPaused(*this, utc)) {
        LOG_ERROR("Could not reopen suspended activity\n");
        // Leave the paused menu. Relaunch retries I/O or runs marker recovery.
        SDK::send_msg<SDK::Session::Signal<SDK::Session::Kept>>(mKernel);
        return;
    }
    connectSensors();

    if (mIntervalsMode || mWorkoutMode) {
        mActivityWriter.addWorkout(mProgram);
    }

    // The run's distance from the lane, once the FIT file is open (the GPS
    // trace pairs with it). Before the first GPS reading the sensor clock is
    // not known: the run starts on it at the first reading.
    mStartSysMs = sysMs();
    mPendingPauseCount = 0;
    if (!restoring) {
        mRunLane = mSettings.lastLane;
        mLaneMin = mLaneMax = 0;
        mNotStandard = false;
    }
    if (mClock.synced()) {
        startTrackSource(sensorNow());
    } else {
        mSrcStartPending = true;
    }

    if (restoring) {
        mPauseSysMs = sysMs();
        mTrackSrc.pause(sensorNow());
        buildPartialSummary();
        sendSummary();
        processTrack();
        SDK::send_msg<CustomMessage::TrackStateUpd>(mKernel, mTrackState);
        SDK::send_msg<SDK::Session::Signal<SDK::Session::Prompt>>(mKernel);
        return;
    }

    mTrackState = Track::State::ACTIVE;

    SDK::send_msg<CustomMessage::TrackStateUpd>(mKernel, mTrackState);
}

void Service::processTrack()
{
    LOG_DEBUG("Time: %u / %u\n", static_cast<uint32_t>(mTimeCounter.getValueActive()), static_cast<uint32_t>(mTimeCounter.getValueTotal()));

    // Retry any track-sensor subscription that lost the connect-ack race at
    // track start. connectSensors() is idempotent, so this is a cheap no-op
    // once everything is connected, and it runs only while the track is active
    // (processTrack) so it never re-powers sensors after the track ends.
    connectSensors();

    // Creating map
    SDK::TrackMapBuilder::GpsPoint newPoint{ mGps.latitude, mGps.longitude };
    // Add point to the track map
    if (mGps.fix && mTrackState == Track::State::ACTIVE) {
        mTrackMapBuilder.addPoint(newPoint);
    }

    // Time, s
    mTrackData.totalTime = mTimeCounter.getValueActive();
    mTrackData.lapTime = mTimeCounter.getLapValueActive();

    // The run's distance, from the lane on a track, else the GPS distance.
    if (mTrackState == Track::State::ACTIVE) {
        Run::Baro baro;
        baro.valid    = mAltitudeCounter.isValid();
        baro.altM     = mAltitudeCounter.getCurrent();
        baro.ascentM  = mAltitudeCounter.getAscent();
        baro.descentM = mAltitudeCounter.getDescent();
        mTrackSrc.tick(sensorNow(), baro);
    }
    if (mTrackSrc.running()) {
        mDistanceCounter.add(mTrackSrc.totalM());
    }

    // Distance, m
    mTrackData.distance = mDistanceCounter.getValueActive();
    mTrackData.lapDistance = mDistanceCounter.getLapValueActive();

    // Speed, m/s
    //
    // The live speed and pace shown to the user are the run's distance over a
    // rolling window (Run::TrackSource, liveSpeed()), not the GPS speed: a
    // single sample's noise moves the pace readout by tens of seconds per
    // kilometre. The window holds while paused, so the readout freezes for
    // the pause. The speed counter takes the same figure, once a tick.
    if (mTrackState == Track::State::ACTIVE) {
        // The GPS speed, for the stride calibrator only.
        mSpeedFilter.tick(mGpsSpeedMs, mGpsSpeedValid && mGpsSpeedFresh,
                          mGps.latitude, mGps.longitude, mGps.fix && mGpsPosFresh);
        // The maxima from the live speed, which the display shows.
        if (liveSpeed() > 0.0f) {
            mSpeedCounter.add(liveSpeed());
        }
    }
    // Consumed every tick, paused or not, so a sample counts as fresh only on the
    // tick that follows it -- including the first tick after a resume.
    mGpsSpeedFresh  = false;
    mGpsPosFresh    = false;
    mGpsSpeedPeakMs = 0.0f;
    // The live speed: the run's distance over a rolling window
    // (Run::TrackSource), not the GPS speed.
    mTrackData.speed = liveSpeed();

    mTrackData.avgSpeed    = speedFromTotals(mTrackData.distance, mTrackData.totalTime);
    mTrackData.maxSpeed    = mSpeedCounter.getMaximum();
    mTrackData.avgLapSpeed = speedFromTotals(mTrackData.lapDistance, mTrackData.lapTime);
    mTrackData.maxLapSpeed = mSpeedCounter.getLapMaximum();


    // Pace, s/m
    const float kMinSpeed = mSpeedCounter.getMinValid();
    mTrackData.pace = getPace(mTrackData.speed, kMinSpeed);
    mTrackData.avgPace = getPace(mTrackData.avgSpeed, kMinSpeed);
    mTrackData.lapPace = getPace(mTrackData.avgLapSpeed, kMinSpeed);


    // HR
    mTrackData.hr = mHrCounter.getCurrent();
    mTrackData.hrSource = mHrSource;  // for the in-activity source-driven HR icon
    mTrackData.avgHR = mHrCounter.getAverage();
    mTrackData.maxHR = mHrCounter.getMaximum();
    mTrackData.avgLapHR = mHrCounter.getLapAverage();
    mTrackData.maxLapHR = mHrCounter.getLapMaximum();


    // Altitude, m: held on a track
    float altM = 0.0f;
    mTrackData.elevation = mTrackSrc.altitude(altM) ? altM : mAltitudeCounter.getCurrent();

    updateOnTrack();

    // Intervals state machine - only while actively running (not paused)
    if (mIntervalsMode && mTrackState == Track::State::ACTIVE) {
        processIntervals();
    }
    if (mWorkoutMode && mTrackState == Track::State::ACTIVE) {
        processWorkout();
    }

    // Update GUI
    SDK::send_msg<CustomMessage::TrackDataUpd>(mKernel, mTrackData);


    if (mTrackState == Track::State::ACTIVE) {
        // Feed the outdoor stride calibrator from the latest latched values,
        // inline at the 1 Hz record-write point and before the FIT write.
        {
            SDK::Calibration::CalibratorSample cs;
            cs.gps_speed_ms           = mSpeedFilter.getInstantSpeed();
            cs.gps_speed_valid        = mSpeedFilter.hasCurrentSample();
            cs.gps_fix_dead_reckoning = mGpsDeadReckoning;
            cs.cadence_spm            = mRunningCadence.cadenceSpm;
            cs.cadence_valid          = mRunningCadence.cadenceValid;
            cs.grade_pct              = mGradeData.gradePct;
            cs.grade_valid            = mGradeData.gradeValid;

            const std::time_t nowUtc = mTimeCounter.getCurrent();
            cs.delta_t_s = (mLastCalibUtc == 0)
                ? 1.0f
                : static_cast<float>(nowUtc - mLastCalibUtc);
            mLastCalibUtc = nowUtc;

            mCalibrator.ingestSample(cs);
        }

        // Save record to the FIT file
        ActivityWriter::RecordData fitRecord = prepareRecordData();
        mActivityWriter.addRecord(fitRecord);

        mSessionNotEmpty = true;    // Session has at least one record
        mLapNotEmpty = true;        // Lap has at least one record

        // Next lap
        bool  switchLap        = false;
        float autoLapDistanceM = 0.0f;  // >0 marks a grid-aligned distance auto-lap
        switch (mLapDivSource) {
        case LapDivSource::DISTANCE: {
            const float target = Settings::Alerts::Distance::toMeters(mSettings.alertDistanceId, mIsImperial);
            if (mDistanceCounter.getLapValueActive() >= target) {
                switchLap        = true;
                autoLapDistanceM = target;
            }
            break;
        }
        case LapDivSource::TIME:
            switchLap = static_cast<uint32_t>(mTimeCounter.getLapValueActive()) >= Settings::Alerts::Time::toSeconds(mSettings.alertTimeId);
            break;

        case LapDivSource::OFF:
        default:
            break;
        }

        if (switchLap) {
            LapEnd end;
            end.trigger = mLapDivSource == LapDivSource::DISTANCE
                              ? SDK::Fit::LapTrigger::Distance
                              : SDK::Fit::LapTrigger::Time;
            // A distance auto-lap is saved at exactly the target distance,
            // with the overshoot carried into the next lap; LapEnded carries
            // the lap as saved, so the lap pop-up shows the same.
            saveLap(end, autoLapDistanceM);
            sendLapEnded();
            notifyLapEnd();
        }

        // After this second's lap alert, so a range alert waits for it.
        processRunAlerts();
    }

}

void Service::commitDistance()
{
    // The distance counter takes the track distance at each tick; a lap,
    // pause or stop between ticks takes it up to now.
    if (mTrackSrc.running()) {
        mDistanceCounter.add(mTrackSrc.totalM());
    }
}

void Service::saveLap(const LapEnd& end, float autoLapDistanceM)
{
    commitDistance();
    // The time counter counts whole seconds. A workout step that ran out
    // ended between two of them: what came after its end (end.carryMs) goes
    // to the next lap, and this lap gets what the last one handed it.
    const uint32_t countedMs = static_cast<uint32_t>(mTimeCounter.getLapValueActive()) * 1000u + mLapCarryMs;
    const uint32_t lapMs     = countedMs > end.carryMs ? countedMs - end.carryMs : 0u;
    const float    lapTime   = static_cast<float>(lapMs) / 1000.0f;
    const int32_t  shiftMs   = static_cast<int32_t>(mLapCarryMs) - static_cast<int32_t>(end.carryMs);
    mLapCarryMs = end.carryMs;

    // A distance auto-lap (autoLapDistanceM > 0) is recorded as exactly the
    // target distance; the overshoot is carried into the next lap below. This
    // keeps lap boundaries on the km/mi grid and makes the reported lap pace
    // agree with the lap duration. A workout step that ran out does the same
    // with what was run beyond its end.
    const bool  gridLap     = autoLapDistanceM > 0.0f;
    const bool  stepLap     = end.ranOut;
    const float counted     = mDistanceCounter.getLapValueActive();
    const float lapDistance = gridLap ? autoLapDistanceM
                            : stepLap ? std::min(end.stepM, counted)
                                      : counted;
    const float lapSpeed    = speedFromTotals(lapDistance, lapTime);

    // Accumulate lap into summary. Its whole seconds are rounded, as the
    // summary rounds the pace, so a 1 km lap's time and pace read the same.
    mSummary.laps.push_back({
        static_cast<std::time_t>((lapMs + 500u) / 1000u),
        lapDistance,
        getPace(lapSpeed, mSpeedCounter.getMinValid())
    });

    // Save lap to the FIT file
    ActivityWriter::LapData fitLap{};

    // Every user stop pauses first -- the GUI pauses on entering the stop menu
    // and the confirm needs a hold -- so the span between that pause and the
    // save is UI time, not activity time. End at the pause instant and trim the
    // same tail from the elapsed span. A lap taken while paused ends where it
    // was taken instead, and the rest of the pause goes to the next lap's
    // elapsed span. A mid-activity lap is not paused, so the tail is zero there
    // -- though only the GUI guarantees that for the intervals phase advance,
    // which does not check the state.
    const std::time_t endUtc  = end.pausedAtUtc != 0 ? end.pausedAtUtc : mTimeCounter.getEndValue();
    const std::time_t tailSec = mTimeCounter.getCurrent() - endUtc;
    const std::time_t headSec = mLapPauseCarrySec;
    mLapPauseCarrySec = end.pausedAtUtc != 0 ? tailSec : 0;

    fitLap.timestamp = endUtc;
    fitLap.timeStart = mTimeCounter.getCurrent() - mTimeCounter.getLapValueTotal() - headSec;
    fitLap.duration  = lapTime;
    fitLap.elapsed   = std::max(static_cast<float>(mTimeCounter.getLapValueTotal() + headSec - tailSec)
                                    + static_cast<float>(shiftMs) / 1000.0f,
                                0.0f);

    fitLap.distance  = lapDistance;

    fitLap.speedAvg  = lapSpeed;
    fitLap.speedMax  = mSpeedCounter.getLapMaximum();

    fitLap.hrAvg     = mHrCounter.getLapAverage();
    fitLap.hrMax     = mHrCounter.getLapMaximum();

    // As the session's: none counted on a track.
    const float lapAsc  = mTrackSrc.ascentM() - mLapAscentM;
    const float lapDesc = mTrackSrc.descentM() - mLapDescentM;
    fitLap.ascent    = lapAsc > 0.0f ? lapAsc : 0.0f;
    fitLap.descent   = lapDesc > 0.0f ? lapDesc : 0.0f;
    mLapAscentM      = mTrackSrc.ascentM();
    mLapDescentM     = mTrackSrc.descentM();
    mTrackSrc.lapsHold(mLapAscentM, mLapDescentM);

    fitLap.wktStepIndex = end.wktStepIndex;
    fitLap.intensity    = end.intensity;
    fitLap.trigger      = end.trigger;

    mActivityWriter.addLap(fitLap);
    mTrackData.lapNum++;

    LOG_INFO("Lap_%u saved. UTC: %u\n", mTrackData.lapNum, static_cast<uint32_t>(mTimeCounter.getCurrent()));
    LOG_INFO("Time: %.3f / %u s\n", lapTime, static_cast<uint32_t>(mTimeCounter.getLapValueTotal()));
    LOG_INFO("Distance: %.3f m\n", lapDistance);
    LOG_INFO("Speed: %.3f / %.3f m/s\n", lapSpeed, mSpeedCounter.getLapMaximum());
    LOG_INFO("Heart rate: %.0f / %.0f bpm\n", mHrCounter.getLapAverage(), mHrCounter.getLapMaximum());
    LOG_INFO("Ascent/Descent: %.1f / %.1f m\n", fitLap.ascent, fitLap.descent);

    // Reset lap counters
    mTimeCounter.resetLap();
    if (gridLap || stepLap) {
        mDistanceCounter.advanceLap(lapDistance);
    } else {
        mDistanceCounter.resetLap();
    }
    mSpeedCounter.resetLap();
    mHrCounter.resetLap();
    mAltitudeCounter.resetLap();

    // Clear track data
    mTrackData.lapTime = 0;
    mTrackData.lapDistance = 0.0f;
    mTrackData.maxLapSpeed = 0.0f;
    mTrackData.avgLapSpeed = 0.0f;
    mTrackData.avgLapHR = 0.0f;
    mTrackData.maxLapHR = 0.0f;

    mLapNotEmpty = false;
}

void Service::buildPartialSummary()
{
    // Same end instant as the FIT session, so the .json summary and the
    // .fit for one activity do not disagree by the trimmed tail.
    mSummary.utc       = mTimeCounter.getEndValue();
    mSummary.time      = mTimeCounter.getValueActive();
    mSummary.distance  = mDistanceCounter.getValueActive();
    mSummary.speedAvg  = speedFromTotals(mSummary.distance, mSummary.time);
    mSummary.elevation = mTrackSrc.ascentM();   // no climbing counted on a track
    mSummary.paceAvg   = getPace(mSummary.speedAvg, mSpeedCounter.getMinValid());
    mSummary.hrMax     = mHrCounter.getMaximum();
    mSummary.hrAvg     = mHrCounter.getAverage();
    mSummary.map       = mTrackMapBuilder.build(skMapMaxPoints);
}

void Service::stopTrack(bool discard)
{
    if (mTrackState == Track::State::INACTIVE) {
        return;
    }

    // A lap taken in the pause that ends the run is dropped: the run ends at
    // the pause, as if it had not been taken.
    mPausedLapUtc = 0;

    if (mTrackState == Track::State::ACTIVE) {
        // The run ends here, as at a pause: the way run on since the last
        // reading counts, and a gap still open (a dropout, a poor spell) is
        // credited by the GPS distance over it.
        mTrackSrc.pause(sensorNow());
    }
    commitDistance(); // the counter is never paused
    mSrcStartPending = false;
    mTrackSrc.finish();

    if (!discard && mSessionNotEmpty) {

        if (mTrackState != Track::State::PAUSED) {
            mActivityWriter.pause(mTimeCounter.getCurrent());
        }

        // The stored tracks, and the summary's track page.
        finishStore();

        if (mLapNotEmpty) {
            // The lap that ends the activity: a workout step's, if one is
            // still running.
            const LapEnd end = (mIntervalsMode || mWorkoutMode) && mEngine.status().running
                ? workoutLap(mEngine.status().step, SDK::Fit::LapTrigger::SessionEnd)
                : LapEnd{SDK::Fit::LapTrigger::SessionEnd};
            saveLap(end);
        }

        // No final record: the activity ends at the pause instant below, so a
        // record stamped at save time would fall outside the session. The
        // battery sample it used to carry goes with it.

        buildPartialSummary();

        // Save FIT file
        ActivityWriter::TrackData fitTrack{};

        // The activity ended when the user paused; see saveLap().
        const std::time_t endUtc  = mTimeCounter.getEndValue();
        const std::time_t tailSec = mTimeCounter.getTrailingPause();

        fitTrack.timestamp = endUtc;
        fitTrack.timeStart = mTimeCounter.getCurrent() - mTimeCounter.getValueTotal();
        fitTrack.duration  = mTimeCounter.getValueActive();
        fitTrack.elapsed   = mTimeCounter.getValueTotal() - tailSec;

        fitTrack.distance  = mDistanceCounter.getValueActive();

        fitTrack.speedAvg  = speedFromTotals(fitTrack.distance, fitTrack.duration);
        fitTrack.speedMax  = mSpeedCounter.getMaximum();

        fitTrack.hrAvg     = mHrCounter.getAverage();
        fitTrack.hrMax     = mHrCounter.getMaximum();

        fitTrack.ascent    = mTrackSrc.ascentM();
        fitTrack.descent   = mTrackSrc.descentM();

        const bool saved = mActivityWriter.stop(fitTrack);
        if (saved) {
            notifyNewActivity();
            // A scheduled workout counts as done only once its activity is
            // saved, and only if completion was reached. started() again
            // first: if the record could not be saved when the run began,
            // the one held is still the workout before, and completed()
            // would mark that one.
            if (mWorkoutReachedEnd && mWorkoutDate != 0
                && !(mSchedule.started(mWorkoutDate, mWorkoutFile) && mSchedule.completed())) {
                LOG_ERROR("Can't save the workout schedule state\n");
            }
            // The latest activity's summary, now that the activity is saved.
            if (!mActivitySummarySerializer.save(mSummary)) {
                LOG_ERROR("Can't save activity summary\n");
            }
        } else {
            LOG_ERROR("activity save failed\n");
            // Do NOT notify: the .fit is left unfinished, so the crash-recovery
            // marker (if any) stays, and the next launch or track start
            // finishes it.
        }
#if TRACKRUN_GPS_TRACE_EN
        mTrace.close();
#endif
        // The summary screen shows this run, saved or not.
        sendSummary();
        SDK::send_msg<CustomMessage::TrackSaveResult>(mKernel,
            saved ? CustomMessage::TrackSaveResult::Result::Saved
                  : CustomMessage::TrackSaveResult::Result::Failed);
    } else {
        mActivityWriter.discard();
        if (!discard) {
            // Asked to save, but nothing was recorded.
            SDK::send_msg<CustomMessage::TrackSaveResult>(mKernel,
                CustomMessage::TrackSaveResult::Result::Empty);
        }
#if TRACKRUN_GPS_TRACE_EN
        mTrace.discard();
#endif
    }

    mTrackState  = Track::State::INACTIVE;
    mWorkoutMode = false;
    LOG_INFO("Track stopped. UTC: %u\n", static_cast<uint32_t>(mTimeCounter.getEndValue()));
    LOG_INFO("Time: %u / %u s\n", static_cast<uint32_t>(mTimeCounter.getValueActive()), static_cast<uint32_t>(mTimeCounter.getValueTotal()));
    LOG_INFO("Distance: %.3f m\n", mDistanceCounter.getValueActive());
    LOG_INFO("Speed: %.3f / %.3f m/s\n", speedFromTotals(mDistanceCounter.getValueActive(), mTimeCounter.getValueActive()), mSpeedCounter.getMaximum());
    LOG_INFO("Heart rate: %.0f / %.0f bpm\n", mHrCounter.getAverage(), mHrCounter.getMaximum());
    LOG_INFO("Ascent/Descent: %.1f / %.1f m (barometer %.1f / %.1f m)\n", mTrackSrc.ascentM(), mTrackSrc.descentM(),
             mAltitudeCounter.getAscent(), mAltitudeCounter.getDescent());

    SDK::send_msg<CustomMessage::TrackStateUpd>(mKernel, mTrackState);

    // Persist the outdoor stride LUT synchronously before the task tears down
    // (only writes if >= 1 sample was accepted this session). finalise()
    // returns false both when nothing was accepted (nothing to persist) and on
    // a real write failure; only the latter is worth flagging, so gate the log
    // on having had accepted samples this session.
    const bool hadCalibData = mCalibrator.acceptedThisSession() > 0;
    if (!mCalibrator.finalise() && hadCalibData) {
        LOG_ERROR("Stride calibrator finalise failed; LUT not persisted\n");
    }

    disconnect();
}

void Service::pauseTrack(bool pause)
{
    if (mTrackState == Track::State::INACTIVE) {
        return;
    }

    if (pause && mTrackState == Track::State::ACTIVE) {
        mTimeCounter.pause();
        // The distance counter is not paused: the track engine leaves paused
        // movement out itself, and still counts the share of the step across
        // the press run before it (docs/OVAL.md).
        mSpeedCounter.pause();
        mHrCounter.pause();
        mAltitudeCounter.pause();

        mActivityWriter.pause(mTimeCounter.getCurrent());
        mPauseSysMs = sysMs();
        mTrackSrc.pause(sensorNow());
        commitDistance(); // with the way run on to the pause

        mCalibrator.pause();   // stop ingesting, reset steady-state counter

        mTrackState = Track::State::PAUSED;
        LOG_INFO("Track paused. UTC: %u\n", static_cast<uint32_t>(mTimeCounter.getCurrent()));
        SDK::send_msg<CustomMessage::TrackStateUpd>(mKernel, mTrackState);

        buildPartialSummary();
        sendSummary();
    } else if (!pause && mTrackState == Track::State::PAUSED) {
        // A lap taken in this pause is saved now, before the counters resume,
        // ending where it was taken; see handleEvent(ManualLap).
        if (mPausedLapUtc != 0) {
            LapEnd end;
            end.pausedAtUtc = mPausedLapUtc;
            mPausedLapUtc   = 0;
            saveLap(end);
        }

        mTimeCounter.resume();
        if (mSrcStartPending) {
            // The source starts at the first reading: the pause is kept to be
            // applied then.
            if (mPendingPauseCount < kPendingPauses) {
                mPendingPauses[mPendingPauseCount++] = {mPauseSysMs, sysMs()};
            } else {
                mPendingPauses[kPendingPauses - 1].resumeSysMs = sysMs();
            }
        }
        mTrackSrc.resume(sensorNow());   // and the live speed window starts again
        mSpeedCounter.resume();
        // Drop the pre-pause samples: they describe the effort before the break.
        // The scale factor is NOT dropped -- it describes how far this receiver
        // is drifting in these conditions, which a stop does not change, and
        // re-earning it would leave the readout uncorrected meanwhile.
        mSpeedFilter.resetHistory();
        mHrCounter.resume();
        if (mWorkoutMode) {
            // Live speed starts again from nothing: blend from it afresh.
            mSpeedGauge.resume();
            mHrGauge.resume();
        }
        mAltitudeCounter.resume();
        mRunAlerts.resume();

        mActivityWriter.resume(mTimeCounter.getCurrent());

        mCalibrator.resume();  // restart steady-state counter from zero
        mLastCalibUtc = 0;     // avoid a spurious cross-pause delta_t

        mTrackState = Track::State::ACTIVE;
        LOG_INFO("Track resumed. UTC: %u\n", static_cast<uint32_t>(mTimeCounter.getCurrent()));
        SDK::send_msg<CustomMessage::TrackStateUpd>(mKernel, mTrackState);
    }
}

Service::LapDivSource Service::getLapDivSource()
{
    if (mSettings.alertDistanceId != Settings::Alerts::Distance::ID_OFF) {
        return LapDivSource::DISTANCE;
    }

    if (mSettings.alertTimeId != Settings::Alerts::Time::ID_OFF) {
        return LapDivSource::TIME;
    }

    return LapDivSource::OFF;
}

void Service::onWristTilt(uint32_t timestampMs)
{
    LOG_DEBUG("Wrist Tilt detected\n");
    backlightOn();
}


// =============================================================================
// Interval training
// =============================================================================

void Service::handleEvent(const CustomMessage::IntervalsNextPhase& /*event*/)
{
    nextStep();
}

void Service::nextStep()
{
    if (mTrackState != Track::State::ACTIVE || !(mIntervalsMode || mWorkoutMode)) {
        return;
    }
    commitDistance(); // the step and its lap end at the distance now
    const auto how = mEngine.next(activeTimeMs(), activeDistanceCm());
    if (how == SDK::Workout::Engine::Change::None) {
        return;
    }
    if (mIntervalsMode) {
        onIntervalsStepEnded(how);
    } else {
        onWorkoutStepEnded(how);
    }
}

uint32_t Service::activeTimeMs() const
{
    return static_cast<uint32_t>(mTimeCounter.getValueActive()) * 1000u;
}

uint32_t Service::activeDistanceCm() const
{
    const float meters = mDistanceCounter.getValueActive();
    return meters > 0.0f ? static_cast<uint32_t>(meters * 100.0f) : 0u;
}

void Service::startIntervals()
{
    const Settings::Intervals& cfg = mSettings.intervals;

    LOG_DEBUG("Intervals cfg: repeats=%u warmUp=%u coolDown=%u lastRest=%u "
             "runMetric=%u runTime=%u runDist=%.1f "
             "restMetric=%u restTime=%u restDist=%.1f\n",
             cfg.repeatsNum, cfg.warmUp, cfg.coolDown, cfg.lastRest,
             cfg.runMetric, cfg.runTime, cfg.runDistance,
             cfg.restMetric, cfg.restTime, cfg.restDistance);

    // A zero time or distance leaves the phase open, as before.
    const auto phase = [](Settings::Intervals::Metric metric, uint32_t timeSec, float distanceM) {
        using End = SDK::Workout::IntervalsSpec::Phase::End;
        SDK::Workout::IntervalsSpec::Phase ph;
        if (metric == Settings::Intervals::TIME && timeSec > 0) {
            ph.end    = End::Time;
            ph.timeMs = timeSec * 1000u;
        } else if (metric == Settings::Intervals::DISTANCE && distanceM > 0.0f) {
            ph.end        = End::Distance;
            ph.distanceCm = static_cast<uint32_t>(std::lround(distanceM * 100.0f));
        }
        return ph;
    };

    mIntervalsSpec          = SDK::Workout::IntervalsSpec{};
    mIntervalsSpec.repeats  = cfg.repeatsNum;
    mIntervalsSpec.run      = phase(cfg.runMetric, cfg.runTime, cfg.runDistance);
    mIntervalsSpec.rest     = phase(cfg.restMetric, cfg.restTime, cfg.restDistance);
    mIntervalsSpec.warmUp   = cfg.warmUp;
    mIntervalsSpec.coolDown = cfg.coolDown;
    mIntervalsSpec.lastRest = cfg.lastRest;
    if (mRunWalkMode) {
        // Run/Walk has its own times, so the Intervals settings stay as they are.
        mIntervalsSpec = RunAlerts::runWalkSpec(mSettings.runAlerts);
        LOG_INFO("Run/Walk: run %u s, walk %u s\n",
                 static_cast<unsigned>(mSettings.runAlerts.runWalkRunSec),
                 static_cast<unsigned>(mSettings.runAlerts.runWalkWalkSec));
    }
    mIntervalsLayout = SDK::Workout::buildIntervals(mIntervalsSpec, mProgram);
    if (mRunWalkMode) {
        static_assert(sizeof(RunAlerts::kRunWalkName) <= sizeof(mProgram.name), "name fits");
        std::memcpy(mProgram.name, RunAlerts::kRunWalkName, sizeof(RunAlerts::kRunWalkName));
    }
    mEngine.start(mProgram, 0, 0);
    mLeadIn.stepStarted();

    mTrackData.intervals = Track::IntervalsData{};
    // totalRepeats is the literal number of RUN-REST cycles the user selected.
    // repeatsNum == 0 means 'Open' (unlimited): totalRepeats stays 0 and the GUI
    // shows just the current repeat with no total.
    mTrackData.intervals.totalRepeats = mRunWalkMode ? 0 : cfg.repeatsNum;
    mTrackData.intervals.runWalk      = mRunWalkMode;
    updateIntervalsData();
}

void Service::processIntervals()
{
    if (mIntervalsCompleted) {
        return;
    }

    const float speedMs = liveSpeed();
    const uint32_t speedMmps = speedMs > 0.0f ? static_cast<uint32_t>(speedMs * 1000.0f) : 0u;
    const auto how = mEngine.update(activeTimeMs(), activeDistanceCm(), speedMmps,
                                    liveSpeedValid());
    if (how != SDK::Workout::Engine::Change::None) {
        onIntervalsStepEnded(how);
        return;
    }
    updateIntervalsData();

    // A beep each second as a timed or measured phase nears its end.
    if (mLeadIn.tick(mEngine.status())) {
        playBuzzerPattern(skLeadInBeepMs);
    }
}

void Service::onIntervalsStepEnded(SDK::Workout::Engine::Change how)
{
    mLeadIn.stepStarted();

    // The step that ended is recorded as its own lap, before the next begins.
    // An automatic end means its time or distance ran out.
    if (mLapNotEmpty) {
        saveLap(endedStepLap(how));
    }

    if (mEngine.status().finished) {
        LOG_INFO("Intervals: workout completed\n");

        // The programmed workout is done, but the session keeps running so the
        // user can record additional manual laps and end it themselves. Drop out
        // of intervals mode so the track screen reverts to normal faces and R2
        // records a lap (not a phase advance).
        mIntervalsCompleted = true;
        mIntervalsMode = false;
        mTrackData.intervalsMode = false;
        mRunAlerts.startSegment(RunAlerts::kFreeRun, activeDistanceCm());

        notifyStepChange();
        SDK::send_msg<CustomMessage::IntervalsWorkoutCompleted>(mKernel);
        return;
    }

    // Every change of phase alerts the same way, whether the phase ran out
    // or the runner moved on with R2.
    updateIntervalsData();
    mRunAlerts.startSegment(RunAlerts::forPhase(mTrackData.intervals.phase), activeDistanceCm());
    SDK::send_msg<CustomMessage::IntervalsPhaseAlert>(mKernel, mTrackData.intervals);
    notifyStepChange();
}

Track::IntervalsPhase Service::intervalsPhase(uint16_t step) const
{
    if (step == mIntervalsLayout.warmUp) {
        return Track::IntervalsPhase::WARM_UP;
    }
    if (step == mIntervalsLayout.coolDown) {
        return Track::IntervalsPhase::COOL_DOWN;
    }
    if (step == mIntervalsLayout.rest) {
        return Track::IntervalsPhase::REST;
    }
    return Track::IntervalsPhase::RUN;
}

void Service::updateIntervalsData()
{
    const SDK::Workout::Engine::Status& st = mEngine.status();
    const SDK::Workout::Step&           step = mProgram.steps[st.step];
    Track::IntervalsData&               iv   = mTrackData.intervals;

    iv.phase = intervalsPhase(st.step);
    switch (step.end) {
    case SDK::Workout::StepEnd::Time:
        iv.metric        = Track::IntervalsMetric::TIME_REMAINING;
        iv.phaseTimerSec = static_cast<std::time_t>(st.remainingMs / 1000u);
        iv.distRemaining = 0.0f;
        break;
    case SDK::Workout::StepEnd::Distance:
        iv.metric        = Track::IntervalsMetric::DISTANCE;
        iv.phaseTimerSec = 0;
        iv.distRemaining = static_cast<float>(st.remainingCm) / 100.0f;
        break;
    default:
        iv.metric        = Track::IntervalsMetric::TIME_OPEN;
        iv.phaseTimerSec = static_cast<std::time_t>(st.stepTimeMs / 1000u);
        iv.distRemaining = 0.0f;
        break;
    }

    const uint32_t repeat = SDK::Workout::intervalsRepeat(mIntervalsSpec, mIntervalsLayout, st);
    iv.repeat = static_cast<uint8_t>(std::min<uint32_t>(repeat, UINT8_MAX));
}

Service::LapEnd Service::workoutLap(uint16_t step, SDK::Fit::LapTrigger trigger) const
{
    LapEnd end;
    end.trigger = trigger;
    uint16_t index = 0;
    if (SDK::Workout::fitStepIndex(mProgram, step, index)) {
        end.wktStepIndex = index;
        // As the file gave it; a file that left it out gets the step's kind.
        const SDK::Workout::Step& s = mProgram.steps[step];
        if (s.raw.intensity != static_cast<uint8_t>(SDK::Fit::Intensity::Invalid)) {
            end.intensity = static_cast<SDK::Fit::Intensity>(s.raw.intensity);
        } else {
            switch (s.intensity) {
            case SDK::Workout::Intensity::Rest:     end.intensity = SDK::Fit::Intensity::Rest; break;
            case SDK::Workout::Intensity::Warmup:   end.intensity = SDK::Fit::Intensity::Warmup; break;
            case SDK::Workout::Intensity::Cooldown: end.intensity = SDK::Fit::Intensity::Cooldown; break;
            default:                                end.intensity = SDK::Fit::Intensity::Active; break;
            }
        }
    }
    return end;
}

Service::LapEnd Service::endedStepLap(SDK::Workout::Engine::Change how) const
{
    const SDK::Workout::Engine::Ended& ended = mEngine.ended();
    LapEnd end = workoutLap(ended.step, lapTrigger(how, ended.step));

    // The engine was given these same totals this tick, and a step that ran
    // out ended short of them; one ended by hand ends here. Its distance is
    // the engine's, so a distance step's lap is exactly that distance.
    if (how == SDK::Workout::Engine::Change::Auto) {
        const uint32_t nowMs = activeTimeMs();
        end.ranOut  = true;
        end.carryMs = ended.atTimeMs < nowMs ? nowMs - ended.atTimeMs : 0u;
        end.stepM   = static_cast<float>(ended.distanceCm) / 100.0f;
    }
    return end;
}

SDK::Fit::LapTrigger Service::lapTrigger(SDK::Workout::Engine::Change how, uint16_t step) const
{
    // An automatic end means the step's time or distance ran out.
    if (how != SDK::Workout::Engine::Change::Auto) {
        return SDK::Fit::LapTrigger::Manual;
    }
    return mProgram.steps[step].end == SDK::Workout::StepEnd::Distance
               ? SDK::Fit::LapTrigger::Distance
               : SDK::Fit::LapTrigger::Time;
}

void Service::notifyStepChange()
{
    LOG_DEBUG("Step change\n");

    // The alert screen, then the next one: keep the backlight on for both.
    backlightOn(skBacklightTimeout * 2);
    playVibroPattern(SDK::Message::RequestVibroPlay::Effect::SHORT_DOUBLE_CLICK_STRONG_1_100);
    playBuzzerPattern(150, 2);
}


// =============================================================================
// Structured workouts
// =============================================================================

SDK::Workout::Ymd Service::localDate()
{
    const std::tm t = mTimeTracker.getLocalTime(std::time(nullptr));
    const int year = t.tm_year + 1900;
    if (year < 2020) {
        return 0;  // the clock has not been set
    }
    return static_cast<SDK::Workout::Ymd>(year) * 10000u
         + static_cast<SDK::Workout::Ymd>(t.tm_mon + 1) * 100u
         + static_cast<SDK::Workout::Ymd>(t.tm_mday);
}

void Service::scanWorkouts()
{
    // The GUI keeps a pointer to the list, and the scan reads each file into
    // mProgram, so the list is only built while no run is going.
    if (mTrackState == Track::State::INACTIVE) {
        mSchedule.load();
        mLibrary.scan(mKernel.fs, localDate(), mReader, mProgram);
        LOG_INFO("Workouts: %u listed, %u left out of a full list\n",
                 static_cast<unsigned>(mLibrary.size()), static_cast<unsigned>(mLibrary.dropped()));
    }
}

void Service::sendWorkoutList()
{
    // Today's workout is offered at launch unless it was completed.
    uint16_t today = CustomMessage::WorkoutList::kNoToday;
    const size_t t = mLibrary.today();
    if (t != SDK::Workout::Library::kNone
        && !mSchedule.isCompleted(mLibrary.entry(t).date, mLibrary.entry(t).file)) {
        today = static_cast<uint16_t>(t);
    }
    SDK::send_msg<CustomMessage::WorkoutList>(mKernel, &mLibrary, today);
}

bool Service::readWorkout(uint16_t index)
{
    char path[SDK::Interface::IFileSystem::skMaxPathLen];
    if (index >= mLibrary.size() || !mLibrary.path(index, path, sizeof(path))) {
        return false;
    }
    auto file = mKernel.fs.file(path);
    if (!file) {
        return false;
    }
    const auto result = mReader.read(*file, mProgram);
    if (result != SDK::Fit::FitWorkoutReader::Result::Ok) {
        LOG_WARNING("Can't read %s: %s\n", path, SDK::Fit::FitWorkoutReader::resultName(result));
        return false;
    }
    return true;
}

void Service::handleEvent(const CustomMessage::WorkoutDetailsRequest& event)
{
    // Only before a run: during one, mProgram holds the workout being run.
    const bool ok = mTrackState == Track::State::INACTIVE && readWorkout(event.index);
    SDK::send_msg<CustomMessage::WorkoutDetails>(mKernel, event.index, ok ? &mProgram : nullptr);
}

bool Service::startWorkout(uint16_t index)
{
    // Read again: the file may have changed since the list was made.
    if (!readWorkout(index)) {
        LOG_WARNING("Workout %u not started; this is a free run\n", static_cast<unsigned>(index));
        return false;
    }
    mEngine.start(mProgram, 0, 0);
    mLeadIn.stepStarted();
    startWorkoutStep();

    const SDK::Workout::Library::Entry& e = mLibrary.entry(index);
    if (e.date != 0) {
        mWorkoutDate = e.date;
        std::memcpy(mWorkoutFile, e.file, sizeof(mWorkoutFile));
        if (!mSchedule.started(e.date, e.file)) {
            LOG_ERROR("Can't save the workout schedule state\n");
        }
    }
    LOG_INFO("Workout started: %s\n", mProgram.name);
    return true;
}

bool Service::hasTrustedHr() const
{
    return mHrCounter.getCurrent() > 20 && mTrackData.hrTrustLevel >= 1 && mTrackData.hrTrustLevel <= 3;
}

bool Service::hasFreshHrSample() const
{
    // Samples come every second; the last one's values stay behind when the
    // sensor goes quiet.
    return mHrSampled && SDK::Timer::elapsed(mKernel.sys.getTimeMs(), mHrSampleMs) < skHrFreshMs;
}

bool Service::hasFreshTrustedHr() const
{
    // The counter and trust level keep the last sample's values too.
    return hasTrustedHr() && hasFreshHrSample();
}

bool Service::hrBand(const SDK::Workout::Step& step, float& low, float& high) const
{
    // Zone n is [threshold n-1, threshold n); the last threshold is maximum HR.
    const float maxHr = mHrThresholds[CustomMessage::kHrThresholdsCount - 1];
    switch (step.hrKind) {
    case SDK::Workout::HeartRateTarget::Zone:
        if (step.hrZone < 1 || step.hrZone >= CustomMessage::kHrThresholdsCount) {
            return false;
        }
        low  = mHrThresholds[step.hrZone - 1];
        high = mHrThresholds[step.hrZone];
        break;
    case SDK::Workout::HeartRateTarget::Bpm:
        low  = step.hrLow;
        high = step.hrHigh;
        break;
    case SDK::Workout::HeartRateTarget::PercentMax:
        low  = step.hrLow * maxHr / 100.0f;
        high = step.hrHigh * maxHr / 100.0f;
        break;
    }
    // A file may give the ends either way round.
    if (low > high) {
        std::swap(low, high);
    }
    return high > 0.0f;
}

void Service::startWorkoutStep()
{
    const SDK::Workout::Step& s = mProgram.steps[mEngine.status().step];
    mZoneAlerts.stepStarted();
    mAlertRepeat = nullptr;   // the last step's alert does not repeat into this one
    mBandLow  = 0.0f;
    mBandHigh = 0.0f;

    // Both gauges run on every step: an untargeted one still has a value and
    // a step average to show.
    const bool speedTargeted = s.target == SDK::Workout::Target::Speed && s.speedLowMmps > 0 && s.speedHighMmps > 0;
    if (speedTargeted) {
        mBandLow  = static_cast<float>(std::min(s.speedLowMmps, s.speedHighMmps)) / 1000.0f;
        mBandHigh = static_cast<float>(std::max(s.speedLowMmps, s.speedHighMmps)) / 1000.0f;
        mSpeedGauge.startStep(mBandLow, mBandHigh);
    } else {
        mSpeedGauge.startStep();
    }

    float low = 0.0f;
    float high = 0.0f;
    const bool hrTargeted = s.target == SDK::Workout::Target::HeartRate && hrBand(s, low, high);
    if (hrTargeted) {
        mBandLow  = low;
        mBandHigh = high;
        mHrGauge.startStep(low, high);
    } else {
        mHrGauge.startStep();
    }

    // The range alerts stand aside for the step's own target.
    mRunAlerts.startSegment(RunAlerts::forStep(s.intensity, speedTargeted, hrTargeted), activeDistanceCm());
}

SDK::Workout::Zone Service::targetZone() const
{
    switch (mProgram.steps[mEngine.status().step].target) {
    case SDK::Workout::Target::Speed:     return mSpeedGauge.zone();
    case SDK::Workout::Target::HeartRate: return mHrGauge.zone();
    default:                              return SDK::Workout::Zone::Unknown;
    }
}

void Service::processWorkout()
{
    const float    speedMs   = liveSpeed();
    const uint32_t speedMmps = speedMs > 0.0f ? static_cast<uint32_t>(speedMs * 1000.0f) : 0u;
    const auto how = mEngine.update(activeTimeMs(), activeDistanceCm(), speedMmps,
                                    liveSpeedValid());
    if (how != SDK::Workout::Engine::Change::None) {
        onWorkoutStepEnded(how);
        return;
    }
    const SDK::Workout::Engine::Status& st = mEngine.status();
    mWorkoutReachedEnd = mWorkoutReachedEnd || st.reachedEnd;

    // The live speed is valid while the GPS is not weak (liveSpeedValid());
    // the gauge treats a false as a lost signal.
    mSpeedGauge.tick(speedMs, liveSpeedValid(),
                     st.stepDistanceCm);
    mHrGauge.tick(mHrCounter.getCurrent(), hasFreshTrustedHr());

    const auto alert = mZoneAlerts.tick(targetZone());
    const bool beep  = mLeadIn.tick(st);
    if (alert != SDK::Workout::ZoneAlerts::Alert::None) {
        playZoneAlert(alert);
    } else if (beep) {
        playBuzzerPattern(skLeadInBeepMs);
    }
    sendWorkoutData();
}

void Service::onWorkoutStepEnded(SDK::Workout::Engine::Change how)
{
    mLeadIn.stepStarted();

    // The step that ended is recorded as its own lap, before the next begins.
    if (mLapNotEmpty) {
        saveLap(endedStepLap(how));
    }
    mWorkoutReachedEnd = mWorkoutReachedEnd || mEngine.status().reachedEnd;

    if (mEngine.status().finished) {
        LOG_INFO("Workout completed\n");
        // The run carries on as a free run, as after Intervals.
        endWorkout();
        notifyStepChange();
        SDK::send_msg<CustomMessage::IntervalsWorkoutCompleted>(mKernel);
        return;
    }

    // Every step change alerts the same way, whether the step ran out or the
    // runner moved on.
    startWorkoutStep();
    sendWorkoutSteps();
    notifyStepChange();
    sendWorkoutData();
}

void Service::handleEvent(const CustomMessage::WorkoutEnd& /*event*/)
{
    if (!mWorkoutMode || mTrackState == Track::State::INACTIVE) {
        return;
    }
    // Completion already reached stands; ending before it does not count.
    // The step in progress ends here as a manual lap. next() is not used: on
    // the last step it would count the workout as completed.
    mWorkoutReachedEnd = mWorkoutReachedEnd || mEngine.status().reachedEnd;
    if (mLapNotEmpty) {
        saveLap(workoutLap(mEngine.status().step, SDK::Fit::LapTrigger::Manual));
    }
    LOG_INFO("Workout ended\n");
    endWorkout();
}

void Service::endWorkout()
{
    mEngine.stop();
    mWorkoutMode = false;
    mTrackData.workoutMode = false;
    mRunAlerts.startSegment(RunAlerts::kFreeRun, activeDistanceCm());
}

void Service::sendWorkoutData()
{
    const SDK::Workout::Engine::Status& st = mEngine.status();
    const SDK::Workout::Step&           s  = mProgram.steps[st.step];

    auto msg = SDK::make_msg<CustomMessage::WorkoutData>(mKernel);
    if (!msg) {
        return;
    }
    msg->remainingMs  = st.remainingMs;
    msg->remainingCm  = st.remainingCm;
    msg->stepTimeMs   = st.stepTimeMs;
    msg->rep          = st.rep;
    msg->reps         = st.reps;
    msg->stepEnd      = static_cast<uint8_t>(s.end);
    msg->target       = static_cast<uint8_t>(s.target);
    msg->intensity    = static_cast<uint8_t>(s.intensity);
    msg->leadIn       = st.leadIn;
    msg->low          = mBandLow;
    msg->high         = mBandHigh;
    msg->zone         = static_cast<uint8_t>(targetZone());

    if (s.target == SDK::Workout::Target::Speed && mBandHigh > 0.0f) {
        // The arc is laid out on pace, with faster to the right. At or below
        // the floor the live pace has, the speed goes as 0, which shows no
        // pace, as the live pace does.
        const auto  pace  = [](float mps) { return mps > 0.05f ? 1000.0f / mps : 1.0e6f; };
        const float speed = mSpeedGauge.valueMps();
        msg->value = speed > mSpeedFilter.getMinValid() ? speed : 0.0f;
        msg->arc   = 1.0f - SDK::Workout::arcFraction(pace(msg->value), pace(mBandHigh),
                                                      pace(mBandLow), skArcMarginSecPerKm);
    } else if (s.target == SDK::Workout::Target::HeartRate && mBandHigh > 0.0f) {
        msg->value = mHrGauge.valueBpm();
        msg->arc   = SDK::Workout::arcFraction(msg->value, mBandLow, mBandHigh, skArcMarginBpm);
    }
    msg.send();
}

void Service::sendWorkoutSteps()
{
    const SDK::Workout::Engine::Status& st = mEngine.status();
    sendWorkoutStep(&mProgram.steps[st.step], false);
    uint16_t next = 0;
    sendWorkoutStep(mEngine.peekNext(next) ? &mProgram.steps[next] : nullptr, true);
}

void Service::sendWorkoutStep(const SDK::Workout::Step* step, bool next)
{
    auto msg = SDK::make_msg<CustomMessage::WorkoutStep>(mKernel);
    if (!msg) {
        return;
    }
    msg->next = next;
    msg->none = step == nullptr;
    if (step) {
        const char* notes = step->notes[0] != '\0' ? step->notes : step->name;
        std::strncpy(msg->notes, notes, sizeof(msg->notes) - 1);
        SDK::Workout::stepDuration(*step, mIsImperial, msg->duration, sizeof(msg->duration));
        SDK::Workout::stepTarget(*step, mIsImperial, msg->target, sizeof(msg->target));
        msg->intensity = static_cast<uint8_t>(step->intensity);
        if (!next) {
            msg->rep  = mEngine.status().rep;
            msg->reps = mEngine.status().reps;
        }
    }
    msg.send();
}

void Service::playAlertTwice(const SDK::Message::RequestBuzzerPlay::Note notes[], uint8_t count)
{
    static constexpr uint32_t kGapMs = 1000;

    // Both playings do not fit one message, so the repeat is a second
    // message, sent once the first has played and the gap has passed. It is
    // not sent sooner: a message that arrives while notes are playing cuts
    // the current note short. The service loop runs at least every 500 ms,
    // so the gap is 1-1.5 s.
    if (count > SDK::Message::RequestBuzzerPlay::skMaxNotes) {
        count = SDK::Message::RequestBuzzerPlay::skMaxNotes;
    }
    if (count == 0) {
        return;
    }
    playBuzzerNotes(notes, count);

    uint32_t playMs = 0;
    for (uint8_t i = 0; i < count; ++i) {
        playMs += notes[i].time;
    }
    mAlertRepeat        = notes;
    mAlertRepeatCount   = count;
    mAlertRepeatFromMs  = mKernel.sys.getTimeMs();
    mAlertRepeatAfterMs = playMs + kGapMs;
}

void Service::sendAlertRepeat()
{
    if (mAlertRepeat == nullptr) {
        return;
    }
    // Once the run is paused or stopped, or the workout has ended, the repeat
    // no longer applies.
    if (!mWorkoutMode || mTrackState != Track::State::ACTIVE) {
        mAlertRepeat = nullptr;
        return;
    }
    if (SDK::Timer::elapsed(mKernel.sys.getTimeMs(), mAlertRepeatFromMs) < mAlertRepeatAfterMs) {
        return;
    }
    playBuzzerNotes(mAlertRepeat, mAlertRepeatCount);
    mAlertRepeat = nullptr;
}

void Service::playZoneAlert(SDK::Workout::ZoneAlerts::Alert alert, bool twice)
{
    // Pitch, rhythm and loudness tell them apart: too slow is long and falls
    // from C7 to C6 twice, too fast is short and rises from C8 to C9 twice,
    // and back in range rises through a C7 major triad (4 : 5 : 6). A kernel
    // without pitch support plays every note at its default pitch, so the
    // rhythms alone still tell them apart. Each plays twice, about 1 s apart,
    // unless @p twice is false (the range alerts), which plays it once.
    static constexpr uint16_t kLowHz  = 1047;  // C6
    static constexpr uint16_t kHighHz = 8372;  // C9
    static constexpr uint16_t kMidHz  = 4186;  // C8
    static constexpr uint16_t kRootHz = 2093;  // C7
    // Each silence keeps the pitch before it, so the buzzer is not retuned for it.
    static const SDK::Message::RequestBuzzerPlay::Note kBackIn[] = {
        {120, 100, 0, kRootHz},
        {30, 0, 0, kRootHz},
        {120, 100, 0, kRootHz * 5 / 4},
        {30, 0, 0, kRootHz * 5 / 4},
        {240, 100, 0, kRootHz * 3 / 2},
    };
    static const SDK::Message::RequestBuzzerPlay::Note kBelow[] = {
        {300, 100, 0, kRootHz},
        {150, 0, 0, kRootHz},
        {300, 100, 0, kLowHz},
        {150, 0, 0, kLowHz},
        {300, 100, 0, kRootHz},
        {150, 0, 0, kRootHz},
        {300, 100, 0, kLowHz},
    };
    static const SDK::Message::RequestBuzzerPlay::Note kAbove[] = {
        {80, 100, 0, kMidHz},
        {80, 0, 0, kMidHz},
        {80, 100, 0, kHighHz},
        {80, 0, 0, kHighHz},
        {80, 100, 0, kMidHz},
        {80, 0, 0, kMidHz},
        {80, 100, 0, kHighHz},
    };

    const auto play = [&](const SDK::Message::RequestBuzzerPlay::Note notes[], uint8_t count) {
        if (twice) {
            playAlertTwice(notes, count);
        } else {
            playBuzzerNotes(notes, count);
        }
    };

    backlightOn();
    switch (alert) {
    case SDK::Workout::ZoneAlerts::Alert::Above:  // too fast, or heart rate too high
        play(kAbove, sizeof(kAbove) / sizeof(kAbove[0]));
        playVibroPattern(SDK::Message::RequestVibroPlay::Effect::DOUBLE_CLICK_100);
        break;
    case SDK::Workout::ZoneAlerts::Alert::Below:  // too slow, or heart rate too low
        play(kBelow, sizeof(kBelow) / sizeof(kBelow[0]));
        playVibroPattern(SDK::Message::RequestVibroPlay::Effect::ALERT_750MS_100);
        break;
    case SDK::Workout::ZoneAlerts::Alert::BackIn:  // brief and cheerful
        play(kBackIn, sizeof(kBackIn) / sizeof(kBackIn[0]));
        playVibroPattern(SDK::Message::RequestVibroPlay::Effect::STRONG_CLICK_100);
        break;
    default:
        break;
    }
}


// =============================================================================
// Pace and heart-rate range alerts
// =============================================================================

void Service::processRunAlerts()
{
    RunAlerts::Input in;
    in.speedMps   = liveSpeed();
    // As the workout's pace gauge has it (processWorkout()).
    in.speedValid = liveSpeedValid();
    in.distanceCm = activeDistanceCm();
    in.hrBpm      = mHrCounter.getCurrent();
    // No reading once the sensor has been quiet for skHrFreshMs.
    in.hrValid    = hasFreshTrustedHr();

    // Never over another alert: not while the buzzer started less than
    // RunAlerts::kQuietMs ago (a lap, a phase change, a lead-in beep, a
    // workout's zone alert or a range alert), nor while a workout alert's
    // second playing is still to come.
    const bool quiet = mBuzzClock.quiet(mKernel.sys.getTimeMs()) || mAlertRepeat != nullptr;
    playRunAlert(mRunAlerts.tick(in, quiet));
}

void Service::playRunAlert(const RunAlerts::Alert& alert)
{
    // As RunAlerts::feedback() says: the workout zone alerts' patterns, played
    // once (playZoneAlert() also turns the backlight on); back in range is a
    // vibration tap only.
    const RunAlerts::Feedback fb = RunAlerts::feedback(alert.kind);
    if (fb.sound != SDK::Workout::ZoneAlerts::Alert::None) {
        playZoneAlert(fb.sound, false);
    }
    if (fb.tap) {
        playVibroPattern(SDK::Message::RequestVibroPlay::Effect::STRONG_CLICK_100);
    }
    if (fb.message) {
        LOG_INFO("Range alert %u: %.4f\n", static_cast<unsigned>(fb.kind), alert.value);
        SDK::send_msg<CustomMessage::RunAlert>(mKernel, fb.kind, alert.value);
    }
}

// =============================================================================
// Track Run: the run's distance from the lane, the lane, stored tracks
// =============================================================================

void Service::onGpsReading(const SDK::SensorDataParser::GpsLocation& parser)
{
    const uint32_t sys = sysMs();
    const uint32_t tMs = mGpsUnwrap(parser.getTimestamp());
    // The first reading sets the clock's offset outright. No run is timed on
    // it before then (startTrack() waits for it), so nothing has to move.
    mClock.onSample(tMs, sys);

    float lat = 0.0f, lon = 0.0f, alt = 0.0f;
    parser.getCoordinates(lat, lon, alt);
    const float precision = parser.getPrecision();
    Oval::Sample s;
    s.tMs  = tMs;
    s.fix  = parser.isCoordinatesValid();
    s.lat  = lat;
    s.lon  = lon;
    s.altM = s.fix ? alt : std::numeric_limits<float>::quiet_NaN();
#if defined(SIMULATOR)
    // The simulator reports precision as 3 + |N(0, 1.5)| "metres", not HDOP:
    // read as HDOP it would be nearly always poor. Scaled by 1 / uereM it
    // reads as good GPS, 0.75 to 1.25 (docs/OVAL.md).
    s.hdop = precision / Oval::Config().uereM;
#else
    s.hdop = precision; // read as HDOP (docs/OVAL.md)
#endif
    s.gpsDistM = mLatestGpsDistM;

    if (mTrackState == Track::State::INACTIVE) {
        // The start screen: the start point, and "Track n" or "New track".
        mTrackSrc.prime(s);
        mPreRunWeak.add(tMs, s.fix, s.hdop, mTrackSrc.session().config().maxHdop);
        traceRow(s, precision, true);
        updatePreRun();
        return;
    }
    if (mSrcStartPending) {
        // Start was pressed before the first reading: the run starts on the
        // sensor clock at the press.
        startTrackSource(tMs - (sys - mStartSysMs));
        // With the pauses since, in order, on the sensor clock.
        for (uint8_t i = 0; i < mPendingPauseCount; ++i) {
            mTrackSrc.pause(tMs - (sys - mPendingPauses[i].pauseSysMs));
            mTrackSrc.resume(tMs - (sys - mPendingPauses[i].resumeSysMs));
        }
        mPendingPauseCount = 0;
        if (mTrackState == Track::State::PAUSED) {
            mTrackSrc.pause(tMs - (sys - mPauseSysMs));
        }
    }
    mTrackSrc.reading(s);
    traceRow(s, precision, false);
}

void Service::startTrackSource(uint32_t startMs)
{
    mSrcStartPending = false;
    if (!mTrackSrc.start(startMs, mRunLane, Oval::LaneTable::outdoor(), &mStore)) {
        LOG_ERROR("The track distance did not start (lane %u)\n", mRunLane);
        return;
    }
    mTrackSrc.restoreElevation(mSavedAscent, mSavedDescent);
    LOG_INFO("Track Run started: lane %u, %u stored tracks, %s\n", mRunLane, mStore.count(),
             mRunLane == Oval::Session::kNoLane           ? "on the road"
             : mTrackSrc.session().trackNumber() != 0     ? "on a stored track"
                                                          : "on a track not stored");
#if TRACKRUN_GPS_TRACE_EN
    const char*  text  = nullptr;
    const size_t len   = mStoreFile.serialise(mStore, text);
    float        scale = 0.0f;
#if defined(SIMULATOR)
    scale = 1.0f / Oval::Config().uereM;
#endif
    if (!mAwaitingResume) mTrace.open(mActivityWriter.fitPath(), startMs, mRunLane, BUILD_VERSION, text, len, scale);
#endif
}

bool Service::liveSpeedValid() const
{
    // The window needs a few seconds of readings, and GPS that is not weak;
    // a runner standing still has a valid speed of 0.
    return mTrackSrc.running() && mTrackSrc.speedReady() && !mTrackData.onTrack.weakGps;
}

void Service::updateOnTrack()
{
    Track::OnTrack& o = mTrackData.onTrack;
    const Run::TrackStatus st = mTrackSrc.status(sensorNow());
    o.segment     = static_cast<uint8_t>(st.segment);
    o.trackNumber = st.trackNumber;
    o.lane        = st.lane;
    o.cal         = static_cast<uint8_t>(st.cal);
    o.fitLocked   = st.fitLocked;
    mNotStandard  = mNotStandard || o.cal == Track::OnTrack::NOT_STANDARD;
    o.calLaps     = st.calLaps;
    o.weakGps     = st.weakGps;
    o.autoJoins   = st.autoJoins;
    o.trackM      = mTrackSrc.session().trackDistanceM();
    // The number a new track would be saved as: TrackStore::saveNew() takes
    // the lowest free one, or replaces the least recently used track not used
    // in this run; new tracks earlier in the run take theirs first. 0 when
    // every track is kept.
    {
        const Oval::Session& ses  = mTrackSrc.session();
        uint16_t             keep = ses.usedStoredTracks();
        for (uint8_t i = 0; i < ses.visitedCount(); ++i) {
            uint8_t n = 0;
            ses.storeOutcome(i, n);
            if (n >= 1 && n <= Oval::TrackStore::kMaxTracks) {
                keep = static_cast<uint16_t>(keep | (1u << (n - 1)));
            }
        }
        if (ses.trackNumber() >= 1 && ses.trackNumber() <= Oval::TrackStore::kMaxTracks) {
            keep = static_cast<uint16_t>(keep | (1u << (ses.trackNumber() - 1)));
        }
        o.newTrackNumber = mStore.newNumber(keep, ses.newTracksSoFar());
    }
    // The lanes run on a track, for the summary.
    if (st.segment == Oval::Session::Segment::Track && st.lane != Oval::Session::kNoLane) {
        mLaneMin = mLaneMin == 0 || st.lane < mLaneMin ? st.lane : mLaneMin;
        mLaneMax = st.lane > mLaneMax ? st.lane : mLaneMax;
    }
}

void Service::finishStore()
{
    const Oval::Session& s = mTrackSrc.session();
    TrackRunSummary& tr = mSummary.trackRun;
    tr = TrackRunSummary{};
    tr.onTrack     = mLaneMax != 0;
    tr.laneMin     = mLaneMin;
    tr.laneMax     = mLaneMax;
    tr.laneLast    = s.lane();
    tr.roadM       = s.roadDistanceM();
    tr.trackM      = s.trackDistanceM();
    tr.notStandard = mNotStandard;

    // Dates are UNIX seconds from the watch clock. There is no "clock is set"
    // flag in the SDK: a time before 2024 is taken as not set, and 0 passed.
    const std::time_t now  = std::time(nullptr);
    const uint32_t    nowS = now >= static_cast<std::time_t>(1704067200) ? static_cast<uint32_t>(now) : 0u;
    if (nowS == 0) {
        LOG_WARNING("Watch clock not set: track dates saved as 0\n");
    }
    const Oval::TrackStore    before = mStore;
    Oval::StoreOutcome        outcomes[Oval::Session::kMaxVisited];
    uint8_t                   numbers[Oval::Session::kMaxVisited] = {};
    Oval::TrackStore::Applied applied[Oval::Session::kMaxVisited];
    const uint8_t visits = s.visitedCount() < Oval::Session::kMaxVisited ? s.visitedCount() : Oval::Session::kMaxVisited;
    for (uint8_t i = 0; i < visits; ++i) {
        outcomes[i] = s.storeOutcome(i, numbers[i]);
    }
    // A track used with no outcome here is touched too: saved for that.
    bool changed = mStore.applyRun(outcomes, numbers, visits, nowS, applied, s.usedStoredTracks());
    for (uint8_t i = 0; i < visits; ++i) {
        const Oval::TrackStore::Applied& ap = applied[i];
        LOG_INFO("Track visit %u: outcome %u for track %u -> track %u%s%s, lane %u\n", i,
                 static_cast<unsigned>(outcomes[i].kind), numbers[i], ap.number,
                 ap.replaced != 0 ? " (replaced the least recently used)" : "", ap.changed ? ", store changed" : "",
                 outcomes[i].lane);
        changed = changed || ap.changed;
        if (numbers[i] != 0 && tr.trackNumber == 0) {
            tr.trackNumber = numbers[i];
        }
        if (ap.kind == Oval::StoreOutcome::Kind::New && ap.number != 0 && tr.savedNumber == 0) {
            tr.savedNumber = ap.number;
        }
        if (ap.kind == Oval::StoreOutcome::Kind::New || ap.kind == Oval::StoreOutcome::Kind::Updated
            || ap.kind == Oval::StoreOutcome::Kind::Replaced) {
            tr.calLocked = true;
        }
    }
    if (changed && mStoreFile.save(mStore) != TrackStoreFile::SaveResult::Saved) {
        // Not written: the store goes back to what tracks.txt holds, and no
        // "New track saved as Track n" for a track the next start will not have.
        mStore = before;
        tr.savedNumber = 0;
        LOG_WARNING("Stored tracks not saved: the run's track changes are lost\n");
    }
}

void Service::handleEvent(const CustomMessage::SetLane& event)
{
    // 1 to 8, or 0: "No lane" (the road).
    if (event.lane > Settings::kLanes) {
        return;
    }
    // The lane Start uses next time, and this run's from here.
    if (mSettings.lastLane != event.lane) {
        mSettings.lastLane = event.lane;
        if (!mSettingsSerializer.save(mSettings)) {
            LOG_ERROR("Lane %u not saved for the next run\n", event.lane);
        }
    }
    if (mTrackState == Track::State::INACTIVE) {
        LOG_INFO("Start lane: %u\n", event.lane);
        updatePreRun();
        return;
    }
    if (mSrcStartPending) {
        // Started, but the run waits for its first reading: the lane it
        // starts in.
        mRunLane = event.lane;
        LOG_INFO("Lane %u for the start\n", event.lane);
        return;
    }
    const uint32_t t = sensorNow();
    if (mTrackSrc.setLane(event.lane, t)) {
        mRunLane = event.lane;
#if TRACKRUN_GPS_TRACE_EN
        mTrace.action("lane_set", t, event.lane);
#endif
        LOG_INFO("Lane set to %u%s\n", event.lane, event.lane == 0 ? " (no lane)" : "");
    } else {
        LOG_INFO("Lane %u not set\n", event.lane);
    }
}

void Service::handleEvent(const CustomMessage::TrackListReq& /*event*/)
{
    sendTrackList();
}

void Service::handleEvent(const CustomMessage::ForgetTrack& event)
{
    // Settings > Tracks: the others keep their numbers.
    if (mTrackState != Track::State::INACTIVE) {
        LOG_WARNING("Forget track %u refused: a run is in progress\n", event.number);
    } else {
        const Oval::TrackStore before = mStore;
        if (!mStore.forget(event.number)) {
            LOG_WARNING("Forget track %u: no such track\n", event.number);
        } else if (mStoreFile.save(mStore) != TrackStoreFile::SaveResult::Saved) {
            // Not written: the track would be back at the next start, so it
            // stays now too, and the list the GUI is sent still has it.
            mStore = before;
            LOG_WARNING("Track %u not forgotten: tracks.txt could not be saved\n", event.number);
        } else {
            LOG_INFO("Track %u forgotten; %u tracks left\n", event.number, mStore.count());
        }
    }
    sendTrackList();
    updatePreRun(true);
}

void Service::sendTrackList()
{
    if (!mGuiStarted) {
        return;
    }
    auto msg = SDK::make_msg<CustomMessage::TrackList>(mKernel);
    if (!msg) {
        return;
    }
    const Oval::TrackRecord* list[Oval::TrackStore::kMaxTracks] = {};
    const uint8_t n = mStore.list(list);
    msg->count = n < CustomMessage::TrackList::kMax ? n : CustomMessage::TrackList::kMax;
    for (uint8_t i = 0; i < msg->count; ++i) {
        msg->tracks[i].number    = list[i]->number;
        msg->tracks[i].uses      = static_cast<uint16_t>(list[i]->uses);
        msg->tracks[i].lastUsedS = list[i]->lastUsedS;
    }
    // Local time less UTC, from the watch's own conversion, for the dates.
    const std::time_t utc = std::time(nullptr);
    const std::tm     loc = mTimeTracker.getLocalTime(utc);
    const int64_t days = daysFromCivil(loc.tm_year + 1900, static_cast<unsigned>(loc.tm_mon + 1),
                                       static_cast<unsigned>(loc.tm_mday));
    const int64_t localS = days * 86400 + loc.tm_hour * 3600 + loc.tm_min * 60 + loc.tm_sec;
    msg->tzOffsetS = static_cast<int32_t>(localS - static_cast<int64_t>(utc));
    msg.send();
}

void Service::updatePreRun(bool force)
{
    if (mTrackState != Track::State::INACTIVE || !mGuiStarted) {
        return;
    }
    const Run::PreRun pr = mTrackSrc.preRun(&mStore, sensorNow());
    PreRunState m;
    m.status      = pr.status == Run::PreRun::Status::Stored ? CustomMessage::PreRunTrack::STORED
                  : pr.status == Run::PreRun::Status::New    ? CustomMessage::PreRunTrack::NEW_TRACK
                                                              : CustomMessage::PreRunTrack::UNKNOWN;
    m.trackNumber = pr.trackNumber;
    m.uses        = pr.uses;
    m.lane        = mSettings.lastLane;
    m.weakGps     = mPreRunWeak.weak(sensorNow());
    if (!force && mPreRunSentOnce && m.status == mPreRunSent.status && m.trackNumber == mPreRunSent.trackNumber
        && m.lane == mPreRunSent.lane && m.weakGps == mPreRunSent.weakGps && m.uses == mPreRunSent.uses) {
        return;
    }
    auto msg = SDK::make_msg<CustomMessage::PreRunTrack>(mKernel);
    if (msg) {
        msg->status      = m.status;
        msg->trackNumber = m.trackNumber;
        msg->lane        = m.lane;
        msg->weakGps     = m.weakGps;
        msg->uses        = m.uses;
        // Taken as sent only once it is: one not sent goes again next time.
        if (msg.send()) {
            mPreRunSent     = m;
            mPreRunSentOnce = true;
        }
    }
}

void Service::traceRow(const Oval::Sample& s, float rawPrecision, bool preRun)
{
#if TRACKRUN_GPS_TRACE_EN
    Run::TraceFormat::Row r;
    r.tMs      = s.tMs;
    r.fix      = s.fix;
    r.lat      = s.lat;
    r.lon      = s.lon;
    r.altM     = s.altM;
    r.hdop     = rawPrecision; // as the sensor gave it
    r.gpsDistM = s.gpsDistM;
    if (preRun) {
        r.mode = "pre";
        r.lane = mSettings.lastLane;
        mTrace.preRun(r);
        return;
    }
    if (!mTrace.isOpen()) {
        return;
    }
    r.trackDistM = mTrackSrc.totalM();
    {
        // Laps of the track calibration has covered, on a track.
        const Oval::Session& ses = mTrackSrc.session();
        r.lap = (ses.segment() == Oval::Session::Segment::Track && ses.tracker().isRunning())
            ? static_cast<int32_t>(ses.tracker().calibrationLaps())
            : -1;
    }
    r.mode       = mTrackSrc.traceMode();
    r.lane       = mTrackSrc.session().lane();
    r.segment    = mTrackSrc.traceSegment();
    mTrace.row(r);
#else
    (void)s;
    (void)rawPrecision;
    (void)preRun;
#endif
}
