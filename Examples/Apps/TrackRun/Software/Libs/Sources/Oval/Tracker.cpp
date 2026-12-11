/*******************************************************************************
 * @file   Tracker.cpp
 * @brief  Oval: the distance run on one track: GPS distance, then the way
 *         along the lane line once a model is in use. See Tracker.hpp and
 *         docs/OVAL.md.
 ******************************************************************************/

#include "Oval/Tracker.hpp"

#include <cmath>

namespace Oval {

namespace {

/** Lining up waits for this many calibration points (about 18 m), and each
 *  step of its solve moves the offset at most this far. */
constexpr uint16_t kAlignMinPoints = 6;
constexpr float    kAlignMaxStepM  = 10.0f;
constexpr float    kAlignSimilarFit = 0.25f; // fits this close are alike

/** The HDOP at which Config::alignMaxScaleM was set (the return-visit tests' noise
 *  is the realistic HDOP's noise at 1.0). Points poorer than this on average
 *  widen the limit in proportion. */
constexpr float kAlignScaleRefHdop = 1.0f;

/** The turn test at the end of lining up (solveTurn). A stored
 *  track that lines up best turned by kTurnLimitDeg or more, and by
 *  kTurnSigma standard errors, is another track: the visit's own locked fit
 *  of a right track is within 1.5 degrees of the stored one, a mis-stored
 *  heading within about 6 (ReturnVisit.ChangedTrackReplacesTheStoredOne),
 *  and a neighbour beside it turned 15 degrees or more. */
constexpr float kTurnLimitDeg   = 10.0f;
constexpr float kTurnSigma      = 4.0f;
constexpr int   kTurnIterations = 8;
constexpr float kTurnMaxStepRad = 0.0873f; // 5 degrees a step

/** After lining up, the turn test is repeated every kTurnEvery
 *  calibration points (30 m) until the visit's first fit confirms the stored
 *  track, or, with no fit, until calibration has covered kConfirmLaps laps.
 *  A turn drops the track only on kTurnMinPathM of points or more, found by
 *  kTurnRuns tests in a row the same way round (turnTest). */
constexpr uint16_t kTurnEvery    = 10;
constexpr uint8_t  kConfirmLaps  = 2;
constexpr float    kTurnMinPathM = 200.0f;
constexpr int8_t   kTurnRuns     = 2;

/** A step along the line this long or longer says which way the runner is
 *  going: more than a reading's jitter, less than a reading's way at a walk. */
constexpr float kDirStepM = 1.0f;
// How far a step from a reading checked against nothing may run ahead of
// the odometer over it. The kernel's distance ticks on its own, so one
// reading can see it not move while the position does.
constexpr float kAnchorTolM = 10.0f;

inline float clampf(float v, float lo, float hi) noexcept
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/** Solves the symmetric 3 x 3 system A x = b, A as a00 a01 a02 a11 a12 a22. */
bool solve3(const float A[6], const float b[3], float x[3]) noexcept
{
    const float c00 = A[3] * A[5] - A[4] * A[4];
    const float c01 = A[2] * A[4] - A[1] * A[5];
    const float c02 = A[1] * A[4] - A[2] * A[3];
    const float det = A[0] * c00 + A[1] * c01 + A[2] * c02;
    if (!(std::fabs(det) > 1e-12f)) {
        return false;
    }
    const float c11 = A[0] * A[5] - A[2] * A[2];
    const float c12 = A[1] * A[2] - A[0] * A[4];
    const float c22 = A[0] * A[3] - A[1] * A[1];
    x[0] = (c00 * b[0] + c01 * b[1] + c02 * b[2]) / det;
    x[1] = (c01 * b[0] + c11 * b[1] + c12 * b[2]) / det;
    x[2] = (c02 * b[0] + c12 * b[1] + c22 * b[2]) / det;
    return true;
}

} // namespace

Tracker::Tracker(const Config& cfg) noexcept
    : mCfg(cfg), mCal(cfg)
{
    reset();
}

void Tracker::setConfig(const Config& cfg) noexcept
{
    mCfg = cfg;
    mCal.setConfig(cfg);
    reset();
}

void Tracker::reset() noexcept
{
    mTable = LaneTable();
    clearRun();
}

void Tracker::clearRun() noexcept
{
    mCal.reset(mTable);
    mModel.clear();
    mFrame.clear();

    mRunning  = false;
    mHaveT    = false;
    mSupplied = false;
    mLastT    = 0;
    mLane     = 1;
    mMode     = Mode::Calibrating;

    mPaused      = false;
    mPauseStartT = 0;
    mPauses.reset();

    mDistM       = 0.0;
    mHaveOdo     = false;
    mLastOdo     = 0.0f;
    mHaveLastP   = false;
    mLastGood    = false;
    mLastP       = Vec2();
    mRecentHead  = 0;
    mRecentCount = 0;
    mWasMoving   = false;
    mHdop        = -1.0f;

    mPlaced     = false;
    mWantSwitch = false;
    mLine       = false;
    mLineDistM  = 0.0;
    mLineOdo    = 0.0f;
    mHavePrev   = false;
    mPrevP      = Vec2();
    mPrevT      = 0;
    mPrevOdo    = 0.0f;
    mPrevDistM  = 0.0;
    mReanchor   = false;
    mPrevChecked = false;
    mGapHadFix  = false;
    mGapNoFix   = false;
    mGapSilent  = false;
    mGapUnread  = false;
    mGapReported = false;
    mHaveReadT  = false;
    mReadT      = 0;
    mGapOff     = false;
    mHaveGoodT  = false;
    mGoodT      = 0;
    mHaveSkip   = false;
    mSkipP      = Vec2();
    mSkipT      = 0;

    mOff           = false;
    mLeft          = false;
    mOffLastT      = 0;
    mOffRun        = 0;
    mOnRun         = 0;
    mOffSinceT     = 0;
    mOffFirstT     = 0;
    mOffFirstDistM = 0.0f;

    mHaveLateral = false;
    mOffLanesM   = 0.0f;
    mLateralM    = 0.0f;

    mDriftOn = false;
    mDrift   = Vec2();
    mDA[0] = mDA[1] = mDA[2] = 0.0f;
    mDB[0] = mDB[1] = 0.0f;
    mDW = mDN = 0.0f;

    mStored.clear();
    mStoredGiven = false;
    mAlign       = Alignment();
    mAlignA[0] = mAlignA[1] = mAlignA[2] = 0.0f;
    mAlignPts    = 0;
    mTurnPts     = 0;
    mTurnRun     = 0;
    mVisit       = VisitCheck();
}

bool Tracker::isGood(const Sample& s) const noexcept
{
    return s.fix && std::isfinite(s.lat) && std::isfinite(s.lon)
        && !(s.hdop > mCfg.maxHdop);
}

// ---------------------------------------------------------------------------
// Start, pause, lane
// ---------------------------------------------------------------------------

bool Tracker::start(uint32_t tMs, uint8_t lane, const LaneTable& table, const TrackModel* supplied) noexcept
{
    if (!table.isValidLane(lane)) {
        return false;
    }
    mTable = table;
    clearRun();
    mRunning = true;
    mLane    = lane;
    mLastT   = tMs;

    if (supplied != nullptr && supplied->isValid() && supplied->hasGeo()) {
        // A stored track: lined up with the day's GPS first (alignStep),
        // then measured on, and drift tracking takes over.
        mModel          = *supplied;
        mStored         = *supplied;
        mStoredGiven    = true;
        mSupplied       = true;
        mAlign.supplied = true;
        mAlign.aligning = true;
        mMode           = Mode::Calibrated;
        mCal.setLockLaps(mCfg.calVisitLaps);
    }
    return true;
}

Tracker::Events Tracker::dropStoredPick(uint32_t tMs) noexcept
{
    Events ev;
    if (mRunning && mAlign.aligning) {
        abandonStored(tMs, ev);
    }
    return ev;
}

void Tracker::pause(uint32_t tMs) noexcept
{
    if (!mRunning || mPaused) {
        return;
    }
    // On the line, the way from the last reading counted to the pause is
    // the odometer's, as Run counts it, no faster than maxSpeedMps: no
    // reading places the runner there (a run that stops has none after it).
    // Off the track, nothing is.
    if (mLine && mHavePrev) {
        if (!mOff) {
            const float odo  = mLastOdo - mPrevOdo;
            const float most = mCfg.maxSpeedMps * 0.001f * static_cast<float>(msDiff(tMs, mPrevT));
            credit(odo < most ? odo : most);
        }
        mPrevOdo   = mLastOdo;
        mPrevDistM = mDistM;
    }
    mPaused      = true;
    mPauseStartT = tMs;
    mPauses.pause(tMs);
}

void Tracker::resume(uint32_t tMs) noexcept
{
    if (!mRunning || !mPaused) {
        return;
    }
    mPauses.resume(tMs);
    mOffRun  = 0; // judged afresh from the resume
    mOnRun   = 0;
    if (mOff) {
        // Off the track at the pause: still off, offTrackMs counts from the
        // resume.
        mOffSinceT = tMs;
    }
    mPaused = false;
    // Where the runner went while paused is not counted along the line: the
    // first reading back on it counts the odometer's way since the pause,
    // which leaves paused time out, as Run counts it. On the track at the
    // pause, the line runs on from the resume, so a leave judged after it is
    // dated after it. Off it, the runner left at the last reading counted,
    // before the pause, and a leave judged after the resume is dated there.
    if (mHavePrev && !mOff) {
        mPrevT = tMs;
    }
    mReanchor    = mLine;
    mRecentCount = 0; // moving on is judged afresh from the resume
    mWasMoving   = false;
}

bool Tracker::setLane(uint8_t lane) noexcept
{
    if (!mTable.isValidLane(lane)) {
        return false;
    }
    // The runner stays where they are; only the line under them changes. The
    // last reading counted is kept as a GPS position, so the next step is
    // measured on the new lane's line.
    mLane = lane;
    return true;
}

// ---------------------------------------------------------------------------
// Per reading
// ---------------------------------------------------------------------------

Tracker::Events Tracker::update(const Sample& s, float odometerM) noexcept
{
    Events ev;
    if (!mRunning) {
        return ev;
    }
    if (mHaveT && msDiff(s.tMs, mLastT) <= 0) {
        return ev;
    }
    mHaveT = true;
    mLastT = s.tMs;
    // No reading at all for over maxCrossGapMs, and none reported left out
    // (gapReadings()): the gap rule takes it as a dropout.
    if (mHaveReadT && !mGapReported && msDiff(s.tMs, mReadT) > static_cast<int32_t>(mCfg.maxCrossGapMs)) {
        mGapUnread = true;
    }
    mGapReported = false;
    mHaveReadT   = true;
    mReadT       = s.tMs;

    // The odometer's step since it last moved: GPS distance, with paused
    // time already left out. Through a dropout it can stay put while the
    // runner runs on, and add the way at the next fix.
    bool  good    = isGood(s);
    float odoStep = 0.0f;
    if (mHaveOdo && odometerM > mLastOdo) {
        odoStep = odometerM - mLastOdo;
    }
    mOdoStep = odoStep;
    mHaveOdo = true;
    mLastOdo = odometerM;

    mLastGood = good;
    if (good && !mFrame.hasOrigin()) {
        mFrame.setOrigin(s.lat, s.lon);
    }
    mHdop = s.hdop;
    if (!good && s.fix) {
        mGapHadFix = true; // a poor reading
    } else if (!s.fix) {
        mGapNoFix = true; // a dropout reading
    }
    const Vec2 p = good ? mFrame.toLocal(s.lat, s.lon) : Vec2();
    if (good) {
        mLastP     = p;
        mHaveLastP = true;
    }
    if (good && !mPaused) {
        // The readings movingOn() judges: running, not the pause.
        mRecent[mRecentHead] = Recent{s.tMs, p, s.altM, s.hdop, mLane, false};
        mRecentHead = static_cast<uint8_t>((mRecentHead + 1u) % kRecent);
        if (mRecentCount < kRecent) {
            ++mRecentCount;
        }
    }

    if (mSupplied && !mPlaced && mFrame.hasOrigin()) {
        mPlaced = mModel.placeIn(mFrame);
        if (mPlaced) {
            mStored = mModel;
        }
    }

    // Calibration collects good readings while running on the track. On a
    // stored track it runs in the background, for the visit check.
    // While the stored track is still to be confirmed, being off its line
    // says as much about the stored track as about the runner (a neighbour
    // turned from this one), so the points are kept: the turn test and the
    // visit's first fit need them. Only readings taken moving on count: see
    // Config::calMovingMps.
    if (good && !mPaused) {
        const bool moving = movingOn();
        if (mOff && !storedUnconfirmed()) {
            // Not one to collect, here or when the runner moves back on.
            mRecent[(mRecentHead + kRecent - 1u) % kRecent].fed = true;
        } else if (moving && mWasMoving && !mCal.isFinal()) {
            feedCalibration(s.tMs, ev);
        }
        mWasMoving = moving;
    }
    // Lining a stored track up with the day's GPS, from those points.
    if (mAlign.aligning && mPlaced && mCal.pointCount() != mAlignPts) {
        alignStep(s.tMs, ev);
    }
    // Lined up, but not yet confirmed by the visit's first fit: is
    // it turned from this track after all? Every kTurnEvery points (30 m).
    if (mCal.pointCount() < mTurnPts) {
        mTurnPts = mCal.pointCount(); // the calibrator thinned its points
    }
    if (mAlign.done && storedUnconfirmed() && mPlaced && mCal.pointCount() >= mTurnPts + kTurnEvery) {
        turnStep(s.tMs, ev);
    }
    if (mAlign.done && storedUnconfirmed() && mCal.lapsCovered() >= kConfirmLaps) {
        confirmStored(2); // no fit by then to check it against: confirmed by laps
    }

    // Off the line, the distance is GPS distance; this reading's step
    // included when the line starts at it.
    if (!mLine) {
        credit(odoStep);
    }
    if (good) {
        // The gap rule's "seen all the while": no stretch without a good
        // reading longer than maxCrossGapMs.
        if (mHaveGoodT && msDiff(s.tMs, mGoodT) > static_cast<int32_t>(mCfg.maxCrossGapMs)) {
            mGapSilent = true;
        }
        mHaveGoodT = true;
        mGoodT     = s.tMs;
    }
    if (good && mModel.isValid() && (!mSupplied || mPlaced) && mMode != Mode::NotStandard) {
        lineReading(p, s.tMs, ev);
    }
    return ev;
}

void Tracker::credit(float m) noexcept
{
    if (m > 0.0f) {
        mDistM += static_cast<double>(m);
    }
}

void Tracker::addEvent(Events& ev, EventType type, uint32_t tMs) noexcept
{
    if (ev.count >= kMaxEvents) {
        return;
    }
    Event& e = ev.items[ev.count++];
    e = Event();
    e.type   = type;
    e.tMs    = tMs;
    e.totalM = static_cast<float>(mDistM);
    e.mode   = mMode;
}

void Tracker::setMode(Mode m, uint32_t tMs, Events& ev) noexcept
{
    if (m == mMode) {
        return;
    }
    mMode = m;
    addEvent(ev, EventType::ModeChanged, tMs);
}

void Tracker::onCalibration(Calibrator::Change c, uint32_t tMs, Events& ev) noexcept
{
    switch (c) {
    case Calibrator::Change::None:
        return;
    case Calibrator::Change::Checked:
    case Calibrator::Change::Locked: {
        if (mSupplied) {
            // The stored track is in use: this run's own fits are only for
            // checking it. If not yet confirmed: is the stored track turned
            // from this one? Then, at lock, the visit check.
            if (mAlign.done && storedUnconfirmed()) {
                firstFitCheck(tMs, ev);
                if (!mSupplied) {
                    return; // dropped: this fit carries the run on
                }
            }
            if (c == Calibrator::Change::Locked) {
                checkVisit();
            }
            return;
        }
        if (c == Calibrator::Change::Checked) {
            return; // only a stored track's fits stop short of locking
        }
        TrackModel m = mCal.model();
        m.setGeo(mFrame);
        addEvent(ev, EventType::CalibrationLocked, tMs);
        if (mLine) {
            rebaseModel(m, Vec2());
        } else {
            mModel      = m;
            mWantSwitch = true;
        }
        // The fit is where the GPS trace was over the lap it rests on; from
        // here a slow offset is tracked against it.
        mDriftOn = true;
        mDrift   = Vec2();
        mDA[0] = mDA[1] = mDA[2] = 0.0f;
        mDB[0] = mDB[1] = 0.0f;
        mDW = mDN = 0.0f;
        return;
    }
    case Calibrator::Change::Rejected:
        if (mSupplied) {
            if (mAlign.done) {
                confirmStored(3); // nothing to check it against
            }
            return; // the visit cannot be checked; the stored track stays in use
        }
        // Not a standard track: GPS distance from here, what was measured
        // on the line kept.
        addEvent(ev, EventType::CalibrationRejected, tMs);
        endLine();
        mModel.clear();
        mWantSwitch = false;
        setMode(Mode::NotStandard, tMs, ev);
        return;
    }
}

// ---------------------------------------------------------------------------
// On the line
// ---------------------------------------------------------------------------

float Tracker::nearest(float pos, float ref) const noexcept
{
    const float len = lapLen();
    return pos + std::floor((ref - pos) / len + 0.5f) * len;
}

bool Tracker::movingOn() const noexcept
{
    // The mean of the newest five readings against the mean of the oldest
    // five: noise goes every way and the means take most of it out, while
    // running keeps on one way, so a runner standing still does not seem to
    // move on. Fewer readings, just after Start or a resume, leave too much
    // of the noise in the means, so the check waits for ten.
    if (mRecentCount < 2u * kMovingEnds) {
        return false;
    }
    const uint8_t ends = kMovingEnds;
    const Recent& first = mRecent[(mRecentHead + kRecent - mRecentCount) % kRecent];
    Vec2  a{0.0f, 0.0f};
    Vec2  b{0.0f, 0.0f};
    float ta = 0.0f;
    float tb = 0.0f;
    for (uint8_t i = 0; i < ends; ++i) {
        const Recent& o = mRecent[(mRecentHead + kRecent - mRecentCount + i) % kRecent];
        const Recent& n = mRecent[(mRecentHead + kRecent - ends + i) % kRecent];
        a  = a + o.p;
        b  = b + n.p;
        ta += 0.001f * static_cast<float>(msDiff(o.tMs, first.tMs));
        tb += 0.001f * static_cast<float>(msDiff(n.tMs, first.tMs));
    }
    const float dt = (tb - ta) / static_cast<float>(ends);
    if (!(dt > 0.0f)) {
        return false;
    }
    return length(b - a) / static_cast<float>(ends) >= mCfg.calMovingMps * dt;
}

void Tracker::feedCalibration(uint32_t tMs, Events& ev) noexcept
{
    // The recent readings not yet taken, oldest first: the ones that showed
    // the runner moving on count too, so calibration starts where the
    // running did.
    for (uint8_t i = 0; i < mRecentCount && !mCal.isFinal(); ++i) {
        Recent& e = mRecent[(mRecentHead + kRecent - mRecentCount + i) % kRecent];
        if (!e.fed) {
            e.fed = true;
            onCalibration(mCal.add(e.p, e.lane, e.altM, e.hdop), tMs, ev);
            // Lining a stored track up takes a step for each point, as when
            // the points come one a reading.
            if (mAlign.aligning && mPlaced && mCal.pointCount() != mAlignPts) {
                alignStep(tMs, ev);
            }
        }
    }
}

void Tracker::beginLine(Vec2 p, uint32_t tMs) noexcept
{
    mLine       = true;
    mWantSwitch = false;
    mLineDistM  = mDistM;
    mLineOdo    = mLastOdo;
    mOff        = false;
    mLeft       = false;
    mOffRun     = 0;
    mOnRun      = 0;
    mReanchor   = false;
    mDir        = 0;
    setPrev(p, tMs);
}

void Tracker::endLine() noexcept
{
    mLine        = false;
    mOff         = false;
    mLeft        = false;
    mOffRun      = 0;
    mOnRun       = 0;
    mReanchor    = false;
    mHavePrev    = false;
    mHaveLateral = false;
    mOffLanesM   = 0.0f;
}

void Tracker::setPrev(Vec2 p, uint32_t tMs) noexcept
{
    mHavePrev  = true;
    mPrevP     = p;
    mPrevT     = tMs;
    mPrevOdo   = mLastOdo;
    mPrevDistM = mDistM;
    mGapHadFix = false;
    mGapNoFix  = false;
    mGapSilent = false;
    mGapUnread = false;
    mGapOff    = false;
    mHaveSkip  = false;
    mPrevChecked = false;
}

void Tracker::rebaseModel(const TrackModel& next, Vec2 nextDrift) noexcept
{
    // A refined fit: the last reading counted is kept as a GPS position, so
    // the next step is measured on the new model. Nothing is credited or
    // taken back. A model that runs the other way round turns the way the
    // runner was last going round with it.
    if (next.clockwise() != mModel.clockwise()) {
        mDir = static_cast<int8_t>(-mDir);
    }
    mModel = next;
    mDrift = nextDrift;
}

float Tracker::stepAlong(float pos, uint32_t tMs) const noexcept
{
    const float   prev    = linePos(mPrevP);
    const int32_t sinceMs = msDiff(tMs, mPrevT);
    if (sinceMs <= static_cast<int32_t>(mCfg.maxCrossGapMs) || (!mGapSilent && !mGapHadFix && !mGapNoFix)) {
        // Readings close together, or a gap of good readings off the track
        // (the runner seen all the while, not far round it): the nearer way
        // round.
        return nearest(pos, prev) - prev;
    }
    // A gap in good readings (a dropout, a spell of HDOP over maxHdop, or
    // no readings at all): the runner may have gone more than half a lap.
    // The odometer over the
    // gap (readings with no fix or a poor HDOP keep it counting) says how
    // far, not which way: the way round that fits it best in the direction
    // the runner was last going (either, before that is known), no faster
    // than maxSpeedMps.
    const float dt   = 0.001f * static_cast<float>(sinceMs) * mPauses.activeShare(mPrevT, tMs);
    const float odo  = mLastOdo - mPrevOdo;
    const float on   = nearest(pos, prev + odo) - prev;
    const float back = nearest(pos, prev - odo) - prev;
    const bool  fwd  = mDir != 0 ? mDir > 0 : std::fabs(std::fabs(on) - odo) <= std::fabs(std::fabs(back) - odo);
    // The way the candidate taken goes: with little odometer, the one ahead
    // of prev + odo can still lie behind prev.
    const float sel  = fwd ? on : back;
    const float sign = sel < 0.0f ? -1.0f : 1.0f;
    float       d    = std::fabs(sel);
    const float most = mCfg.maxSpeedMps * dt;
    if (d > most) {
        d = most;
    }
    // Only poor readings over it, each with a fix: the odometer summed their
    // jitter, so it reads over rather than under, and the way along the
    // line is no more than it, so a long rest in poor GPS is not placed a
    // lap on. Across a dropout, or no readings, it adds the chord, which
    // reads under: such a gap is not capped.
    if (mGapHadFix && !mGapNoFix && !mGapUnread && d > odo) {
        d = odo > 0.0f ? odo : 0.0f;
    }
    return sign * d;
}

void Tracker::lineReading(Vec2 p, uint32_t tMs, Events& ev) noexcept
{
    const float off = lineOffset();
    const TrackModel::Projection pr = mModel.project(p - mDrift, off);
    mLateralM    = pr.lateralM;
    mHaveLateral = true;
    // Off the track is off the lanes, not off the runner's own line: a lane
    // set wrong (a stored track's last lane, lanes away) is still the track,
    // and its distance is the runner's to put right.
    const float inner = mTable.lineOffsetM(1) - off;
    const float outer = mTable.lineOffsetM(mTable.laneCount()) - off;
    mOffLanesM = pr.lateralM < inner ? inner - pr.lateralM : (pr.lateralM > outer ? pr.lateralM - outer : 0.0f);
    // A reading poorer than unknownHdop is judged by distances widened by
    // its relative error.
    const float widen = hdopWiden(mHdop, mCfg);
    // Leaving: further than offLanesM beyond the lanes. Coming back: within
    // three quarters of it, so nowhere is the runner both off and back on.
    const bool onTrack = mOffLanesM <= (mOff ? 0.75f : 1.0f) * mCfg.offLanesM * widen;

    if (mAlign.aligning) {
        return; // still lining up: GPS distance
    }
    if (!mLine) {
        // A model is ready (lined up, or the first fit that passes the
        // checks): the line starts at a reading on the track, with no credit
        // for the start itself.
        const bool ready = mSupplied ? mAlign.done : mWantSwitch;
        if (!ready || mPaused || !onTrack) {
            return;
        }
        beginLine(p, tMs);
        setMode(Mode::Calibrated, tMs, ev);
        return;
    }

    if (mPaused) {
        return; // nothing counts while paused; resume() restarts the line
    }

    // Off the track: nothing is credited. A far reading or two is GPS noise;
    // offTrackReadings in a row is the runner leaving, and offTrackMs of it
    // has them gone.
    if (!onTrack) {
        mOnRun    = 0;
        mOffLastT = tMs;
        mGapOff   = true;
        if (!mOff) {
            if (++mOffRun == 1) {
                mOffFirstT     = tMs;
                mOffFirstDistM = static_cast<float>(mDistM);
            }
            if (mOffRun < (mCfg.offTrackReadings > 0 ? mCfg.offTrackReadings : 1)) {
                return;
            }
            mOff       = true;
            mOffSinceT = tMs;
        }
        if (!mLeft && msDiff(tMs, mOffSinceT) >= static_cast<int32_t>(mCfg.offTrackMs)) {
            mLeft = true;
        }
        return;
    }
    mOffRun = 0;
    bool rejoined = false;
    if (mOff) {
        if (!mLeft && mOnRun == 0 && msDiff(tMs, mOffSinceT) >= static_cast<int32_t>(mCfg.offTrackMs)
            && msDiff(tMs, mOffLastT) > static_cast<int32_t>(mCfg.maxCrossGapMs)) {
            // Off offTrackMs, the last of it with no good reading to say so
            // (a dropout, a poor spell): the runner left, judged at this
            // reading, which the Session sees before the line runs on from
            // the next.
            mLeft = true;
            return;
        }
        if (++mOnRun < (mCfg.rejoinReadings > 0 ? mCfg.rejoinReadings : 1)) {
            return;
        }
        // Back on the track. Before the runner is judged gone: GPS noise, or
        // a step or two out of the lanes, and the way along the line since
        // the last reading counted is credited, as across any gap. After it
        // (Session ends the visit there; a Tracker run on its own carries
        // on): a detour, and neither it nor any track it skipped is
        // credited, the line running on from this reading.
        const bool gone = mLeft;
        mOff   = false;
        mOnRun = 0;
        mLeft  = false;
        if (gone) {
            setPrev(p, tMs);
            mReanchor = false; // the line runs on from here, a resume while off included
            return;
        }
        rejoined = true;
    }

    float step    = 0.0f;
    bool  checked = false;
    if (mReanchor || !mHavePrev) {
        // Resumed: the odometer's way since the pause (it leaves paused
        // time out), as Run counts it.
        mReanchor = false;
        if (mHavePrev) {
            step = mLastOdo - mPrevOdo;
            credit(step);
        }
    } else {
        // The way along the line from the last reading counted, whichever
        // way the runner went; a step of a metre or more says which way
        // they are going. Across a spell off the track it is no more than
        // the odometer's way over the spell: off the lanes, the runner may
        // have come back on further round than they ran (a track picked by
        // mistake, beside the one run).
        const float along = stepAlong(posOf(pr.tau), tMs);
        step = std::fabs(along);
        // The last reading counted was checked against nothing (the line's
        // first, the first after a resume or a detour, one put in place
        // below): the step from it must agree with the odometer, which a
        // wild position does not move. Else either may be the wild one:
        // the odometer's way is credited, and the line runs on from this
        // reading, checked against nothing in turn. Across a gap the gap
        // rule has the odometer already.
        if (!mPrevChecked && !rejoined && msDiff(tMs, mPrevT) <= static_cast<int32_t>(mCfg.maxCrossGapMs)) {
            const float odo = mLastOdo - mPrevOdo;
            if (step > (odo > 0.0f ? odo : 0.0f) + kAnchorTolM) {
                credit(odo);
                setPrev(p, tMs);
                return;
            }
        }
        // Faster than maxSpeedMps since the last reading counted: a wild
        // fix, neither counted nor kept, so the next reading measures from
        // the last good one (the allowance grows with the time since it).
        // A rejoin is held to the odometer below instead.
        const float dt = 0.001f * static_cast<float>(msDiff(tMs, mPrevT)) * mPauses.activeShare(mPrevT, tMs);
        if (!rejoined && step > mCfg.maxSpeedMps * dt) {
            if (mHaveSkip) {
                // Two skipped in a row that agree with each other: the last
                // counted was the wild one (the first after a resume, or a
                // detour, is not checked against anything). The odometer's
                // way since it, no faster than maxSpeedMps, and the line
                // runs on from here.
                const float skipDt = 0.001f * static_cast<float>(msDiff(tMs, mSkipT)) * mPauses.activeShare(mSkipT, tMs);
                const float sp     = linePos(mSkipP);
                if (std::fabs(nearest(posOf(pr.tau), sp) - sp) <= mCfg.maxSpeedMps * skipDt) {
                    const float odo  = mLastOdo - mPrevOdo;
                    const float most = mCfg.maxSpeedMps * dt;
                    credit(odo < most ? odo : most);
                    setPrev(p, tMs);
                    return;
                }
            }
            mHaveSkip = true;
            mSkipP    = p;
            mSkipT    = tMs;
            mLastP    = mPrevP; // a record placed on the line takes the last reading counted
            return;
        }
        // A reading or two beyond the lanes since the last counted, not yet
        // judged off: held to the odometer too (a cut across a bend reads
        // shorter than the arc).
        if (rejoined || mGapOff) {
            const float odo = mLastOdo - mPrevOdo;
            step = step < odo ? step : (odo > 0.0f ? odo : 0.0f);
        }
        checked = !rejoined;
        credit(step);
        if (step >= kDirStepM) {
            mDir = along > 0.0f ? 1 : -1;
        }
    }
    setPrev(p, tMs);
    mPrevChecked = checked;
    if (step > 0.0f && mDriftOn) {
        trackDrift(pr.tau, pr.lateralM, step);
    }
}

void Tracker::trackDrift(float tau, float lateral, float progressM) noexcept
{
    // A translation between GPS and the model, from the lateral offsets
    // weighted over about the last lap. A shift of the runner's own line
    // (another lane) is the same all the way round and cancels out over a
    // lap; a translation does not. It moves at most driftPerLapM a lap.
    const float len    = lapLen();
    const float lambda = std::exp(-progressM / len);
    const Vec2  n      = mModel.normalAt(tau);
    const float la     = lateral + dot(n, mDrift);
    // Each reading weighted by its HDOP, relative to the mean
    // weight over the same span, so the prior below keeps its strength.
    const float hw = hdopWeight(mHdop, mCfg);
    mDW = lambda * mDW + hw;
    mDN = lambda * mDN + 1.0f;
    const float w = hw * (mDN / mDW);
    mDA[0] = lambda * mDA[0] + w * n.x * n.x;
    mDA[1] = lambda * mDA[1] + w * n.x * n.y;
    mDA[2] = lambda * mDA[2] + w * n.y * n.y;
    mDB[0] = lambda * mDB[0] + w * la * n.x;
    mDB[1] = lambda * mDB[1] + w * la * n.y;

    // Solve (A + eps I) t = b + eps d: with too few directions seen, the
    // estimate stays near the current offset.
    const float eps = 2.0f;
    const float a   = mDA[0] + eps, b = mDA[1], c = mDA[2] + eps;
    const float det = a * c - b * b;
    if (!(det > 1e-6f)) {
        return;
    }
    const float rx = mDB[0] + eps * mDrift.x;
    const float ry = mDB[1] + eps * mDrift.y;
    const Vec2  t{(c * rx - b * ry) / det, (a * ry - b * rx) / det};
    Vec2        step = t - mDrift;
    const float cap  = mCfg.driftPerLapM * progressM / len;
    const float l    = length(step);
    if (l > cap && l > 0.0f) {
        step = step * (cap / l);
    }
    mDrift = mDrift + step;
}

// ---------------------------------------------------------------------------
// Return visits: lining a stored track up with the day's GPS
// ---------------------------------------------------------------------------

Vec2 Tracker::shrinkOffset(Vec2 d, const float A[3], float scale, bool* unsure) const noexcept
{
    // The offset used is the estimate, direction by direction, only as far
    // as the points are sure of it: along each eigenvector of A (eigenvalue
    // l), the component c is used in full beyond alignSigHi standard errors
    // (scale / sqrt(l)), not at all within alignSigLo, and in proportion
    // between. A day's offset of several metres is used whole; a track
    // stored in the right place is not moved by noise; and along a straight
    // before the first bend, where nothing is known yet, nothing moves.
    const float a    = A[0] + 1.0f, b = A[1], c = A[2] + 1.0f;
    const float tr   = a + c;
    const float det  = a * c - b * b;
    const float disc = 0.25f * tr * tr - det;
    const float root = std::sqrt(disc > 0.0f ? disc : 0.0f);
    const float l1   = 0.5f * tr + root;
    const float l2   = 0.5f * tr - root;
    // Eigenvector of l1.
    Vec2 e1{b, l1 - a};
    if (length(e1) < 1e-6f) {
        e1 = (a >= c) ? Vec2{1.0f, 0.0f} : Vec2{0.0f, 1.0f};
    }
    e1 = e1 * (1.0f / length(e1));
    const Vec2 e2{-e1.y, e1.x};
    const float lo   = mCfg.alignSigLo;
    const float span = mCfg.alignSigHi > lo + 0.01f ? mCfg.alignSigHi - lo : 0.01f;
    bool between = false;
    auto used = [&](float comp, float l) {
        const float se = scale / std::sqrt(l > 1e-3f ? l : 1e-3f);
        const float f  = (std::fabs(comp) / (se > 1e-3f ? se : 1e-3f) - lo) / span;
        between = between || (f > 0.0f && f < 1.0f);
        return comp * (f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f));
    };
    const Vec2 out = e1 * used(dot(d, e1), l1) + e2 * used(dot(d, e2), l2);
    if (unsure != nullptr) {
        *unsure = between;
    }
    return out;
}

