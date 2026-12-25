#ifndef MODEL_HPP
#define MODEL_HPP

#include "touchgfx/UIEventListener.hpp"

#include <texts/TextKeysAndLanguages.hpp>
#include <images/BitmapDatabase.hpp>

#include "SDK/Kernel/Kernel.hpp"
#include "SDK/Interfaces/IGuiLifeCycleCallback.hpp"
#include "SDK/Interfaces/ICustomMessageHandler.hpp"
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
constexpr float kMinDist  = 0.0f;   ///< km or mi  -- negative = no data
constexpr float kMinSpeed = 0.0f;   ///< km/h or mi/h -- negative = no data
constexpr float kMinPace  = 30.0f;  ///< sec/km or sec/mi -- below any human pace
constexpr float kMinHR    = 20.0f;  ///< bpm -- below physiological minimum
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
    void exitApp(int status = 0);

    // Date/Time
    void getDate(uint8_t& month, uint8_t& day, uint8_t& weekday);
    void getTime(uint8_t& h, uint8_t& m, uint8_t& s);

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

    // Track
    /// False if the start could not be sent: nothing started, and Start can
    /// be chosen again. The service may still fail to start the track; the
    /// GUI then shows the "not started" result (see showStartFailed()).
    bool trackStart();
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
    /// Seconds elapsed in the current pause, 0 when not paused.
    ///
    /// Lives here rather than in a presenter because presenters are recreated
    /// on every screen transition, and because the Model keeps receiving the
    /// 1 Hz clock regardless of which screen is up -- a pause that spans a
    /// screen change must keep counting.
    std::time_t getPausedSeconds() const;
    const Track::Data& getTrackData() const;
    void saveLap();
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

    bool isTrackSummaryAvailable() const;
    const ActivitySummary& getTrackSummary() const;

private:
    ModelListener*        modelListener;
    const SDK::Kernel&    mKernel;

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
    bool    mUnitsImperial     = false;
    bool    mTimeFormat12h     = false;
    uint8_t mHrThresholds[App::Config::kHrThresholdsCount] = {};
    uint8_t mHrThresholdsCount = App::Config::kHrThresholdsCount;
    Settings mSettings {};

    // Kernel state
    bool    mGpsFix         = false;
    uint8_t mBatteryLevel   = 0;
    uint8_t mAccessoryState = 0;   // SDK::Accessory::State (0 = UNAVAILABLE)

    // Track
    HoldConfirmMode        mHoldConfirmMode = HoldConfirmMode::Discard;
    bool                   mLapFromPauseMenu = false;
    bool                   mPausedLapTaken   = false;
    Track::State           mTrackState      {};
    ActivitySummary        mActivitySummary {};  ///< Copied from the last SUMMARY
    bool                   mStartFailed     = false;
    bool                   mSettingsNotSaved = false;
    bool                   mStartPending     = false;  ///< A start was sent; its state hasn't come
    Track::Data            mTrackData       {};

    /// Wall-clock seconds derived from the 1 Hz LOCAL_TIME message, and the
    /// value it held when the current pause began. Differencing timestamps
    /// rather than counting ticks keeps the pause duration honest if the
    /// service coalesces a multi-second gap into one message.
    std::time_t mNowSec        = 0;
    std::time_t mPauseStartSec = 0;
};

#endif // MODEL_HPP
