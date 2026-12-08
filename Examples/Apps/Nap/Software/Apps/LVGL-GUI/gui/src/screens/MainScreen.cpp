/**
 ******************************************************************************
 * @file    MainScreen.cpp
 * @brief   Nap's one screen, in four states: choose, napping, ringing, done.
 *
 * Laid out like the watch's Timer: the title over a grey rule, a picker with
 * the chosen length large and its neighbours small, a large countdown, and
 * the button arcs in the activity apps' colours (amber starts, red ends).
 *
 * Choose:  L1 / L2 pick a shorter / longer nap, R1 starts, R2 leaves.
 * Started: "Nap started" for two seconds, then the countdown.
 * Napping: the countdown, a slow Zzz, and whether alerts are muted. R1 ends the nap early,
 *          R2 leaves the app with the nap still running.
 * Ringing: R1 stops the alarm, L1 snoozes it.
 * Done:    how long the nap lasted. R1 starts over, R2 leaves.
 ******************************************************************************
 */

#include "gui/screens/MainScreen.hpp"

#include <cstdio>
#include <initializer_list>

#include "SDK/GUI/Button.hpp"
#include "SDK/GUI/Color.hpp"
#include "SDK/GUI/LVGL/Draw.hpp"

#include "NapSleepEstimator.hpp"
#include "gui/Assets.hpp"

namespace Draw  = SDK::LVGL::Draw;
namespace Color = SDK::GUI::Color;
using Buttons   = SDK::LVGL::Buttons;
using State     = NapSession::State;

namespace
{
constexpr uint32_t kTickMs   = 250;
constexpr uint32_t kSplashMs = 2000;

constexpr int32_t kAboveY = 42;    ///< SemiBold 30 box
constexpr int32_t kBigY   = 82;    ///< SemiBold 60 box; digits land at ~86-130
constexpr int32_t kBelowY = 146;
constexpr int32_t kNoteY  = 196;   ///< choose: under the picker
constexpr int32_t kZzzY     = 136; ///< napping: under the countdown
constexpr int32_t kNoteNapY = 180; ///< napping: whether alerts are muted
constexpr int32_t kSubY   = 176;
} // namespace

MainScreen::MainScreen(Model& model)
    : mModel(model)
    , mPreset(model.nap().presetIndex)
{
    mRoot = lv_obj_create(nullptr);
    Draw::applyScreen(mRoot);
    lv_obj_add_event_cb(mRoot, &MainScreen::keyEventCb, LV_EVENT_KEY, this);

    mTitle = std::make_unique<SDK::LVGL::Title>(mRoot, &poppins_italic_18, "NAP");

    mLabel   = Draw::label(mRoot, &poppins_italic_18, "", 40, 54, 160);
    mAbove   = Draw::label(mRoot, &poppins_semibold_30, "", 40, kAboveY, 160, LV_TEXT_ALIGN_CENTER, Color::GRAY);
    mBig     = Draw::label(mRoot, &poppins_semibold_60, "", 0, kBigY, 10, LV_TEXT_ALIGN_LEFT);
    mBigUnit = Draw::label(mRoot, &poppins_regular_18, "", 0, kBigY, 10, LV_TEXT_ALIGN_LEFT);
    mWord    = Draw::label(mRoot, &poppins_semibold_30, "", 20, 92, 200);
    mBelow   = Draw::label(mRoot, &poppins_semibold_30, "", 40, kBelowY, 160, LV_TEXT_ALIGN_CENTER, Color::GRAY);
    mNote    = Draw::label(mRoot, &poppins_italic_18, "", 40, kNoteY, 160);
    mSub     = Draw::label(mRoot, &poppins_regular_18, "", 50, kSubY, 140, LV_TEXT_ALIGN_CENTER, Color::GRAY);
    mZzz     = Draw::label(mRoot, &poppins_semibold_30, "", 60, kZzzY, 120, LV_TEXT_ALIGN_CENTER, Color::TEAL);

    // Actions named beside their buttons, as Timer names Reset.
    mHintL1 = Draw::label(mRoot, &poppins_regular_18, "", 34, 56, 90, LV_TEXT_ALIGN_LEFT);
    mHintR1 = Draw::label(mRoot, &poppins_regular_18, "", 110, 56, 90, LV_TEXT_ALIGN_RIGHT);

    // Done: two columns between teal rules, like an activity's lap face.
    mSummary = Draw::container(mRoot, 0, 0, 240, 240);
    Draw::hline(mSummary, 35, 140, 170);
    Draw::label(mSummary, &poppins_italic_18, "Snoozes", 30, 144, 88);
    Draw::label(mSummary, &poppins_italic_18, "Asleep", 122, 144, 88);
    mSnoozes = Draw::label(mSummary, &poppins_semibold_30, "", 30, 165, 88);
    mAsleep  = Draw::label(mSummary, &poppins_semibold_30, "", 122, 165, 88);
    Draw::vline(mSummary, 119, 148, 54);
    Draw::hline(mSummary, 35, 204, 170);

    mButtons = std::make_unique<Buttons>(mRoot);

    mTick = lv_timer_create(&MainScreen::tickCb, kTickMs, this);

    mModel.bind(this);
    show(mModel.nap());
}