bool Tracker::solveAlignment(const TrackModel& m, Vec2& d, float A[3], float& scale) const noexcept
{
    // A free 2D offset d between GPS and the model (the shape stays fixed),
    // from the calibrator's points, each against its own lane's line: Gauss-
    // Newton on the lateral offsets, with Huber weights. A weak prior holds d
    // where it is in a direction no point has faced yet (along a straight).
    const uint16_t n = mCal.pointCount();
    if (n < 3 || !m.isValid()) {
        return false;
    }
    const float huber = mCfg.alignHuberM > 0.1f ? mCfg.alignHuberM : 0.1f;
    const float prior = 1.0f;
    // Each point is also weighted by its HDOP, relative to the mean
    // weight, so the prior keeps its strength.
    float wSum = 0.0f;
    for (uint16_t i = 0; i < n; ++i) {
        wSum += mCal.pointWeight(i);
    }
    const float wNorm = static_cast<float>(n) / wSum;
    for (int it = 0; it < 6; ++it) {
        float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, b0 = 0.0f, b1 = 0.0f;
        float u0 = 0.0f, u1 = 0.0f, u2 = 0.0f;
        for (uint16_t i = 0; i < n; ++i) {
            const float off = mTable.lineOffsetM(mCal.pointLane(i));
            const TrackModel::Projection pr = m.project(mCal.point(i) - d, off);
            const Vec2  nn = m.normalAt(pr.tau);
            const float r  = pr.lateralM;
            const float w  = (std::fabs(r) <= huber ? 1.0f : huber / std::fabs(r)) * (mCal.pointWeight(i) * wNorm);
            a0 += w * nn.x * nn.x;
            a1 += w * nn.x * nn.y;
            a2 += w * nn.y * nn.y;
            b0 += w * nn.x * r;
            b1 += w * nn.y * r;
            u0 += nn.x * nn.x;
            u1 += nn.x * nn.y;
            u2 += nn.y * nn.y;
        }
        // Moving the model by step lowers each lateral offset by n . step.
        const float a = a0 + prior, b = a1, c = a2 + prior;
        const float det = a * c - b * b;
        if (!(det > 1e-6f)) {
            return false;
        }
        Vec2 step{(c * b0 - b * b1) / det, (a * b1 - b * b0) / det};
        const float sl = length(step);
        if (sl > kAlignMaxStepM) {
            step = step * (kAlignMaxStepM / sl); // small steps: no leaping to the far straight
        }
        d = d + step;
        A[0] = u0;
        A[1] = u1;
        A[2] = u2;
        if (!std::isfinite(d.x) || !std::isfinite(d.y)) {
            return false;
        }
        if (length(step) < 0.01f) {
            break;
        }
    }
    TrackModel shifted = m;
    shifted.set(m.centre() + d, m.headingRad(), m.kerbRadiusM(), m.clockwise());
    scale = mCal.scaleFor(shifted, 0.0f);
    return true;
}

