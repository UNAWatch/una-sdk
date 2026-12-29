#ifndef MODELLISTENER_HPP
#define MODELLISTENER_HPP

#include <gui/model/Model.hpp>
#include <gui/common/FrontendApplication.hpp>

class ModelListener
{
public:
    ModelListener() : model(0) {}
    
    virtual ~ModelListener() {}

    void bind(Model* m)
    {
        model = m;
    }


    using IdleScreen = SDK::GUI::ActivityIdle::Screen;
    virtual IdleScreen idleScreen() { return IdleScreen::Other; }
    virtual void showReminder(uint8_t) {}
    virtual void onIdleTimeout() {}
    virtual void onGpsFix(bool acquired) {}
    virtual void onBatteryLevel(uint8_t level) {}
    virtual void onDate(uint16_t year, uint8_t month, uint8_t day, uint8_t wday) {}
    virtual void onTime(uint8_t hour, uint8_t minute, uint8_t sec) {}
    virtual void onSettings(const Settings& settings) {}
    virtual void onTrackState(const Track::State& state) {}
    virtual void onTrackData(const Track::Data& data) {}
    virtual void onLapChanged(uint8_t lapEnd) {}
    virtual void onIntervalsPhaseAlert() {}
    /// A pace or heart-rate alert played (Model::getRunAlert()).
    virtual void onRunAlert() {}
    virtual void onIntervalsWorkoutCompleted() {}
    virtual void onActivitySummary(const ActivitySummary& summary) {}
    virtual void onTrackSaveResult(CustomMessage::TrackSaveResult::Result result) {}
    virtual void onAccessoryStatus(uint8_t state, const char* name) {}  // WP-S4
    virtual void onWorkoutList() {}
    virtual void onWorkoutDetails() {}
    virtual void onWorkoutData(const Model::WorkoutFace& face) {}
    virtual void onWorkoutStep(bool next) {}


protected:
    Model* model;

    
};

#endif // MODELLISTENER_HPP
