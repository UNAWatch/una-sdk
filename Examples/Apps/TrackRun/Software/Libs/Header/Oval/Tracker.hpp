/*******************************************************************************
 * @file   Tracker.hpp
 * @brief  Oval: the distance run on one track. The service uses
 *         Oval::Session, which owns a Tracker for each visit to a track and
 *         counts the road between (Session.hpp).
 *
 *         The distance is GPS distance (the Session's odometer, as on the
 *         road) until a model of the track is in use, and from then on the
 *         way along the runner's lane line, reading by reading. What was
 *         measured before is kept as it was. It never decreases.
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
 *         On the line, the position along it is smoothed by an alpha-beta
 *         filter; distance is a high-water mark on it, so it never goes
 *         back. Off the track (beyond the lanes by offLanesM) nothing is
 *         credited, and after offTrackMs hasLeft() says so (the Session
 *         ends the visit). A slowly varying offset between GPS and the model
 *         is tracked.
 *
 *         Stored tracks: a supplied model is first lined up with the day's
 *         GPS (a free 2D offset over roughly the first bend), which also
 *         checks the running direction and whether it is the right track.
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
        uint8_t  flips      = 0;     ///< Times the running direction was reversed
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

    /** The odometer at tMs, before the first reading: that reading's step is
     *  then the visit's (a visit begun between readings). */
    void seedOdometer(float odometerM, uint32_t tMs) noexcept
    {
        mHaveOdo  = true;
        mLastOdo  = odometerM;
        mLastOdoT = tMs;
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
        mGapHadFix = mGapHadFix || poor;
        mGapNoFix  = mGapNoFix || noFix;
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
     *  reading was not good (no fix, a poor HDOP): that one has no position. */
    bool lanePosition(double& lat, double& lon) const noexcept;

    /** The tracked offset between GPS and the model (drift tracking). */
    Vec2 driftOffset() const noexcept { return mDrift; }

    /** Off the track (for Session): offTrackReadings readings in a
     *  row beyond the lanes by offLanesM, nothing credited. offTrackFromTMs()
     *  is when the runner was last on the track (the last reading within a
     *  third of offTrackM of their line that still moved along it, if it came
     *  within kSafeMaxAgeMs of going off; else the first reading off), and
     *  offTrackFromM() the distance then. hasLeft(): off for offTrackMs. */
    bool     isOffTrack() const noexcept { return mOff; }
    uint32_t offTrackFromTMs() const noexcept { return mHaveSafe ? mSafeT : mOffFirstT; }
    float    offTrackFromM() const noexcept { return mHaveSafe ? static_cast<float>(mSafeDistM) : mOffFirstDistM; }
    bool     hasLeft() const noexcept { return mLeft; }

    /** Lining up a stored track, and the visit check. */
    const Alignment&  alignment() const noexcept { return mAlign; }
    const VisitCheck& visitCheck() const noexcept { return mVisit; }

    /** The distance run on the track. Never decreases. */
    float distanceM() const noexcept { return mShownM; }
    /** The distance measured, without that hold: it steps back by a few
     *  metres where the runner turned off the track (offTrackFromM()). */
    float measuredM() const noexcept { return static_cast<float>(mDistM); }

    const Calibrator& calibrator() const noexcept { return mCal; }

private:
    /** A recent reading, for the speed along the line when the filter
     *  starts (recentSpeed) and for whether the runner is moving on
     *  (movingOn). Calibration takes it once the runner is (fed), or
     *  passes it over, taken off the line of a confirmed stored track. */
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
    /** How many of them recentSpeed() fits, at most. */
    static constexpr uint8_t kSpeedReadings = 8;

    void clearRun() noexcept;
    bool isGood(const Sample& s) const noexcept;
    void addEvent(Events& ev, EventType type, uint32_t tMs) noexcept;
    void setMode(Mode m, uint32_t tMs, Events& ev) noexcept;
    void onCalibration(Calibrator::Change c, uint32_t tMs, Events& ev) noexcept;
    void credit(float m) noexcept;

    // On the line: positions are metres along the current lane's line,
    // unwrapped (whole laps added), from station 0.
    float lineOffset() const noexcept { return mTable.lineOffsetM(mLane); }
    float lapLen() const noexcept { return mModel.lapLengthM(lineOffset()); }
    float posOf(float tau) const noexcept { return mModel.sOf(tau, lineOffset()); }
    float nearest(float pos, float ref) const noexcept; ///< pos plus whole laps, nearest ref
    void  beginLine(float pos, uint32_t tMs) noexcept;
    void  endLine() noexcept;
    float recentSpeed(uint32_t tMs) const noexcept;
    bool  movingOn() const noexcept;
    void  feedCalibration(uint32_t tMs, Events& ev) noexcept;
    void  anchor(float pos, uint32_t tMs, float allowM) noexcept;
    void  rebaseModel(const TrackModel& next, Vec2 nextDrift) noexcept;
    void  lineReading(Vec2 p, uint32_t tMs, Events& ev) noexcept;
    float advance(float z, float pred, uint32_t tMs, bool gap, bool poorSpell = false) noexcept;
    void  trackDrift(float tau, float lateral, float progressM) noexcept;
    /** True when it reversed the model (the reading's station is then the
     *  old model's). */
    bool  watchDirection(Vec2 p, float tau) noexcept;
    /** On the line: the runner turned round at mX; creditM (the way back not
     *  yet credited) is credited, and the model reversed with the runner
     *  where they are. */
    void  reverseOnLine(float creditM) noexcept;
    /** A gap's reading taken as a turn only if running on to the same place
     *  would have needed this many times the speed before the gap. */
    static constexpr float kTurnPaceK = 1.5f;
    /** ...and at least this speed: before the gap the runner may have been
     *  standing or jogging. */
    static constexpr float kTurnMinMps = 4.0f;
    /** The most the share since mResumeT can be: maxSpeedMps over the
     *  active time since. */
    float resumeShareCap(uint32_t tMs) const noexcept;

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
    uint32_t mResumeT     = 0;      ///< The resume the line has waited to restart from since

    // Distance
    double   mDistM     = 0.0;   ///< Credited
    float    mShownM    = 0.0f;  ///< Its highest so far
    bool     mHaveOdo   = false;
    float    mLastOdo   = 0.0f;  ///< The odometer at the last reading
    float    mOdoStep   = 0.0f;  ///< That reading's step
    uint32_t mLastOdoT  = 0;     ///< and when it last moved, or the last reading with a fix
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
    float    mX          = 0.0f;  ///< Smoothed position
    float    mV          = 0.0f;  ///< Smoothed speed, m/s
    uint32_t mFilterT    = 0;
    float    mUmax       = 0.0f;  ///< High-water mark of mX
    float    mFilterOdo  = 0.0f;  ///< The odometer at mFilterT
    double   mLineDistM  = 0.0;   ///< Distance where the line started
    float    mLineOdo    = 0.0f;  ///< and the odometer then
    uint8_t  mOutliers   = 0;
    bool     mGapHadFix  = false; ///< A reading with a fix but a poor HDOP since the filter's last one
    bool     mGapNoFix   = false; ///< A reading with no fix since the filter's last one
    bool     mNeedAnchor = false; ///< After a resume: restart on the next reading on the track
    float    mResumeRunM = 0.0f;  ///< The odometer's share since the resume, until then

    // Off track
    bool     mOff        = false; ///< Off the track: nothing credited
    bool     mLeft       = false; ///< Off long enough to have left
    uint8_t  mOffRun     = 0;     ///< Consecutive off-track readings
    uint8_t  mOnRun      = 0;     ///< Consecutive on-track readings while off
    uint32_t mOffSinceT  = 0;     ///< When offTrackReadings in a row confirmed it
    uint32_t mOffFirstT  = 0;     ///< The first of those readings
    float    mOffFirstDistM = 0.0f; ///< and the distance then
    float    mOffV       = 0.0f;  ///< Speed along the line when the runner went off
    float    mRejoinPos  = 0.0f;  ///< Position at the first on-track reading of a rejoin
    uint32_t mRejoinT    = 0;     ///< and its time
    float    mLastZ      = 0.0f;  ///< Raw position of the last reading used on the line
    bool     mHaveZ      = false;
    float    mSafeUmax   = 0.0f;  ///< Progress at the last reading close to the line, kept
    double   mSafeDistM  = 0.0;   ///< to undo what the filter's momentum credits as the
    bool     mHaveSafe   = false; ///< runner turns off the track
    uint32_t mSafeT      = 0;     ///< and its time

    bool  mHaveLateral = false;
    float mLateralM    = 0.0f;
    float mOffLanesM   = 0.0f;
    /** The last reading on the runner's line (mSafeT) is where they left
     *  only if it came this soon before the reading that confirms them off
     *  (the offTrackReadings-th in a row). */
    static constexpr uint32_t kSafeMaxAgeMs = 20000;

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
    bool       mHaveDirP   = false; ///< Running direction: smoothed position, and the way
    Vec2       mDirP;               ///< moved along the stored direction while lining up
    float      mDirAcc     = 0.0f;
    float      mDirPeak    = 0.0f;  ///< mDirAcc's highest since the direction was last set
    VisitCheck mVisit;
};

} // namespace Oval

#endif // OVAL_TRACKER_HPP
