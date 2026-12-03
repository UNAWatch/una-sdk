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

/** How much of each reading goes into the smoothed position the running
 *  direction is judged by. */
constexpr float kDirSmooth = 0.3f;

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

/** The speed along the line when the filter starts: a line fit over the
 *  readings of the last kSpeedWindowMs. */
constexpr int32_t kSpeedWindowMs = 5000;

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
    mResumeT     = 0;
    mPauses.reset();

    mDistM       = 0.0;
    mShownM      = 0.0f;
    mHaveOdo     = false;
    mLastOdo     = 0.0f;
    mLastOdoT    = 0;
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
    mX          = 0.0f;
    mV          = 0.0f;
    mFilterT    = 0;
    mUmax       = 0.0f;
    mFilterOdo  = 0.0f;
    mGapHadFix  = false;
    mGapNoFix   = false;
    mLineDistM  = 0.0;
    mLineOdo    = 0.0f;
    mOutliers   = 0;
    mNeedAnchor = false;
    mResumeRunM = 0.0f;

    mOff           = false;
    mLeft          = false;
    mOffRun        = 0;
    mOnRun         = 0;
    mOffSinceT     = 0;
    mOffFirstT     = 0;
    mOffFirstDistM = 0.0f;
    mOffV          = 0.0f;
    mRejoinPos     = 0.0f;
    mRejoinT       = 0;
    mSafeUmax      = 0.0f;
    mSafeDistM     = 0.0;
    mSafeT         = 0;
    mHaveSafe      = false;
    mLastZ         = 0.0f;
    mHaveZ         = false;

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
    mHaveDirP    = false;
    mDirP        = Vec2();
    mDirAcc      = 0.0f;
    mDirPeak     = 0.0f;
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
    // On the line, the runner ran on from the last reading to the pause:
    // that much is credited, at the speed then, as the odometer credits its
    // share of the step.
    if (mLine && !mOff && mNeedAnchor) {
        // Paused again before the line restarted: the odometer's share run
        // since the resume counts, as the reading after it would have counted
        // it, no faster than maxSpeedMps since the resume.
        const float most = resumeShareCap(tMs);
        credit(mResumeRunM < most ? mResumeRunM : most);
        mResumeRunM = 0.0f;
    } else if (mLine && !mOff) {
        const int32_t sinceMs = msDiff(tMs, mFilterT);
        if (sinceMs > static_cast<int32_t>(mCfg.maxCrossGapMs)) {
            // A gap still open at the pause (a dropout, or a spell of HDOP
            // over maxHdop): no reading places the runner, so the way over
            // it is the odometer's, as the run counts it with no lane, no
            // faster than maxSpeedMps. The resume restarts the line.
            const float odo  = mLastOdo - mFilterOdo;
            const float most = mCfg.maxSpeedMps * 0.001f * static_cast<float>(sinceMs);
            credit(odo < most ? odo : most);
        } else if (sinceMs > 0 && mV >= mCfg.stillMps) {
            const float to = mX + mV * 0.001f * static_cast<float>(sinceMs);
            if (to > mUmax) {
                credit(to - mUmax);
                mUmax = to;
            }
        }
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
    if (!mNeedAnchor) {
        mResumeT = tMs; // a second pause before the line restarted waits on from the first
    }
    mOffRun  = 0; // judged afresh from the resume
    mOnRun   = 0;
    if (mOff) {
        // Off the track at the pause: back on, the spell credits nothing
        // along the track, as for a pause on it; still off, offTrackMs
        // counts from the resume.
        mOffV      = 0.0f;
        mOffSinceT = tMs;
    }
    mHaveSafe = false; // from before the pause
    mPaused   = false;
    // Where the runner went while paused is not credited, nor taken for
    // running: the direction's smoothed position starts again. A share
    // still held (the step into a second pause) carries on to the next
    // reading on the line.
    mNeedAnchor = mLine;
    mHaveDirP   = false;
    mRecentCount = 0; // the speed is judged afresh from the resume
    mWasMoving   = false;
}