MainScreen::~MainScreen()
{
    if (mTick) {
        lv_timer_delete(mTick);
    }
    if (mSplash) {
        lv_timer_delete(mSplash);
    }
    mModel.bind(nullptr);
    lv_obj_delete(mRoot);
}

void MainScreen::keyEventCb(lv_event_t* e)
{
    auto* self = static_cast<MainScreen*>(lv_event_get_user_data(e));
    self->onKey(static_cast<uint8_t>(lv_event_get_key(e)));
}

void MainScreen::tickCb(lv_timer_t* t)
{
    auto* self = static_cast<MainScreen*>(lv_timer_get_user_data(t));
    self->updateCountdown();
}

void MainScreen::onKey(uint8_t code)
{
    namespace Btn = SDK::GUI::Button;
    using CustomMessage::NapAction;

    switch (mModel.nap().state) {
        case State::Idle:
            switch (code) {
                case Btn::L1:
                    if (mPreset > 0) {
                        mPreset = NapSession::stepPreset(mPreset, -1);
                        mPresetTouched = true;
                        showChoose();
                    }
                    break;
                case Btn::L2:
                    if (mPreset + 1 < NapSession::kPresetCount) {
                        mPreset = NapSession::stepPreset(mPreset, +1);
                        mPresetTouched = true;
                        showChoose();
                    }
                    break;
                case Btn::R1:
                    mStartRequested = true;
                    mModel.startNap(mPreset);
                    break;
                case Btn::R2: mModel.exitApp(); break;
                default: break;
            }
            break;

        case State::Napping:
            switch (code) {
                case Btn::R1: mModel.control(NapAction::Stop); break;
                case Btn::R2: mModel.exitApp(); break;     // the nap carries on
                default: break;
            }
            break;

        case State::Ringing:
            switch (code) {
                case Btn::L1: mModel.control(NapAction::Snooze); break;
                case Btn::R1:
                case Btn::R2: mModel.control(NapAction::Stop); break;
                default: break;
            }
            break;

        case State::Done:
            switch (code) {
                case Btn::R1: mModel.control(NapAction::Clear); break;
                case Btn::R2: mModel.exitApp(); break;
                default: break;
            }
            break;
    }
}

void MainScreen::onNapState(const CustomMessage::NapState& state)
{
    show(state);
}

void MainScreen::show(const CustomMessage::NapState& state)
{
    if (state.state != State::Idle) {
        mPickerOpen    = false;
        mPresetTouched = false;
    }

    switch (state.state) {
        case State::Idle:
            // Take the service's length when the picker comes up, not on every
            // Idle state: one that arrives late must not undo the user's pick.
            if (!mPickerOpen || !mPresetTouched) {
                mPreset = state.presetIndex;
            }
            mPickerOpen = true;
            showChoose();
            break;
        case State::Napping:
            if (mStartRequested) {
                mStartRequested = false;
                showStarted(state);
            } else if (!mSplash) {
                showNapping(state);
            }
            break;
        case State::Ringing: showRinging(); break;
        case State::Done:    showDone(state); break;
    }
}

