#include <gui/tracklap_screen/TrackLapView.hpp>
#include <texts/TextKeysAndLanguages.hpp>
#include <SDK/GUI/Color.hpp>


static constexpr uint16_t kDismissTicks = SDK::Utils::secToTicks(5, App::Config::kFrameRate);
/// Lap pressed this soon after a lap is taken is a double press: ignored.
static constexpr uint16_t kLapGuardTicks = SDK::Utils::secToTicks(2, App::Config::kFrameRate);

// The delta chip, under the pace (moved up 8 px for it), inside the round
// screen at its corners. As RunLVGL's.
static constexpr int16_t kPaceTextY = 130;
static constexpr int16_t kPaceY     = 150;
static constexpr int16_t kChipX     = 60;
static constexpr int16_t kChipY     = 201;
static constexpr int16_t kChipW     = 120;
static constexpr int16_t kChipH     = 22;

TrackLapView::TrackLapView()
    : mDismissCb(this, &TrackLapView::onDismiss)
{
}

void TrackLapView::setupScreen()
{
    TrackLapViewBase::setupScreen();

    paceText.setY(kPaceTextY);
    paceValue.setY(kPaceY);
    mChip.setPosition(kChipX, kChipY, kChipW, kChipH);
    mChip.setColor(touchgfx::colortype(SDK::GUI::Color::WHITE));
    mChip.setVisible(false);
    add(mChip);
    mChipText.setPosition(kChipX, kChipY, kChipW, kChipH);
    mChipText.setTypedText(touchgfx::TypedText(T_TMP_MEDIUM_18));
    mChipText.setColor(touchgfx::colortype(SDK::GUI::Color::BLACK));
    mChipText.setWildcard(mChipBuf);
    mChipText.setVisible(false);
    add(mChipText);

    buttons.setL1(Buttons::NONE);
    buttons.setL2(Buttons::NONE);
    buttons.setR1(Buttons::NONE);
    buttons.setR2(Buttons::NONE);

    mDismissTimer.setDuration(kDismissTicks);
    mDismissTimer.setCallback(mDismissCb);
    mDismissTimer.start();

    mLapGuard.setDuration(kLapGuardTicks);
    mLapGuard.start();
}

void TrackLapView::tearDownScreen()
{
    mDismissTimer.stop();
    mLapGuard.stop();
    TrackLapViewBase::tearDownScreen();
}

void TrackLapView::setUnitsImperial(bool isImperial)
{
    mIsImperial = isImperial;
}

void TrackLapView::setLapNum(uint32_t n)
{
    const uint16_t kBuffSize = 16;
    touchgfx::Unicode::UnicodeChar buffer[kBuffSize] { };

    Unicode::snprintf(buffer, kBuffSize, "%s %u",
        touchgfx::TypedText(T_TEXT_LAP).getText(), n + 1);

    title.set(buffer);
}

void TrackLapView::setDelta(const LapCompare::Delta& d)
{
    const bool show = d.verdict != LapCompare::Verdict::None;
    if (show) {
        char line[kChipTextSize];
        LapCompare::line(line, sizeof(line), d);
        touchgfx::Unicode::strncpy(mChipBuf, line, kChipTextSize - 1);
        mChipBuf[kChipTextSize - 1] = 0;
        const uint32_t fill = d.verdict == LapCompare::Verdict::Faster ? SDK::GUI::Color::LIME_SOFT
                            : d.verdict == LapCompare::Verdict::Slower ? SDK::GUI::Color::SALMON
                                                                        : SDK::GUI::Color::WHITE;
        mChip.setColor(touchgfx::colortype(fill));
    }
    mChip.setVisible(show);
    mChipText.setVisible(show);
    mChip.invalidate();
    mChipText.invalidate();
}

void TrackLapView::setPace(float secPerM)
{
    auto paceConv = [this](float s) -> float {
        if (s < 1e-6f) return 0.0f;
        const float secPerKm = s * 1000.0f;
        return mIsImperial ? secPerKm / SDK::Utils::kmToMiles(1.0f) : secPerKm;
    };

    float value = paceConv(secPerM);

    if (value < App::Display::kMinPace) {
        Unicode::snprintf(paceValueBuffer, PACEVALUE_SIZE, "---");
    } else {
        // Round to the nearest second so a grid-aligned lap's pace matches its
        // displayed whole-second duration (pace is a float speed round-trip that
        // lands a hair below the exact value; truncating would drop a second).
        auto hms = SDK::Utils::toHMS(static_cast<std::time_t>(value + 0.5f));
        // Under an hour: the service sends no pace below 0.5 m/s.
        Unicode::snprintf(paceValueBuffer, PACEVALUE_SIZE, "%u:%02u", hms.m, hms.s);
    }
    paceValue.invalidate();
}

void TrackLapView::setDistance(float metres)
{
    auto distConv = [this](float m) -> float {
        const float km = m / 1000.0f;
        return mIsImperial ? SDK::Utils::kmToMiles(km) : km;
    };

    float value = distConv(metres);

    if (value < App::Display::kMinDist) {
        Unicode::snprintf(distanceValueBuffer, DISTANCEVALUE_SIZE, "---");
    } else if (value < 10.0f) {
        Unicode::snprintfFloat(distanceValueBuffer, DISTANCEVALUE_SIZE, "%.02f", value);
    } else if (value < 100.0f) {
        Unicode::snprintfFloat(distanceValueBuffer, DISTANCEVALUE_SIZE, "%.01f", value);
    } else {
        Unicode::snprintfFloat(distanceValueBuffer, DISTANCEVALUE_SIZE, "%.0f", value);
    }

    distanceValue.invalidate();
}

void TrackLapView::setTimer(std::time_t sec)
{
    auto hms = SDK::Utils::toHMS(sec);
    if (hms.h == 0) {
        Unicode::snprintf(timeValueBuffer, TIMEVALUE_SIZE, "%u:%02u", hms.m, hms.s);
    } else {
        Unicode::snprintf(timeValueBuffer, TIMEVALUE_SIZE, "%u:%02u", hms.h, hms.m);
    }
    timeValue.invalidate();
}

void TrackLapView::handleKeyEvent(uint8_t key)
{
    if (key == SDK::GUI::Button::L2) {
        // Disabled by design
        //mDismissTimer.stop();
        //application().gotoTrackScreenNoTransition();
    }
    if (key == SDK::GUI::Button::R2 && mLapGuard.isRunning()) {
        return;   // a double press of Lap: one lap, not two
    }
    // Lap or Pause closes it and acts (FrontendApplication::popupKey()).
    if (application().popupKey(key)) {
        // The switch comes on the next tick: the timer must not send the
        // pop-up back before it.
        mDismissTimer.stop();
    }
}

void TrackLapView::onDismiss()
{
    presenter->dismiss();
}
