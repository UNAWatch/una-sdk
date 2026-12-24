/**
 ******************************************************************************
 * @file    NapSession.hpp
 * @brief   One nap: its length, the alarm at the end, snoozes and the tally.
 *
 * Plain arithmetic on a millisecond clock with no sensor, thread or message,
 * so it is tested on the host (Tests/Host/apps/Nap). Times are compared as
 * signed differences, so the 49-day wrap of a 32-bit tick changes nothing.
 ******************************************************************************
 */

#ifndef NAP_SESSION_HPP
#define NAP_SESSION_HPP

#include <cstdint>

class NapSession
{
public:
    enum class State : uint8_t {
        Idle = 0,   ///< No nap: the length is being chosen.
        Napping,    ///< Counting down to the alarm.
        Ringing,    ///< The alarm is going off.
        Done,       ///< Ended by the user; the tally is ready.
    };

    /// Lengths offered, minutes. The first nap of the app starts at kDefaultIndex.
    static constexpr uint16_t kPresetsMin[] = { 10, 15, 20, 25, 30, 45, 60, 90 };
    static constexpr uint8_t  kPresetCount  = sizeof(kPresetsMin) / sizeof(kPresetsMin[0]);
    static constexpr uint8_t  kDefaultIndex = 2;    // 20 min

    /// How much a snooze adds, minutes.
    static constexpr uint16_t kSnoozeMin = 5;

    /// How long the alarm rings unanswered before the nap ends by itself, ms.
    static constexpr uint32_t kRingTimeoutMs = 5 * 60 * 1000;

    State state() const { return mState; }

    /// Begin a nap of @p minutes at @p nowMs. Ignored unless idle or done.
    bool start(uint32_t nowMs, uint16_t minutes)
    {
        if (mState == State::Napping || mState == State::Ringing || minutes == 0) {
            return false;
        }
        mState      = State::Napping;
        mStartMs    = nowMs;
        mLegStartMs = nowMs;
        mEndMs      = nowMs + static_cast<uint32_t>(minutes) * 60000u;
        mPlannedMin = minutes;
        mSnoozes    = 0;
        mNappedMin  = 0;
        return true;
    }

    /**
     * @brief   Advance to @p nowMs.
     * @retval  'true' on the tick the alarm starts ringing, so the caller
     *          raises it once.
     */
    bool tick(uint32_t nowMs)
    {
        if (mState == State::Napping && reached(nowMs, mEndMs)) {
            mState  = State::Ringing;
            mRingMs = nowMs;
            return true;
        }
        if (mState == State::Ringing && reached(nowMs, mRingMs + kRingTimeoutMs)) {
            finish(nowMs);
        }
        return false;
    }

    /// Ring again in kSnoozeMin minutes. Only while ringing.
    bool snooze(uint32_t nowMs)
    {
        if (mState != State::Ringing) {
            return false;
        }
        mState = State::Napping;
        mLegStartMs = nowMs;
        mEndMs = nowMs + static_cast<uint32_t>(kSnoozeMin) * 60000u;
        ++mSnoozes;
        return true;
    }

    /// End the nap, ringing or not, and keep the tally.
    bool stop(uint32_t nowMs)
    {
        if (mState != State::Napping && mState != State::Ringing) {
            return false;
        }
        finish(nowMs);
        return true;
    }

    /// Back to choosing a length.
    void clear() { mState = State::Idle; }

    /// Whether the nap holds the watch quiet: from start until it ends.
    bool isActive() const { return mState == State::Napping || mState == State::Ringing; }

    /// Milliseconds to the alarm while napping, else 0.
    uint32_t remainingMs(uint32_t nowMs) const
    {
        if (mState != State::Napping || reached(nowMs, mEndMs)) {
            return 0;
        }
        return mEndMs - nowMs;
    }

    uint32_t endMs() const { return mEndMs; }
    /// Length of the current countdown, ms: the nap itself, or the last snooze.
    uint32_t legMs() const { return mEndMs - mLegStartMs; }
    uint32_t startMs() const { return mStartMs; }
    uint16_t plannedMin() const { return mPlannedMin; }
    uint8_t  snoozes() const { return mSnoozes; }
    /// Whole minutes from start to the end of the nap; set once it is done.
    uint16_t nappedMin() const { return mNappedMin; }

    /// The preset index after moving @p step places, held to the list's ends.
    static uint8_t stepPreset(uint8_t index, int step)
    {
        int next = static_cast<int>(index) + step;
        if (next < 0) {
            next = 0;
        }
        if (next >= kPresetCount) {
            next = kPresetCount - 1;
        }
        return static_cast<uint8_t>(next);
    }

private:
    static bool reached(uint32_t nowMs, uint32_t atMs)
    {
        return static_cast<int32_t>(nowMs - atMs) >= 0;
    }

    void finish(uint32_t nowMs)
    {
        mState = State::Done;
        mNappedMin = static_cast<uint16_t>((nowMs - mStartMs + 30000u) / 60000u);
    }

    State    mState      = State::Idle;
    uint32_t mStartMs    = 0;
    uint32_t mLegStartMs = 0;   ///< Start of the current countdown (nap or snooze)
    uint32_t mEndMs      = 0;
    uint32_t mRingMs     = 0;
    uint16_t mPlannedMin = 0;
    uint16_t mNappedMin  = 0;
    uint8_t  mSnoozes    = 0;
};

#endif // NAP_SESSION_HPP
