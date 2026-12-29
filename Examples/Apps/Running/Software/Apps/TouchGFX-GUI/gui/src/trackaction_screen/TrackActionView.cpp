#include <gui/trackaction_screen/TrackActionView.hpp>

constexpr uint16_t kTrackTitleInfoSwitchPeriod = SDK::Utils::secToTicks(3, App::Config::kFrameRate);

TrackActionView::TrackActionView() :
    mUpdateItemCb(this, &TrackActionView::updateItem),
    mUpdateCenterItemCb(this, &TrackActionView::updateCenterItem),
    mCarouselCb(this, &TrackActionView::onCarouselUpdate)
{
}

void TrackActionView::setupScreen()
{
    TrackActionViewBase::setupScreen();

    menuLayout.showTitle(false);

    menuLayout.getButtons().setL1(Buttons::NONE);
    menuLayout.getButtons().setL2(Buttons::NONE);
    menuLayout.getButtons().setR1(Buttons::AMBER);
    menuLayout.getButtons().setR2(Buttons::NONE);

    menuLayout.setAnimationSteps(App::Config::kMenuAnimationSteps);
    menuLayout.setUpdateItemCallback(mUpdateItemCb);
    menuLayout.setUpdateCenterItemCallback(mUpdateCenterItemCb);
    menuLayout.setNumberOfItems(Menu::ID_COUNT);

    mItemLayout.simple.msgOffsetY = -6;
    menuLayout.getMenu().setItemLayout(mItemLayout);

    infoCarousel.setPeriod(kTrackTitleInfoSwitchPeriod);
    infoCarousel.setUpdateCallback(mCarouselCb);
    infoCarousel.setCount(4);   // fires onCarouselUpdate(0) immediately

    menuLayout.invalidate();
}

void TrackActionView::tearDownScreen()
{
    TrackActionViewBase::tearDownScreen();
}

// ---- Presenter -> View ------------------------------------------------------

void TrackActionView::setMode(bool lap, bool workout)
{
    mLapShown    = lap;
    mWorkoutMode = workout;
    menuLayout.getButtons().setR2(presenter->awaitingResume() ? Buttons::WHITE :
                                  (lap ? Buttons::AMBER : Buttons::NONE));
    menuLayout.setNumberOfItems(Menu::ID_COUNT - (mHideLater ? 1 : 0) - (lap ? 0 : 1) - (workout ? 0 : 1));
    menuLayout.invalidate();
}

uint16_t TrackActionView::itemAt(int16_t row) const
{
    // Without Lap, its row is left out; without a workout, End workout's.
    uint16_t item = static_cast<uint16_t>(row);
    if (mHideLater && item >= Menu::ID_LATER) ++item;
    if (!mLapShown && item >= Menu::ID_LAP) {
        ++item;
    }
    if (!mWorkoutMode && item >= Menu::ID_END_WORKOUT) {
        ++item;
    }
    return item;
}

void TrackActionView::setPositionId(uint16_t id)
{
    // A left-out item selects the row above it: Lap's selects Resume.
    int16_t row = 0;
    for (int16_t r = 1; r < menuLayout.getNumberOfItems() && itemAt(r) <= id; ++r) {
        row = r;
    }
    menuLayout.selectItem(row);
}

uint16_t TrackActionView::getPositionId()
{
    return itemAt(static_cast<int16_t>(menuLayout.getSelectedItem()));
}

void TrackActionView::setUnitsImperial(bool isImperial)
{
    mIsImperial = isImperial;
    infoCarousel.refresh();
}

void TrackActionView::setTimer(std::time_t sec)
{
    pauseIndicator.setTime(sec);
}

void TrackActionView::setAvgPace(float secPerM)
{
    auto paceConv = [this](float s) -> float {
        if (s < 1e-6f) return 0.0f;
        const float secPerKm = s * 1000.0f;
        return mIsImperial ? secPerKm / SDK::Utils::kmToMiles(1.0f) : secPerKm;
    };

    mAvgPaceConv = paceConv(secPerM);
    infoCarousel.refresh();
}

void TrackActionView::setDistance(float metres)
{
    auto distConv = [this](float m) -> float {
        const float km = m / 1000.0f;
        return mIsImperial ? SDK::Utils::kmToMiles(km) : km;
    };

    mDistanceConv = distConv(metres);
    infoCarousel.refresh();
}

