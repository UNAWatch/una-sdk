/**
 ******************************************************************************
 * @file    MainScreen.hpp
 * @brief   ABC's screen: three faces (altimeter, barometer, compass) that
 *          L1 and L2 step through, laid out like the activity apps' faces.
 ******************************************************************************
 */

#ifndef MAIN_SCREEN_HPP
#define MAIN_SCREEN_HPP

#include <cstdint>
#include <memory>

#include "lvgl.h"

#include "SDK/GUI/LVGL/Buttons.hpp"
#include "SDK/GUI/LVGL/ScrollIndicator.hpp"
#include "SDK/GUI/LVGL/Title.hpp"

#include "Commands.hpp"
#include "gui/model/Model.hpp"
#include "gui/model/ModelListener.hpp"

class MainScreen : public ModelListener
{
public:
    enum Face : uint8_t { ALTITUDE = 0, BAROMETER, COMPASS, FACE_COUNT };

    explicit MainScreen(Model& model);
    ~MainScreen();

    MainScreen(const MainScreen&)            = delete;
    MainScreen& operator=(const MainScreen&) = delete;

    /// The LVGL screen object, to pass to lv_screen_load().
    lv_obj_t* root() const { return mRoot; }

    // ModelListener
    void onState(const CustomMessage::AbcState& state) override;

private:
    static constexpr int kCardinals = 4;
    static constexpr int kTicks     = 24;

    void buildAltitude();
    void buildBarometer();
    void buildCompass();

    void onKey(uint8_t code);
    static void keyEventCb(lv_event_t* e);
    static void noticeEndCb(lv_timer_t* t);

    void showFace(uint8_t face, int direction);
    void show(const CustomMessage::AbcState& state);
    void showAltitude(const CustomMessage::AbcState& s);
    void showBarometer(const CustomMessage::AbcState& s);
    void showCompass(const CustomMessage::AbcState& s);
    void setRoseVisible(bool visible);
    /// Turn the rose so that @p headingDeg sits under the mark at 12 o'clock.
    void placeRose(float headingDeg);

    Model&    mModel;
    lv_obj_t* mRoot = nullptr;
    lv_obj_t* mFace[FACE_COUNT] {};
    uint8_t   mCurrent = ALTITUDE;

    // Altitude
    lv_obj_t* mAltValue   = nullptr;
    lv_obj_t* mAltUnit    = nullptr;
    lv_obj_t* mAscent     = nullptr;
    lv_obj_t* mDescent    = nullptr;
    lv_obj_t* mVertSpeed  = nullptr;
    lv_obj_t* mAltNote    = nullptr;

    // Barometer
    lv_obj_t* mBaroValue  = nullptr;
    lv_obj_t* mBaroUnit   = nullptr;
    lv_obj_t* mBaroChange = nullptr;

    // Compass
    lv_obj_t* mDegrees    = nullptr;
    lv_obj_t* mPoint      = nullptr;
    lv_obj_t* mCompassMsg = nullptr;
    lv_obj_t* mLubber     = nullptr;
    lv_obj_t* mCalibrate  = nullptr;   ///< how to calibrate, in place of the rose
    lv_obj_t* mCardinal[kCardinals] {};
    lv_obj_t* mTick[kTicks] {};

    /// Runs while "Reset" is shown in place of the altitude note.
    lv_timer_t* mNotice = nullptr;

    std::unique_ptr<SDK::LVGL::Title>           mTitle;
    std::unique_ptr<SDK::LVGL::ScrollIndicator> mScroll;
    std::unique_ptr<SDK::LVGL::Buttons>         mButtons;
};

#endif // MAIN_SCREEN_HPP