bool Tracker::solveTurn(const TrackModel& m, Vec2 d, float& turnRad, float& seRad) const noexcept
{
    // The stored model, moved by d, is also turned about its centre
    // by turnRad to fit this run's points best (Gauss-Newton on the lateral
    // offsets, three unknowns, Huber and HDOP weights as solveAlignment). A
    // neighbour turned 15 to 50 degrees can be lined up by an offset alone
    // well enough to pass the checks above; turned as well, it fits,
    // and the turn shows it is another track. Its standard error comes from
    // the scatter of the points about the turned model.
    const uint16_t n = mCal.pointCount();
    if (n < 6 || !m.isValid()) {
        return false;
    }
    const float huber = mCfg.alignHuberM > 0.1f ? mCfg.alignHuberM : 0.1f;
    float wSum = 0.0f;
    for (uint16_t i = 0; i < n; ++i) {
        wSum += mCal.pointWeight(i);
    }
    const float wNorm = static_cast<float>(n) / wSum;
    float th = 0.0f;
    float N[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}; // a00 a01 a02 a11 a12 a22
    float rr = 0.0f, ww = 0.0f;
    for (int it = 0; it < kTurnIterations; ++it) {
        TrackModel mm = m;
        mm.set(m.centre() + d, m.headingRad() + th, m.kerbRadiusM(), m.clockwise());
        const Vec2 c = mm.centre();
        float b[3] = {0.0f, 0.0f, 0.0f};
        for (float& v : N) {
            v = 0.0f;
        }
        rr = ww = 0.0f;
        for (uint16_t i = 0; i < n; ++i) {
            const float off = mTable.lineOffsetM(mCal.pointLane(i));
            const TrackModel::Projection pr = mm.project(mCal.point(i), off);
            const Vec2  nn = mm.normalAt(pr.tau);
            const Vec2  x  = mm.pointAt(pr.tau, off) - c;
            const float r  = pr.lateralM;
            const float w  = (std::fabs(r) <= huber ? 1.0f : huber / std::fabs(r)) * (mCal.pointWeight(i) * wNorm);
            // Moving the model by (dx, dy) and turning it by dth lowers r by
            // n . (dx, dy) + dth n . perp(x).
            const float j[3] = {nn.x, nn.y, nn.x * -x.y + nn.y * x.x};
            N[0] += w * j[0] * j[0];
            N[1] += w * j[0] * j[1];
            N[2] += w * j[0] * j[2];
            N[3] += w * j[1] * j[1];
            N[4] += w * j[1] * j[2];
            N[5] += w * j[2] * j[2];
            b[0] += w * j[0] * r;
            b[1] += w * j[1] * r;
            b[2] += w * j[2] * r;
            rr += w * r * r;
            ww += w;
        }
        // The same weak hold on the offset as solveAlignment.
        float A[6] = {N[0] + 1.0f, N[1], N[2], N[3] + 1.0f, N[4], N[5] + 1e-3f};
        float step[3];
        if (!solve3(A, b, step)) {
            return false;
        }
        Vec2 sd{step[0], step[1]};
        const float sl = length(sd);
        if (sl > kAlignMaxStepM) {
            sd = sd * (kAlignMaxStepM / sl);
        }
        const float st = clampf(step[2], -kTurnMaxStepRad, kTurnMaxStepRad);
        d  = d + sd;
        th += st;
        if (!std::isfinite(d.x) || !std::isfinite(d.y) || !std::isfinite(th)) {
            return false;
        }
        if (sl < 0.01f && std::fabs(st) < 1e-4f) {
            break;
        }
    }
    // The variance of the turn: the scatter times the turn's part of the
    // inverse normal matrix (by its cofactor).
    const float det = N[0] * (N[3] * N[5] - N[4] * N[4]) - N[1] * (N[1] * N[5] - N[4] * N[2])
        + N[2] * (N[1] * N[4] - N[3] * N[2]);
    if (!(det > 1e-9f) || !(ww > 3.0f)) {
        return false;
    }
    const float s2 = rr / (ww - 3.0f);
    turnRad = th;
    seRad   = std::sqrt(s2 * (N[0] * N[3] - N[1] * N[1]) / det);
    return true;
}

