#ifndef TRACKSAVEDVIEW_HPP
#define TRACKSAVEDVIEW_HPP

#include <gui_generated/tracksaved_screen/TrackSavedViewBase.hpp>
#include <gui/tracksaved_screen/TrackSavedPresenter.hpp>
#include <touchgfx/Callback.hpp>
#include <SDK/GUI/CountdownTimer.hpp>

/// What became of a track: "Saving…" until the service says how the save
/// went, or a track that did not start. Also says when the settings could
/// not be saved.
class TrackSavedView : public TrackSavedViewBase
{
public:
    TrackSavedView();
    virtual ~TrackSavedView() {}
    virtual void setupScreen();
    virtual void tearDownScreen();

    /// The save is under way: wait for its result.
    void showSaving();
    void showSaveResult(CustomMessage::TrackSaveResult::Result result);
    /// The track did not start; leads back to the main screen.
    void showStartFailed();
    /// The settings could not be saved; leads to the main screen.
    void showSettingsNotSaved();

private:
    void show(TypedTextId heading, bool tick, TypedTextId subtitle);
    void onDismiss();
    void onReplyTimeout();

    SDK::GUI::CountdownTimer            mDismissTimer;
    SDK::GUI::CountdownTimer            mReplyTimer;
    touchgfx::Callback<TrackSavedView>  mDismissCb;
    touchgfx::Callback<TrackSavedView>  mReplyCb;
    bool                                mWaiting      = false;  ///< A save was sent
    bool                                mAnswered     = false;  ///< The service's result arrived
    bool                                mNothingSaved = false;  ///< ... and it was Empty
    bool                                mBackToMain   = false;  ///< Dismiss to Main, not the summary
};

#endif // TRACKSAVEDVIEW_HPP
