/**
 ******************************************************************************
 * @file    TrackIntervalsCompletedScreen.hpp
 * @brief   "Workout Completed" notice shown for five seconds when the
 *          programmed intervals finish; the session itself keeps running.
 *          Lap and Pause work on it as on the track faces.
 ******************************************************************************
 */

#ifndef TRACK_INTERVALS_COMPLETED_SCREEN_HPP
#define TRACK_INTERVALS_COMPLETED_SCREEN_HPP

#include "gui/screens/Screen.hpp"

class TrackIntervalsCompletedScreen : public Screen
{
public:
    explicit TrackIntervalsCompletedScreen(Model& model);
    ~TrackIntervalsCompletedScreen() override;

    void onShow() override;
    /// Lap or Pause closes it and acts (ScreenManager::popupKey()).
    void onKey(uint8_t code) override;

protected:
    void build() override;

private:
    static void dismissCb(lv_timer_t* t);

    lv_timer_t* mDismiss = nullptr;
};

#endif // TRACK_INTERVALS_COMPLETED_SCREEN_HPP
