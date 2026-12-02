/*******************************************************************************
 * @file   Config.hpp
 * @brief  Oval: every tuning threshold, with its default: reading quality,
 *         then calibration and measuring on the lane line, then stored
 *         tracks and return visits, then road and track in one run
 *         (Session). The GPS precision figure is HDOP, with the helpers
 *         that turn it into an error in metres and a weight.
 *
 *         docs/OVAL.md explains each one.
 ******************************************************************************/

#ifndef OVAL_CONFIG_HPP
#define OVAL_CONFIG_HPP

#include <cstdint>

namespace Oval {

struct Config {
    // Reading quality (the precision figure is HDOP) -------------------------

    /** Readings with a worse HDOP are not used for any position decision
     *  (the step-sum fallback, calibration, the lane line, joins and exits).
     *  Readings with no HDOP count as good. */
    float maxHdop = 4.0f;

    /** HDOP taken for a reading with none, the top of the normal range. Also
     *  the reference that readings are weighted against (hdopRelError()). */
    float unknownHdop = 1.5f;

    /** Metres of horizontal error per unit of HDOP (the user equivalent range
     *  error): hdopErrorM() is HDOP times this. */
    float uereM = 4.0f;

    // GPS distance ----------------------------------------------------------

    /** Pre-run fixes this recent at Start are averaged to look up a stored
     *  track. */
    uint32_t primeWindowMs = 5000;

    /** A step of GPS distance faster than this is cut to this speed. */
    float maxSpeedMps = 12.0f;

    // Calibration -----------------------------------------------------------

    /** A point is stored once the runner is this far from the last stored
     *  point, so slow and fast runners give similar data. Doubles each time
     *  the buffer is thinned. */
    float calSpacingM = 3.0f;

    /** The template is fitted at each lap of coverage until a fit passes
     *  the quality checks, which locks the calibration. A fit failing them
     *  before calRejectLaps waits for the next lap (the distance is GPS
     *  distance until a fit passes); from then on it rejects the track. */
    uint8_t calRejectLaps = 3;

    /** On a stored track the visit's own fit only checks the stored one:
     *  a fit that passes before this many laps of coverage confirms it is
     *  the right track, and the visit check uses the first that passes from
     *  then on, which rests on more points than a new track's first fit. */
    uint8_t calVisitLaps = 3;

    /** The fit searches bend radii from fitRadiusMinM to fitRadiusMaxM, wider
     *  than the allowed 35 to 38 m so a real 35 m or 38 m track is not cut off
     *  by noise. A fit that ends on the edge of this range is not a standard
     *  track. The four non-standard shapes all fit large radii, so only the
     *  top edge is tight. */
    float fitRadiusMinM = 32.5f;
    float fitRadiusMaxM = 39.75f;

    /** Quality: the noise-corrected systematic residual (shape mismatch) and
     *  the robust residual scale, each at most this. */
    float maxShapeM = 2.0f;
    float maxScaleM = 9.0f;

    /** Coverage: each twelfth of the fitted track needs this many
     *  inlier points. */
    uint8_t minBinPoints = 2;

    // On the lane line --------------------------------------------------------

    /** Alpha-beta filter on the along-line position. */
    float abAlpha = 0.5f;
    float abBeta  = 0.12f;

    /** A reading whose along-line position is further than this from the
     *  prediction (widened by HDOP, plus half of maxSpeedMps x the time since
     *  the last reading used) is an outlier, and is not used. Three in a row
     *  restart the filter at the third. */
    float outlierM = 20.0f;

    /** Progress is credited only while the smoothed speed along the line is
     *  at least this: standing near the line, noise alone never moves the
     *  distance on. Crediting is only delayed, never lost. */
    float stillMps = 0.5f;

    /** Calibration takes points only while the runner is moving on at least
     *  this, on two readings in a row: the mean of the newest five of the
     *  last 16 readings (half of them, from six, just after Start or a
     *  resume) at least this times their time apart from the mean of the
     *  oldest five. Standing at the line, the noise
     *  would otherwise sweep round its own centre and count as laps.
     *  Walking clears it. */
    float calMovingMps = 1.0f;

    /** Readings further apart than this are a gap: the runner went on at
     *  about the average speed over it. Also the longest the runner is taken
     *  to have run on from the last reading to a pause. */
    uint32_t maxCrossGapMs = 10000;

    /** Off track: offTrackReadings readings in a row beyond the lanes by
     *  offLanesM (below) freeze progress; offTrackMs of it is leaving the
     *  track; back within three quarters of offLanesM for rejoinReadings
     *  readings rejoins. Where the runner left is the last reading within a
     *  third of offTrackM of their own line that still moved along it. */
    float    offTrackM        = 15.0f;

    /** Leaving the track is judged outside its lanes, from lane 1's line to
     *  the last lane's, not from the runner's lane line: a lane set that is
     *  not the runner's is still the track. Off once further than offLanesM
     *  beyond them; back on within three quarters of it. 12 m beyond the
     *  lanes is about 16 m from a middle lane's line. */
    float    offLanesM        = 12.0f;
    uint8_t  offTrackReadings = 3;
    uint32_t offTrackMs       = 30000;
    uint8_t  rejoinReadings   = 5;

    /** Drift tracking, once the model is locked or lined up: the offset
     *  between GPS and the model moves at most driftPerLapM a lap. */
    float driftPerLapM = 1.5f;

    // Stored tracks ---------------------------------------------------------

    /** A stored track is recognised at Start when its centre is this close
     *  to the averaged pre-run position. */
    float storeNearM = 150.0f;

    /** A wrongly picked stored track is replaced by the run's own locked fit
     *  when the two centres are this close; further apart, the fit is saved
     *  as a new track. */
    float storeReplaceNearM = 50.0f;

