#ifndef MAINVIEW_HPP
#define MAINVIEW_HPP

#include <gui_generated/main_screen/MainViewBase.hpp>
#include <gui/main_screen/MainPresenter.hpp>
#include <SDK/GUI/SensorStatusRow.hpp>
#include <SDK/GUI/ActivityReminder.hpp>

class MainView : public MainViewBase
{
public:
    MainView();
    void showReminder(uint8_t seconds) { mReminder.show(seconds); }
    virtual ~MainView() {}
    virtual void setupScreen();
    virtual void tearDownScreen();

    void setGpsFix(bool state);

    // External-HR link status -> the heart icon in the sensor-status row.
    void setAccessoryStatus(uint8_t state, const char* name);

    void setPositionId(uint16_t id);
    uint16_t getPositionId();

    /// Start's hint: the armed workout's name (nullptr when none is armed),
    /// else "Run/Walk" when @p runWalk (a plain Start runs it), else none.
    void setArmedWorkout(const char* name, bool runWalk = false);

    virtual void handleTickEvent() override;

protected:
    SDK::GUI::ActivityReminder mReminder;
    using Menu = App::MenuNav::Root;

    bool mGpsFix = false;
    SDK::GUI::SensorStatusRow mSensorRow;

    bool mArmed = false;
    bool mRunWalk = false;  ///< Start runs Run/Walk (on, and no workout armed)
    touchgfx::Unicode::UnicodeChar mArmedName[32] {};

    MenuItemConfig mItems[Menu::ID_COUNT] {};
    MenuItemConfig mCenterItems[Menu::ID_COUNT] {};

    touchgfx::Callback<MainView, MainMenuItem&,       int16_t> mUpdateItemCb;
    touchgfx::Callback<MainView, MainMenuCenterItem&, int16_t> mUpdateCenterItemCb;
    touchgfx::Callback<MainView, int16_t>                      mpAnimationMiddleCb;

    void setupItems();
    void updateItem(MainMenuItem& item, int16_t index);
    void updateCenterItem(MainMenuCenterItem& item, int16_t index);
    void onAnimationMiddle(int16_t index);

    virtual void handleKeyEvent(uint8_t key) override;
    void onConfirm();
    void updateBackground(int16_t index);
};

#endif // MAINVIEW_HPP
