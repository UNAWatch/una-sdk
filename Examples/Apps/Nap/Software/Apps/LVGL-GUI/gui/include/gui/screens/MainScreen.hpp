/**
 ******************************************************************************
 * @file    MainScreen.hpp
 * @brief   Nap's one screen, in four states: choose, napping, ringing, done.
 ******************************************************************************
 */

#ifndef MAIN_SCREEN_HPP
#define MAIN_SCREEN_HPP

#include <cstdint>
#include <memory>

#include "lvgl.h"

#include "SDK/GUI/LVGL/Buttons.hpp"
#include "SDK/GUI/LVGL/Title.hpp"

#include "Commands.hpp"
#include "gui/model/Model.hpp"
#include "gui/model/ModelListener.hpp"

class MainScreen : public ModelListener
{
public:
    explicit MainScreen(Model& model);
    ~MainScreen();

    MainScreen(const MainScreen&)            = delete;
    MainScreen& operator=(const MainScreen&) = delete;

    /// The LVGL screen object, to pass to lv_screen_load().
    lv_obj_t* root() const { return mRoot; }

    // ModelListener
    void onNapState(const CustomMessage::NapState& state) override;

private:
    void onKey(uint8_t code);
    static void keyEventCb(lv_event_t* e);
    static void tickCb(lv_timer_t* t);
    static void splashEndCb(lv_timer_t* t);
    void showStarted(const CustomMessage::NapState& state);

    void show(const CustomMessage::NapState& state);
    void showChoose();
    void showNapping(const CustomMessage::NapState& state);
    void showRinging();
    void showDone(const CustomMessage::NapState& state);
    /// Redraw the countdown from the clock; called every quarter second.
    void updateCountdown();

    Model&    mModel;
    lv_obj_t* mRoot   = nullptr;
    lv_obj_t* mBig      = nullptr;   ///< SemiBold 60: length, countdown
    lv_obj_t* mBigUnit  = nullptr;   ///< "min" beside it
    lv_obj_t* mAbove    = nullptr;   ///< picker: the shorter length
    lv_obj_t* mBelow    = nullptr;   ///< picker: the longer length
    lv_obj_t* mWord     = nullptr;   ///< SemiBold 30: "Wake up"
    lv_obj_t* mLabel    = nullptr;   ///< italic line above the value
    lv_obj_t* mNote     = nullptr;   ///< italic line below the value
    lv_obj_t* mSub      = nullptr;   ///< regular line at the bottom
    lv_obj_t* mHintL1   = nullptr;   ///< action beside L1
    lv_obj_t* mHintR1   = nullptr;   ///< action beside R1
    lv_obj_t* mSummary  = nullptr;   ///< done: rules and the two columns
    lv_obj_t* mZzz      = nullptr;   ///< napping: Z, Zz, Zzz in turn
    lv_obj_t* mSnoozes  = nullptr;
    lv_obj_t* mAsleep   = nullptr;

    /// Length offered in the choose state, an index into kPresetsMin.
    uint8_t mPreset;
    /// The picker is up; the service's preset is taken only on the way in.
    bool mPickerOpen = false;
    /// The user moved the picker, so a late Idle state must not undo it.
    bool mPresetTouched = false;

    lv_timer_t* mTick = nullptr;

    /// Runs while "Nap started" is up, before the countdown.
    lv_timer_t* mSplash = nullptr;
    /// Set by R1 on the picker: the next Napping state gets "Nap started" first.
    bool mStartRequested = false;
    /// This screen started the nap and saw the hold taken. Reopening the app
    /// does not show "Alerts muted": the user may have turned sleep mode off
    /// by hand since, which ends the hold without the app hearing of it.
    bool mQuietSeenHere = false;

    void hideAll();
    void setBig(const char* value, const char* unit);

    std::unique_ptr<SDK::LVGL::Title>     mTitle;
    std::unique_ptr<SDK::LVGL::Buttons>   mButtons;
};

#endif // MAIN_SCREEN_HPP
