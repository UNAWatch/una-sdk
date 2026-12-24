/**
 ******************************************************************************
 * @file    AltitudeTracker.hpp
 * @brief   Climb, descent, range and vertical speed from barometric altitude.
 *
 * Barometric altitude is smooth but not still: a watch on a table wanders by
 * a metre or so as the air moves. Summing every small step would count that
 * wander as climbing, so ascent and descent are only counted once the
 * altitude has moved by more than kStepM from the last point counted. Real
 * climbs are made of many such steps and lose nothing to it.
 *
 * Vertical speed is the change over the last kRateWindowMs, from samples kept
 * kRateSlotMs apart, so a single noisy sample cannot make a spike of it.
 *
 * When the sea-level reference changes (the phone sends a known altitude) the
 * same air reads at a different altitude. shift() moves everything kept by
 * that amount, so a recalibration is neither climbing nor vertical speed.
 *
 * Plain arithmetic with no clock, sensor or thread, so it is tested on the
 * host (Tests/Host/apps/ABC).
 ******************************************************************************
 */

#ifndef ALTITUDE_TRACKER_HPP
#define ALTITUDE_TRACKER_HPP

#include <cmath>
#include <cstdint>

class AltitudeTracker
{
public:
    /// The standard atmosphere's sea-level pressure, Pa.
    static constexpr float kStandardSeaLevelPa = 101325.0f;

    /**
     * @brief   Altitude of a pressure against a sea-level reference (ISA).
     * @param   pressurePa: Station pressure, Pa.
     * @param   seaLevelPa: Sea-level reference (QNH), Pa.
     * @retval  Metres; NaN if either pressure is not a positive number.
     */
    static float altitudeM(float pressurePa, float seaLevelPa)
    {
        if (!(pressurePa > 0.0f) || !(seaLevelPa > 0.0f)) {
            return std::nanf("");
        }
        return 44330.0f * (1.0f - std::pow(pressurePa / seaLevelPa, 1.0f / 5.255877f));
    }

    /// Smallest change counted as climbing or descending, metres.
    static constexpr float kStepM = 3.0f;

    /// Vertical speed is taken over this much history, ms.
    static constexpr uint32_t kRateWindowMs = 60000;

    /// Spacing of the samples the vertical speed is taken from, ms.
    static constexpr uint32_t kRateSlotMs = 5000;

    /// Forget everything: the next sample starts a new session.
    void reset()
    {
        mHasValue = false;
        mAscentM = 0.0f;
        mDescentM = 0.0f;
        mSlotCount = 0;
        mSlotHead = 0;
    }

    /// Zero climb, descent and range from the current altitude, which is kept
    /// on screen; the vertical speed keeps its history.
    void resetTotals()
    {
        mAscentM = 0.0f;
        mDescentM = 0.0f;
        mAnchorM = mCurrentM;
        mMinM = mCurrentM;
        mMaxM = mCurrentM;
    }

    /**
     * @brief   Add an altitude sample.
     * @param   altitudeM: Metres. A non-finite value is ignored.
     * @param   timeMs: When it was taken; any monotonic millisecond clock.
     */
    void add(float altitudeM, uint32_t timeMs)
    {
        if (!std::isfinite(altitudeM)) {
            return;
        }

        if (!mHasValue) {
            mHasValue = true;
            mCurrentM = altitudeM;
            mAnchorM = altitudeM;
            mMinM = altitudeM;
            mMaxM = altitudeM;
            pushSlot(altitudeM, timeMs);
            return;
        }

        mCurrentM = altitudeM;
        if (altitudeM < mMinM) {
            mMinM = altitudeM;
        }
        if (altitudeM > mMaxM) {
            mMaxM = altitudeM;
        }

        const float step = altitudeM - mAnchorM;
        if (step >= kStepM) {
            mAscentM += step;
            mAnchorM = altitudeM;
        } else if (step <= -kStepM) {
            mDescentM -= step;
            mAnchorM = altitudeM;
        }

        const Slot &last = mSlots[(mSlotHead + kSlots - 1) % kSlots];
        if (static_cast<uint32_t>(timeMs - last.timeMs) >= kRateSlotMs) {
            pushSlot(altitudeM, timeMs);
        }
    }

    /**
     * @brief   Move everything kept by @p deltaM, for a new sea-level reference.
     * @details The current altitude, the point steps are counted from, the
     *          range and the vertical speed's history all move, so the next
     *          sample continues from where the user is and the change of
     *          reference counts as neither climb nor descent.
     */
    void shift(float deltaM)
    {
        if (!mHasValue || !std::isfinite(deltaM)) {
            return;
        }
        mCurrentM += deltaM;
        mAnchorM += deltaM;
        mMinM += deltaM;
        mMaxM += deltaM;
        for (uint32_t i = 0; i < mSlotCount; ++i) {
            mSlots[(mSlotHead + kSlots - 1 - i) % kSlots].altitudeM += deltaM;
        }
    }

    bool  hasValue() const { return mHasValue; }
    float current() const { return mCurrentM; }
    float minimum() const { return mMinM; }
    float maximum() const { return mMaxM; }
    float ascent() const { return mAscentM; }
    float descent() const { return mDescentM; }

    /**
     * @brief   Vertical speed in metres per minute.
     * @param   rate: Set when this returns true.
     * @retval  'false' until there is at least half a window of history.
     */
    bool verticalSpeed(float &rate) const
    {
        if (mSlotCount < 2) {
            return false;
        }
        const Slot &newest = mSlots[(mSlotHead + kSlots - 1) % kSlots];
        // The oldest slot still inside the window: after a gap in the
        // samples, older ones would stretch the rate over more than a minute.
        uint32_t back = mSlotCount;
        while (back > 1 &&
               newest.timeMs - mSlots[(mSlotHead + kSlots - back) % kSlots].timeMs > kRateWindowMs) {
            --back;
        }
        if (back < 2) {
            return false;
        }
        const Slot &oldest = mSlots[(mSlotHead + kSlots - back) % kSlots];
        const uint32_t span = newest.timeMs - oldest.timeMs;
        if (span < kRateWindowMs / 2) {
            return false;
        }
        rate = (newest.altitudeM - oldest.altitudeM) * 60000.0f / static_cast<float>(span);
        return true;
    }

private:
    struct Slot {
        float    altitudeM;
        uint32_t timeMs;
    };

    /// One more than a window's worth, so a full window is always available.
    static constexpr uint32_t kSlots = kRateWindowMs / kRateSlotMs + 1;

    void pushSlot(float altitudeM, uint32_t timeMs)
    {
        mSlots[mSlotHead] = {altitudeM, timeMs};
        mSlotHead = (mSlotHead + 1) % kSlots;
        if (mSlotCount < kSlots) {
            ++mSlotCount;
        }
    }

    Slot     mSlots[kSlots] {};
    uint32_t mSlotHead = 0;
    uint32_t mSlotCount = 0;

    bool  mHasValue = false;
    float mCurrentM = 0.0f;
    float mAnchorM = 0.0f;
    float mMinM = 0.0f;
    float mMaxM = 0.0f;
    float mAscentM = 0.0f;
    float mDescentM = 0.0f;
};

#endif // ALTITUDE_TRACKER_HPP
