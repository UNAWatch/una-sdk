#ifndef MODEL_HPP
#define MODEL_HPP

#include "touchgfx/UIEventListener.hpp"

#include <texts/TextKeysAndLanguages.hpp>
#include <images/BitmapDatabase.hpp>

#include "SDK/Kernel/Kernel.hpp"
#include "SDK/Interfaces/IGuiLifeCycleCallback.hpp"
#include "SDK/Interfaces/ICustomMessageHandler.hpp"
#include "SDK/Calibration/OutdoorStrideCalibConfig.hpp"  // bin layout constants (header-only)
#include <SDK/Utils/Utils.hpp>
#include <SDK/GUI/Config.hpp>
#include <SDK/GUI/Color.hpp>
#include <SDK/GUI/Button.hpp>

#include "Commands.hpp"
#include "Settings.hpp"
#include "ActivitySummary.hpp"
#include "Track.hpp"
#include "AppMenu.hpp"


// ---------------------------------------------------------------------------
// App::Config -- application-level constants (timing, frame rate).
// Screens include this transitively via Presenter -> ModelListener -> Model.hpp.
// ---------------------------------------------------------------------------
namespace App::Config
{
constexpr uint32_t kFrameRate = SDK::GUI::Config::kFrameRate;

constexpr uint32_t kMenuAnimationSteps = 4;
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
constexpr float kMinSpeed = 0.1f;  ///< km/h or mph -- below this show "---" (not moving)
constexpr float kMinHR = 20.0f;    ///< bpm -- below physiological minimum

/// Convert speed in m/s to display units (km/h or mph).
inline float speedToDisplay(float speedMps, bool isImperial)
{
    return isImperial ? speedMps * 2.2369363f : speedMps * 3.6f;
}
} // namespace App::Display


class FrontendApplication;
class ModelListener;