void TrackActionView::setAvgHR(float hr)
{
    mAvgHr = hr;
    infoCarousel.refresh();
}

void TrackActionView::setElevation(float metres)
{
    mElevationConv = mIsImperial ? SDK::Utils::metersToFeet(metres) : metres;
    infoCarousel.refresh();
}

// ---- Menu callbacks --------------------------------------------------------

static const TypedTextId sItemIds[App::MenuNav::TrackView::Action::ID_COUNT] = {
    T_TEXT_RESUME,
    TYPED_TEXT_INVALID,
    T_TEXT_LAP,
    T_TEXT_END_WORKOUT,
    T_TEXT_SUMMARY,
    T_TEXT_SAVE,
    T_TEXT_DISCARD,
};

void TrackActionView::updateItem(MainMenuItem& item, int16_t index)
{
    if (index < 0 || index >= menuLayout.getNumberOfItems()) return;

    MenuItemConfig cfg;
    if (mConfirmLater) {
        cfg.msgChar = index == 0 ? "No" : "Yes";
        item.apply(cfg);
        return;
    }
    cfg.msgId = sItemIds[itemAt(index)];
    if (itemAt(index) == Menu::ID_LATER) {
        cfg.msgChar = presenter->suspendFailed() ? "Retry save" :
            (presenter->awaitingResume() ? "Keep for later" : "Resume Later");
    } else if (itemAt(index) == Menu::ID_RESUME && presenter->awaitingResume()) {
        cfg.msgId = TYPED_TEXT_INVALID;
        cfg.msgChar = "Resume?";
    }
    item.apply(cfg);
}

void TrackActionView::updateCenterItem(MainMenuCenterItem& item, int16_t index)
{
    if (index < 0 || index >= menuLayout.getNumberOfItems()) return;

    MenuItemConfig cfg;
    if (mConfirmLater) {
        cfg.msgChar = index == 0 ? "No" : "Yes";
        item.apply(cfg);
        return;
    }
    cfg.msgId = sItemIds[itemAt(index)];
    if (itemAt(index) == Menu::ID_LATER) {
        // Keep the longer label clear of the left scroll indicator.
        cfg.msgIdType = T_TMP_SEMIBOLD_25;
        cfg.msgChar = presenter->suspendFailed() ? "Retry save" :
            (presenter->awaitingResume() ? "Keep for later" : "Resume Later");
    } else if (itemAt(index) == Menu::ID_RESUME && presenter->awaitingResume()) {
        cfg.msgId = TYPED_TEXT_INVALID;
        cfg.msgChar = "Resume?";
    }
    item.apply(cfg);
}

// ---- Carousel callback -----------------------------------------------------

void TrackActionView::onCarouselUpdate(int16_t index)
{
    const uint16_t kBufSize = 10;
    touchgfx::Unicode::UnicodeChar buf[kBufSize] {};

    switch (index) {

    case 0:
        infoCarousel.setTitle(T_TEXT_AVG_DOT_PACE_UC);
        {
            if (mAvgPaceConv < App::Display::kMinPace) {
                Unicode::snprintf(buf, kBufSize, "---");
            } else {
                // Round to the nearest second (consistent with the lap pace displays).
                auto hms = SDK::Utils::toHMS(static_cast<std::time_t>(mAvgPaceConv + 0.5f));
                // Under an hour: the service sends no pace below 0.5 m/s.
                Unicode::snprintf(buf, kBufSize, "%u:%02u", hms.m, hms.s);
            }
        }
        break;

    case 1:
        infoCarousel.setTitle(T_TEXT_DISTANCE_UC); 
        {
            if (mDistanceConv < App::Display::kMinDist) {
                Unicode::snprintf(buf, kBufSize, "---");
            } else if (mDistanceConv < 100.0f) {
                Unicode::snprintfFloat(buf, kBufSize, "%.02f", mDistanceConv);
            } else {
                Unicode::snprintfFloat(buf, kBufSize, "%.01f", mDistanceConv);
            }
        }
        break;

    case 2:
        infoCarousel.setTitle(T_TEXT_AVG_DOT_HR);
        if (mAvgHr < App::Display::kMinHR) {
            Unicode::snprintf(buf, kBufSize, "---");
        } else {
            Unicode::snprintfFloat(buf, kBufSize, "%.0f", mAvgHr);
        }
        break;

    case 3:
        infoCarousel.setTitle(T_TEXT_ELEVATION_UC);
        Unicode::snprintf(buf, kBufSize, "%d", static_cast<int16_t>(mElevationConv));
        break;

    default:
        break;
    }

    infoCarousel.setValue(buf);
}

