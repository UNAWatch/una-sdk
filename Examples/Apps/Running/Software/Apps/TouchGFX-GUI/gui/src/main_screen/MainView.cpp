#include <gui/main_screen/MainView.hpp>
#include <images/BitmapDatabase.hpp>
#include <gui/common/WorkoutUi.hpp>


MainView::MainView() :
    mUpdateItemCb(this, &MainView::updateItem),
    mUpdateCenterItemCb(this, &MainView::updateCenterItem),
    mpAnimationMiddleCb(this, &MainView::onAnimationMiddle)
{
}

void MainView::setupScreen()
{
    MainViewBase::setupScreen();

    setupItems();
    menuLayout.setAnimationSteps(App::Config::kMenuAnimationSteps);
    menuLayout.setTitle(T_TEXT_APP_NAME_UC);
    menuLayout.setInfoMsg(TYPED_TEXT_INVALID);   // GPS status now shown by the icon row
    menuLayout.setUpdateItemCallback(mUpdateItemCb);
    menuLayout.setUpdateCenterItemCallback(mUpdateCenterItemCb);
    menuLayout.setAnimationMiddleCallback(mpAnimationMiddleCb);
    menuLayout.setNumberOfItems(Menu::ID_COUNT);
    menuLayout.invalidate();

    // Sensor-status row (GPS + external HR) below the title.
    add(mSensorRow);
    add(mReminder);
    mSensorRow.setPosition(0, 52, 240, 24);
    mSensorRow.setIcons(BITMAP_SENSORGPSDARK_ID, BITMAP_SENSORGPSLIGHT_ID,
                        BITMAP_SENSORHRDARK_ID, BITMAP_SENSORHRLIGHT_ID);
    mSensorRow.setGps(SDK::GUI::SensorStatusRow::gpsState(mGpsFix));

    updateBackground(menuLayout.getSelectedItem());
}

void MainView::tearDownScreen()
{
    MainViewBase::tearDownScreen();
}

void MainView::setGpsFix(bool state)
{
    mGpsFix = state;
    mSensorRow.setGps(SDK::GUI::SensorStatusRow::gpsState(state));
    updateBackground(menuLayout.getSelectedItem());
}

void MainView::setAccessoryStatus(uint8_t state, const char* /*name*/)
{
    mSensorRow.setHr(SDK::GUI::SensorStatusRow::hrState(state));
}

void MainView::setPositionId(uint16_t id)
{
    menuLayout.selectItem(id);
    updateBackground(menuLayout.getSelectedItem());
}

uint16_t MainView::getPositionId()
{
    return menuLayout.getSelectedItem();
}

void MainView::setArmedWorkout(const char* name, bool runWalk)
{
    mArmed   = name != nullptr;
    mRunWalk = !mArmed && runWalk;
    MenuItemConfig& start = mCenterItems[Menu::ID_START];
    if (mArmed) {
        WorkoutUi::toText(name, mArmedName, sizeof(mArmedName) / sizeof(mArmedName[0]));
        WorkoutUi::fitWidth(mArmedName, T_TMP_ITALIC_18, 180);
        start.style   = MenuItemConfig::TIP;
        start.tipId   = TYPED_TEXT_INVALID;
        start.tipText = mArmedName;
    } else if (mRunWalk) {
        start.style   = MenuItemConfig::TIP;
        start.tipId   = T_TEXT_RUN_WALK;
        start.tipText = nullptr;
    } else {
        start.style   = MenuItemConfig::SIMPLE;
        start.tipId   = TYPED_TEXT_INVALID;
        start.tipText = nullptr;
    }
    menuLayout.invalidate();
}

void MainView::handleTickEvent()
{
    MainViewBase::handleTickEvent();
    presenter->checkTodayPrompt();
}

