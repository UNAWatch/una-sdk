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

    view.setIntervals(model->getSettings().intervals, model->isUnitsImperial());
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