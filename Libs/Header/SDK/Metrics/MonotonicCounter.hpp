/**
 * @file MonotonicCounter.hpp
 * @date 06-02-2025
 * @author Denys Saienko <denys.saienko@droid-technologies.com>
 * @brief Monotonic counter template for tracking cumulative metrics
 */

#ifndef SDK_METRICS_MONOTONIC_COUNTER_HPP
#define SDK_METRICS_MONOTONIC_COUNTER_HPP

#include <cstdint>
#include <type_traits>

namespace SDK::Metric {

/**
 * @brief Universal monotonic counter template for activity tracking
 *
 * Tracks cumulative metrics that monotonically increase over time.
 * Suitable for: distance, steps, floors, calories, time duration.
 * NOT suitable for: speed, heart rate, cadence, pace.
 *                   Altitude tracking with ascent/descent accumulation.
 *
 * Provides both active values (excluding pauses) and total values (including pauses).
 * Handles pause/resume to avoid sensor jumps affecting calculations.
 *
 * @tparam T Arithmetic type for counter values (int, uint32_t, float, double, etc.)
 */
template<typename T>
class MonotonicCounter {
    static_assert(std::is_arithmetic<T>::value, "T must be an arithmetic type");

public:
    /**
     * @brief Construct and zero-initialize all state.
     *        Call init() before use.
     */
    MonotonicCounter();

    ~MonotonicCounter() = default;

    /**
     * @brief Initialize the counter and reset all state.
     *        Must be called before add().
     */
    void init();

    /**
     * @brief Reset all accumulated values (total and lap, active and including-pauses).
     */
    void reset();

    /**
     * @brief Close the current lap and start a new one from the current
     *        position, gap-free. Lap values reset to zero; total values are
     *        preserved. Unlike a re-seat on the next sample, no sub-sample
     *        distance is dropped at the lap boundary.
     */
    void resetLap();

    /**
     * @brief Close the current lap as exactly @p span and carry the overshoot
     *        into the next lap.
     *
     * Unlike resetLap(), which re-bases at the next sample and therefore
     * discards whatever was accumulated beyond the lap target, advanceLap()
     * shifts the lap base forward by @p span. The amount already accumulated
     * past @p span becomes the starting value of the new lap, so distance-
     * triggered laps stay pinned to exact multiples of the target instead of
     * drifting by the per-sample overshoot.
     *
     * @param span Lap size to close on, in the counter's value units.
     */
    void advanceLap(T span);

    /**
     * @brief Add new metric measurement.
     *
     * First call after init/reset sets the base point.
     * Subsequent calls with values smaller than the previous are ignored (sensor errors).
     *
     * @param currentValue Current absolute metric value from sensor
     */
    void add(T currentValue);

    /**
     * @brief Get total active value (excluding pauses).
     */
    T getValueActive() const;

    /**
     * @brief Get total value including pauses.
     */
    T getValueTotal() const;

    /**
     * @brief Get current lap active value (excluding pauses).
     */
    T getLapValueActive() const;

    /**
     * @brief Get current lap total value including pauses.
     */
    T getLapValueTotal() const;

    /**
     * @brief Get the most recent value added via add().
     */
    T getCurrent() const;

    /**
     * @brief Pause metric tracking. Active value stops accumulating.
     */
    void pause();

    /**
     * @brief Resume metric tracking after pause.
     *        Adjusts base points to exclude the metric accumulated during the pause.
     */
    void resume();

    /**
     * @brief Returns true if at least one measurement has been added after init/reset.
     */
    bool isValid() const;

    /**
     * @brief Returns true if at least one measurement has been added after last lap reset.
     */
    bool isLapValid() const;

    /**
     * @brief Returns true if counter is currently paused.
     */
    bool isPaused() const;

    /**
     * @brief Last value that counts as activity.
     *
     * The value latched by pause() while paused, otherwise the most recent
     * value added. A pause that is never resumed is not part of the activity,
     * so this is where the activity ends.
     */
    T getEndValue() const;

    /**
     * @brief Span fed into the total since an unresumed pause; T{} while running.
     *
     * add() keeps feeding the total across a pause, so this is the tail to trim
     * from an elapsed span that ends at getEndValue().
     */
    T getTrailingPause() const;

