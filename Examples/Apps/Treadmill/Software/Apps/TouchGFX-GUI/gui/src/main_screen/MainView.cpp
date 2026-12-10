#include <gui/main_screen/MainView.hpp>
#include <images/BitmapDatabase.hpp>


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
    menuLayout.setUpdateItemCallback(mUpdateItemCb);
    menuLayout.setUpdateCenterItemCallback(mUpdateCenterItemCb);
    menuLayout.setAnimationMiddleCallback(mpAnimationMiddleCb);
    menuLayout.setNumberOfItems(Menu::ID_COUNT);
    // Treadmill has no GPS: no acquisition status line under the title.
    menuLayout.setInfoMsg(TYPED_TEXT_INVALID);
    menuLayout.invalidate();

    // Sensor-status row (external HR only -- no GPS on a treadmill) below the
    // title. Pass BITMAP_INVALID for the two GPS icon slots so the row shows
    // just the heart icon, and never call setGps().
    add(mSensorRow);
    mSensorRow.setPosition(0, 52, 240, 24);
    mSensorRow.setIcons(touchgfx::BITMAP_INVALID, touchgfx::BITMAP_INVALID,
                        BITMAP_SENSORHRDARK_ID, BITMAP_SENSORHRLIGHT_ID);

    updateBackground(menuLayout.getSelectedItem());
}

void MainView::setAccessoryStatus(uint8_t state, const char* /*name*/)
{
    mSensorRow.setHr(SDK::GUI::SensorStatusRow::hrState(state));
}

void MainView::tearDownScreen()
{
    MainViewBase::tearDownScreen();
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

void MainView::setupItems()
{
    // START
    mCenterItems[Menu::ID_START].msgId     = T_TEXT_START;
    mCenterItems[Menu::ID_START].msgIdType = T_TMP_SEMIBOLD_35;

    mItems[Menu::ID_START].msgId = T_TEXT_START;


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
        // No GPS to wait for on a treadmill: start the activity immediately.
        // If the start can't be sent, stay: Start can be chosen again.
        if (presenter->startTrack()) {
            application().gotoTrackScreenNoTransition();
        }
        break;

    case Menu::ID_INTERVALS:
        application().gotoMenuIntervalsScreenNoTransition();
        break;

    case Menu::ID_SETTINGS:
        application().gotoMenuSettingsScreenNoTransition();
        break;

    default:
        break;
    };
}

void MainView::updateBackground(int16_t /*index*/)
{
    // Every entry is always actionable on a treadmill (no GPS gating).
    menuLayout.setBackground(SDK::GUI::Color::TEAL_DARK);
    menuLayout.getButtons().setR1(Buttons::AMBER);
}
