#ifndef PICKERLOGIC_HPP
#define PICKERLOGIC_HPP

#include <cstdint>
#include <cstdio>
#include <gui/containers/TwoTonePicker.hpp>
#include <gui/model/AppMenu.hpp>
#include <SDK/Utils/Utils.hpp>
#include <texts/TextKeysAndLanguages.hpp>

/**
 * Headless state + rendering logic shared by the Treadmill two-stage pickers, so
 * each View stays a thin shell that only wires keys to a save action. The View
 * owns one of these structs plus the generated `picker` (a TwoTonePicker) and
 * calls render(picker) on every change.
 */
namespace PickerLogic {

// -----------------------------------------------------------------------------
// Distance: whole.fraction, displayed in km or mi. The fraction step comes from
// the Menu descriptor (0.05 for intervals, 0.01 for calibrate); the displayed
// hundredths are derived from it so one template covers both.
// -----------------------------------------------------------------------------
template<typename Menu>
struct Distance {
    enum Stage { WHOLE = 0, FRAC };

    Stage    stage    = WHOLE;
    bool     imperial = false;
    uint16_t whole    = 0;
    uint16_t fracIdx  = 0;

    static int hundStep() { return static_cast<int>(Menu::kFracStep * 100.0f + 0.5f); }
    uint16_t maxWhole() const { return imperial ? Menu::kMaxWholeMi : Menu::kMaxWholeKm; }

    void seed(float meters, bool isImperial)
    {
        imperial = isImperial;
        float units = meters / 1000.0f;            // km
        if (imperial) units = SDK::Utils::kmToMiles(units);

        whole = static_cast<uint16_t>(units);
        if (whole > maxWhole()) whole = maxWhole();

        float frac = units - whole;
        uint16_t idx = static_cast<uint16_t>(frac / Menu::kFracStep + 0.5f);
        // A fraction that rounds up to the next whole carries into it
        // (4.99999 mi is 5.00), or stays on the top step at the maximum.
        if (idx >= Menu::kCountFrac) {
            if (whole < maxWhole()) {
                ++whole;
                idx = 0;
            } else {
                idx = Menu::kCountFrac - 1;
            }
        }
        fracIdx = idx;
        stage = WHOLE;
    }

    void dec()
    {
        if (stage == WHOLE) { if (whole > 0) --whole; }
        else                { if (fracIdx > 0) --fracIdx; }
    }
    void inc()
    {
        if (stage == WHOLE) { if (whole < maxWhole()) ++whole; }
        else                { if (fracIdx + 1u < Menu::kCountFrac) ++fracIdx; }
    }

    bool atFrac() const { return stage == FRAC; }
    void toFrac()  { stage = FRAC; }
    void toWhole() { stage = WHOLE; }

    /// Chosen value in metres.
    float meters() const
    {
        const float units = whole + fracIdx * Menu::kFracStep;
        const float km    = imperial ? SDK::Utils::milesToKm(units) : units;
        return km * 1000.0f;
    }

    void render(TwoTonePicker& p) const
    {
        const bool leftActive = (stage == WHOLE);
        char left[8], right[8], up1[8] = "", up2[8] = "";
        std::snprintf(left, sizeof left, "%02u", whole);
        std::snprintf(right, sizeof right, "%02u", static_cast<unsigned>(fracIdx * hundStep()));

        if (leftActive) {
            if (whole + 1u <= maxWhole()) std::snprintf(up1, sizeof up1, "%02u", whole + 1u);
            if (whole + 2u <= maxWhole()) std::snprintf(up2, sizeof up2, "%02u", whole + 2u);
        } else {
            if (fracIdx + 1u < Menu::kCountFrac)
                std::snprintf(up1, sizeof up1, "%02u", static_cast<unsigned>((fracIdx + 1u) * hundStep()));
            if (fracIdx + 2u < Menu::kCountFrac)
                std::snprintf(up2, sizeof up2, "%02u", static_cast<unsigned>((fracIdx + 2u) * hundStep()));
        }

        p.renderSubtitleSingle(imperial ? T_TEXT_MILES_SUB : T_TEXT_KILOMETERS);
        p.renderValue(leftActive, left, right, ".", up1, up2);
    }
};

// -----------------------------------------------------------------------------
// Time: minutes:seconds. Minute/second ranges + steps come from the Menu.
// -----------------------------------------------------------------------------
template<typename Menu>
struct Time {
    enum Stage { MIN = 0, SEC };

    Stage    stage   = MIN;
    uint16_t minutes = 0;
    uint16_t seconds = 0;

    void seed(uint32_t totalSeconds)
    {
        uint16_t m = static_cast<uint16_t>(totalSeconds / 60u);
        uint16_t s = static_cast<uint16_t>(totalSeconds % 60u);
        if (m > Menu::kMaxMin) m = Menu::kMaxMin;
        s = ((s + Menu::kStepSec / 2u) / Menu::kStepSec) * Menu::kStepSec;
        // Seconds that round up to the next minute carry into it, or stay
        // on the top step at the maximum.
        if (s >= 60u && m < Menu::kMaxMin) {
            ++m;
            s = 0;
        }
        if (s > Menu::kMaxSec) s = Menu::kMaxSec;
        minutes = m;
        seconds = s;
        stage = MIN;
    }

