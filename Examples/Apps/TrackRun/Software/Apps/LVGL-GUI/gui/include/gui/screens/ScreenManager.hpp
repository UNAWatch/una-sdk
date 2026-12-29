/**
 ******************************************************************************
 * @file    ScreenManager.hpp
 * @brief   Owns the active screen and switches between them.
 *
 * The LVGL counterpart of the TouchGFX FrontendApplication's goto*Screen()
 * calls. A switch is requested with goTo() and performed on the next
 * lv_timer_handler() pass, never inside the event or message callback that
 * asked for it, so the requesting screen is not deleted under its own feet.
 * Screens are built on entry and destroyed on exit, as TouchGFX views are.
 *
 * Every switch runs from one LVGL timer made at start-up, while the pool is
 * empty. Resuming it needs no memory, so a switch can't be refused when the
 * pool is full.
 ******************************************************************************
 */

#ifndef SCREEN_MANAGER_HPP
#define SCREEN_MANAGER_HPP

#include <cstdint>

typedef struct _lv_timer_t lv_timer_t;

class Model;
class Screen;

enum class ScreenId : uint8_t {
    Main,
    // Structured workouts
    WorkoutToday,
    WorkoutList,
    WorkoutMenu,
    WorkoutDetails,
    // Intervals configuration
    MenuIntervals,
    MenuIntervalsRepeats,
    MenuIntervalsRun,
    MenuIntervalsRest,
    MenuIntervalsRunTime,
    MenuIntervalsRunDistance,
    MenuIntervalsRestTime,
    MenuIntervalsRestDistance,
    // Settings
    MenuSettings,
    MenuAlerts,
    MenuAlertDistance,
    MenuAlertTime,
    MenuAlertDistanceSaved,
    MenuAlertTimeSaved,
    // Settings > Run Alerts
    MenuRunAlerts,
    MenuRunWalk,
    MenuRunPace,
    MenuRunHr,
    MenuRunPaceLimit,
    MenuRunAlertPicker,
    MenuRunHrList,
    MenuRunAlertSaved,
    // Settings > Tracks
    MenuTracks,
    MenuTrackDetail,
    // The lane picker
    Lane,
    // Activity
    TrackStartConfirm,
    TrackIntervalsCountdown,
    Track,
    TrackIntervalsAlert,
    TrackIntervalsCompleted,
    TrackWorkoutStep,
    TrackAction,
    SuspendConfirm,
    TrackHoldConfirm,
    TrackLap,
    TrackRunAlert,
    TrackSaved,
    TrackDiscarded,
    TrackStartFailed,
    SettingsNotSaved,
    TrackSummary,
    TrackNotice,
};

class ScreenManager
{
public:
    static ScreenManager& instance();

    /// Bind the model and show the first screen.
    void start(Model& model, ScreenId first);

    /// Request a switch; performed on the next frame. The Track screen is
    /// reached through the step card or a pop-up while one waits to be shown
    /// (goToWaitingPopup()). False only if start() had no room for the
    /// switch timer and LVGL has no room to schedule this switch either;
    /// the next goTo() then tries again.
    bool goTo(ScreenId id);

    /// Open the step card if a step started while another screen showed, else
    /// the first pop-up waiting (Model::waitingPopup()). False if none is, or
    /// if the switch could not be scheduled.
    bool goToWaitingPopup();

    /// Lap or Pause pressed on a pop-up over the Track screen: the pop-up
    /// closes and the button does what it does on the Track screen
    /// (TrackScreen::onKey()). Pause (R1) opens the pause menu, which pauses
    /// the run. Lap (R2) takes a lap in a free run, and moves to the next
    /// phase or step in Intervals or a workout. Not on the lap pop-up of a
    /// lap taken in the pause menu, where the run is paused. True if @p code
    /// was one of the two.
    bool popupKey(uint8_t code);

private:
    ScreenManager() = default;

    static void asyncCb(void* user);
    static void switchTimerCb(lv_timer_t* timer);
    void switchNow(ScreenId id);
    Screen* create(ScreenId id);
    /// The step card or the first pop-up waiting, else Track.
    ScreenId trackOrPopup() const;

    Model*   mModel   = nullptr;
    Screen*  mCurrent = nullptr;
    ScreenId mPending = ScreenId::Main;
    bool     mPendingSet = false;
    lv_timer_t* mSwitchTimer = nullptr;  ///< Runs each switch; paused between them
};

#endif // SCREEN_MANAGER_HPP
