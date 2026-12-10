#include <gui/trackintervalscountdown_screen/TrackIntervalsCountdownView.hpp>
#include <gui/trackintervalscountdown_screen/TrackIntervalsCountdownPresenter.hpp>

TrackIntervalsCountdownPresenter::TrackIntervalsCountdownPresenter(TrackIntervalsCountdownView& v)
    : view(v)
{

}

void TrackIntervalsCountdownPresenter::activate()
{
    model->resetIdleTimer();
    model->setCountingDown(true);

    if (isWorkout()) {
        const size_t armed = static_cast<size_t>(model->getArmedWorkout());
        view.setWorkout(model->getWorkoutLibrary()->entry(armed), model->isUnitsImperial());
    } else if (isRunWalk()) {
        const Settings::RunAlerts& ra = model->getSettings().runAlerts;
        view.setRunWalk(ra.runWalkRunSec, ra.runWalkWalkSec);
    } else {
        view.setIntervals(model->getSettings().intervals, model->isUnitsImperial());
    }
}

bool TrackIntervalsCountdownPresenter::isWorkout() const
{
    // Intervals chosen from their menu win over an armed workout.
    if (model->isPendingIntervalsMode()) {
        return false;
    }
    const SDK::Workout::Library* lib = model->getWorkoutLibrary();
    const int16_t armed = model->getArmedWorkout();
    return lib != nullptr && armed >= 0 && static_cast<size_t>(armed) < lib->size();
}

bool TrackIntervalsCountdownPresenter::isRunWalk() const
{
    return model->startMode(model->isPendingIntervalsMode()) == RunAlerts::StartMode::RunWalk;
}

void TrackIntervalsCountdownPresenter::deactivate()
{
    // Cancelled or started: either way the countdown is over.
    model->setCountingDown(false);
}

void TrackIntervalsCountdownPresenter::startTrack()
{
    // The countdown has nothing to go back to: a start that can't be sent
    // shows the "not started" result, which leads back to the main screen.
    if (isWorkout()) {
        // The next-step card for the first step follows from the Track screen.
        if (model->trackStart(false)) {
            model->application().gotoTrackScreenNoTransition();
        } else {
            model->showStartFailed();
        }
        return;
    }
    if (isRunWalk()) {
        // Run/Walk opens with the RUN pop-up (the model pre-filled it).
        if (model->trackStart(false)) {
            model->application().gotoTrackIntervalsAlertScreenNoTransition();
        } else {
            model->showStartFailed();
        }
        return;
    }
    if (!model->trackStart(true)) {
        model->showStartFailed();
        return;
    }

    if (model->getSettings().intervals.warmUp) {
        model->application().gotoTrackScreenNoTransition();
    } else {
        model->application().gotoTrackIntervalsAlertScreenNoTransition();
    }
}