bool Tracker::setLane(uint8_t lane) noexcept
{
    if (!mTable.isValidLane(lane)) {
        return false;
    }
    if (mRunning && mLine && lane != mLane) {
        // The runner stays where they are; only the line under them changes.
        // Positions are carried over by station, laps and all, so the rest
        // is measured on the new lane's line.
        const float oldOff = lineOffset();
        const float oldLen = lapLen();
        const float kx     = std::floor(mX / oldLen);
        const float ku     = std::floor(mUmax / oldLen);
        const float tauX   = mModel.tauOf(mX - kx * oldLen, oldOff);
        const float tauU   = mModel.tauOf(mUmax - ku * oldLen, oldOff);
        mLane = lane;
        const float newLen = lapLen();
        mX        = posOf(tauX) + kx * newLen;
        mUmax     = posOf(tauU) + ku * newLen;
        mHaveSafe = false;
        mHaveZ    = false;
        mOnRun    = 0; // a rejoin under way restarts on the new line
    }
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

    // The odometer's step since it last moved: GPS distance, with paused
    // time already left out. Through a dropout it can stay put while the
    // runner runs on, and add the way at the next fix.
    bool           good    = isGood(s);
    float          odoStep = 0.0f;
    const uint32_t stepT   = mHaveOdo ? mLastOdoT : s.tMs;
    if (mHaveOdo && odometerM > mLastOdo) {
        odoStep = odometerM - mLastOdo;
    }
    // A reading with a fix dates the next step even when the odometer did
    // not move (the runner standing): only readings with no fix carry it
    // back.
    if (!mHaveOdo || odometerM != mLastOdo || s.fix) {
        mLastOdoT = s.tMs;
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
        // The readings recentSpeed() fits and movingOn() judges: running,
        // not the pause.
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
    } else if (mNeedAnchor && odoStep > 0.0f) {
        // Resumed, and not yet back on the line: the share of each step run
        // since the resume is kept for the reading the line restarts on
        // (readings with no fix, or not on the track, carry it on).
        // The share is the step's active time after that resume, of its
        // active time (a step that began before it ran partly before the
        // pause: pause() credited the way to the pause or, over a gap still
        // open then, the odometer's to the last reading, and the rest of
        // that part is not counted).
        const uint32_t from     = msDiff(mResumeT, stepT) > 0 ? mResumeT : stepT;
        const int32_t  span     = msDiff(s.tMs, stepT);
        const int32_t  after    = msDiff(s.tMs, from);
        const float    activeMs = static_cast<float>(span > 0 ? span : 0) * mPauses.activeShare(stepT, s.tMs);
        const float    afterMs  = static_cast<float>(after > 0 ? after : 0) * mPauses.activeShare(from, s.tMs);
        if (activeMs > 0.0f && afterMs > 0.0f) {
            mResumeRunM += odoStep * clampf(afterMs / activeMs, 0.0f, 1.0f);
        }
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
    if (static_cast<float>(mDistM) > mShownM) {
        mShownM = static_cast<float>(mDistM);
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

float Tracker::recentSpeed(uint32_t tMs) const noexcept
{
    // Speed along the line over the last few seconds of readings, by a line
    // fit, so the filter starts at the runner's pace rather than from rest.
    const float off = lineOffset();
    float   st = 0.0f, sy = 0.0f, stt = 0.0f, sty = 0.0f, prev = 0.0f;
    uint8_t n = 0;
    const uint8_t count = mRecentCount < kSpeedReadings ? mRecentCount : kSpeedReadings;
    for (uint8_t i = 0; i < count; ++i) {
        const Recent& e  = mRecent[(mRecentHead + kRecent - count + i) % kRecent];
        const int32_t dt = msDiff(e.tMs, tMs);
        if (dt < -kSpeedWindowMs) {
            continue;
        }
        const float pos = posOf(mModel.project(e.p - mDrift, off).tau);
        const float y   = n == 0 ? pos : nearest(pos, prev);
        const float t   = 0.001f * static_cast<float>(dt);
        prev = y;
        st  += t;
        sy  += y;
        stt += t * t;
        sty += t * y;
        ++n;
    }
    if (n < 3) {
        return 0.0f;
    }
    const float fn  = static_cast<float>(n);
    const float sxx = stt - st * st / fn;
    if (!(sxx > 1e-3f)) {
        return 0.0f;
    }
    return clampf((sty - st * sy / fn) / sxx, 0.0f, mCfg.maxSpeedMps);
}

void Tracker::beginLine(float pos, uint32_t tMs) noexcept
{
    mLine       = true;
    mWantSwitch = false;
    mX          = pos;
    mV          = recentSpeed(tMs);
    mFilterT    = tMs;
    mFilterOdo  = mLastOdo;
    mGapHadFix  = false;
    mGapNoFix   = false;
    mUmax       = pos;
    mOutliers   = 0;
    mLineDistM  = mDistM;
    mLineOdo    = mLastOdo;
    mResumeRunM = 0.0f;
    mDirPeak    = mDirAcc; // a turn credits only the way back run on the line
    mOff        = false;
    mLeft       = false;
    mOffRun     = 0;
    mOnRun      = 0;
    mNeedAnchor = false;
    mHaveSafe   = false;
    mHaveZ      = false;
}

void Tracker::endLine() noexcept
{
    mLine        = false;
    mOff         = false;
    mLeft        = false;
    mOffRun      = 0;
    mOnRun       = 0;
    mNeedAnchor  = false;
    mHaveSafe    = false;
    mHaveZ       = false;
    mHaveLateral = false;
    mOffLanesM   = 0.0f;
}

void Tracker::anchor(float pos, uint32_t tMs, float allowM) noexcept
{
    // Back on the line after time off the track. Ground covered meanwhile is
    // not credited beyond allowM: only what the runner runs from here. A
    // move within outlierM is taken as noise.
    if (pos > mUmax + mCfg.outlierM + allowM) {
        // Further on than allowM: allowM of it is credited (after a short
        // spell off, as far as running on at the speed before would have
        // gone), the rest is not. Crediting none of it would make a false
        // alarm that ran a little over cost the whole spell.
        credit(allowM);
        mUmax = pos;
    }
    mX         = pos;
    mV         = recentSpeed(tMs);
    mFilterT   = tMs;
    mFilterOdo = mLastOdo;
    mGapHadFix = false;
    mGapNoFix  = false;
    mOutliers  = 0;
    mHaveSafe  = false;
    mHaveZ     = false;
    mHaveDirP  = false; // the way off and back is not running along the track
}

void Tracker::rebaseModel(const TrackModel& next, Vec2 nextDrift) noexcept
{
    // A refined fit: keep the runner where they are on the track, now
    // measured on the new model. Nothing is credited or taken back.
    // Positions are compared in GPS coordinates, so the offset between GPS
    // and each model is allowed for.
    const float off  = lineOffset();
    const float len  = lapLen();
    const float revs = std::floor(mX / len);
    const float tauX = mModel.tauOf(mX - revs * len, off);
    const Vec2  here = mModel.pointAt(tauX, off) + mDrift;
    mModel = next;
    mDrift = nextDrift;
    const float xNew = posOf(mModel.project(here - mDrift, off).tau) + revs * lapLen();
    const float x    = nearest(xNew, mX);
    const float d    = x - mX;
    mX        = x;
    mUmax    += d;
    mHaveSafe = false;
    mHaveZ    = false;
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
        // Still lining up: GPS distance, and the running direction watched
        // (not the way walked while paused).
        if (!mPaused) {
            watchDirection(p, pr.tau);
        }
        return;
    }
    // The way back the watch has counted before this reading (a gap below
    // credits the rest of it itself).
    const float backBefore = mDirPeak - mDirAcc;
    // Not while off the track either: the way off and back is not running
    // along it.
    if (mLine && !mPaused && !mOff && onTrack) {
        if (watchDirection(p, pr.tau)) {
            return; // turned round: this reading was placed on the old direction
        }
    }
    const float pos = posOf(pr.tau);
    if (!mLine) {
        // A model is ready (lined up, or the first fit that passes the
        // checks): the line starts at a reading on the track, with no credit
        // for the start itself.
        const bool ready = mSupplied ? mAlign.done : mWantSwitch;
        if (!ready || mPaused || !onTrack) {
            return;
        }
        beginLine(pos, tMs);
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
        mOnRun = 0;
        if (!mOff) {
            if (++mOffRun == 1) {
                mOffFirstT     = tMs;
                mOffFirstDistM = static_cast<float>(mDistM);
            }
            if (mOffRun < (mCfg.offTrackReadings > 0 ? mCfg.offTrackReadings : 1)) {
                return;
            }
            mOff        = true;
            mOffSinceT  = tMs;
            mResumeRunM = 0.0f; // the way off is not run along the track
            // The last reading on the runner's line counts only if it is
            // recent: with a lane set that is not the one run, the runner is
            // never close to its line, and an old one would date the exit
            // back. Without it, the exit is the first reading off.
            if (mHaveSafe && msDiff(tMs, mSafeT) > static_cast<int32_t>(kSafeMaxAgeMs)) {
                mHaveSafe = false;
            }
            mOffV = (mV > 0.0f && !mNeedAnchor) ? mV : 0.0f;
            // The filter's momentum kept crediting as the runner turned away:
            // go back to the last reading close to the line. The distance
            // shown holds; only what is measured from here changes.
            if (mHaveSafe && mUmax - mSafeUmax >= 3.0f * mCfg.outlierM) {
                mHaveSafe = false; // too far back to be where the runner left
            } else if (mHaveSafe && mSafeUmax < mUmax) {
                if (mSafeDistM < mDistM) {
                    mDistM = mSafeDistM; // what was credited at that reading
                }
                mUmax = mSafeUmax;
            }
        }
        if (!mLeft && msDiff(tMs, mOffSinceT) >= static_cast<int32_t>(mCfg.offTrackMs)) {
            mLeft = true;
        }
        return;
    }
    mOffRun = 0;
    if (mOff) {
        if (mOnRun == 0) {
            mRejoinPos = pos;
            mRejoinT   = tMs;
        }
        if (++mOnRun < (mCfg.rejoinReadings > 0 ? mCfg.rejoinReadings : 1)) {
            return;
        }
        // Back on the track: restart from the first reading back. After a
        // short spell the way along the track is credited as far as running
        // on at the speed before would have gone, so a false alarm costs
        // nothing; after a real absence none of it is.
        mOff   = false;
        mOnRun = 0;
        float allow = 0.0f;
        if (mLeft || msDiff(mRejoinT, mOffSinceT) >= static_cast<int32_t>(mCfg.offTrackMs)) {
            // Away for offTrackMs or more, whether or not readings came
            // meanwhile (an outage): none of the way along is credited.
            mLeft = false;
        } else {
            const int32_t offMs = msDiff(mRejoinT, offTrackFromTMs());
            allow = mOffV * 0.001f * static_cast<float>(offMs > 0 ? offMs : 0);
        }
        // The filter restarts at the first reading back, so this one moves
        // it on by the time since.
        anchor(nearest(mRejoinPos, mUmax), mRejoinT, allow);
        // Back behind the mark, the way to it is not counted again (the
        // high-water mark), unless the runner resumed before coming back: as
        // at a resume on the track, the line then runs on from here, ahead
        // of the mark or behind it.
        if (mNeedAnchor) {
            mUmax = mX;
        }
        mNeedAnchor = false;
        mResumeRunM = 0.0f; // the rejoin allowance stands for the way meanwhile
    } else if (mNeedAnchor) {
        mNeedAnchor = false;
        // The runner ran on from the resume to this reading: the odometer's
        // share of each step after the resume (update() keeps it), as in Run.
        // The share before the pause was credited by pause(). No faster than
        // maxSpeedMps since the resume.
        {
            const float most = resumeShareCap(tMs);
            credit(mResumeRunM < most ? mResumeRunM : most);
            mResumeRunM = 0.0f;
        }
        // As in Run: what was run before the pause and what is run from the
        // resume both count, and the way between does not. The line runs on
        // from this reading.
        const float at = nearest(pos, mUmax);
        mUmax      = at;
        mX         = at;
        mV         = recentSpeed(tMs);
        mFilterT   = tMs;
        mFilterOdo = mLastOdo;
        mGapHadFix = false;
        mGapNoFix  = false;
        mOutliers  = 0;
        mHaveSafe = false;
        mHaveZ    = false;
        return;
    }

    // Unwrap the reading next to the prediction. After a gap in good
    // readings, the odometer since the last one says roughly how far the
    // runner went (readings with no fix or a poor HDOP keep it counting).
    const int32_t sinceMs = msDiff(tMs, mFilterT);
    const float   dt      = 0.001f * static_cast<float>(sinceMs > 0 ? sinceMs : 0);
    const bool    gap     = sinceMs > static_cast<int32_t>(mCfg.maxCrossGapMs);
    const float   pred    = gap ? mX + (mLastOdo - mFilterOdo) : mX + mV * dt;
    // A gap of poor readings only, each with a fix (a spell of HDOP over
    // maxHdop): the odometer summed their jitter, so it reads over rather
    // than under, and no more than it is credited (advance()), so a long rest
    // in poor GPS is not placed a lap on. Across a dropout it adds the chord,
    // which reads under: a gap with one is not capped.
    const bool poorSpell = gap && mGapHadFix && !mGapNoFix;
    if (gap) {
        // The odometer says how far, not which way: a runner who turned
        // round before the gap (not yet judged so) is that far back. When the
        // reading fits that clearly better, and running on to the same place
        // would have taken well over the speed before the gap (through a
        // dropout the odometer adds the chord, which fits a long way on as
        // well as the short way back), and the way back is a turn's worth (as
        // the direction watch judges one, widened by this reading's HDOP, so
        // a standing runner's noise is not), they turned: the way back is
        // credited, no faster than maxSpeedMps, and the model reversed here.
        const float odo   = mLastOdo - mFilterOdo;
        const float zf    = nearest(pos, mX + odo);
        const float zb    = nearest(pos, mX - odo);
        const float ef    = std::fabs((zf - mX) - odo);
        const float eb    = std::fabs((mX - zb) - odo);
        const float ahead = zb + lapLen() - mX; // the same place, running on
        const float vRef  = std::fabs(mV) > kTurnMinMps ? std::fabs(mV) : kTurnMinMps;
        const float paced = kTurnPaceK * vRef * dt + mCfg.outlierM;
        const bool  turnsWorth = backBefore + (mX - zb) >= mCfg.alignDirM * hdopWiden(mHdop, mCfg);
        if (zb < mX && eb + mCfg.outlierM < ef && ahead > paced && turnsWorth) {
            const float back = mX - zb;
            const float most = mCfg.maxSpeedMps * dt;
            const float ran  = back < most ? back : most;
            mX = zb;
            reverseOnLine(backBefore + ran);
            mV         = dt > 0.0f ? clampf(ran / dt, 0.0f, mCfg.maxSpeedMps) : 0.0f;
            mFilterT   = tMs;
            mFilterOdo = mLastOdo;
            mGapHadFix = false;
            mGapNoFix  = false;
            mOutliers  = 0;
            mHaveDirP  = false; // the smoothed position is from before the gap
            return;
        }
    }
    const float   z       = nearest(pos, pred);
    const float   zPrev    = mLastZ;
    const bool    havePrev = mHaveZ;
    const float   progress = advance(z, pred, tMs, gap, poorSpell);
    const bool    accepted = mFilterT == tMs; // not turned away as a jump
    // A reading the filter took, close to the runner's own line, whose raw
    // position still moved on along it, marks where the runner still was
    // running the track (the way off, across the other lanes, is not).
    if (accepted && std::fabs(pr.lateralM) <= mCfg.offTrackM * widen / 3.0f && havePrev && z > zPrev) {
        mSafeUmax  = mUmax;
        mSafeDistM = mDistM;
        mSafeT     = tMs;
        mHaveSafe  = true;
    }
    if (progress > 0.0f && mDriftOn) {
        trackDrift(pr.tau, pr.lateralM, progress);
    }
}

bool Tracker::watchDirection(Vec2 p, float tau) noexcept
{
    // Running the track the other way round: the runner's own movement
    // (lightly smoothed GPS positions, so neither noise nor the offset still
    // being lined up can fake it) has gone alignDirM against the model's
    // direction along the track, net: while a stored track is lined up, and
    // on the line on any track. A run-up the other way only delays it.
    const float off  = lineOffset();
    const Vec2  prev = mDirP;
    mDirP = mHaveDirP ? mDirP + (p - mDirP) * kDirSmooth : p;
    if (mHaveDirP && length(mDirP - prev) < mCfg.outlierM) {
        const Vec2 a = mModel.pointAt(tau, off);
        Vec2       t = mModel.pointAt(tau + 0.01f, off) - a;
        const float l = length(t);
        if (l > 1e-4f) {
            mDirAcc += dot(mDirP - prev, t * (1.0f / l));
        }
    }
    // Forward running counts for no more than alignDirM: turning round is
    // alignDirM against the direction, net, from wherever the runner turned.
    if (mDirAcc > mCfg.alignDirM) {
        mDirAcc = mCfg.alignDirM;
    }
    if (mDirAcc > mDirPeak) {
        mDirPeak = mDirAcc; // the furthest forward: where the runner turned
    }
    mHaveDirP = true;
    if (mDirAcc <= -mCfg.alignDirM) {
        // Same track, run the other way. On the line, the runner stays where
        // they are and measures on from there; the way back from where they
        // turned, which the line did not credit, is credited now.
        if (mLine) {
            reverseOnLine(mDirPeak - mDirAcc);
        } else {
            mModel = mModel.reversed();
            ++mAlign.flips;
            mDirAcc  = 0.0f;
            mDirPeak = 0.0f;
        }
        return true;
    }
    return false;
}

float Tracker::resumeShareCap(uint32_t tMs) const noexcept
{
    const int32_t sinceMs = msDiff(tMs, mResumeT);
    const float   active  = static_cast<float>(sinceMs > 0 ? sinceMs : 0) * mPauses.activeShare(mResumeT, tMs);
    return mCfg.maxSpeedMps * 0.001f * active;
}

void Tracker::reverseOnLine(float creditM) noexcept
{
    credit(creditM);
    rebaseModel(mModel.reversed(), mDrift);
    mUmax  = mX;
    mV     = -mV;
    mOnRun = 0; // a rejoin under way restarts on the new direction
    ++mAlign.flips;
    mDirAcc  = 0.0f;
    mDirPeak = 0.0f;
}

float Tracker::advance(float z, float pred, uint32_t tMs, bool gap, bool poorSpell) noexcept
{
    const int32_t dtMs   = msDiff(tMs, mFilterT);
    const float   dt     = dtMs > 0 ? 0.001f * static_cast<float>(dtMs) : 0.001f;
    const float   xPrev  = mX;
    const float   odoGap = mLastOdo - mFilterOdo;

    // Alpha-beta filter, with a gate against one-off jumps along the line.
    const float r    = z - pred;
    const float gate = mCfg.outlierM * hdopWiden(mHdop, mCfg) + 0.5f * mCfg.maxSpeedMps * dt;
    if (std::fabs(r) > gate && !gap) {
        if (++mOutliers < 3) {
            return 0.0f;
        }
        mX = z; // three in a row turned away: the filter was wrong
        mV = 0.0f;
    } else if (gap) {
        // After a gap in the readings (a dropout, or a spell of HDOP over
        // maxHdop) the runner went on at about the average speed over it:
        // carrying that on credits the way covered at once.
        const float vGap = (z - xPrev) / dt;
        mX = z;
        mV = clampf(vGap, 0.0f, mCfg.maxSpeedMps);
    } else {
        mX = pred + mCfg.abAlpha * r;
        mV = clampf(mV + mCfg.abBeta / dt * r, -mCfg.maxSpeedMps, mCfg.maxSpeedMps);
    }
    mOutliers  = 0;
    mFilterT   = tMs;
    mFilterOdo = mLastOdo;
    mGapHadFix = false;
    mGapNoFix  = false;
    mLastZ     = z;
    mHaveZ     = true;

    // Distance is a high-water mark on the smoothed position: noise and
    // jogging back and forth add nothing. Standing still adds nothing either,
    // even when noise moves the position on.
    float progress = 0.0f;
    if (mX > mUmax && mV >= mCfg.stillMps) {
        progress = mX - mUmax;
        if (gap && progress > mCfg.maxSpeedMps * dt) {
            progress = mCfg.maxSpeedMps * dt; // no faster than maxSpeedMps over the gap
        }
        if (poorSpell && progress > odoGap) {
            progress = odoGap > 0.0f ? odoGap : 0.0f; // no more than the kernel's distance
        }
        credit(progress);
        mUmax = mX;
    }
    return progress;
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
    mHaveDirP   = false; // the running direction judged afresh on the next model
    mDirAcc     = 0.0f;
    mDirPeak    = 0.0f;
    mCal.setLockLaps(1); // a new track: its first passing fit is the calibration
    mCal.reopen();       // the stored track's visit check had rejected: fit again
    mDriftOn    = false;
    mDrift      = Vec2();
    mDA[0] = mDA[1] = mDA[2] = 0.0f;
    mDB[0] = mDB[1] = 0.0f;
    mDW = mDN = 0.0f;
    mX          = 0.0f;
    mV          = 0.0f;
    mUmax       = 0.0f;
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
