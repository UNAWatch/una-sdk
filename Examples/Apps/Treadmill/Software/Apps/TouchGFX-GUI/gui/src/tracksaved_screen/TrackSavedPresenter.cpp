#include <gui/tracksaved_screen/TrackSavedView.hpp>
#include <gui/tracksaved_screen/TrackSavedPresenter.hpp>

TrackSavedPresenter::TrackSavedPresenter(TrackSavedView& v)
    : view(v)
{

}

void TrackSavedPresenter::activate()
{
    if (model->takeStartFailed()) {
        model->resetIdleTimer();
        view.showStartFailed();
        return;
    }
    // Stop and finish the track with the distance chosen on the calibrate
    // screen, then wait for the service to say how the save went.
    model->saveTrack();
    view.showSaving();
}

void TrackSavedPresenter::deactivate()
{

}

void TrackSavedPresenter::onTrackSaveResult(CustomMessage::TrackSaveResult::Result result)
{
    view.showSaveResult(result);
}