float Tracker::alignScaleWiden() const noexcept
{
    // The robust scale of the points grows with their noise, which grows with
    // their HDOP: at an HDOP of 1.4 a right track fits 1.4 times as loosely.
    // The wrong-pick limit widens with the root mean square HDOP of the
    // points over kAlignScaleRefHdop, never narrows, and is alignMaxScaleM
    // for points with no HDOP (unwidened, the limit dropped 29 right tracks in
    // 20,000 sweep runs at 4 to 5 m noise, all with that HDOP at 1.09 to 1.50).
    float   sum = 0.0f;
    uint16_t n  = 0;
    for (uint16_t i = 0; i < mCal.pointCount(); ++i) {
        const float h = mCal.pointHdop(i);
        if (h > 0.0f) {
            sum += h * h;
            ++n;
        }
    }
    if (n == 0) {
        return 1.0f;
    }
    const float k = std::sqrt(sum / static_cast<float>(n)) / kAlignScaleRefHdop;
    return k > 1.0f ? k : 1.0f;
}

void Tracker::alignStep(uint32_t tMs, Events& ev) noexcept
{
    mAlignPts = mCal.pointCount();
    if (mAlignPts < kAlignMinPoints) {
        return;
    }
    // From where the last solve ended and from no offset: the better fit
    // wins, so one poor early solve cannot lead the next ones astray. Where a
    // straight meets a bend two offsets can fit about as well; a day's GPS
    // offset is more likely small, so then the smaller one wins.
    Vec2  d     = mAlign.offset;
    float A[3]  = {0.0f, 0.0f, 0.0f};
    float scale = 0.0f;
    const bool fromLast = solveAlignment(mModel, d, A, scale);
    Vec2  d0     = Vec2();
    float A0[3]  = {0.0f, 0.0f, 0.0f};
    float scale0 = 0.0f;
    const bool fromZero = solveAlignment(mModel, d0, A0, scale0);
    if (!fromLast && !fromZero) {
        return;
    }
    const bool similar = fromLast && fromZero && std::fabs(scale0 - scale) <= kAlignSimilarFit * std::fmin(scale0, scale);
    if (!fromLast || (fromZero && (similar ? length(d0) < length(d) : scale0 < scale))) {
        d     = d0;
        scale = scale0;
        A[0]  = A0[0];
        A[1]  = A0[1];
        A[2]  = A0[2];
    }
    bool unsure = false;
    mDrift = shrinkOffset(d, A, scale, &unsure);
    mAlignA[0] = A[0];
    mAlignA[1] = A[1];
    mAlignA[2] = A[2];
    mAlign.offset = d;
    mAlign.scaleM = scale;

    // Not this track: far further off than any day's GPS offset (counting
    // only what the points are sure of, the offset in use: along a straight
    // the estimate can wander far before a bend pins it), or a poor fit
    // whatever the offset.
    const float done = static_cast<float>(mDistM);
    const float path = static_cast<float>(mAlignPts) * mCal.spacingM();
    if ((done >= mCfg.alignMinM || path >= mCfg.alignMaxM)
        && (length(mDrift) > mCfg.alignMaxOffsetM || scale > mCfg.alignMaxScaleM * alignScaleWiden())) {
        abandonStored(tMs, ev);
        return;
    }

    // Lined up once the points face enough directions (roughly the first
    // bend: the smaller eigenvalue of the sum of n n^T against its trace),
    // and each direction of the offset is either used whole or not at all;
    // in between, more points settle it. In any case by alignMaxM.
    const float tr   = A[0] + A[2];
    const float det  = A[0] * A[2] - A[1] * A[1];
    const float disc = 0.25f * tr * tr - det;
    const float lmin = 0.5f * tr - std::sqrt(disc > 0.0f ? disc : 0.0f);
    if ((done >= mCfg.alignMinM && lmin >= mCfg.alignCondFrac * tr && !unsure) || done >= mCfg.alignMaxM) {
        // Lined up by an offset, but would it fit better turned? A
        // neighbour turned 15 to 50 degrees can pass the checks above; turned
        // clearly, it is another track, dropped as a wrong pick before any
        // distance is measured on it.
        if (turnTest(mAlign.offset)) {
            mAlign.turned = true;
            abandonStored(tMs, ev);
            return;
        }
        endAlignment(tMs);
    }
}

