#include <gui/common/FrontendApplication.hpp>

FrontendApplication::FrontendApplication(Model& m, FrontendHeap& heap)
    : FrontendApplicationBase(m, heap)
{

}

void FrontendApplication::gotoTrackScreenNoTransition()
{
    if (!gotoWaitingPopup()) {
        FrontendApplicationBase::gotoTrackScreenNoTransition();
    }
}

bool FrontendApplication::gotoWaitingPopup()
{
    // Each goes back to the Track screen when it is done, which opens the
    // next one waiting.
    if (model.hasStepCard()) {
        gotoTrackWorkoutStepScreenNoTransition();
        return true;
    }
    switch (model.waitingPopup()) {
    case Model::Popup::Lap:
        gotoTrackLapScreenNoTransition();
        return true;
    case Model::Popup::Phase:
        gotoTrackIntervalsAlertScreenNoTransition();
        return true;
    case Model::Popup::RunAlert:
        gotoTrackRunAlertScreenNoTransition();
        return true;
    case Model::Popup::Completed:
        gotoTrackIntervalsWorkoutCompletedScreenNoTransition();
        return true;
    default:
        return false;
    }
}

bool FrontendApplication::popupKey(uint8_t key)
{
    if (model.isLapFromPauseMenu()) {
        return false;
    }
    if (key == SDK::GUI::Button::R1) {
        gotoTrackActionScreenNoTransition();
        return true;
    }
    if (key == SDK::GUI::Button::R2) {
        const Track::Data& data = model.getTrackData();
        if (data.workoutMode || data.intervalsMode) {
            model.intervalsNextPhase();
            gotoTrackScreenNoTransition();
        } else {
            model.saveLap();
            gotoTrackLapScreenNoTransition();
        }
        return true;
    }
    return false;
}