void MainScreen::hideAll()
{
    if (mSplash) {
        lv_timer_delete(mSplash);
        mSplash = nullptr;
    }
    for (lv_obj_t* o : { mLabel, mAbove, mBig, mBigUnit, mWord, mBelow, mNote, mSub,
                         mZzz, mHintL1, mHintR1, mSummary }) {
        Draw::setHidden(o, true);
    }
}

void MainScreen::setBig(const char* value, const char* unit)
{
    lv_label_set_text(mBig, value);
    lv_label_set_text(mBigUnit, unit);

    lv_point_t v;
    lv_point_t u;
    lv_text_get_size(&v, value, &poppins_semibold_60, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_text_get_size(&u, unit, &poppins_regular_18, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    constexpr int32_t kGap = 6;
    const int32_t total = v.x + (unit[0] ? kGap + u.x : 0);
    const int32_t x = 120 - total / 2;

    lv_obj_set_width(mBig, v.x + 2);
    lv_obj_set_pos(mBig, x, kBigY);
    lv_obj_set_width(mBigUnit, u.x + 2);
    // Put the unit on the value's baseline.
    const int32_t baseV = poppins_semibold_60.line_height - poppins_semibold_60.base_line;
    const int32_t baseU = poppins_regular_18.line_height - poppins_regular_18.base_line;
    lv_obj_set_pos(mBigUnit, x + v.x + kGap, kBigY + baseV - baseU);

    Draw::setHidden(mBig, false);
    Draw::setHidden(mBigUnit, unit[0] == '\0');
}

void MainScreen::showChoose()
{
    hideAll();
    char text[8];

    std::snprintf(text, sizeof(text), "%u", static_cast<unsigned>(NapSession::kPresetsMin[mPreset]));
    setBig(text, "min");

    // The neighbours, as Timer's picker shows the lengths either side.
    if (mPreset > 0) {
        std::snprintf(text, sizeof(text), "%u", static_cast<unsigned>(NapSession::kPresetsMin[mPreset - 1]));
        lv_label_set_text(mAbove, text);
        Draw::setHidden(mAbove, false);
    }
    if (mPreset + 1 < NapSession::kPresetCount) {
        std::snprintf(text, sizeof(text), "%u", static_cast<unsigned>(NapSession::kPresetsMin[mPreset + 1]));
        lv_label_set_text(mBelow, text);
        Draw::setHidden(mBelow, false);
    }

    lv_obj_set_y(mNote, kNoteY);
    lv_label_set_text(mNote, "Mutes alerts");
    lv_obj_set_style_text_color(mNote, Draw::rgb(Color::TEAL), LV_PART_MAIN);
    Draw::setHidden(mNote, false);

    mButtons->set(mPreset > 0 ? Buttons::WHITE : Buttons::NONE,
                  mPreset + 1 < NapSession::kPresetCount ? Buttons::WHITE : Buttons::NONE,
                  Buttons::AMBER,       // start
                  Buttons::WHITE);      // back
}

void MainScreen::showNapping(const CustomMessage::NapState& state)
{
    hideAll();

    lv_label_set_text(mHintR1, "End");
    lv_obj_set_y(mNote, kNoteNapY);
    Draw::setHidden(mHintR1, false);

    switch (state.quiet) {
        case CustomMessage::Quiet::On:
            lv_label_set_text(mNote, "Alerts muted");
            lv_obj_set_style_text_color(mNote, Draw::rgb(Color::TEAL), LV_PART_MAIN);
            Draw::setHidden(mNote, false);
            break;
        case CustomMessage::Quiet::Unsupported:
            lv_label_set_text(mNote, "Alerts stay on");
            lv_obj_set_style_text_color(mNote, Draw::rgb(Color::YELLOW_DARK), LV_PART_MAIN);
            Draw::setHidden(mNote, false);
            break;
        default:
            break;
    }

    Draw::setHidden(mZzz, false);

    mButtons->set(Buttons::NONE, Buttons::NONE,
                  Buttons::RED,         // end early
                  Buttons::WHITE);      // back, the nap carries on
    updateCountdown();
}

void MainScreen::showStarted(const CustomMessage::NapState& state)
{
    hideAll();

    lv_label_set_text(mWord, "Nap started");
    Draw::setHidden(mWord, false);

    char text[24];
    std::snprintf(text, sizeof(text), "%u min", static_cast<unsigned>(state.plannedMin));
    lv_label_set_text(mSub, text);
    lv_obj_set_y(mSub, 136);
    Draw::setHidden(mSub, false);

    switch (state.quiet) {
        case CustomMessage::Quiet::On:
            lv_label_set_text(mNote, "Alerts muted");
            lv_obj_set_style_text_color(mNote, Draw::rgb(Color::TEAL), LV_PART_MAIN);
            break;
        case CustomMessage::Quiet::Unsupported:
            lv_label_set_text(mNote, "Alerts stay on");
            lv_obj_set_style_text_color(mNote, Draw::rgb(Color::YELLOW_DARK), LV_PART_MAIN);
            break;
        default:
            lv_label_set_text(mNote, "");
            break;
    }
    lv_obj_set_y(mNote, kNoteNapY);
    Draw::setHidden(mNote, false);

    mButtons->set(Buttons::NONE, Buttons::NONE, Buttons::NONE, Buttons::NONE);
    mSplash = lv_timer_create(&MainScreen::splashEndCb, kSplashMs, this);
}

void MainScreen::splashEndCb(lv_timer_t* t)
{
    auto* self = static_cast<MainScreen*>(lv_timer_get_user_data(t));
    lv_timer_delete(self->mSplash);
    self->mSplash = nullptr;
    self->show(self->mModel.nap());
}

void MainScreen::showRinging()
{
    hideAll();

    lv_label_set_text(mWord, "Wake up");
    Draw::setHidden(mWord, false);

    char text[16];
    std::snprintf(text, sizeof(text), "Snooze %u", static_cast<unsigned>(NapSession::kSnoozeMin));
    lv_label_set_text(mHintL1, text);
    lv_label_set_text(mHintR1, "Stop");
    Draw::setHidden(mHintL1, false);
    Draw::setHidden(mHintR1, false);

    mButtons->set(Buttons::WHITE,       // snooze
                  Buttons::NONE,
                  Buttons::AMBER,       // stop
                  Buttons::NONE);
}

void MainScreen::showDone(const CustomMessage::NapState& state)
{
    hideAll();
    char text[16];

    lv_label_set_text(mLabel, "Nap length");
    Draw::setHidden(mLabel, false);
    std::snprintf(text, sizeof(text), "%u", static_cast<unsigned>(state.nappedMin));
    setBig(text, "min");

    std::snprintf(text, sizeof(text), "%u", static_cast<unsigned>(state.snoozes));
    lv_label_set_text(mSnoozes, text);
    // How the nap was slept appears here once the watch can tell; until then
    // only what is certain is shown.
    if (state.sleptMin != INapSleepEstimator::kUnknown) {
        std::snprintf(text, sizeof(text), "%d", static_cast<int>(state.sleptMin));
        lv_label_set_text(mAsleep, text);
    } else {
        lv_label_set_text(mAsleep, "--");
    }
    Draw::setHidden(mSummary, false);

    mButtons->set(Buttons::NONE, Buttons::NONE,
                  Buttons::AMBER,       // new nap
                  Buttons::WHITE);      // back
}

void MainScreen::updateCountdown()
{
    const CustomMessage::NapState& s = mModel.nap();
    if (s.state != State::Napping || mSplash) {
        return;
    }

    const uint32_t now  = mModel.nowMs();
    const int32_t  left = static_cast<int32_t>(s.endTick - now);
    const uint32_t remMs = (left > 0) ? static_cast<uint32_t>(left) : 0u;
    const uint32_t secs  = (remMs + 999u) / 1000u;

    char text[12];
    std::snprintf(text, sizeof(text), "%02u:%02u",
                  static_cast<unsigned>(secs / 60u) % 100u, static_cast<unsigned>(secs % 60u));
    setBig(text, "");

    // A slow Z, Zz, Zzz, one step a second, so the screen reads as asleep.
    static const char* const kZzz[] = { "Z", "Zz", "Zzz" };
    lv_label_set_text(mZzz, kZzz[(now / 1000u) % 3u]);
}