// ---- Input -----------------------------------------------------------------

void TrackActionView::confirmLater(bool show)
{
    mConfirmLater = show;
    if (show) mPreviousCount = menuLayout.getNumberOfItems();
    infoCarousel.setVisible(!show);
    infoCarousel.invalidate();
    menuLayout.showTitle(show);
    if (show) menuLayout.setTitle("Are you sure?");
    menuLayout.getButtons().setR2(show ? Buttons::WHITE : (mLapShown ? Buttons::AMBER : Buttons::NONE));
    menuLayout.setNumberOfItems(show ? 2 : mPreviousCount);
    menuLayout.selectItem(show ? 0 : Menu::ID_LATER);
    menuLayout.invalidate();
}

void TrackActionView::handleKeyEvent(uint8_t key)
{
    namespace Btn = SDK::GUI::Button;
    const auto suspend = [this] {
        presenter->suspendTrack();
        if (!presenter->suspendFailed()) return;
        if (mConfirmLater) {
            confirmLater(false);
        } else {
            menuLayout.selectItem(Menu::ID_LATER);
            menuLayout.invalidate();
        }
    };
    if (mConfirmLater) {
        if (key == Btn::L1) menuLayout.selectPrev();
        if (key == Btn::L2) menuLayout.selectNext();
        if (key == Btn::R2 || (key == Btn::R1 && menuLayout.getSelectedItem() == 0)) {
            confirmLater(false);
        } else if (key == Btn::R1) {
            suspend();
        }
        return;
    }
    if (key == Btn::R2 && presenter->awaitingResume()) {
        suspend();
        return;
    }

    if (key == SDK::GUI::Button::L1) {
        menuLayout.selectPrev();
        infoCarousel.refresh();  // tick visibility depends on selected item
    }

    if (key == SDK::GUI::Button::L2) {
        menuLayout.selectNext();
        infoCarousel.refresh();
    }

    // Save & End / Discard / End workout start a hold-to-confirm: pressing (and
    // holding) R1 opens the countdown screen immediately; it counts down while R1
    // stays held and releasing early returns here. Resume/Lap/Summary stay plain taps.
    if (key == SDK::GUI::Button::R1_PRESS) {
        switch (itemAt(static_cast<int16_t>(menuLayout.getSelectedItem()))) {
        case Menu::ID_END_WORKOUT:
            presenter->setHoldConfirmMode(Model::HoldConfirmMode::EndWorkout);
            application().gotoTrackHoldConfirmationScreenNoTransition();
            break;
        case Menu::ID_SAVE:
            presenter->setHoldConfirmMode(Model::HoldConfirmMode::Finish);
            application().gotoTrackHoldConfirmationScreenNoTransition();
            break;
        case Menu::ID_DISCARD:
            presenter->setHoldConfirmMode(Model::HoldConfirmMode::Discard);
            application().gotoTrackHoldConfirmationScreenNoTransition();
            break;
        default:
            break;
        }
    }

    if (key == SDK::GUI::Button::R1) {
        switch (itemAt(static_cast<int16_t>(menuLayout.getSelectedItem()))) {
        case Menu::ID_LATER:
            if (presenter->awaitingResume()) suspend();
            else confirmLater(true);
            break;
        case Menu::ID_RESUME:
            if (!presenter->resumeTrack()) break;
            application().gotoTrackScreenNoTransition();
            break;
        case Menu::ID_LAP:
            presenter->saveLap();
            break;
        case Menu::ID_SUMMARY:
            application().gotoTrackSummaryScreenNoTransition();
            break;
        default:
            break;
        }
    }

    // The lap button takes a lap here too, while Lap is shown. The lap screen
    // shows once the Service has taken it: it ignores a lap with nothing in it.
    if (key == SDK::GUI::Button::R2 && mLapShown) {
        presenter->saveLap();
    }
}
