/*******************************************************************************
 * @file   Tracker.hpp
 * @brief  Oval: the distance run on one track. The service uses
 *         Oval::Session, which owns a Tracker for each visit to a track and
 *         counts the road between (Session.hpp).
 *
 *         The distance is GPS distance (the Session's odometer, as on the
 *         road) until a model of the track is in use, and from then on the
 *         way along the runner's lane line, reading by reading. What was
 *         measured before is kept as it was.
 *
 *         Modes:
 *           Calibrating  no model yet: GPS distance, while calibration
 *                        collects points.
 *           Calibrated   a model is in use: the fitted one (the first fit
 *                        that passes the checks locks the calibration), or a
 *                        stored one (once it is lined up with the day's GPS).
 *                        Each reading is placed on the runner's lane line.
 *           NotStandard  calibration found the track is not a standard 400 m
 *                        track: GPS distance from then on.
 *
 *         On the line, each reading is snapped to the lane line, and the way
 *         along the line from the last reading counted is added, whichever
 *         way the runner went: running the track either way round, turning
 *         and going back all count as run. A gap in the readings is bridged
 *         with the odometer's distance over it. Off the track (beyond the
 *         lanes by offLanesM) nothing is credited, and after offTrackMs
 *         hasLeft() says so (the Session ends the visit); back on, the GPS
 *         distance meanwhile is credited, as after a pause. A slowly varying
 *         offset between GPS and the model is tracked.
 *
 *         Stored tracks: a supplied model is first lined up with the day's
 *         GPS (a free 2D offset over roughly the first bend), which also
 *         checks whether it is the right track.
 *         Calibration runs in the background, and storeOutcome() says at
 *         the end what the visit means for the store. The lane is the
 *         runner's: setLane().
 *
 *         Calls:
 *           Start:           start(tMs, lane, table [, &storedModel])
 *           each reading:    events = update(sample, odometerM)
 *           pause menu:      pause(tMs), resume(tMs), setLane(lane)
 *           Stop:            storeOutcome()
 *
 *         No heap, no exceptions, no SDK headers. Not thread-safe.
 ******************************************************************************/

#ifndef OVAL_TRACKER_HPP
#define OVAL_TRACKER_HPP

#include "Oval/Calibrator.hpp"
#include "Oval/Config.hpp"
#include "Oval/LaneTable.hpp"
#include "Oval/LocalFrame.hpp"
#include "Oval/PauseLog.hpp"
#include "Oval/Sample.hpp"
#include "Oval/TrackModel.hpp"
#include "Oval/TrackStore.hpp"

#include <cstdint>

namespace Oval {

class Tracker {
public:
    enum class Mode : uint8_t { Calibrating, Calibrated, NotStandard };

    /** How far calibration has got. */
    enum class CalStage : uint8_t {
        None,        ///< No fit has locked
        Locked,      ///< A fit passed: model() can be stored
        Supplied,    ///< A stored model was given at Start
        Rejected,    ///< Not a standard track
    };

    enum class EventType : uint8_t {
        CalibrationLocked,      ///< A fit passed the checks
        CalibrationRejected,    ///< Not a standard track
        ModeChanged,            ///< mode is the new mode
    };

    struct Event {
        EventType type   = EventType::ModeChanged;
        uint32_t  tMs    = 0;    ///< The reading
        float     totalM = 0.0f; ///< Distance then
        Mode      mode   = Mode::Calibrating;
    };

