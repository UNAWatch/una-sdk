/*******************************************************************************
 * @file   Odometer.hpp
 * @brief  Oval: GPS distance as the run counts it. The kernel's GPS_DISTANCE
 *         deltas, each cut to maxSpeedMps over the time it took; with no
 *         kernel distance, the steps between good positions. A step across
 *         a pause counts only its share before the pause and after the
 *         resume, and nothing counts while paused.
 *
 *         The Session keeps one for the run: the road's distance, and a
 *         track's until a model of it is in use (Tracker::update()).
 *
 *         No heap, no exceptions, no SDK headers. Not thread-safe.
 ******************************************************************************/

#ifndef OVAL_ODOMETER_HPP
#define OVAL_ODOMETER_HPP

#include "Oval/LocalFrame.hpp"
#include "Oval/PauseLog.hpp"
#include "Oval/Sample.hpp"

#include <cstdint>

namespace Oval {

class Odometer {
public:
    void reset() noexcept { *this = Odometer(); }

    /** A step's speed cap runs over the time since the distance last moved,
     *  up to this much before the step's start. */
    static constexpr int32_t kCapSlackMs = 2000;

    /** A reading. good: its position p (any local frame, the same each
     *  time) can be used. pauses: the run's recent pauses, the one in force
     *  included; each step counts its share outside them. paused: whether the
     *  run is paused now (the share already says so). */
    void add(const Sample& s, bool good, Vec2 p, const PauseLog& pauses, bool paused, float maxSpeedMps) noexcept;

    /** The frame the positions are in moved by d (its new origin in the old
     *  frame). */
    void shift(Vec2 d) noexcept { mStepP = mStepP - d; }

    double metres() const noexcept { return mM; }

private:
    double   mM        = 0.0;
    bool     mHaveGps  = false;
    float    mLastGps  = 0.0f;
    uint32_t mLastGpsT = 0;  ///< When the distance last moved, or the last reading with a fix: the share's start
    uint32_t mLastMoveT = 0; ///< When the distance last moved: the speed cap's start
    bool     mHaveStep = false;
    bool     mStepSpansGpsStart = false; ///< The position step began before the distance's first value
    Vec2     mStepP;
    uint32_t mStepT    = 0;
    bool     mHaveT    = false;
    uint32_t mLastT    = 0; ///< The last reading's time
};

} // namespace Oval

#endif // OVAL_ODOMETER_HPP
