/**
 ******************************************************************************
 * @file    Model.hpp
 * @brief   GUI-side state of the Run app and its link to the service process.
 *
 * Ported from the TouchGFX Run app's Model. The service <-> GUI contract
 * (Commands.hpp) is unchanged; what differs is how the model plugs into the
 * toolkit: it registers with SDK::LVGL::Port for lifecycle and custom
 * messages, and screens are plain ModelListeners that own an LVGL screen.
 ******************************************************************************
 */

#ifndef MODEL_HPP
#define MODEL_HPP

#include <cstdint>
#include <ctime>

#include "SDK/Kernel/Kernel.hpp"
#include "SDK/Interfaces/IGuiLifeCycleCallback.hpp"
#include "SDK/Interfaces/ICustomMessageHandler.hpp"
#include "SDK/Utils/Utils.hpp"
#include "SDK/GUI/Config.hpp"
#include "SDK/GUI/Button.hpp"

#include "Commands.hpp"
#include "Settings.hpp"
#include "ActivitySummary.hpp"
#include "Track.hpp"
#include "LapCompare.hpp"
#include "RunAlerts.hpp"
#include "AppMenu.hpp"

// ---------------------------------------------------------------------------
// App::Config -- application-level constants (timing, frame rate).
// ---------------------------------------------------------------------------
namespace App::Config
{
constexpr uint32_t kFrameRate = SDK::GUI::Config::kFrameRate;

constexpr uint32_t kMenuAnimationMs    = 400;                                    // wheel slide
constexpr uint32_t kScreenTimeoutSteps = SDK::Utils::secToTicks(30, kFrameRate);  // 30 s

// HR thresholds
constexpr uint8_t kHrThresholdsCount = CustomMessage::kHrThresholdsCount;
} // namespace App::Config

// ---------------------------------------------------------------------------
// App::Display -- minimum valid values for on-screen display.
// Below these thresholds the widget shows "---" instead of a number.
// ---------------------------------------------------------------------------
namespace App::Display
{
constexpr float kMinDist = 0.0f;   ///< km or mi  -- negative = no data
constexpr float kMinPace = 30.0f;  ///< sec/km or sec/mi -- below any human running pace
constexpr float kMinHR = 20.0f;    ///< bpm -- below physiological minimum
} // namespace App::Display


class ModelListener;