void MainView::setupItems()
{
    // START
    mCenterItems[Menu::ID_START].msgId     = T_TEXT_START;
    mCenterItems[Menu::ID_START].msgIdType = T_TMP_SEMIBOLD_35;

    mItems[Menu::ID_START].msgId = T_TEXT_START;

    // WORKOUTS
    mCenterItems[Menu::ID_WORKOUTS].msgId = T_TEXT_WORKOUTS;
    mItems[Menu::ID_WORKOUTS].msgId       = T_TEXT_WORKOUTS;


    // INTERVALS
    static CenterItemLayout intervalsCenterLayout {};
    intervalsCenterLayout.icon.w     = 40;
    intervalsCenterLayout.icon.h     = 43;
    intervalsCenterLayout.icon.x     = 30;
    intervalsCenterLayout.icon.y     = 10;
    intervalsCenterLayout.icon.textX = 87;
    intervalsCenterLayout.icon.textW = 140;

    mCenterItems[Menu::ID_INTERVALS].style         = MenuItemConfig::ICON;
    mCenterItems[Menu::ID_INTERVALS].msgId         = T_TEXT_INTERVALS;
    mCenterItems[Menu::ID_INTERVALS].msgIdType     = T_TMP_SEMIBOLD_30_L;
    mCenterItems[Menu::ID_INTERVALS].iconId        = BITMAP_INTERVALS_40X43_ID;
    mCenterItems[Menu::ID_INTERVALS].centerLayout  = &intervalsCenterLayout;

    static ItemLayout intervalsLayout {};
    intervalsLayout.icon.w     = 26;
    intervalsLayout.icon.h     = 24;
    intervalsLayout.icon.x     = 62;
    intervalsLayout.icon.y     = 17;
    intervalsLayout.icon.textX = 97;
    intervalsLayout.icon.textW = 130;

    mItems[Menu::ID_INTERVALS].style       = MenuItemConfig::ICON;
    mItems[Menu::ID_INTERVALS].msgId       = T_TEXT_INTERVALS;
    mItems[Menu::ID_INTERVALS].msgIdType   = T_TMP_MEDIUM_18_L;
    mItems[Menu::ID_INTERVALS].iconId      = BITMAP_INTERVALS_24X26_ID;
    mItems[Menu::ID_INTERVALS].itemLayout  = &intervalsLayout;


    // SETTINGS
    mCenterItems[Menu::ID_SETTINGS].msgId = T_TEXT_SETTINGS;

    mItems[Menu::ID_SETTINGS].msgId = T_TEXT_SETTINGS;
}

void MainView::updateItem(MainMenuItem& item, int16_t index)
{
    if (index < 0 || index >= Menu::ID_COUNT) {
        return;
    }
    item.apply(mItems[index]);
}

void MainView::updateCenterItem(MainMenuCenterItem& item, int16_t index)
{
    if (index < 0 || index >= Menu::ID_COUNT) {
        return;
    }
    item.apply(mCenterItems[index]);
}

void MainView::onAnimationMiddle(int16_t index)
{
    updateBackground(index);
}

void MainView::handleKeyEvent(uint8_t key)
{
    if (presenter->consumeReminderKey(key)) {
        mReminder.setVisible(false);
        invalidate();
        return;
    }
    if (key == SDK::GUI::Button::L1) {
        menuLayout.selectPrev();
    }

    if (key == SDK::GUI::Button::L2) {
        menuLayout.selectNext();
    }

    if (key == SDK::GUI::Button::R1) {
        onConfirm();
    }

    if (key == SDK::GUI::Button::R2) {
        presenter->exitApp();
    }
}

void MainView::onConfirm()
{
    int16_t idx = static_cast<int16_t>(menuLayout.getSelectedItem());
    if (idx < 0 || idx >= Menu::ID_COUNT) {
        return;
    }

    switch (idx) {
    case Menu::ID_START:
        if (mGpsFix == true && (mArmed || mRunWalk)) {
            // A workout or Run/Walk starts with the countdown, as Intervals do.
            presenter->setPendingIntervalsMode(false);
            application().gotoTrackIntervalsCountdownScreenNoTransition();
        } else if (mGpsFix == true) {
            // If the start can't be sent, stay: Start can be chosen again.
            if (presenter->startTrack()) {
                application().gotoTrackScreenNoTransition();
            }
        } else {
            presenter->setPendingIntervalsMode(false);
            application().gotoTrackStartConfirmationScreenNoTransition();
        }
        break;

    case Menu::ID_WORKOUTS:
        application().gotoWorkoutListScreenNoTransition();
        break;
    case Menu::ID_INTERVALS:
        // No GPS-fix check here: the intervals menu is always accessible so the
        // user can configure their workout before heading outside. The fix check
        // and warning happen when Start is selected inside the intervals menu.
        application().gotoMenuIntervalsScreenNoTransition();
        break;

    case Menu::ID_SETTINGS:
        application().gotoMenuSettingsScreenNoTransition();
        break;

    default:
        break;
    };
}

void MainView::updateBackground(int16_t index)
{
    switch (index) {
        case Menu::ID_START:
            if (mGpsFix == true) {
                menuLayout.setBackground(SDK::GUI::Color::TEAL_DARK);
                menuLayout.getButtons().setR1(Buttons::AMBER);
            } else {
                menuLayout.setBackground(SDK::GUI::Color::GRAY_DARK);
                menuLayout.getButtons().setR1(Buttons::NONE);
            }
            break;

        // Intervals is always selectable regardless of GPS fix: the fix check is
        // deferred to the Start action inside the intervals menu.
        case Menu::ID_INTERVALS:
        default:
            menuLayout.setBackground(SDK::GUI::Color::TEAL_DARK);
            menuLayout.getButtons().setR1(Buttons::AMBER);
            break;
    }
}
