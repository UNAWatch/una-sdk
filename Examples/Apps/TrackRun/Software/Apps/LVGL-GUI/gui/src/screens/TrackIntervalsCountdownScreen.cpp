/**
 ******************************************************************************
 * @file    TrackIntervalsCountdownScreen.cpp
 * @brief   Countdown before an intervals workout (see the header).
 ******************************************************************************
 */

#include "gui/screens/TrackIntervalsCountdownScreen.hpp"
#include "gui/screens/ScreenManager.hpp"
#include "gui/theme/Theme.hpp"
#include "gui/Assets.hpp"
#include "gui/Format.hpp"
#include "gui/WorkoutUi.hpp"

using namespace SDK::GUI;

TrackIntervalsCountdownScreen::TrackIntervalsCountdownScreen(Model& model)
    : Screen(model)
{
}

TrackIntervalsCountdownScreen::~TrackIntervalsCountdownScreen()
{
    lv_anim_delete(this, nullptr);
}

void TrackIntervalsCountdownScreen::build()
{
    using F = Theme::Font;
    Theme::hline(mRoot, 63, 113, 114, Color::GRAY_DARK);
    Theme::hline(mRoot, 63, 81, 114, Color::GRAY_DARK);
    mButtons = std::make_unique<Widgets::Buttons>(mRoot);
    mButtons->set(Widgets::Buttons::NONE, Widgets::Buttons::NONE,
                  Widgets::Buttons::AMBER, Widgets::Buttons::WHITE);
    mRing = std::make_unique<Widgets::TimerRing>(mRoot);
    mRing->setColor(Color::YELLOW_DARK);
    mRing->setRemaining(1000);
    Theme::imageTinted(mRoot, &img_crosswhite_17x17, 187, 163, SDK::GUI::Color::WHITE);
    Theme::imageTinted(mRoot, &img_tickgreen_22x17, 186, 60, SDK::GUI::Color::YELLOW_DARK);
    mCount = Theme::label(mRoot, F::SemiBold60, "5", 70, 142, 100);
    mRest  = Theme::label(mRoot, F::Medium18, "", 40, 119, 160);
    mRun   = Theme::label(mRoot, F::Medium18, "", 40, 87, 160);
    mReps  = Theme::label(mRoot, F::Medium18, "", 40, 55, 160);
}

bool TrackIntervalsCountdownScreen::isWorkout() const
{
    // Intervals chosen from their menu win over an armed workout.
    if (mModel.isPendingIntervalsMode()) {
        return false;
    }
    const SDK::Workout::Library* lib = mModel.getWorkoutLibrary();
    const int16_t armed = mModel.getArmedWorkout();
    return lib != nullptr && armed >= 0 && static_cast<size_t>(armed) < lib->size();
}

bool TrackIntervalsCountdownScreen::isRunWalk() const
{
    return mModel.startMode(mModel.isPendingIntervalsMode()) == RunAlerts::StartMode::RunWalk;
}

void TrackIntervalsCountdownScreen::onShow()
{
    mModel.resetIdleTimer();
    mModel.setCountingDown(true);

    const bool imperial = mModel.isUnitsImperial();
    char buf[64];
    if (isWorkout()) {
        // The workout's name, totals and steps.
        const SDK::Workout::Library::Entry& e =
            mModel.getWorkoutLibrary()->entry(static_cast<size_t>(mModel.getArmedWorkout()));
        const lv_font_t* font = Theme::font(Theme::Font::Medium18);
        WorkoutUi::toText(e.name, buf, sizeof(buf));
        WorkoutUi::fitWidth(buf, sizeof(buf), font, kLineW);
        lv_label_set_text(mReps, buf);
        WorkoutUi::formatTotals(e, imperial, buf, sizeof(buf));
        WorkoutUi::fitWidth(buf, sizeof(buf), font, kLineW);
        lv_label_set_text(mRun, buf);
        snprintf(buf, sizeof(buf), "%u steps", static_cast<unsigned>(e.steps));
        lv_label_set_text(mRest, buf);
    } else if (isRunWalk()) {
        // Run/Walk repeats until stopped: "Reps: Open", then both times.
        const Settings::RunAlerts& ra = mModel.getSettings().runAlerts;
        char reps[8];
        Fmt::intervalsRepeats(reps, sizeof(reps), 0);
        snprintf(buf, sizeof(buf), "Reps: %s", reps);
        lv_label_set_text(mReps, buf);
        Fmt::intervalsPhaseSummary(buf, sizeof(buf), "Run", Settings::Intervals::TIME, ra.runWalkRunSec, 0.0f,
                                   imperial);
        lv_label_set_text(mRun, buf);
        Fmt::intervalsPhaseSummary(buf, sizeof(buf), "Walk", Settings::Intervals::TIME, ra.runWalkWalkSec, 0.0f,
                                   imperial);
        lv_label_set_text(mRest, buf);
    } else {
        const Settings::Intervals& iv = mModel.getSettings().intervals;
        char reps[8];
        Fmt::intervalsRepeats(reps, sizeof(reps), iv.repeatsNum);
        snprintf(buf, sizeof(buf), "Reps: %s", reps);
        lv_label_set_text(mReps, buf);
        Fmt::intervalsPhaseSummary(buf, sizeof(buf), "Run", iv.runMetric, iv.runTime, iv.runDistance, imperial);
        lv_label_set_text(mRun, buf);
        Fmt::intervalsPhaseSummary(buf, sizeof(buf), "Rest", iv.restMetric, iv.restTime, iv.restDistance, imperial);
        lv_label_set_text(mRest, buf);
    }

    mShownSeconds = kTimeoutMs / 1000;
    lv_label_set_text_fmt(mCount, "%u", static_cast<unsigned>(mShownSeconds));

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, this);
    lv_anim_set_values(&a, static_cast<int32_t>(kTimeoutMs), 0);
    lv_anim_set_duration(&a, kTimeoutMs);
    lv_anim_set_exec_cb(&a, &TrackIntervalsCountdownScreen::animExecCb);
    lv_anim_set_completed_cb(&a, &TrackIntervalsCountdownScreen::animReadyCb);
    lv_anim_start(&a);
}

