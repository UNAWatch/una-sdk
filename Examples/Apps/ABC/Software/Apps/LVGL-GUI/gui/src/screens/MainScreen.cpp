/**
 ******************************************************************************
 * @file    MainScreen.cpp
 * @brief   ABC's screen: three faces (altimeter, barometer, compass) that
 *          L1 and L2 step through, laid out like the activity apps' faces.
 *
 * The look is the UNA activity apps': an italic title over a grey rule,
 * italic labels, SemiBold values, teal dividers, the face indicator on the
 * left bezel and the button arcs where the buttons are. R1 (amber) resets
 * the climb on the altitude face; R2 goes back.
 *
 * On the compass face the mark at the top is the direction the forearm
 * points. The rose turns underneath it, so N on the ring always points at
 * magnetic north, and the number in the middle is the bearing of the mark.
 ******************************************************************************
 */

#include "gui/screens/MainScreen.hpp"

#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "SDK/GUI/Button.hpp"
#include "SDK/GUI/Color.hpp"
#include "SDK/GUI/LVGL/Draw.hpp"

#include "HeadingFilter.hpp"
#include "gui/Assets.hpp"

namespace Draw  = SDK::LVGL::Draw;
namespace Color = SDK::GUI::Color;
using SDK::LVGL::Buttons;

