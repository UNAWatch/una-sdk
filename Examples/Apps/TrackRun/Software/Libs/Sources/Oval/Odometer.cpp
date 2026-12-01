/*******************************************************************************
 * @file   Odometer.cpp
 * @brief  Oval: GPS distance as the run counts it. See Odometer.hpp.
 ******************************************************************************/

#include "Oval/Odometer.hpp"

#include <cmath>

namespace Oval {

namespace {

/** A step of distance, cut to maxSpeed over the time it took. */
inline float limitStep(float d, int32_t dtMs, float maxSpeedMps) noexcept
{
    if (!(d > 0.0f) || dtMs <= 0) {
        return 0.0f;
    }
    const float maxStep = maxSpeedMps * static_cast<float>(dtMs) * 0.001f;
    return d < maxStep ? d : maxStep;
}

} // namespace

void Odometer::add(const Sample& s, bool good, Vec2 p, const PauseLog& pauses, bool paused, float maxSpeedMps) noexcept
{
    float    delta = 0.0f;
    bool     have  = false;
    uint32_t fromT = s.tMs; // where the step began
    if (std::isfinite(s.gpsDistM)) {
        if (mHaveGps) {
            // The step began when the distance last moved, or at the last
            // reading with a fix: through a dropout it stays put while the
            // runner runs on, and the next fix adds the way since; with a fix
            // and no move, the runner stood there.
            // The cap is over the time since the distance last moved (the
            // distance comes on a tick of its own, so a reading can see no
            // move and the next two steps), but no more than kCapSlackMs
            // before the step's start: a jump after standing still is cut.
            const float d = s.gpsDistM - mLastGps;
            fromT         = mLastGpsT;
            if (d != 0.0f) {
                const int32_t moveMs = msDiff(s.tMs, mLastMoveT);
                const int32_t mostMs = msDiff(s.tMs, mLastGpsT) + kCapSlackMs;
                delta      = limitStep(d, moveMs < mostMs ? moveMs : mostMs, maxSpeedMps);
                mLastMoveT = s.tMs;
            }
            if (d != 0.0f || s.fix) {
                mLastGpsT = s.tMs;
            }
            have = true;
            if (!good && mStepSpansGpsStart && mHaveStep) {
                // Still within the step from before the distance's first
                // value: the positions count all of it at the next good
                // reading, this part of the distance's way included.
                have  = false;
                delta = 0.0f;
            } else if (!good) {
                mHaveStep = false; // counted to here: a position step starts afresh
            }
        } else {
            // The distance's first value: it counts from here, and a position
            // step since the last good reading is still to count (it spans
            // the time before this value, which the distance does not).
            mLastGpsT  = s.tMs;
            mLastMoveT = s.tMs;
            mStepSpansGpsStart = mHaveStep;
        }
        mHaveGps = true;
        mLastGps = s.gpsDistM;
    } else {
        mHaveGps = false;
    }
    if (good) {
        if (mStepSpansGpsStart && mHaveStep) {
            // The step from a good reading before the distance's first value:
            // the positions cover all of it, the distance only its end.
            have  = false;
            delta = 0.0f;
            fromT = s.tMs;
        }
        mStepSpansGpsStart = false;
        if (!have && mHaveStep) {
            delta = limitStep(length(p - mStepP), msDiff(s.tMs, mStepT), maxSpeedMps);
            have  = true;
            fromT = mStepT;
        }
        mHaveStep = true;
        mStepP    = p;
        mStepT    = s.tMs;
    }
    // A step across a pause counts only its active share (with no reading in
    // the pause, its movement would otherwise count).
    if (have) {
        delta *= pauses.activeShare(fromT, s.tMs);
    }
    mHaveT = true;
    mLastT = s.tMs;
    // A step that ends in a pause counts only the part before the pause
    // began (the active share above); one wholly inside it, nothing.
    (void)paused;
    if (have) {
        mM += static_cast<double>(delta);
    }
}

} // namespace Oval