void Tracker::endAlignment(uint32_t tMs) noexcept
{
    mAlign.aligning = false;
    mAlign.done     = true;
    mAlign.endM     = static_cast<float>(mDistM);
    mAlign.endTMs   = tMs;
    // Drift tracking takes over from the offset found, seeded with its normal
    // equations so it starts there and then moves at most driftPerLapM a lap.
    mDriftOn = true;
    mDA[0] = mAlignA[0];
    mDA[1] = mAlignA[1];
    mDA[2] = mAlignA[2];
    mDB[0] = mDA[0] * mDrift.x + mDA[1] * mDrift.y;
    mDB[1] = mDA[1] * mDrift.x + mDA[2] * mDrift.y;
    mDW = mDN = 0.0f;
}

void Tracker::abandonStored(uint32_t tMs, Events& ev) noexcept
{
    // A wrong pick: the run carries on as on a new track. What was measured
    // stays; GPS distance from here, calibration goes on from the points it
    // has, and the line starts again on its first fit.
    mAlign.aligning  = false;
    mAlign.abandoned = true;
    mAlign.endM      = static_cast<float>(mDistM);
    mAlign.endTMs    = tMs;
    if (mLine && !mAlign.confirmed) {
        // Measured on the line of a track the runner was not on: from where
        // that line started, the distance is GPS distance, as on a track not
        // stored. It is made up to that, never taken down.
        // To the reading before this one: update() credits this reading's
        // step once the line has ended.
        const double gps  = static_cast<double>(mLastOdo - mOdoStep - mLineOdo);
        const double line = mDistM - mLineDistM;
        if (gps > line) {
            credit(static_cast<float>(gps - line));
        }
    }
    mSupplied   = false;
    mPlaced     = false;
    mModel.clear();
    endLine();
    mCal.setLockLaps(1); // a new track: its first passing fit is the calibration
    mCal.reopen();       // the stored track's visit check had rejected: fit again
    mDriftOn    = false;
    mDrift      = Vec2();
    mDA[0] = mDA[1] = mDA[2] = 0.0f;
    mDB[0] = mDB[1] = 0.0f;
    mDW = mDN = 0.0f;
    mWantSwitch = false;
    const Calibrator::FitInfo& fit = mCal.lastFit();
    if (mCal.hasModel() || (fit.valid && fit.failed == Calibrator::Reject::None)) {
        // A fit of this run's own has passed: the line starts on it. A check
        // (made while the stored track was in use) is locked by the next fit;
        // a locked fit is the calibration from here, as at a lock.
        mModel = mCal.model();
        mModel.setGeo(mFrame);
        mWantSwitch = true;
        if (mCal.hasModel()) {
            addEvent(ev, EventType::CalibrationLocked, tMs);
            mDriftOn = true;
        }
    }
    setMode(Mode::Calibrating, tMs, ev);
}

