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
