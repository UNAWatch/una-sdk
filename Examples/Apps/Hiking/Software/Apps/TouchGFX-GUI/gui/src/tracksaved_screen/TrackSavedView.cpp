#include <gui/tracksaved_screen/TrackSavedView.hpp>
#include <images/BitmapDatabase.hpp>

static constexpr uint16_t kDismissTicks = SDK::Utils::secToTicks(2, App::Config::kFrameRate);
// The service answers a save at once. Without an answer by then, the save is
// treated as failed: the recovery marker, if any, finishes it later.
static constexpr uint16_t kReplyTicks = SDK::Utils::secToTicks(10, App::Config::kFrameRate);

static const touchgfx::Unicode::UnicodeChar kNoText[] = { 0 };

TrackSavedView::TrackSavedView()
    : mDismissCb(this, &TrackSavedView::onDismiss)
    , mReplyCb(this, &TrackSavedView::onReplyTimeout)
{
}

void TrackSavedView::setupScreen()
{
    TrackSavedViewBase::setupScreen();

    if (const char* variant = application().getModel().variantTitle()) {
        title.set(variant);
    } else {
        title.set(T_TEXT_APP_NAME_UC);
    }

    mDismissTimer.setDuration(kDismissTicks);
    mDismissTimer.setCallback(mDismissCb);
    mReplyTimer.setDuration(kReplyTicks);
    mReplyTimer.setCallback(mReplyCb);
}

void TrackSavedView::tearDownScreen()
{
    mDismissTimer.stop();
    mReplyTimer.stop();
    TrackSavedViewBase::tearDownScreen();
}

void TrackSavedView::showSaving()
{
    mWaiting = true;
    headingText.setWildcard(touchgfx::TypedText(T_TEXT_SAVING).getText());
    subtitleText.setWildcard(kNoText);
    icon.setVisible(false);
    headingText.invalidate();
    subtitleText.invalidate();
    icon.invalidate();
    mReplyTimer.start();
}

void TrackSavedView::showSaveResult(CustomMessage::TrackSaveResult::Result result)
{
    // A result after the timeout still counts: it corrects the timeout's
    // "Not saved" while that is on screen.
    if (!mWaiting || mAnswered) {
        return;   // not waiting for one, or already answered
    }
    mAnswered = true;
    mReplyTimer.stop();

    using R = CustomMessage::TrackSaveResult::Result;
    switch (result) {
        case R::Saved:  show(T_TEXT_SAVED, true, T_TEXT_ACTIVITY_UPLOADED); break;
        case R::Failed: show(T_TEXT_NOT_SAVED, false, T_TEXT_SAVED_NEXT_START); break;
        case R::Empty:
            show(T_TEXT_NOT_SAVED, false, T_TEXT_NOTHING_RECORDED);
            mNothingSaved = true;
            break;
    }
    mDismissTimer.start();   // restarts: a late result shows for the full time
}

void TrackSavedView::showStartFailed()
{
    mBackToMain = true;
    show(T_TEXT_START_FAILED, false, T_TEXT_COULDNT_START);
    mDismissTimer.start();
}

void TrackSavedView::showSettingsNotSaved()
{
    mBackToMain = true;
    show(T_TEXT_NOT_SAVED, false, T_TEXT_KEPT_UNTIL_CLOSE);
    mDismissTimer.start();
}

void TrackSavedView::show(TypedTextId heading, bool tick, TypedTextId subtitle)
{
    headingText.setWildcard(touchgfx::TypedText(heading).getText());
    subtitleText.setWildcard(touchgfx::TypedText(subtitle).getText());
    icon.setBitmap(touchgfx::Bitmap(tick ? BITMAP_CIRCLETICK_50X50_ID : BITMAP_CIRCLECROSS_50X50_ID));
    icon.setVisible(true);
    headingText.invalidate();
    subtitleText.invalidate();
    icon.invalidate();
}

void TrackSavedView::onReplyTimeout()
{
    show(T_TEXT_NOT_SAVED, false, T_TEXT_SAVED_NEXT_START);
    mDismissTimer.start();
}

void TrackSavedView::onDismiss()
{
    if (mNothingSaved) {
        // Nothing recorded: the summary would be the previous activity's.
        // The run's end turned GPS off, so close as a discard does.
        presenter->exitApp();
    } else if (mBackToMain) {
        application().gotoMainScreenNoTransition();
    } else {
        application().gotoTrackSummaryScreenNoTransition();
    }
}