class Model : public touchgfx::UIEventListener,
              public SDK::Interface::IGuiLifeCycleCallback,
              public SDK::Interface::ICustomMessageHandler
{
public:
    Model();

    void bind(ModelListener* listener) { modelListener = listener; }

    // Controls
    FrontendApplication& application();
    App::MenuNav::Nav&   menu();
    void tick();
    void handleKeyEvent(uint8_t key);
    void invalidate();
    void resetIdleTimer();
    void exitApp();

    // Date/Time
    void getDate(uint8_t& month, uint8_t& day, uint8_t& weekday);
    void getTime(uint8_t& h, uint8_t& m, uint8_t& s);

    // Power
    uint8_t getBatteryLevel() const;

    // Latest external-HR link status (SDK::Accessory::State); the kernel only
    // sends on change, so screens read this on activate to show the current icon.
    uint8_t getAccessoryState() const;

    // Settings
    bool isUnitsImperial() const;
    bool is12HourFormat() const;
    const uint8_t* getHrThresholds() const;
    uint8_t        getHrThresholdsCount() const;
    const Settings& getSettings() const;
    void saveSettings(const Settings& sett);

    // Track
    void setPendingIntervalsMode(bool mode);
    bool isPendingIntervalsMode() const;
    const Track::IntervalsData& getPendingAlertIntervals() const;
    /// False if the start could not be sent: nothing started, and Start can
    /// be chosen again. The service may still fail to start the track; the
    /// GUI then shows the "not started" result (see showStartFailed()).
    bool trackStart(bool intervalsMode);
    /// Show that the track did not start: the TrackSaved screen, in its
    /// "not started" form, which leads back to the main screen.
    void showStartFailed();
    /// True once, after showStartFailed(): the TrackSaved screen shows the
    /// failed start rather than saving the track.
    bool takeStartFailed();
    /// Show that the settings could not be saved: the TrackSaved screen,
    /// in its "not saved" form, which leads to the main screen.
    void showSettingsNotSaved();
    /// True once, after showSettingsNotSaved().
    bool takeSettingsNotSaved();
    /// The start countdown is shown (true) or has closed (false). No
    /// settings notice replaces it.
    void setCountingDown(bool shown) { mCountingDown = shown; }
    void intervalsNextPhase();
    bool isTrackActive() const;
    void trackPause();
    void trackResume();
    bool isTrackPaused() const;
    const Track::Data& getTrackData() const;
    void saveLap();
    /// Stop the track to save it, with the distance set by
    /// setCalibrationDistance(). The TrackSaved screen calls it, so that it is
    /// the screen showing when the service answers with TRACK_SAVE_RESULT.
    void saveTrack();
    void discardTrack();

    // Hold-to-confirm: which action the shared TrackHoldConfirmation screen performs.
    enum class HoldConfirmMode { Finish, Discard };
    void setHoldConfirmMode(HoldConfirmMode mode);
    HoldConfirmMode getHoldConfirmMode() const;

    // A lap taken on the pause menu returns there from the lap screen.
    void setLapFromPauseMenu(bool fromPauseMenu);
    bool isLapFromPauseMenu() const;

    // The Service takes one lap per pause; once it has, the pause
    // menu leaves Lap out until the activity resumes.
    bool isPausedLapTaken() const;
    /// Post-run Calibrate & Save (§5): the actual treadmill distance in metres
    /// (<= 0 means "skip" — finalise with the estimate), sent by the next
    /// saveTrack().
    void setCalibrationDistance(float distanceActualM);
    bool isTrackSummaryAvailable() const;
    const ActivitySummary& getTrackSummary() const;

    // Calibration (Settings -> Calibration). All on-disk access lives in the
    // Service; the GUI only requests a snapshot and issues a clear command.
    /// Snapshot of the calibration state for the View Data screen.
    struct CalibrationView {
        enum Status : uint8_t { UNCALIBRATED = 0, ESTIMATING, CALIBRATED };
        struct Bin {
            uint16_t loSpm = 0;   ///< Bin lower-edge cadence (SPM)
            uint16_t hiSpm = 0;   ///< Bin upper-edge cadence (SPM)
            uint8_t  pct   = 0;   ///< Fill toward validity: steps/kBinValidMinSteps, 0..100
            bool     valid = false;
        };
        Status   status         = UNCALIBRATED;
        uint16_t validBins      = 0;
        float    totalDistanceM = 0.0f;
        uint16_t binCount       = 0;
        Bin      bins[SDK::Calibration::Config::kBinCount] {};
    };

    /// Ask the Service for a fresh calibration snapshot; the reply arrives
    /// asynchronously via ModelListener::onCalibrationData().
    void requestCalibrationData();

    /// Ask the Service to back up + clear the calibration stores.
    void clearCalibrationData();

    /// Last calibration snapshot received from the Service.
    const CalibrationView& getCalibrationView() const { return mCalibView; }

private:
    // Fields required for GUI <-> Service communication
    ModelListener*           modelListener;
    const SDK::Kernel&       mKernel;

    // IGuiLifeCycleCallback
    void onStart()   override;
    void onResume()  override;
    void onSuspend() override;
    void onStop()    override;

    // ICustomMessageHandler
    bool customMessageHandler(SDK::MessageBase* message) override;

    void decIdleTimer();
    bool isAnyKeyPressed(uint8_t key) const;

    // State
    bool     mIsRunning  = false;
    bool     mInvalidate = false;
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
    uint8_t mBatteryLevel   = 0;
    uint8_t mAccessoryState = 0;   // SDK::Accessory::State (0 = UNAVAILABLE)

    // Track
    HoldConfirmMode        mHoldConfirmMode       = HoldConfirmMode::Discard;
    bool                   mLapFromPauseMenu      = false;
    bool                   mPausedLapTaken        = false;
    bool                   mPendingIntervalsMode  = false;
    Track::IntervalsData   mPendingAlertIntervals {};  ///< Snapshot from last INTERVALS_PHASE_ALERT
    Track::State           mTrackState            {};
    ActivitySummary        mActivitySummary       {};  ///< Copied from the last SUMMARY
    bool                   mStartFailed           = false;
    bool                   mSettingsNotSaved      = false;
    bool                   mStartPending          = false;  ///< A start was sent; its state hasn't come
    bool                   mCountingDown          = false;  ///< The start countdown is shown
    float                  mCalibrationDistanceM  = 0.0f;  ///< Sent by the next saveTrack()
    Track::Data            mTrackData             {};

    // Calibration snapshot (mirrored from the Service on request).
    CalibrationView        mCalibView             {};
};

#endif // MODEL_HPP