    /** How lining a stored track up with the day's GPS went. */
    struct Alignment {
        bool     supplied   = false; ///< A stored model was given at Start
        bool     aligning   = false; ///< Still lining up
        bool     done       = false; ///< Lined up; drift tracking has taken over
        bool     abandoned  = false; ///< Not this track (a wrong pick): calibrating from scratch
        float    endM       = 0.0f;  ///< Distance when it ended
        uint32_t endTMs     = 0;     ///< and when
        float    scaleM     = 0.0f;  ///< Robust residual scale of the points against the aligned model
        Vec2     offset;             ///< The offset found
        // A stored track turned from this one is another track
        float    turnDeg    = 0.0f;  ///< The turn that lines the stored track up best, latest
        float    turnSeDeg  = 0.0f;  ///< and its standard error
        bool     turned     = false; ///< Dropped as turned: another track beside this one
        bool     confirmed  = false; ///< The visit's first fit agreed with it (or no fit could)
        uint8_t  confirmedBy = 0;    ///< 1 the first fit, 2 calibration laps with no fit, 3 a rejected fit,
                                     ///< 4 the run's own fit (confirmOwnFit)
        float    dropM      = 0.0f;  ///< Distance when dropped as turned
    };

    /** The stored track in use is still to be confirmed by the visit's
     *  first fit. */
    bool storedUnconfirmed() const noexcept
    {
        return mAlign.supplied && !mAlign.abandoned && !mAlign.confirmed;
    }

    /** The model supplied at start() is the run's own fit (a track not
     *  stored, visited earlier in the run), not a stored track: it cannot be
     *  a turned neighbour, so it needs no confirming. Call after start(). */
    void confirmOwnFit() noexcept
    {
        if (mAlign.supplied && !mAlign.abandoned) {
            mAlign.confirmed   = true;
            mAlign.confirmedBy = 4;
        }
    }

    /** The visit's locked fit against the stored track. */
    struct VisitCheck {
        bool               done       = false;
        float              headingDeg = 0.0f; ///< Heading difference
        float              radiusM    = 0.0f; ///< R difference
        float              centreM    = 0.0f; ///< Centre difference, the day's offset removed
        float              scaleRatio = 0.0f; ///< Stored track's scale on the visit's points / the visit's own
        StoreOutcome::Kind kind       = StoreOutcome::Kind::None; ///< Updated, Replaced or Unchanged
    };

    static constexpr uint8_t kMaxEvents = 8;

    struct Events {
        uint8_t count = 0;
        Event   items[kMaxEvents];
    };

    explicit Tracker(const Config& cfg = Config()) noexcept;

    void          setConfig(const Config& cfg) noexcept;
    const Config& config() const noexcept { return mCfg; }
    void          reset() noexcept;

    /** Start of the visit. With a supplied model (a stored track, with its
     *  latitude and longitude) it is lined up with the day's GPS over
     *  roughly the first bend, then measured on. */
    bool start(uint32_t tMs, uint8_t lane, const LaneTable& table,
               const TrackModel* supplied = nullptr) noexcept;

    /** A reading, with the Session's odometer then: the GPS distance run so
     *  far (it leaves paused time out and covers readings with no fix). */
    Events update(const Sample& s, float odometerM) noexcept;

    /** The odometer now, before the first reading: that reading's step is
     *  then the visit's (a visit begun between readings). */
    void seedOdometer(float odometerM) noexcept
    {
        mHaveOdo  = true;
        mLastOdo  = odometerM;
    }

    /** The stored track supplied is a wrong pick, as the caller judged from
     *  where the runner is: dropped as lining up drops one (alignment()
     *  says abandoned), if it is still being lined up. */
    Events dropStoredPick(uint32_t tMs) noexcept;

    void pause(uint32_t tMs) noexcept;
    void resume(uint32_t tMs) noexcept;

    /** Readings a replay leaves out before the next one it gives: one with a
     *  fix but not good (poor), one with no fix (noFix). They count towards
     *  the gap rule (section 6.3 of docs/OVAL.md) as update() would count
     *  them. */
    void gapReadings(bool poor, bool noFix) noexcept
    {
        mGapHadFix   = mGapHadFix || poor;
        mGapNoFix    = mGapNoFix || noFix;
        mGapReported = mGapReported || poor || noFix;
    }

    /** The runner's lane change, from this point. */
    bool setLane(uint8_t lane) noexcept;

    /** What the visit means for the stored tracks, for TrackStore::apply()
     *  with the number of the track supplied at Start. */
    StoreOutcome storeOutcome() const noexcept;

