#include <gui/tracksaved_screen/TrackSavedView.hpp>
#include <gui/tracksaved_screen/TrackSavedPresenter.hpp>

TrackSavedPresenter::TrackSavedPresenter(TrackSavedView& v)
    : view(v)
{

}

void TrackSavedPresenter::activate()
{
    // Take both: a notice left pending would replace the next save.
    const bool startFailed      = model->takeStartFailed();
    const bool settingsNotSaved = model->takeSettingsNotSaved();
    if (startFailed) {
        model->resetIdleTimer();
        view.showStartFailed();
        return;
    }
    if (settingsNotSaved) {
        model->resetIdleTimer();
        view.showSettingsNotSaved();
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