void Tracker::checkVisit() noexcept
{
    // The visit's own locked fit against the stored track, once the day's
    // offset is removed: the offset that best lines the stored track up with
    // all of this run's points.
    const TrackModel& v = mCal.model();
    const Calibrator::FitInfo& f = mCal.lastFit();
    Vec2  d     = mDrift;
    float A[3]  = {0.0f, 0.0f, 0.0f};
    float scale = 0.0f;
    if (!v.isValid() || !mStored.isValid() || !solveAlignment(mStored, d, A, scale)) {
        return;
    }
    TrackModel s = mStored;
    s.set(mStored.centre() + d, mStored.headingRad(), mStored.kerbRadiusM(), mStored.clockwise());

    float dh = std::fmod(std::fabs(v.headingRad() - s.headingRad()), 3.14159265f);
    if (dh > 0.5f * 3.14159265f) {
        dh = 3.14159265f - dh;
    }
    mVisit.done       = true;
    mVisit.headingDeg = dh * 57.2957795f;
    mVisit.radiusM    = std::fabs(v.kerbRadiusM() - s.kerbRadiusM());
    mVisit.centreM    = length(v.centre() - s.centre());
    const float own   = f.scaleM > 0.3f ? f.scaleM : 0.3f;
    mVisit.scaleRatio = mCal.scaleFor(s, f.runnerM) / own;

    const bool agree = mVisit.headingDeg <= mCfg.visitAgreeHeadingDeg && mVisit.radiusM <= mCfg.visitAgreeRM
        && mVisit.centreM <= mCfg.visitAgreeCentreM && mVisit.scaleRatio <= mCfg.visitAgreeScaleRatio;
    const bool differ = mVisit.headingDeg > mCfg.visitReplaceHeadingDeg || mVisit.radiusM > mCfg.visitReplaceRM
        || mVisit.centreM > mCfg.visitReplaceCentreM || mVisit.scaleRatio > mCfg.visitReplaceScaleRatio;
    mVisit.kind = agree ? StoreOutcome::Kind::Updated
                        : (differ ? StoreOutcome::Kind::Replaced : StoreOutcome::Kind::Unchanged);

    if (differ && mLine) {
        // The stored track does not fit this visit (resurfaced, or a poor
        // first calibration): the rest of this run uses the visit's own fit,
        // which sits where today's GPS is, so drift tracking starts again
        // from zero.
        TrackModel m = v;
        m.setGeo(mFrame);
        rebaseModel(m, Vec2());
        mDA[0] = mDA[1] = mDA[2] = 0.0f;
        mDB[0] = mDB[1] = 0.0f;
        mDW = mDN = 0.0f;
        mDriftOn = true;
    }
}