namespace
{
constexpr uint32_t kNoticeMs   = 1500;
constexpr uint32_t kSlideMs    = 300;
constexpr float    kFeetPerM   = 3.28084f;
constexpr float    kInHgPerHpa = 0.0295300f;

const char* const kTitles[MainScreen::FACE_COUNT] = { "ALTITUDE", "BAROMETER", "COMPASS" };

// Shared layout of the two number faces, after the activity apps' lap face.
constexpr int32_t kValueY    = 46;    ///< SemiBold 60 box; digits land at ~49-93
constexpr int32_t kRule1Y    = 106;
constexpr int32_t kColLabelY = 110;
constexpr int32_t kColValueY = 133;
constexpr int32_t kRule2Y    = 170;
constexpr int32_t kLine1Y    = 172;
constexpr int32_t kLine2Y    = 196;

// Compass
constexpr int32_t kRoseCx      = 120;
constexpr int32_t kRoseCy      = 141;
constexpr int32_t kTickRadius  = 90;
constexpr int32_t kLabelRadius = 74;
constexpr int32_t kLabelBox    = 30;
constexpr float   kDegToRad    = 3.14159265358979323846f / 180.0f;

const char* const kCardinalText[] = { "N", "E", "S", "W" };

/// Whole units in the user's system, rounded half away from zero.
long toUnits(float metres, bool imperial)
{
    return std::lround(imperial ? metres * kFeetPerM : metres);
}

/// Centre a value and its unit as one line: the value in @p value, the unit
/// in the smaller @p unit, with a small gap, on the value's baseline.
void placeWithUnit(lv_obj_t* value, lv_obj_t* unit, const char* valueText,
                   const char* unitText, int32_t y)
{
    lv_label_set_text(value, valueText);
    lv_label_set_text(unit, unitText);

    lv_point_t v;
    lv_point_t u;
    lv_text_get_size(&v, valueText, &poppins_semibold_60, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_text_get_size(&u, unitText, &poppins_regular_18, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    constexpr int32_t kGap = 6;
    const int32_t total = v.x + (unitText[0] ? kGap + u.x : 0);
    const int32_t x = 120 - total / 2;

    lv_obj_set_width(value, v.x + 2);
    lv_obj_set_pos(value, x, y);
    lv_obj_set_width(unit, u.x + 2);
    // Baselines: SemiBold 60 sits ~63 px below its box top, Regular 18 ~19.
    const int32_t baseV = poppins_semibold_60.line_height - poppins_semibold_60.base_line;
    const int32_t baseU = poppins_regular_18.line_height - poppins_regular_18.base_line;
    lv_obj_set_pos(unit, x + v.x + kGap, y + baseV - baseU);
}
} // namespace

MainScreen::MainScreen(Model& model)
    : mModel(model)
{
    mRoot = lv_obj_create(nullptr);
    Draw::applyScreen(mRoot);
    lv_obj_add_event_cb(mRoot, &MainScreen::keyEventCb, LV_EVENT_KEY, this);

    for (int i = 0; i < FACE_COUNT; ++i) {
        mFace[i] = Draw::container(mRoot, 0, 0, 240, 240);
    }
    buildAltitude();
    buildBarometer();
    buildCompass();

    mTitle   = std::make_unique<SDK::LVGL::Title>(mRoot, &poppins_italic_18, kTitles[ALTITUDE]);
    mScroll  = std::make_unique<SDK::LVGL::ScrollIndicator>(mRoot, SDK::LVGL::ScrollIndicator::kSmall);
    mScroll->setCount(FACE_COUNT);
    mButtons = std::make_unique<Buttons>(mRoot);

    mModel.bind(this);
    showFace(ALTITUDE, 0);
    show(mModel.state());
}

MainScreen::~MainScreen()
{
    if (mNotice) {
        lv_timer_delete(mNotice);
    }
    mModel.bind(nullptr);
    lv_obj_delete(mRoot);
}

// ---------------------------------------------------------------------------
// Faces

void MainScreen::buildAltitude()
{
    lv_obj_t* f = mFace[ALTITUDE];
    mAltValue = Draw::label(f, &poppins_semibold_60, "", 0, kValueY, 10, LV_TEXT_ALIGN_LEFT);
    mAltUnit  = Draw::label(f, &poppins_regular_18, "", 0, kValueY, 10, LV_TEXT_ALIGN_LEFT);
    Draw::hline(f, 35, kRule1Y, 170);

    Draw::label(f, &poppins_italic_18, "Ascent", 30, kColLabelY, 88);
    Draw::label(f, &poppins_italic_18, "Descent", 122, kColLabelY, 88);
    mAscent  = Draw::label(f, &poppins_semibold_30, "", 30, kColValueY, 88);
    mDescent = Draw::label(f, &poppins_semibold_30, "", 122, kColValueY, 88);
    Draw::vline(f, 119, kRule1Y + 8, kRule2Y - kRule1Y - 8);
    Draw::hline(f, 35, kRule2Y, 170);

    mVertSpeed = Draw::label(f, &poppins_regular_18, "", 40, kLine1Y + 4, 160);
    mAltNote   = Draw::label(f, &poppins_italic_18, "", 50, kLine2Y + 2, 140,
                             LV_TEXT_ALIGN_CENTER, Color::YELLOW_DARK);
}

void MainScreen::buildBarometer()
{
    lv_obj_t* f = mFace[BAROMETER];
    mBaroValue = Draw::label(f, &poppins_semibold_60, "", 0, kValueY, 10, LV_TEXT_ALIGN_LEFT);
    mBaroUnit  = Draw::label(f, &poppins_regular_18, "", 0, kValueY, 10, LV_TEXT_ALIGN_LEFT);
    Draw::hline(f, 35, kRule1Y, 170);

    // The change is all a barometer can say without a history: the app keeps
    // none while it is closed, so it counts from when the app opened.
    Draw::label(f, &poppins_italic_18, "Since opened", 30, kColLabelY, 180);
    mBaroChange = Draw::label(f, &poppins_semibold_30, "", 30, kColValueY, 180);
    Draw::hline(f, 35, kRule2Y, 170);
}

void MainScreen::buildCompass()
{
    lv_obj_t* f = mFace[COMPASS];

    for (int i = 0; i < kTicks; ++i) {
        // Every other tick is a short grey dot; the ones between the
        // cardinals at 45 degrees are white.
        const bool major = (i % 3) == 0;
        mTick[i] = Draw::dot(f, kRoseCx, kRoseCy - kTickRadius, major ? 3 : 2,
                             major ? Color::WHITE : Color::GRAY);
    }

    for (int i = 0; i < kCardinals; ++i) {
        mCardinal[i] = Draw::label(f, &poppins_semibold_20, kCardinalText[i], 0, 0, kLabelBox,
                                   LV_TEXT_ALIGN_CENTER, (i == 0) ? Color::RED : Color::WHITE);
    }

    // The mark the bearing is read against: the forearm's direction.
    mLubber = Draw::box(f, kRoseCx - 3, kRoseCy - kTickRadius - 9, 6, 16, Color::YELLOW_DARK, 3);

    mDegrees    = Draw::label(f, &poppins_semibold_40, "", 50, kRoseCy - 38, 140);
    mPoint      = Draw::label(f, &poppins_italic_20, "", 70, kRoseCy + 8, 100, LV_TEXT_ALIGN_CENTER, Color::TEAL);
    mCompassMsg = Draw::label(f, &poppins_italic_18, "", 60, kRoseCy + 8, 120,
                              LV_TEXT_ALIGN_CENTER, Color::YELLOW_DARK);

    // Shown in place of the rose until the watch has been calibrated: where
    // to do it. An app cannot open a kernel settings screen, so it says the way.
    mCalibrate = Draw::container(f, 0, 0, 240, 240);
    Draw::label(mCalibrate, &poppins_italic_18, "Not calibrated", 30, 58, 180,
                LV_TEXT_ALIGN_CENTER, Color::YELLOW_DARK);
    Draw::label(mCalibrate, &poppins_regular_18, "To calibrate, go to", 25, 92, 190);
    Draw::label(mCalibrate, &poppins_semibold_20, "Settings", 25, 120, 190);
    Draw::label(mCalibrate, &poppins_semibold_20, "Sensors", 25, 146, 190);
    Draw::label(mCalibrate, &poppins_semibold_20, "Compass", 25, 172, 190);
}

// ---------------------------------------------------------------------------
// Keys

void MainScreen::keyEventCb(lv_event_t* e)
{
    auto* self = static_cast<MainScreen*>(lv_event_get_user_data(e));
    self->onKey(static_cast<uint8_t>(lv_event_get_key(e)));
}

void MainScreen::onKey(uint8_t code)
{
    namespace Btn = SDK::GUI::Button;
    switch (code) {
        case Btn::L1:
            showFace(static_cast<uint8_t>((mCurrent + FACE_COUNT - 1) % FACE_COUNT), -1);
            break;
        case Btn::L2:
            showFace(static_cast<uint8_t>((mCurrent + 1) % FACE_COUNT), +1);
            break;
        case Btn::R1:
            if (mCurrent != ALTITUDE) {
                break;
            }
            mModel.resetSession();
            lv_label_set_text(mAltNote, "Reset");
            if (mNotice) {
                lv_timer_reset(mNotice);
            } else {
                mNotice = lv_timer_create(&MainScreen::noticeEndCb, kNoticeMs, this);
            }
            break;
        case Btn::R2:
            mModel.setCompass(false);
            mModel.exitApp();
            break;
        default:
            break;
    }
}

void MainScreen::noticeEndCb(lv_timer_t* t)
{
    auto* self = static_cast<MainScreen*>(lv_timer_get_user_data(t));
    lv_timer_delete(self->mNotice);
    self->mNotice = nullptr;
    self->show(self->mModel.state());
}

void MainScreen::showFace(uint8_t face, int direction)
{
    const bool wasCompass = (mCurrent == COMPASS);
    mCurrent = face;
    for (int i = 0; i < FACE_COUNT; ++i) {
        Draw::setHidden(mFace[i], i != face);
    }
    mTitle->setText(kTitles[face]);
    if (direction == 0) {
        mScroll->setActive(face);
    } else {
        mScroll->animateTo(face, kSlideMs, direction);
    }

    // Reset is the altitude face's only action: amber only there.
    mButtons->set(Buttons::NONE, Buttons::NONE,
                  face == ALTITUDE ? Buttons::AMBER : Buttons::NONE,
                  Buttons::WHITE);

    // The magnetometer runs only while the rose is on screen.
    if ((face == COMPASS) != wasCompass) {
        mModel.setCompass(face == COMPASS);
    }
    show(mModel.state());
}

// ---------------------------------------------------------------------------
// Values

void MainScreen::onState(const CustomMessage::AbcState& state)
{
    show(state);
}

void MainScreen::show(const CustomMessage::AbcState& s)
{
    switch (mCurrent) {
        case ALTITUDE:  showAltitude(s);  break;
        case BAROMETER: showBarometer(s); break;
        case COMPASS:   showCompass(s);   break;
        default: break;
    }
}

void MainScreen::showAltitude(const CustomMessage::AbcState& s)
{
    const char* unit = s.imperial ? "ft" : "m";
    char text[32];

    if (!s.hasAltitude) {
        placeWithUnit(mAltValue, mAltUnit, "--", "", kValueY);
        lv_label_set_text(mAscent, "--");
        lv_label_set_text(mDescent, "--");
        lv_label_set_text(mVertSpeed, "");
    } else {
        std::snprintf(text, sizeof(text), "%ld", toUnits(s.altitudeM, s.imperial));
        placeWithUnit(mAltValue, mAltUnit, text, unit, kValueY);

        std::snprintf(text, sizeof(text), "%ld", toUnits(s.ascentM, s.imperial));
        lv_label_set_text(mAscent, text);
        std::snprintf(text, sizeof(text), "%ld", toUnits(s.descentM, s.imperial));
        lv_label_set_text(mDescent, text);

        if (s.hasSpeed) {
            const long rate = toUnits(s.verticalSpeedMpm, s.imperial);
            if (rate == 0) {
                lv_label_set_text(mVertSpeed, "Level");
            } else {
                std::snprintf(text, sizeof(text), "%+ld %s/min", rate, unit);
                lv_label_set_text(mVertSpeed, text);
            }
        } else {
            lv_label_set_text(mVertSpeed, "");
        }
    }

    if (mNotice) {
        return;     // leave "Reset" up
    }
    // Without a reference from the phone the altitude assumes sea level is at
    // standard pressure, which weather alone can put a few hundred metres out.
    lv_label_set_text(mAltNote, s.standardReference ? "Not calibrated" : "");
}

void MainScreen::showBarometer(const CustomMessage::AbcState& s)
{
    char text[24];

    if (!s.hasPressure) {
        placeWithUnit(mBaroValue, mBaroUnit, "--", "", kValueY);
        lv_label_set_text(mBaroChange, "--");
        return;
    }

    // Station pressure only. The kernel's sea-level reference (P0) is not
    // shown: it is the altimeter's calibration, worked out from whatever
    // altitude the phone last sent, not the sea-level pressure a weather
    // service reports, and showing it as one invites the wrong comparison.
    if (s.imperial) {
        std::snprintf(text, sizeof(text), "%.2f", static_cast<double>(s.pressureHpa * kInHgPerHpa));
        placeWithUnit(mBaroValue, mBaroUnit, text, "inHg", kValueY);
        std::snprintf(text, sizeof(text), "%+.2f inHg",
                      static_cast<double>((s.pressureHpa - s.startPressureHpa) * kInHgPerHpa));
    } else {
        std::snprintf(text, sizeof(text), "%ld", std::lround(s.pressureHpa));
        placeWithUnit(mBaroValue, mBaroUnit, text, "hPa", kValueY);
        std::snprintf(text, sizeof(text), "%+.1f hPa", static_cast<double>(s.pressureHpa - s.startPressureHpa));
    }
    lv_label_set_text(mBaroChange, text);
}

void MainScreen::setRoseVisible(bool visible)
{
    for (lv_obj_t* o : mCardinal) {
        Draw::setHidden(o, !visible);
    }
    for (lv_obj_t* o : mTick) {
        Draw::setHidden(o, !visible);
    }
    Draw::setHidden(mLubber, !visible);
    Draw::setHidden(mDegrees, !visible);
    Draw::setHidden(mPoint, !visible);
    Draw::setHidden(mCompassMsg, !visible);
    Draw::setHidden(mCalibrate, visible);
}

void MainScreen::showCompass(const CustomMessage::AbcState& s)
{
    using CustomMessage::HeadingStatus;

    setRoseVisible(s.heading != HeadingStatus::NotCalibrated);
    if (s.heading == HeadingStatus::NotCalibrated) {
        return;
    }

    if (s.heading != HeadingStatus::Ok) {
        // No bearing to draw: no rose either, only "--" and, when it helps,
        // what to do about it.
        for (lv_obj_t* o : mCardinal) {
            Draw::setHidden(o, true);
        }
        for (lv_obj_t* o : mTick) {
            Draw::setHidden(o, true);
        }
        Draw::setHidden(mLubber, true);
        lv_label_set_text(mDegrees, "--");
        lv_label_set_text(mPoint, "");
        lv_label_set_text(mCompassMsg, s.heading == HeadingStatus::NoBearing ? "Hold level" : "");
        return;
    }

    char text[8];
    const int degrees = static_cast<int>(std::lround(s.headingDeg)) % 360;
    std::snprintf(text, sizeof(text), "%d\xC2\xB0", degrees);
    lv_label_set_text(mDegrees, text);
    lv_label_set_text(mPoint, HeadingFilter::cardinal(s.headingDeg));
    lv_label_set_text(mCompassMsg, "");
    placeRose(s.headingDeg);
}

void MainScreen::placeRose(float headingDeg)
{
    // A point at bearing b sits on the face at angle (b - heading) clockwise
    // from 12 o'clock.
    const int32_t lh = lv_font_get_line_height(&poppins_semibold_20);
    for (int i = 0; i < kCardinals; ++i) {
        const float a = (static_cast<float>(i) * 90.0f - headingDeg) * kDegToRad;
        const int32_t cx = kRoseCx + static_cast<int32_t>(std::lround(kLabelRadius * std::sin(a)));
        const int32_t cy = kRoseCy - static_cast<int32_t>(std::lround(kLabelRadius * std::cos(a)));
        lv_obj_set_pos(mCardinal[i], cx - kLabelBox / 2, cy - lh / 2);
    }

    for (int i = 0; i < kTicks; ++i) {
        const float a = (static_cast<float>(i) * 15.0f - headingDeg) * kDegToRad;
        const int32_t cx = kRoseCx + static_cast<int32_t>(std::lround(kTickRadius * std::sin(a)));
        const int32_t cy = kRoseCy - static_cast<int32_t>(std::lround(kTickRadius * std::cos(a)));
        const int32_t r = lv_obj_get_width(mTick[i]) / 2;
        lv_obj_set_pos(mTick[i], cx - r, cy - r);
    }
}