    // State ------------------------------------------------------------------

    bool     isRunning() const noexcept { return mRunning; }
    bool     isPaused() const noexcept { return mPaused; }
    Mode     mode() const noexcept { return mMode; }
    CalStage calibrationStage() const noexcept;
    uint8_t  calibrationLaps() const noexcept { return mCal.lapsCovered(); }
    uint8_t  lane() const noexcept { return mLane; }

    /** Distance on the lane line is measured (a model is in use, lined up). */
    bool onLine() const noexcept { return mLine; }

    /** The model in use (locked or supplied). */
    bool              hasModel() const noexcept { return mModel.isValid(); }
    const TrackModel& model() const noexcept { return mModel; }

    /** The locked model, with its latitude, longitude and altitude, for
     *  the track store. False until locked. */
    bool lockedModel(TrackModel& out) const noexcept;

    /** The local frame (origin at the first good reading). */
    const LocalFrame& frame() const noexcept { return mFrame; }

    /** Lateral offset of the latest reading from the lane line, positive
     *  outward (with a model). */
    bool  hasLateralOffset() const noexcept { return mHaveLateral; }
    float lateralOffsetM() const noexcept { return mLateralM; }

    /** How far the latest reading is outside the track's lanes, from lane
     *  1's line to the last lane's (0 within them), drift included (with a
     *  model): what the off-track check (offLanesM) and the Session's exit
     *  check measure. A runner on another lane than the one set is on the
     *  track. */
    float offLanesM() const noexcept { return mOffLanesM; }

    /** The latest good reading placed on the runner's lane line of the model
     *  in use (drift included), as latitude and longitude: the FIT record
     *  positions on a track. False without a model, or when the latest
     *  reading was not good (no fix, a poor HDOP): that one has no position.
     *  After a reading skipped as too fast, the last reading counted. */
    bool lanePosition(double& lat, double& lon) const noexcept;

    /** The tracked offset between GPS and the model (drift tracking). */
    Vec2 driftOffset() const noexcept { return mDrift; }

    /** Off the track (for Session): offTrackReadings readings in a
     *  row beyond the lanes by offLanesM, nothing credited. offTrackFromTMs()
     *  is when the runner was last on the track (the last reading counted on
     *  the line, or a resume since it taken on the track; else the first
     *  reading off), and
     *  offTrackFromM() the distance then. hasLeft(): off for offTrackMs. */
    bool     isOffTrack() const noexcept { return mOff; }
    uint32_t offTrackFromTMs() const noexcept { return mHavePrev ? mPrevT : mOffFirstT; }
    float    offTrackFromM() const noexcept { return mHavePrev ? static_cast<float>(mPrevDistM) : mOffFirstDistM; }
    bool     hasLeft() const noexcept { return mLeft; }

    /** Lining up a stored track, and the visit check. */
    const Alignment&  alignment() const noexcept { return mAlign; }
    const VisitCheck& visitCheck() const noexcept { return mVisit; }

    /** The distance run on the track. */
    float distanceM() const noexcept { return static_cast<float>(mDistM); }

    const Calibrator& calibrator() const noexcept { return mCal; }

private:
    /** A recent reading, for whether the runner is moving on (movingOn).
     *  Calibration takes it once the runner is (fed), or passes it over,
     *  taken off the line of a confirmed stored track. */
    struct Recent {
        uint32_t tMs  = 0;
        Vec2     p;
        float    altM = 0.0f;
        float    hdop = -1.0f;
        uint8_t  lane = 0; ///< the lane set when it was taken
        bool     fed  = false;
    };
    static constexpr uint8_t kRecent = 16;
    /** How many of the newest and of the oldest of them movingOn() takes the
     *  mean of. It judges only a full window of twice as many. */
    static constexpr uint8_t kMovingEnds = 5;