    void dec()
    {
        if (stage == MIN) { if (minutes >= Menu::kStepMin) minutes -= Menu::kStepMin; }
        else              { if (seconds >= Menu::kStepSec) seconds -= Menu::kStepSec; }
    }
    void inc()
    {
        if (stage == MIN) { if (minutes + Menu::kStepMin <= Menu::kMaxMin) minutes += Menu::kStepMin; }
        else              { if (seconds + Menu::kStepSec <= Menu::kMaxSec) seconds += Menu::kStepSec; }
    }

    bool atSec() const { return stage == SEC; }
    void toSec() { stage = SEC; }
    void toMin() { stage = MIN; }

    uint32_t totalSeconds() const { return minutes * 60u + seconds; }

    void render(TwoTonePicker& p) const
    {
        const bool leftActive = (stage == MIN);
        char left[8], right[8], up1[8] = "", up2[8] = "";
        std::snprintf(left, sizeof left, "%02u", minutes);
        std::snprintf(right, sizeof right, "%02u", seconds);

        if (leftActive) {
            if (minutes + Menu::kStepMin <= Menu::kMaxMin)
                std::snprintf(up1, sizeof up1, "%02u", minutes + Menu::kStepMin);
            if (minutes + 2u * Menu::kStepMin <= Menu::kMaxMin)
                std::snprintf(up2, sizeof up2, "%02u", minutes + 2u * Menu::kStepMin);
        } else {
            if (seconds + Menu::kStepSec <= Menu::kMaxSec)
                std::snprintf(up1, sizeof up1, "%02u", seconds + Menu::kStepSec);
            if (seconds + 2u * Menu::kStepSec <= Menu::kMaxSec)
                std::snprintf(up2, sizeof up2, "%02u", seconds + 2u * Menu::kStepSec);
        }

        p.renderSubtitleDual(T_TEXT_MINS, T_TEXT_SECS, leftActive);
        p.renderValue(leftActive, left, right, ":", up1, up2);
    }
};

// -----------------------------------------------------------------------------
// BoundedTime: minutes:seconds between bounds set at run time, seconds in 5 s
// steps. For the Run Alerts pickers (Run/Walk times, pace limits), whose
// bounds come from RunAlerts::pickerBounds() and sit on the 5 s step. A
// minutes step that would cross a bound stops on it.
// -----------------------------------------------------------------------------
struct BoundedTime {
    enum Stage { MIN = 0, SEC };
    static constexpr uint32_t kStepSec = 5;

    Stage    stage    = MIN;
    uint32_t total    = 0;
    uint32_t minTotal = 0;
    uint32_t maxTotal = 0;

    void seed(uint32_t totalSeconds, uint32_t lo, uint32_t hi)
    {
        minTotal = lo;
        maxTotal = hi;
        total    = totalSeconds < lo ? lo : (totalSeconds > hi ? hi : totalSeconds);
        stage    = MIN;
    }
    uint32_t minutes() const { return total / 60u; }
    uint32_t seconds() const { return total % 60u; }

    void dec()
    {
        if (stage == MIN) {
            if (total > minTotal) total = total >= minTotal + 60u ? total - 60u : minTotal;
        } else if (seconds() >= kStepSec && total >= minTotal + kStepSec) {
            total -= kStepSec;
        }
    }
    void inc()
    {
        if (stage == MIN) {
            if (total < maxTotal) total = total + 60u <= maxTotal ? total + 60u : maxTotal;
        } else if (seconds() + kStepSec < 60u && total + kStepSec <= maxTotal) {
            total += kStepSec;
        }
    }
    bool atSec() const { return stage == SEC; }
    void toSec() { stage = SEC; }
    void toMin() { stage = MIN; }
    uint32_t totalSeconds() const { return total; }

    /// @p subLeft / @p subRight: the subtitles (Mins. / Secs., or a pace's
    /// Min/km / Sec). @p insetLeft for a wide left subtitle.
    void render(TwoTonePicker& p, TypedTextId subLeft = T_TEXT_MINS, TypedTextId subRight = T_TEXT_SECS,
                bool insetLeft = false) const
    {
        const bool leftActive = (stage == MIN);
        char left[12], right[12], up1[12] = "", up2[12] = "";
        std::snprintf(left, sizeof left, "%02u", static_cast<unsigned>(minutes()));
        std::snprintf(right, sizeof right, "%02u", static_cast<unsigned>(seconds()));
        // The values above: the next ones a press would reach.
        if (leftActive) {
            const uint32_t maxMin = maxTotal / 60u;
            if (minutes() + 1u <= maxMin) std::snprintf(up1, sizeof up1, "%02u", static_cast<unsigned>(minutes() + 1u));
            if (minutes() + 2u <= maxMin) std::snprintf(up2, sizeof up2, "%02u", static_cast<unsigned>(minutes() + 2u));
        } else {
            for (uint32_t k = 1; k <= 2; ++k) {
                const uint32_t s = seconds() + k * kStepSec;
                if (s < 60u && total + k * kStepSec <= maxTotal) {
                    std::snprintf(k == 1 ? up1 : up2, sizeof up1, "%02u", static_cast<unsigned>(s));
                }
            }
        }
        p.renderSubtitleDual(subLeft, subRight, leftActive, insetLeft);
        p.renderValue(leftActive, left, right, ":", up1, up2);
    }
};

} // namespace PickerLogic

#endif // PICKERLOGIC_HPP
