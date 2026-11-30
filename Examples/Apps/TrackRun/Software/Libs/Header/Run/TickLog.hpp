/*******************************************************************************
 * @file   TickLog.hpp
 * @brief  Run: the altitude and climb of each recent second of the run, for a
 *         track joined some time back.
 *
 *         One entry per active 1 Hz tick: its time on the sensor clock, the
 *         altitude written to the record and the run's effective ascent and
 *         descent so far (counted only off the track). Paused ticks are not
 *         logged. When the elevation hold begins, the climb since the
 *         Session's join time is backed out (since()) and the altitude from
 *         there is held at the join's (flattenFrom()).
 *
 *         Ascent and descent are kept in decimetres modulo 65536: the climb
 *         since a tick is right up to 6.5 km.
 *
 *         How far back the join time is when the hold begins:
 *         - A join the Session notices: the join point is at most
 *           kJoinScan + kJoinExtend (112) ring points back from the newest,
 *           one every Config::ringSpacingM (3 m) of GPS distance, and the
 *           entry at most 3 s before it: about 340 m of running, under five
 *           minutes at a walk (1.2 m/s).
 *         - A lane set, or Start, on a track not stored: the hold begins at
 *           the first fit that passes, at Config::calRejectLaps (3) laps of
 *           coverage at the latest: about 1,360 m in lane 8.
 *         900 ticks hold the second down to about 1.5 m/s (11:00/km), and the
 *         first three times over. A join further back than the oldest tick kept
 *         backs out the climb from that tick: the climb before it stays.
 *
 *         Plain C++, no SDK headers, no heap.
 ******************************************************************************/

#ifndef RUN_TICK_LOG_HPP
#define RUN_TICK_LOG_HPP

#include <cstdint>

namespace Run {

class TickLog {
public:
    static constexpr uint16_t kSize = 900; ///< 15 minutes of ticks

    void reset() noexcept
    {
        mHead  = 0;
        mCount = 0;
    }

    /** An active tick. Ticks not after the newest are ignored. */
    void add(uint32_t tMs, float altM, float ascentM, float descentM) noexcept;

    /** The ascent and descent gained since tMs (from the last tick at or
     *  before it, else the oldest tick kept, to the newest), and the altitude
     *  at that tick. False if the log is empty. */
    bool since(uint32_t tMs, float& ascentM, float& descentM, float& altM) const noexcept;

    /** From tMs on, ascent and descent stay what they were at tMs, and the
     *  altitude is altM: a track joined some seconds back holds its
     *  elevation back to where the runner joined it. */
    void flattenFrom(uint32_t tMs, float altM) noexcept;

    uint16_t count() const noexcept { return mCount; }

private:
    struct Entry {
        uint32_t tMs;
        uint16_t ascDm;  ///< Effective ascent so far, dm, modulo 65536
        uint16_t descDm;
        float    altM;
    };
    static_assert(sizeof(Entry) == 12, "a tick is 12 bytes");

    const Entry& back(uint16_t b) const noexcept { return mE[(mHead + kSize - 1u - b) % kSize]; }
    Entry&       back(uint16_t b) noexcept { return mE[(mHead + kSize - 1u - b) % kSize]; }
    /** The newest tick at or before tMs, else the oldest kept. mCount > 0. */
    uint16_t atOrBefore(uint32_t tMs) const noexcept;

    Entry    mE[kSize] = {};
    uint16_t mHead  = 0;
    uint16_t mCount = 0;
};

} // namespace Run

#endif // RUN_TICK_LOG_HPP