    void clearRun() noexcept;
    bool isGood(const Sample& s) const noexcept;
    void addEvent(Events& ev, EventType type, uint32_t tMs) noexcept;
    void setMode(Mode m, uint32_t tMs, Events& ev) noexcept;
    void onCalibration(Calibrator::Change c, uint32_t tMs, Events& ev) noexcept;
    void credit(float m) noexcept;

    // On the line: positions are metres along the current lane's line, from
    // station 0.
    float lineOffset() const noexcept { return mTable.lineOffsetM(mLane); }
    float lapLen() const noexcept { return mModel.lapLengthM(lineOffset()); }
    float posOf(float tau) const noexcept { return mModel.sOf(tau, lineOffset()); }
    float nearest(float pos, float ref) const noexcept; ///< pos plus whole laps, nearest ref
    /** A GPS position (drift removed) on the runner's lane line. */
    float linePos(Vec2 p) const noexcept { return posOf(mModel.project(p - mDrift, lineOffset()).tau); }
    void  beginLine(Vec2 p, uint32_t tMs) noexcept;
    void  endLine() noexcept;
    /** The reading at p is the last counted, at tMs. */
    void  setPrev(Vec2 p, uint32_t tMs) noexcept;
    bool  movingOn() const noexcept;
    void  feedCalibration(uint32_t tMs, Events& ev) noexcept;
    void  rebaseModel(const TrackModel& next, Vec2 nextDrift) noexcept;
    void  lineReading(Vec2 p, uint32_t tMs, Events& ev) noexcept;
    /** The way along the line from the last reading counted to pos, at tMs,
     *  signed (above 0 the way the line's position grows): the nearer way
     *  round, or over a gap the way round, in the direction the runner was
     *  last going, that best fits the odometer's distance over it. */
    float stepAlong(float pos, uint32_t tMs) const noexcept;
    void  trackDrift(float tau, float lateral, float progressM) noexcept;

    // Return visits and the visit check
    Vec2  shrinkOffset(Vec2 d, const float A[3], float scale, bool* unsure = nullptr) const noexcept;
    void  alignStep(uint32_t tMs, Events& ev) noexcept;
    bool  solveAlignment(const TrackModel& m, Vec2& d, float A[3], float& scale) const noexcept;
    bool  solveTurn(const TrackModel& m, Vec2 d, float& turnRad, float& seRad) const noexcept;
    float alignScaleWiden() const noexcept;
    void  endAlignment(uint32_t tMs) noexcept;
    void  abandonStored(uint32_t tMs, Events& ev) noexcept;
    void  checkVisit() noexcept;
    void  turnStep(uint32_t tMs, Events& ev) noexcept;
    bool  turnTest(Vec2 offset) noexcept;
    void  firstFitCheck(uint32_t tMs, Events& ev) noexcept;
    void  confirmStored(uint8_t by) noexcept;
    void  dropTurned(uint32_t tMs, Events& ev) noexcept;

    Config     mCfg;
    LaneTable  mTable;
    Calibrator mCal;
    TrackModel mModel;
    LocalFrame mFrame;

    // Run and clock
    bool     mRunning  = false;
    bool     mHaveT    = false;
    bool     mSupplied = false;
    uint32_t mLastT    = 0;
    uint8_t  mLane     = 1;
    Mode     mMode     = Mode::Calibrating;

    // Pauses
    bool     mPaused      = false;
    PauseLog mPauses;            ///< Recent pauses, for a step across one
    uint32_t mPauseStartT = 0;

    // Distance
    double   mDistM     = 0.0;   ///< Credited
    bool     mHaveOdo   = false;
    float    mLastOdo   = 0.0f;  ///< The odometer at the last reading
    float    mOdoStep   = 0.0f;  ///< That reading's step
    bool     mHaveLastP = false;
    bool     mLastGood  = false; ///< The latest reading was good
    Vec2     mLastP;             ///< Latest good position
    Recent   mRecent[kRecent];
    uint8_t  mRecentHead  = 0;
    uint8_t  mRecentCount = 0;
    bool     mWasMoving   = false; // the last reading showed the runner moving on