void TrackIntervalsCountdownScreen::onHide()
{
    // Cancelled or started: either way the countdown is over.
    mModel.setCountingDown(false);
}

void TrackIntervalsCountdownScreen::onKey(uint8_t code)
{
    namespace Btn = SDK::GUI::Button;
    if (code == Btn::R1) {
        startTrack();
    } else if (code == Btn::R2) {
        cancel();
    }
}

void TrackIntervalsCountdownScreen::onSuspend()
{
    // The countdown runs on the wall clock, so left alone it would start
    // the run on resume, unseen. A suspend cancels it, as R2 does.
    cancel();
}

void TrackIntervalsCountdownScreen::cancel()
{
    if (mStarted) {
        // The run is on and its screen is on the way: leave it be.
        return;
    }
    lv_anim_delete(this, nullptr);
    // A workout or Run/Walk came from Start on the main menu.
    ScreenManager::instance().goTo(isWorkout() || isRunWalk() ? ScreenId::Main : ScreenId::MenuIntervals);
}

void TrackIntervalsCountdownScreen::animExecCb(void* var, int32_t value)
{
    auto* self = static_cast<TrackIntervalsCountdownScreen*>(var);
    if (value < 0) {
        value = 0;
    }
    self->mRing->setRemaining(static_cast<uint32_t>(value) * 1000u / kTimeoutMs);
    const uint32_t seconds = static_cast<uint32_t>(value) / 1000u;
    if (seconds != self->mShownSeconds) {
        self->mShownSeconds = seconds;
        lv_label_set_text_fmt(self->mCount, "%u", static_cast<unsigned>(seconds));
    }
}

void TrackIntervalsCountdownScreen::animReadyCb(lv_anim_t* a)
{
    static_cast<TrackIntervalsCountdownScreen*>(a->var)->startTrack();
}

void TrackIntervalsCountdownScreen::startTrack()
{
    if (mStarted) {
        return;
    }
    mStarted = true;
    lv_anim_delete(this, nullptr);
    // A start that can't be sent shows the "not started" result, which
    // leads back to the main screen.
    if (isWorkout()) {
        // The step card for the first step follows from the Track screen.
        ScreenManager::instance().goTo(mModel.trackStart(false) ? ScreenId::Track
                                                                : ScreenId::TrackStartFailed);
        return;
    }
    if (isRunWalk()) {
        // Run/Walk opens with the RUN pop-up (the model pre-filled it).
        ScreenManager::instance().goTo(mModel.trackStart(false) ? ScreenId::TrackIntervalsAlert
                                                                : ScreenId::TrackStartFailed);
        return;
    }
    if (!mModel.trackStart(true)) {
        ScreenManager::instance().goTo(ScreenId::TrackStartFailed);
        return;
    }
    // With a warm-up the track faces come first; otherwise the RUN alert opens
    // the workout (the model pre-filled its snapshot in trackStart()).
    ScreenManager::instance().goTo(mModel.getSettings().intervals.warmUp ? ScreenId::Track
                                                                          : ScreenId::TrackIntervalsAlert);
}