void Tracker::turnStep(uint32_t tMs, Events& ev) noexcept
{
    // The turn test again, on the points so far. Lining up can end
    // after 100 m, a straight and part of a bend, where a turn and an offset
    // look alike; half a lap pins the turn to a degree or two.
    if (turnTest(mDrift)) {
        dropTurned(tMs, ev);
    }
}

bool Tracker::turnTest(Vec2 offset) noexcept
{
    // One turn test on the points so far, from the offset in use. A
    // clear turn (kTurnLimitDeg, kTurnSigma standard errors) counts only on
    // kTurnMinPathM of points or more, and drops the track only when two
    // tests in a row find it, the same way round: on a bend's worth of points
    // at 5 m noise one test found a right track turned 30 degrees.
    mTurnPts = mCal.pointCount();
    float turn = 0.0f, se = 0.0f;
    if (!solveTurn(mModel, offset, turn, se)) {
        mTurnRun = 0;
        return false;
    }
    mAlign.turnDeg   = turn * 57.2957795f;
    mAlign.turnSeDeg = se * 57.2957795f;
    const float path = static_cast<float>(mTurnPts) * mCal.spacingM();
    const bool  clear = path >= kTurnMinPathM && std::fabs(mAlign.turnDeg) >= kTurnLimitDeg
        && std::fabs(mAlign.turnDeg) >= kTurnSigma * mAlign.turnSeDeg;
    if (!clear) {
        mTurnRun = 0;
        return false;
    }
    const int8_t way = turn > 0.0f ? 1 : -1;
    mTurnRun = (mTurnRun * way > 0) ? static_cast<int8_t>(mTurnRun + way) : way;
    return mTurnRun * way >= kTurnRuns;
}

