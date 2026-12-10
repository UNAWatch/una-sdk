/**
 ******************************************************************************
 * @file    TrackResultScreen.hpp
 * @brief   What became of a track: saved, discarded or not started. Also
 *          says when the settings could not be saved.
 *
 * Port of the Run app's TrackSavedView and TrackDiscardedView, which differ
 * only in text, icon, the service command they issue and where they go next.
 * A save shows "Saving…" until the service says how it went.
 ******************************************************************************
 */

#ifndef TRACK_RESULT_SCREEN_HPP
#define TRACK_RESULT_SCREEN_HPP

#include <memory>

#include "gui/screens/Screen.hpp"
#include "gui/widgets/Widgets.hpp"

class TrackResultScreen : public Screen
{
public:
    enum class Result : uint8_t { Saved, Discarded, StartFailed, SettingsNotSaved };

    TrackResultScreen(Model& model, Result result);
    ~TrackResultScreen() override;

    void onShow() override;
    void onTrackSaveResult(CustomMessage::TrackSaveResult::Result result) override;

protected:
    void build() override;

private:
    static void dismissCb(lv_timer_t* t);
    static void replyTimeoutCb(lv_timer_t* t);
    void show(const char* title, bool tick, const char* text);
    void startDismiss();

    Result      mResult;
    lv_timer_t* mDismiss = nullptr;
    lv_timer_t* mReplyTimeout = nullptr;
    bool        mAnswered     = false;  ///< The service's save result arrived
    bool        mNothingSaved = false;  ///< ... and it was Empty: no summary to show
    lv_obj_t*   mHeading = nullptr;
    lv_obj_t*   mIcon    = nullptr;
    lv_obj_t*   mText    = nullptr;
    std::unique_ptr<Widgets::Title> mTitle;
};

#endif // TRACK_RESULT_SCREEN_HPP