class Model : public SDK::Interface::IGuiLifeCycleCallback,
              public SDK::Interface::ICustomMessageHandler
{
public:
    Model();

    /// The screen that receives model events. Exactly one is bound at a time.
    void bind(ModelListener* listener) { modelListener = listener; }

    /// Remembered menu / face positions, so a screen reopens where it was left.
    App::MenuNav::Nav& menu() { return mMenu; }

    // Controls
    void handleKeyEvent(uint8_t key);
    void resetIdleTimer();
    void exitApp(int status = 0);

    // Date/Time
    void getDate(uint8_t& month, uint8_t& day, uint8_t& weekday) const;
    void getTime(uint8_t& h, uint8_t& m, uint8_t& s) const;
    /// Today's local date as YYYYMMDD, as workout dates are; 0 before the
    /// clock is known.
    uint32_t getTodayYmd() const;

    // Power
    uint8_t getBatteryLevel() const;

    // Settings
    bool isUnitsImperial() const;
    bool is12HourFormat() const;
    const uint8_t* getHrThresholds() const;
    uint8_t        getHrThresholdsCount() const;
    const Settings& getSettings() const;
    void saveSettings(const Settings& sett);

    // GPS
    bool hasGpsFix() const;

    // Latest external-HR link status (SDK::Accessory::State); the kernel only
    // sends on change, so screens read this on activate to show the current icon.
    uint8_t getAccessoryState() const;

    // Hold-to-confirm: which action the shared TrackHoldConfirmation screen performs.
    enum class HoldConfirmMode { Finish, Discard, EndWorkout, Forget };
    void setHoldConfirmMode(HoldConfirmMode mode);
    HoldConfirmMode getHoldConfirmMode() const;

    // A lap taken on the pause menu returns there from the lap screen.
    void setLapFromPauseMenu(bool fromPauseMenu);
    bool isLapFromPauseMenu() const;

    // The Service takes one lap per pause; once it has, the pause
    // menu leaves Lap out until the activity resumes.
    bool isPausedLapTaken() const;

    // Settings > Run Alerts: the setting the shared picker, list and Saved
    // screens are editing.
    void setRunAlertField(RunAlerts::Field field) { mRunAlertField = field; }
    RunAlerts::Field runAlertField() const { return mRunAlertField; }
    /// Store @p value in the field being edited (RunAlerts::setField()) and save.
    void saveRunAlert(uint32_t value);

    // Track
    void setPendingIntervalsMode(bool mode);
    bool isPendingIntervalsMode() const;
    const Track::IntervalsData& getPendingAlertIntervals() const;
    /// Starts the run Start chose. With @p intervalsMode false a plain Start
    /// runs an armed workout, else Run/Walk when it is on, else a free run.
    /// False if the start could not be sent: nothing started, and Start can
    /// be chosen again. The service may still fail to start the track; it
    /// then says so (ModelListener::onTrackStartFailed()).
    bool trackStart(bool intervalsMode);
    /// The start countdown is shown (true) or has closed (false). No
    /// settings notice replaces it.
    void setCountingDown(bool shown) { mCountingDown = shown; }
    /// What Start runs now (RunAlerts::startMode(), as the service decides).
    /// @p intervalsRequested: Start came from the Intervals menu.
    RunAlerts::StartMode startMode(bool intervalsRequested) const;
    /// The last pace or heart-rate alert, for its pop-up.
    struct RunAlertInfo {
        Track::RunAlertKind kind  = Track::RunAlertKind::PACE_FAST;
        float               value = 0.0f;  ///< s/m for a pace, bpm for heart rate
    };
    const RunAlertInfo& getRunAlert() const { return mRunAlert; }
    void intervalsNextPhase();
    bool isTrackActive() const;
    void trackPause();
    void trackResume();
    void suspendTrack();
    bool awaitingResume() const { return mAwaitingResume; }
    bool suspendFailed() const { return mSuspendFailed; }
private:
    bool mAwaitingResume = false;
    bool mSuspendFailed = false;
public:
    bool isTrackPaused() const;
    const Track::Data& getTrackData() const;
    void saveLap();
    void saveTrack();
    void discardTrack();
    bool isTrackSummaryAvailable() const;
    const ActivitySummary& getTrackSummary() const;

    // Track Run: the lane and the stored tracks

    /// The start screen's track (CustomMessage::PreRunTrack).
    struct PreRun {
        uint8_t  status      = CustomMessage::PreRunTrack::UNKNOWN;
        uint8_t  trackNumber = 0;
        uint8_t  lane        = 1;     ///< The lane Start uses; 0: "No lane"
        bool     weakGps     = false;
        uint16_t uses        = 0;
    };
    const PreRun& getPreRun() const { return mPreRun; }
    /// 1 to 8, or 0 for "No lane": before a run, the lane Start uses; in a
    /// run, the lane from now.
    void    setLane(uint8_t lane);
    /// In a run, the run's lane; else the one Start uses.
    uint8_t currentLane() const;
    /// Settings > Lane shortcut: a hold of Lap opens the lane picker.
    bool    laneShortcut() const { return mSettings.laneHoldEn; }
    /// Where the lane picker goes back to.
    enum class LaneFrom : uint8_t { Start, Pause, Run };
    void     setLaneFrom(LaneFrom from) { mLaneFrom = from; }
    LaneFrom laneFrom() const { return mLaneFrom; }

    /// The stored tracks (CustomMessage::TrackList), for Settings > Tracks.
    struct Tracks {
        uint8_t                              count     = 0;
        int32_t                              tzOffsetS = 0;
        CustomMessage::TrackList::Entry      tracks[CustomMessage::TrackList::kMax] {};
        bool                                 received  = false; ///< A list has come (the latest is held)
    };
    const Tracks& getTracks() const { return mTracks; }
    void requestTrackList();
    void forgetTrack(uint8_t number);
    /// The stored track Settings > Tracks has open.
    void    setChosenTrack(uint8_t number) { mChosenTrack = number; }
    uint8_t chosenTrack() const { return mChosenTrack; }

    // Structured workouts
    static constexpr int16_t kNoWorkout = CustomMessage::TrackStart::kNoWorkout;

    /// What the workout faces show, from the latest WORKOUT_DATA.
    struct WorkoutFace {
        uint32_t remainingMs = 0;
        uint32_t remainingCm = 0;
        uint32_t stepTimeMs  = 0;
        uint32_t rep         = 0;
        uint32_t reps        = 0;
        float    value       = 0.0f;  ///< m/s or bpm; 0 with no target
        float    arc         = 0.0f;  ///< 0-1 along the gauge
        uint8_t  stepEnd     = 0;     ///< SDK::Workout::StepEnd
        uint8_t  target      = 0;     ///< SDK::Workout::Target
        uint8_t  zone        = 0;     ///< SDK::Workout::Zone
        uint8_t  intensity   = 0;     ///< SDK::Workout::Intensity
        bool     leadIn      = false;
    };

    /// A step for the next-step card and faces, from WORKOUT_STEP.
    struct WorkoutStepInfo {
        char     notes[SDK::Workout::kStepNotesBytes] = {};
        char     duration[24] = {};
        char     target[32]   = {};
        uint32_t rep       = 0;
        uint32_t reps      = 0;
        uint8_t  intensity = 0;
        bool     none      = true;  ///< No step (next: nothing follows)
    };

    /// The workout list from the service; null until it arrives. The service
    /// builds it when the GUI starts, and sends WORKOUT_LIST again after a
    /// run, with the same list, for today's workout.
    const SDK::Workout::Library* getWorkoutLibrary() const;
    /// True once, if today's scheduled workout should be offered at launch.
    bool takeTodayPrompt();
    uint16_t getTodayWorkout() const;

    /// The workout the list or the today prompt is showing.
    void     setChosenWorkout(uint16_t index);
    uint16_t getChosenWorkout() const;

    /// Where Details goes back to: the today prompt, or the workout's menu.
    void setDetailsFromToday(bool today) { mDetailsFromToday = today; }
    bool isDetailsFromToday() const { return mDetailsFromToday; }

    /// The workout the next run follows; kNoWorkout for none.
    void    armWorkout(int16_t index);
    int16_t getArmedWorkout() const;

    /// Ask for a workout in full; onWorkoutDetails() follows.
    void requestWorkoutDetails(uint16_t index);
    /// The workout asked for, or null if it could not be read. Valid until
    /// the next request or run.
    const SDK::Workout::Program* getWorkoutDetails() const;

    void endWorkout();
    const WorkoutFace&     getWorkoutFace() const;
    const WorkoutStepInfo& getWorkoutStep(bool next) const;
    /// True once after a step starts, for the next-step card.
    bool takeStepCard();
    /// A step card is waiting to be shown; unlike takeStepCard() it stays.
    bool hasStepCard() const { return mStepCard; }

    /// The pop-ups that show over the track faces, besides the step card. One
    /// that comes while another shows waits, and they show in the order they
    /// came; each takes itself off the list as it shows (takePopup()).
    enum class Popup : uint8_t { None, Lap, Phase, RunAlert, Completed, Notice };
    /// The first to come of the pop-ups still waiting, or None.
    Popup waitingPopup() const { return mWaitingCount > 0 ? mWaiting[0] : Popup::None; }
    /// @p popup is showing: it waits no longer.
    void takePopup(Popup popup);
    /// The lap a lap pop-up shows, as it stood when the lap was taken: a
    /// pop-up that waits would otherwise show the next lap.
    struct LapInfo {
        uint32_t    num      = 0;     ///< Track::Data::lapNum
        float       distance = 0.0f;  ///< m
        std::time_t time     = 0;     ///< s
        float       pace     = 0.0f;  ///< s/m
        LapCompare::Delta delta {};   ///< Against the lap before it, by pace
    };
    const LapInfo& getLap() const { return mLap; }
    /// The track notice: a known track the run joined by itself, or a new
    /// track's calibration locked.
    struct NoticeInfo {
        enum class Kind : uint8_t { Joined, Locked };
        Kind    kind        = Kind::Joined;
        uint8_t trackNumber = 0;   ///< Joined: 0 for a track not stored, visited earlier in the run
        uint8_t lane        = 0;   ///< Joined
        uint8_t newNumber   = 0;   ///< Locked: the number it saves as; 0 if none is free
    };
    const NoticeInfo& getNotice() const { return mNotice; }

private:
    // Fields required for GUI <-> Service communication
    ModelListener*           modelListener;
    const SDK::Kernel&       mKernel;

    // IGuiLifeCycleCallback
    void onStart()   override;
    void onFrame()   override;
    void onResume()  override;
    void onSuspend() override;
    void onStop()    override;

    // ICustomMessageHandler
    bool customMessageHandler(SDK::MessageBase* message) override;

    void decIdleTimer();
    void waitPopup(Popup popup);
    void keepLap();
    void keepLap(uint32_t num, float distance, std::time_t time, float pace);
    static bool isClick(uint8_t key);

    // State
    bool     mIsRunning  = false;
    uint32_t mIdleTimer  = 0;

    App::MenuNav::Nav mMenu {};
    std::tm           mTime {};

    // Settings (mirrored from Service)
    bool mUnitsImperial = false;
    bool mTimeFormat12h = false;
    uint8_t mHrThresholds[App::Config::kHrThresholdsCount] = {};
    uint8_t mHrThresholdsCount = App::Config::kHrThresholdsCount;
    Settings mSettings {};

    // Kernel state
    bool    mGpsFix         = false;
    uint8_t mBatteryLevel   = 0;
    uint8_t mAccessoryState = 0;   // SDK::Accessory::State (0 = UNAVAILABLE)

    RunAlerts::Field       mRunAlertField         = RunAlerts::Field::RunTime;

    // Track
    HoldConfirmMode        mHoldConfirmMode       = HoldConfirmMode::Discard;
    bool                   mLapFromPauseMenu      = false;
    bool                   mPausedLapTaken        = false;
    bool                   mPendingIntervalsMode  = false;
    Track::IntervalsData   mPendingAlertIntervals {};  ///< Snapshot from last INTERVALS_PHASE_ALERT
    RunAlertInfo           mRunAlert              {};  ///< From the last RUN_ALERT
    Track::State           mTrackState            {};
    ActivitySummary        mActivitySummary       {};  ///< Copied from the last SUMMARY
    Track::Data            mTrackData             {};

    // Structured workouts
    const SDK::Workout::Library* mWorkoutLibrary = nullptr;
    const SDK::Workout::Program* mWorkoutDetails = nullptr;
    uint16_t        mTodayWorkout   = CustomMessage::WorkoutList::kNoToday;
    bool            mTodayPrompted  = false;
    uint16_t        mChosenWorkout  = 0;
    int16_t         mArmedWorkout   = kNoWorkout;
    int16_t         mStartedWorkout = kNoWorkout;  ///< What the last start used up
    bool            mStartPending   = false;       ///< A start was sent; its state hasn't come
    bool            mCountingDown   = false;       ///< The start countdown is shown
    bool            mStepCard       = false;
    static constexpr uint8_t kPopups = 5;  ///< Popup kinds besides None
    Popup           mWaiting[kPopups] {};
    uint8_t         mWaitingCount   = 0;
    LapInfo         mLap            {};
    LapCompare::Tracker mLapCompare;   ///< Each lap against the one before
    bool            mDetailsFromToday = false;
    WorkoutFace     mWorkoutFace    {};
    WorkoutStepInfo mWorkoutStep    {};
    WorkoutStepInfo mWorkoutNext    {};

    // Track Run
    PreRun          mPreRun         {};
    LaneFrom        mLaneFrom       = LaneFrom::Start;
    Tracks          mTracks         {};
    uint8_t         mChosenTrack    = 0;
    NoticeInfo      mNotice         {};
    uint16_t        mAutoJoinsSeen  = 0;   ///< Track::OnTrack::autoJoins already noticed
    uint8_t         mLastCal        = Track::OnTrack::CAL_NONE;
    bool            mLastFitLocked  = false;
};

#endif // MODEL_HPP