void Tracker::firstFitCheck(uint32_t tMs, Events& ev) noexcept
{
    // The visit's first fit against the stored track: their headings (an
    // offset does not turn a track). Turned by kTurnLimitDeg or more, it is
    // another track; otherwise the stored track is confirmed. A one-lap fit's
    // heading is within about 1.5 degrees (95th percentile, docs/OVAL.md); R
    // and the centre are left to the visit check at lock, where a changed
    // track is replaced, not dropped.
    const TrackModel& v = mCal.model();
    if (!v.isValid() || !mStored.isValid()) {
        return; // the next fit, then
    }
    float dh = std::fmod(std::fabs(v.headingRad() - mStored.headingRad()), 3.14159265f);
    if (dh > 0.5f * 3.14159265f) {
        dh = 3.14159265f - dh;
    }
    if (dh * 57.2957795f >= kTurnLimitDeg) {
        mAlign.turnDeg = dh * 57.2957795f;
        dropTurned(tMs, ev);
    } else {
        confirmStored(1);
    }
}

void Tracker::confirmStored(uint8_t by) noexcept
{
    mAlign.confirmed   = true;
    mAlign.confirmedBy = by;
}

void Tracker::dropTurned(uint32_t tMs, Events& ev) noexcept
{
    // The stored track is turned from this one: another track beside it.
    // What was measured on it stays (its line is close to this track's for
    // much of the way); the run carries on as on a new track.
    mAlign.turned = true;
    mAlign.dropM  = static_cast<float>(mDistM);
    abandonStored(tMs, ev);
}

StoreOutcome Tracker::storeOutcome() const noexcept
{
    StoreOutcome o;
    const bool locked = mCal.stage() == Calibrator::Stage::Locked && mCal.hasModel();
    if (locked) {
        o.model = mCal.model();
        o.model.setGeo(mFrame);
        o.quality.scaleM = mCal.lastFit().scaleM;
        o.quality.shapeM = mCal.lastFit().shapeM;
    }
    if (!mStoredGiven) {
        o.kind = locked ? StoreOutcome::Kind::New : StoreOutcome::Kind::None;
    } else if (mAlign.abandoned) {
        // A wrong pick. Its own fit replaces the picked track if the two are
        // close and run the same way (then it was this track after all,
        // badly stored), else it is a new track. Turned beyond
        // visitReplaceHeadingDeg, it is another track beside the picked one,
        // a warm-up track beside the main one, and both are kept.
        float dh = 0.0f;
        if (locked && mStored.isValid()) {
            dh = std::fmod(std::fabs(o.model.headingRad() - mStored.headingRad()), 3.14159265f);
            if (dh > 0.5f * 3.14159265f) {
                dh = 3.14159265f - dh;
            }
        }
        if (!locked) {
            o.kind = StoreOutcome::Kind::None;
        } else if (mStored.isValid() && length(o.model.centre() - mStored.centre()) <= mCfg.storeReplaceNearM
                   && dh * 57.2957795f <= mCfg.visitReplaceHeadingDeg) {
            o.kind = StoreOutcome::Kind::Replaced;
        } else {
            o.kind = StoreOutcome::Kind::New;
        }
    } else if (locked && mVisit.done) {
        o.kind = mVisit.kind;
    } else {
        o.kind = mAlign.done ? StoreOutcome::Kind::Unchanged : StoreOutcome::Kind::None;
    }
    if (o.kind == StoreOutcome::Kind::None || o.kind == StoreOutcome::Kind::Unchanged) {
        o.model.clear();
        o.quality = FitQuality();
    }
    return o;
}

bool Tracker::lanePosition(double& lat, double& lon) const noexcept
{
    // The reading projected onto the lane line, as lineReading()
    // projects it, and put back in GPS terms.
    if (!mRunning || !mModel.isValid() || !mHaveLastP || !mLastGood || !mFrame.hasOrigin()) {
        return false;
    }
    const float off = lineOffset();
    const TrackModel::Projection pr = mModel.project(mLastP - mDrift, off);
    mFrame.toLatLon(mModel.pointAt(pr.tau, off) + mDrift, lat, lon);
    return true;
}

// ---------------------------------------------------------------------------
// Derived values
// ---------------------------------------------------------------------------

Tracker::CalStage Tracker::calibrationStage() const noexcept
{
    if (mSupplied) {
        return CalStage::Supplied;
    }
    switch (mCal.stage()) {
    case Calibrator::Stage::Locked:   return CalStage::Locked;
    case Calibrator::Stage::Rejected: return CalStage::Rejected;
    default:                          return CalStage::None;
    }
}

bool Tracker::lockedModel(TrackModel& out) const noexcept
{
    if (mSupplied || mCal.stage() != Calibrator::Stage::Locked || !mModel.isValid()) {
        return false;
    }
    out = mModel;
    return true;
}

} // namespace Oval
