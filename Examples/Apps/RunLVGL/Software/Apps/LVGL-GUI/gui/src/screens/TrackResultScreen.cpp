/**
 ******************************************************************************
 * @file    TrackResultScreen.cpp
 * @brief   What became of a track: saved, discarded or not started. Also
 *          says when the settings could not be saved.
 ******************************************************************************
 */

#include "gui/screens/TrackResultScreen.hpp"
#include "gui/screens/ScreenManager.hpp"
#include "gui/theme/Theme.hpp"
#include "gui/Assets.hpp"
#include "gui/Strings.hpp"

namespace
{
constexpr uint32_t kDismissMs = 2000;
// The service answers a save at once. Without an answer by then, the save is
// treated as failed: the recovery marker, if any, finishes it later.
constexpr uint32_t kReplyTimeoutMs = 10000;
} // namespace

TrackResultScreen::TrackResultScreen(Model& model, Result result)
    : Screen(model)
    , mResult(result)
{
}

TrackResultScreen::~TrackResultScreen()
{
    if (mDismiss) {
        lv_timer_delete(mDismiss);
    }
    if (mReplyTimeout) {
        lv_timer_delete(mReplyTimeout);
    }
}

void TrackResultScreen::build()
{
    mHeading = Theme::label(mRoot, Theme::Font::SemiBold30, "", 41, 47, 159);
    mIcon    = Theme::imageTinted(mRoot, &img_circletick_50x50, 95, 95, SDK::GUI::Color::YELLOW_DARK);
    mText    = Theme::label(mRoot, Theme::Font::Medium18, "", 48, 156, 144);
    mTitle   = std::make_unique<Widgets::Title>(mRoot, Strings::kAppNameUc);

    switch (mResult) {
        case Result::Saved:
            // Until the service says how the save went.
            lv_label_set_text(mHeading, "Saving\xE2\x80\xA6");
            lv_obj_add_flag(mIcon, LV_OBJ_FLAG_HIDDEN);
            break;
        case Result::Discarded:
            show("Discarded", false, "Activity has\nbeen deleted");
            break;
        case Result::StartFailed:
            show("Failed", false, "Couldn't start.\nTry again.");
            break;
        case Result::SettingsNotSaved:
            show("Not saved", false, "Kept until the\napp closes");
            break;
    }
}

void TrackResultScreen::show(const char* title, bool tick, const char* text)
{
    lv_label_set_text(mHeading, title);
    lv_image_set_src(mIcon, tick ? &img_circletick_50x50 : &img_circlecross_50x50);
    lv_obj_remove_flag(mIcon, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(mText, text);
}

void TrackResultScreen::onShow()
{
    switch (mResult) {
        case Result::Saved:
            mModel.saveTrack();
            mReplyTimeout = lv_timer_create(&TrackResultScreen::replyTimeoutCb, kReplyTimeoutMs, this);
            lv_timer_set_repeat_count(mReplyTimeout, 1);
            return;   // dismissed once the service answers
        case Result::Discarded:
            mModel.resetIdleTimer();
            mModel.discardTrack();
            break;
        case Result::StartFailed:
        case Result::SettingsNotSaved:
            mModel.resetIdleTimer();
            break;
    }
    startDismiss();
}

void TrackResultScreen::onTrackSaveResult(CustomMessage::TrackSaveResult::Result result)
{
    // A reply after the timeout still counts: it corrects the timeout's
    // "Not saved" while that is on screen.
    if (mResult != Result::Saved || mAnswered) {
        return;   // not waiting for one, or already answered
    }
    mAnswered = true;
    if (mReplyTimeout) {
        lv_timer_delete(mReplyTimeout);
        mReplyTimeout = nullptr;
    }
    using R = CustomMessage::TrackSaveResult::Result;
    switch (result) {
        case R::Saved:  show("Saved", true, "Activity has\nbeen saved"); break;
        case R::Failed: show("Not saved", false, "Saved on the\nnext app start"); break;
        case R::Empty:
            show("Not saved", false, "Nothing was\nrecorded");
            mNothingSaved = true;
            break;
    }
    startDismiss();
}

void TrackResultScreen::startDismiss()
{
    if (mDismiss) {
        lv_timer_delete(mDismiss);   // restart: a late reply shows for the full time
    }
    mDismiss = lv_timer_create(&TrackResultScreen::dismissCb, kDismissMs, this);
    lv_timer_set_repeat_count(mDismiss, 1);
}

void TrackResultScreen::replyTimeoutCb(lv_timer_t* t)
{
    auto* self = static_cast<TrackResultScreen*>(lv_timer_get_user_data(t));
    self->mReplyTimeout = nullptr;   // a one-shot timer deletes itself after this call
    self->show("Not saved", false, "Saved on the\nnext app start");
    self->startDismiss();
}

void TrackResultScreen::dismissCb(lv_timer_t* t)
{
    auto* self = static_cast<TrackResultScreen*>(lv_timer_get_user_data(t));
    self->mDismiss = nullptr;   // a one-shot timer deletes itself after this call
    switch (self->mResult) {
        case Result::Saved:
            if (self->mNothingSaved) {
                // Nothing recorded: the summary would be the previous
                // activity's. The run's end turned GPS off, so close as a
                // discard does.
                self->mModel.exitApp();
            } else {
                ScreenManager::instance().goTo(ScreenId::TrackSummary);
            }
            break;
        case Result::Discarded:   self->mModel.exitApp(); break;
        case Result::StartFailed:
        case Result::SettingsNotSaved:
            ScreenManager::instance().goTo(ScreenId::Main);
            break;
    }
}
