/**
 ******************************************************************************
 * @file    HeadingFilter.hpp
 * @brief   Smooths a compass bearing and decides when the screen needs it.
 *
 * A bearing is an angle, so it is averaged as a direction and not as a
 * number: the plain mean of 359 and 1 is 180, the opposite way. Each new
 * bearing moves a unit vector part of the way towards it, and the bearing of
 * that vector is the smoothed one.
 *
 * A watch held still still sees its bearing wander by a fraction of a degree,
 * and a rose that follows every reading quivers with it. The filter only
 * reports a new bearing once it has moved by more than the dead band, which
 * is below what anyone reads off the face.
 *
 * Plain arithmetic with no clock, sensor or thread, so it is tested on the
 * host (Tests/Host/apps/Compass).
 ******************************************************************************
 */

#ifndef HEADING_FILTER_HPP
#define HEADING_FILTER_HPP

#include <cmath>

class HeadingFilter
{
public:
    /// How far each reading pulls the smoothed bearing, 0..1.
    static constexpr float kAlpha = 0.3f;

    /// Smallest change, in degrees, that is worth redrawing.
    static constexpr float kDeadBandDeg = 1.0f;

    /// Forget the history: the next reading is taken as it is.
    void reset()
    {
        mHasValue = false;
        mHasReported = false;
    }

    /**
     * @brief   Add a bearing.
     * @param   degrees: Clockwise from north, any range.
     * @retval  'true' when the smoothed bearing moved past the dead band since
     *          it was last reported, or this is the first reading since reset.
     */
    bool add(float degrees)
    {
        const float rad = degrees * kDegToRad;
        const float x = std::sin(rad);
        const float y = std::cos(rad);

        if (!mHasValue) {
            mX = x;
            mY = y;
            mHasValue = true;
        } else {
            mX += kAlpha * (x - mX);
            mY += kAlpha * (y - mY);
        }

        const float now = value();
        if (!mHasReported || difference(now, mReported) >= kDeadBandDeg) {
            mReported = now;
            mHasReported = true;
            return true;
        }
        return false;
    }

    /// The smoothed bearing, degrees in [0, 360).
    float value() const
    {
        if (!mHasValue) {
            return 0.0f;
        }
        return normalize(std::atan2(mX, mY) * kRadToDeg);
    }

    /// The bearing last reported by add(), degrees in [0, 360).
    float reported() const { return mReported; }

    /// The shorter way round between two bearings, degrees in [0, 180].
    static float difference(float a, float b)
    {
        float d = std::fabs(normalize(a) - normalize(b));
        return (d > 180.0f) ? 360.0f - d : d;
    }

    /// Any angle in degrees folded into [0, 360).
    static float normalize(float degrees)
    {
        float d = std::fmod(degrees, 360.0f);
        if (d < 0.0f) {
            d += 360.0f;
        }
        // fmod of a value just under 360 can round up to exactly 360.
        return (d >= 360.0f) ? 0.0f : d;
    }

    /// Eight-point compass label for a bearing in degrees.
    static const char* cardinal(float degrees)
    {
        static const char* const kPoints[] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
        const int index = static_cast<int>((normalize(degrees) + 22.5f) / 45.0f);
        return kPoints[index % 8];
    }

private:
    static constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    static constexpr float kRadToDeg = 180.0f / 3.14159265358979323846f;

    float mX = 0.0f;
    float mY = 1.0f;
    float mReported = 0.0f;
    bool  mHasValue = false;
    bool  mHasReported = false;
};

#endif // HEADING_FILTER_HPP