    /** When a visit agrees with the stored track it is blended in, weighted
     *  by the visits so far, up to this many: a visit always counts at least
     *  1 / (weight + 1). */
    uint8_t storeBlendMaxWeight = 9;

    // Return visits: lining a stored track up with today's GPS --------------

    /** The day's offset between GPS and the stored track is fitted freely
     *  (no driftPerLapM limit) until the runner has gone at least alignMinM
     *  along the track, the points seen face enough directions (the smaller
     *  eigenvalue of the sum of n n^T at least alignCondFrac of its trace:
     *  roughly the first bend) and no direction of the offset is undecided
     *  (between alignSigLo and alignSigHi); in any case by alignMaxM. Then the
     *  distance is measured on the line, and drift tracking takes over.
     *  Points further than alignHuberM from the line are down-weighted. */
    float alignMinM     = 100.0f;
    float alignMaxM     = 350.0f;
    float alignCondFrac = 0.2f;
    float alignHuberM   = 5.0f;

    /** From alignMinM on, an offset in use beyond alignMaxOffsetM, or a
     *  robust residual scale beyond alignMaxScaleM, means the stored track is
     *  not this one (a wrong pick): it is dropped and the run calibrates from
     *  scratch. */
    float alignMaxOffsetM = 35.0f;
    float alignMaxScaleM  = 9.0f;

    /** Running direction: while a stored track is lined up, and on the line
     *  on any track, a runner whose own movement has gone this far against
     *  the model's direction along the track, net, is running it the other
     *  way round, and the model is reversed (forward running counts for no
     *  more than this, so turning round is judged 30 to 60 m back). */
    float alignDirM     = 30.0f;

    /** While lining up, each direction of the offset estimate is used in
     *  full beyond alignSigHi standard errors, not at all within alignSigLo,
     *  and in proportion between: a day's offset of several metres is used
     *  whole, and a track stored in the right place is not moved by noise. */
    float alignSigLo = 3.5f;
    float alignSigHi = 5.5f;

    // Checking a stored track on each visit ---------------------------------

    /** The visit's locked fit agrees with the stored track (after removing
     *  the day's offset) when the heading, R and centre are within these and
     *  the stored track fits the visit's points at most visitAgreeScaleRatio
     *  times worse than the visit's own fit. It clearly disagrees when any is
     *  beyond the visitReplace values. In between, the stored track stays. */
    float visitAgreeHeadingDeg   = 2.0f;
    float visitAgreeRM           = 1.0f;
    float visitAgreeCentreM      = 3.0f;
    float visitAgreeScaleRatio   = 1.25f;
    float visitReplaceHeadingDeg = 4.0f;
    float visitReplaceRM         = 2.0f;
    float visitReplaceCentreM    = 6.0f;
    float visitReplaceScaleRatio = 1.5f;

    // Road and track in one run (Oval::Session) -----------------------------

    /** Arriving at a known track (stored, or visited earlier in the run):
     *  readings within joinMarginM of the track (outside lane 8's outer
     *  edge, or joinMarginM plus 4 m inside the kerb), moving along it, for
     *  joinConfirmM of path. The
     *  net movement along the track must be at least joinAlongFrac of the
     *  path. After a join that is undone, none for joinRetryM of path. */
    float joinMarginM   = 6.0f;
    float joinConfirmM  = 40.0f;
    float joinAlongFrac = 0.7f;
    float joinRetryM    = 200.0f;

    /** Leaving a track: confirmed after offTrackMs off it, or sooner once
     *  offTrackReadings readings in a row are further than exitFarM beyond
     *  the lanes (no infield cut goes that far). With no model of the track,
     *  the runner has left once further than exitNoModelM from where the
     *  visit began; the way back to exitAwayM from it was the road. */
    float exitFarM      = 50.0f;
    float exitAwayM     = 190.0f;
    float exitNoModelM = 250.0f;

    /** The Session keeps a point every ringSpacingM of GPS distance, for
     *  replaying a join it notices. */
    float ringSpacingM = 3.0f;
};

/** Estimated horizontal error in metres of a reading with this HDOP: HDOP
 *  times uereM. A negative HDOP (unknown) is taken as unknownHdop. */
inline float hdopErrorM(float hdop, const Config& c) noexcept
{
    return (hdop >= 0.0f ? hdop : c.unknownHdop) * c.uereM;
}

/** A reading's estimated error relative to that of a reading with no HDOP:
 *  exactly 1 with no HDOP, so such a run is weighted as if HDOP were not used.
 *  HDOP is taken as at least a third of unknownHdop here. */
inline float hdopRelError(float hdop, const Config& c) noexcept
{
    const float ref = hdopErrorM(-1.0f, c);
    if (!(hdop >= 0.0f) || !(ref > 0.0f)) {
        return 1.0f;
    }
    const float lo = c.unknownHdop / 3.0f;
    return hdopErrorM(hdop > lo ? hdop : lo, c) / ref;
}

/** A reading's weight wherever readings are weighted (calibration, lining up
 *  a stored track, drift tracking): 1 / its relative error squared. 1 with
 *  no HDOP; at most 9. */
inline float hdopWeight(float hdop, const Config& c) noexcept
{
    const float k = hdopRelError(hdop, c);
    return 1.0f / (k * k);
}

/** How far the distances a reading is judged by (off the track, an outlier
 *  along it) widen: its relative error, but never below 1, so they only
 *  ever widen for readings poorer than unknownHdop. */
inline float hdopWiden(float hdop, const Config& c) noexcept
{
    const float k = hdopRelError(hdop, c);
    return k > 1.0f ? k : 1.0f;
}

} // namespace Oval

#endif // OVAL_CONFIG_HPP