    template<class Archive> void sessionFields(Archive& a) {
        a(mValueActive, mValueTotal, mLapValueActive, mLapValueTotal);
        a(mBaseValue, mBaseValueTotal, mLapBaseValue, mLapBaseValueTotal);
        a(mLastValidValue, mPauseStartValue, mIsInitialized, mIsPaused);
        a(mHasData, mHasLapData);
    }

    // A newly subscribed cumulative sensor may restart at any value.
    void rebaseNextSample() { mRebase = true; }

private:
    bool mRebase = false;
    T    mValueActive;        /* Accumulated active value from start (excluding pauses) */
    T    mValueTotal;         /* Accumulated total value from start (including pauses) */
    T    mLapValueActive;     /* Accumulated active value for current lap */
    T    mLapValueTotal;      /* Accumulated total value for current lap */
    T    mBaseValue;          /* Sensor base for active accumulation */
    T    mBaseValueTotal;     /* Sensor base for total accumulation */
    T    mLapBaseValue;       /* Sensor base for lap active accumulation */
    T    mLapBaseValueTotal;  /* Sensor base for lap total accumulation */
    T    mLastValidValue;     /* Last accepted sensor value */
    T    mPauseStartValue;    /* Sensor value at the moment pause() was called */
    bool mIsInitialized;      /* True after init() has been called */
    bool mIsPaused;           /* True while tracking is paused */
    bool mHasData;            /* True after the first add() since init/reset */
    bool mHasLapData;         /* True after the first add() since last resetLap() */
};

// Template implementation

template<typename T>
MonotonicCounter<T>::MonotonicCounter()
    : mValueActive(T{})
    , mValueTotal(T{})
    , mLapValueActive(T{})
    , mLapValueTotal(T{})
    , mBaseValue(T{})
    , mBaseValueTotal(T{})
    , mLapBaseValue(T{})
    , mLapBaseValueTotal(T{})
    , mLastValidValue(T{})
    , mPauseStartValue(T{})
    , mIsInitialized(false)
    , mIsPaused(false)
    , mHasData(false)
    , mHasLapData(false)
{
}

template<typename T>
void MonotonicCounter<T>::init()
{
    mValueActive       = T{};
    mValueTotal        = T{};
    mLapValueActive    = T{};
    mLapValueTotal     = T{};
    mBaseValue         = T{};
    mBaseValueTotal    = T{};
    mLapBaseValue      = T{};
    mLapBaseValueTotal = T{};
    mLastValidValue    = T{};
    mPauseStartValue   = T{};
    mIsInitialized     = true;
    mIsPaused          = false;
    mHasData           = false;
    mHasLapData        = false;
}

template<typename T>
void MonotonicCounter<T>::reset()
{
    mRebase = false;
    mValueActive       = T{};
    mValueTotal        = T{};
    mLapValueActive    = T{};
    mLapValueTotal     = T{};
    mBaseValue         = T{};
    mBaseValueTotal    = T{};
    mLapBaseValue      = T{};
    mLapBaseValueTotal = T{};
    mLastValidValue    = T{};
    mPauseStartValue   = T{};
    mIsPaused          = false;
    mHasData           = false;
    mHasLapData        = false;
}

template<typename T>
void MonotonicCounter<T>::resetLap()
{
    // Close the current lap exactly where it stands and start the next lap
    // there, with no gap: advance each lap base by the amount this lap already
    // consumed (active and includes-pauses independently, so pauses stay
    // correct). The old approach zeroed the base and re-seated on the *next*
    // sample, which dropped the sub-sample sliver between the lap event and the
    // following sample. Base stays seated (mHasLapData untouched), so add()
    // keeps accumulating contiguously.
    mLapBaseValue      = mLapBaseValue      + mLapValueActive;
    mLapBaseValueTotal = mLapBaseValueTotal + mLapValueTotal;
    mLapValueActive    = T{};
    mLapValueTotal     = T{};
}

template<typename T>
void MonotonicCounter<T>::advanceLap(T span)
{
    // Never advance past what the lap has accumulated: a span larger than the
    // current lap value would drive the accumulators negative. Callers close on
    // a target they have already reached (getLapValueActive() >= span), so this
    // only guards against future misuse. Clamping to the active value keeps the
    // total non-negative too, since the active value never exceeds the total.
    if (span > mLapValueActive) {
        span = mLapValueActive;
    }
    // Move the lap base forward by exactly `span`; the excess already covered
    // this lap (the overshoot past the target) rolls into the new lap so lap
    // boundaries never drift. Base stays seated, so add() keeps accumulating
    // instead of re-seating on the next sample.
    mLapValueActive    = mLapValueActive    - span;
    mLapValueTotal     = mLapValueTotal     - span;
    mLapBaseValue      = mLapBaseValue      + span;
    mLapBaseValueTotal = mLapBaseValueTotal + span;
}

template<typename T>
void MonotonicCounter<T>::add(T currentValue)
{
    if (!mIsInitialized) {
        return;
    }

    if (mRebase) {
        mRebase = false;
        mBaseValue = currentValue - mValueActive;
        mBaseValueTotal = currentValue - mValueTotal;
        mLapBaseValue = currentValue - mLapValueActive;
        mLapBaseValueTotal = currentValue - mLapValueTotal;
        mLastValidValue = mPauseStartValue = currentValue;
        mHasData = true;
        return;
    }

    // Seat the base on the first sample. Keyed off mHasData, not the values:
    // a first sample equal to T{} (e.g. distance starting at 0) would otherwise
    // keep the value-sentinel true and re-seat on the next call, dropping the
    // first real movement. This also seats the lap base; resetLap()/advanceLap()
    // keep the lap base seated afterwards, so there is no separate re-seat path.
    if (!mHasData) {
        mBaseValue         = currentValue;
        mBaseValueTotal    = currentValue;
        mLapBaseValue      = currentValue;
        mLapBaseValueTotal = currentValue;
        mLastValidValue    = currentValue;
        mHasData           = true;
        mHasLapData        = true;
        return;
    }

    if (currentValue < mLastValidValue) {
        return;
    }

    mValueTotal    = currentValue - mBaseValueTotal;
    mLapValueTotal = currentValue - mLapBaseValueTotal;

    if (mIsPaused) {
        mLastValidValue = currentValue;
        return;
    }

    mValueActive    = currentValue - mBaseValue;
    mLapValueActive = currentValue - mLapBaseValue;
    mLastValidValue = currentValue;
}

template<typename T>
T MonotonicCounter<T>::getValueActive() const { return mValueActive; }

template<typename T>
T MonotonicCounter<T>::getValueTotal() const { return mValueTotal; }

template<typename T>
T MonotonicCounter<T>::getLapValueActive() const { return mLapValueActive; }

template<typename T>
T MonotonicCounter<T>::getLapValueTotal() const { return mLapValueTotal; }

template<typename T>
T MonotonicCounter<T>::getCurrent() const { return mLastValidValue; }

template<typename T>
void MonotonicCounter<T>::pause()
{
    if (!mIsInitialized || mIsPaused) {
        return;
    }
    mIsPaused        = true;
    mPauseStartValue = mLastValidValue;
}

template<typename T>
void MonotonicCounter<T>::resume()
{
    if (!mIsInitialized || !mIsPaused) {
        return;
    }
    T pauseOffset  = mLastValidValue - mPauseStartValue;
    mBaseValue     = mBaseValue    + pauseOffset;
    mLapBaseValue  = mLapBaseValue + pauseOffset;
    mIsPaused      = false;
}

template<typename T>
bool MonotonicCounter<T>::isValid() const { return mHasData; }

template<typename T>
bool MonotonicCounter<T>::isLapValid() const { return mHasLapData; }

template<typename T>
bool MonotonicCounter<T>::isPaused() const { return mIsPaused; }

template<typename T>
T MonotonicCounter<T>::getEndValue() const
{
    return mIsPaused ? mPauseStartValue : mLastValidValue;
}

template<typename T>
T MonotonicCounter<T>::getTrailingPause() const
{
    return mLastValidValue - getEndValue();
}

}  // namespace SDK::Metric

#endif // SDK_METRICS_MONOTONIC_COUNTER_HPP