    // On the line
    bool     mPlaced     = false; ///< A supplied model has been placed in the frame
    bool     mWantSwitch = false; ///< A fit is waiting for a reading on the track to switch to
    bool     mLine       = false; ///< Measuring on the line
    double   mLineDistM  = 0.0;   ///< Distance where the line started
    float    mLineOdo    = 0.0f;  ///< and the odometer then
    bool     mHavePrev   = false; ///< The last reading counted on the line:
    Vec2     mPrevP;              ///< its GPS position (the model and lane in use place it)
    uint32_t mPrevT      = 0;     ///< when
    float    mPrevOdo    = 0.0f;  ///< the odometer then
    double   mPrevDistM  = 0.0;   ///< and the distance then
    bool     mReanchor   = false; ///< Resumed: the next reading counts the odometer's way since the pause
    bool     mPrevChecked = false; ///< The last reading counted passed the checks against the one before
    int8_t   mDir        = 0;     ///< The way the runner was last going along the line: +1, -1, 0 not yet known
    bool     mGapHadFix  = false; ///< A reading with a fix but a poor HDOP since the last counted
    bool     mGapNoFix   = false; ///< A reading with no fix since the last counted
    bool     mGapSilent  = false; ///< Over maxCrossGapMs between good readings since the last counted
    bool     mGapUnread  = false; ///< Over maxCrossGapMs with no reading at all, none reported left out
    bool     mGapReported = false; ///< gapReadings() reported readings left out before the next
    bool     mHaveReadT  = false; ///< The latest reading of any kind:
    uint32_t mReadT      = 0;     ///< when
    bool     mGapOff     = false; ///< A reading beyond the lanes since the last counted
    bool     mHaveGoodT  = false; ///< The latest good reading, counted or not:
    uint32_t mGoodT      = 0;     ///< when
    bool     mHaveSkip   = false; ///< A reading skipped as too fast since the last counted:
    Vec2     mSkipP;              ///< the latest such, its GPS position
    uint32_t mSkipT      = 0;     ///< and when

    // Off track
    bool     mOff        = false; ///< Off the track: nothing credited
    bool     mLeft       = false; ///< Off long enough to have left
    uint32_t mOffLastT   = 0;     ///< The latest reading off the track
    uint8_t  mOffRun     = 0;     ///< Consecutive off-track readings
    uint8_t  mOnRun      = 0;     ///< Consecutive on-track readings while off
    uint32_t mOffSinceT  = 0;     ///< When offTrackReadings in a row confirmed it
    uint32_t mOffFirstT  = 0;     ///< The first of those readings
    float    mOffFirstDistM = 0.0f; ///< and the distance then

    bool  mHaveLateral = false;
    float mLateralM    = 0.0f;
    float mOffLanesM   = 0.0f;

    float mHdop = -1.0f; ///< HDOP of the reading being handled

    // Drift tracking: a translation between GPS and the model
    bool  mDriftOn = false;
    Vec2  mDrift;
    float mDA[3] = {0.0f, 0.0f, 0.0f}; ///< Normal equations: xx, xy, yy
    float mDB[2] = {0.0f, 0.0f};
    float mDW    = 0.0f; ///< The same decay over the readings' HDOP weights,
    float mDN    = 0.0f; ///< and over 1s: their ratio is the mean weight

    // Return visits
    TrackModel mStored;          ///< The stored track as supplied, placed in this run's frame
    bool       mStoredGiven = false;
    Alignment  mAlign;
    float      mAlignA[3]  = {0.0f, 0.0f, 0.0f}; ///< Sum of n n^T of the last alignment
    uint16_t   mAlignPts   = 0;  ///< Calibrator points at the last alignment
    uint16_t   mTurnPts    = 0;  ///< Calibrator points at the last turn test
    int8_t     mTurnRun    = 0;  ///< Clear turn tests in a row, signed by the way round
    VisitCheck mVisit;
};

} // namespace Oval

#endif // OVAL_TRACKER_HPP
