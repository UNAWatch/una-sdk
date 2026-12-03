# Track Run: the track logic (Oval)

This is a reference to the code that measures a run on a 400 m athletics track: GPS distance until the track is known, fitting the track to the GPS trace, measuring on the runner's lane line, stored tracks, the runner's lane, and runs that mix road and track. It describes what the code does, with the figures from the synthetic tests that check it. Build, test and memory-budget instructions are in [README.md](../README.md). The GPS trace format is in [GPS_TRACE_FORMAT.md](GPS_TRACE_FORMAT.md).

## 1. What it is and where it lives

The track logic is plain C++17. It has no SDK headers, no logging, no exceptions, no RTTI and no heap, so the same sources build for the watch and for the host tests. All its state is fixed-size. It works in `float` metres; `double` is used only where precision needs it (the latitude and longitude origin subtraction, the pre-run position average, and the running distance totals). The service includes the headers as `"Oval/Session.hpp"` and so on; `libs.cmake` globs `Sources/` recursively, so the watch build compiles them all.

The code is in the `Oval` namespace. (In the app, "Track" already means the activity, so code about the athletics track is called Oval.)

| Class | File (`Software/Libs/Header/Oval/`, `Sources/Oval/`) | Role |
|---|---|---|
| `Sample` | `Sample.hpp` | One GPS reading, and wrap-safe helpers for the millisecond clock |
| `Config` | `Config.hpp` | Every tuning threshold with its default, and the HDOP helpers (section 11) |
| `LaneTable` | `LaneTable.*` | Lap length and line offset of every lane (section 3) |
| `LocalFrame`, `Vec2` | `LocalFrame.*` | Latitude and longitude to metres east and north of an origin (section 4) |
| `PauseLog` | `PauseLog.hpp` | The run's recent pauses: how much of a span of time was paused |
| `Odometer` | `Odometer.*` | GPS distance as the run counts it (section 5) |
| `TrackModel` | `TrackModel.*` | A fitted track, and projection onto a lane line (section 6.1) |
| `Calibrator` | `Calibrator.*` | Fits the track template to the GPS trace, and judges the fit (section 6.2) |
| `Tracker` | `Tracker.*` | The distance run on one visit to one track: GPS distance, then the lane line; lining up a stored track (sections 6 and 7) |
| `TrackStore` | `TrackStore.*` | Up to 10 stored tracks and their text file (section 7) |
| `Session` | `Session.*` | Road and track in one run. The one class the service uses. It owns the run's `Odometer` and a `Tracker` (section 10) |

The layers nest: a `Session` keeps the run's odometer, counts the road, and runs a `Tracker` for each visit to a track; a `Tracker` takes the odometer's distance until a model of the track is in use, runs a `Calibrator` in the background on every reading, and measures on the lane line once it has a model.

The engine has no laps. Track Run's laps are Run's (the Lap button and auto-lap by distance or time), taken from the total the Session gives; nothing in Oval counts them.

## 2. Inputs and outputs

### The reading: `Oval::Sample`

| Field | Meaning |
|---|---|
| `tMs` | Sensor timestamp in ms (`SensorDataParserGpsLocation::getTimestamp()`, carried on modulo 2^32 across the watch clock's wrap by `Run::TimeUnwrap`). It wraps after 49.7 days. All arithmetic on it is wrap-safe, as signed 32-bit differences (`msDiff`, `msAfter`). |
| `lat`, `lon` | Degrees. `double` in the struct, although the sensor gives `float`. |
| `hdop` | The parser's precision figure (`getPrecision()`). It is HDOP, unitless, not metres (section 9). Negative means unknown. |
| `fix` | Coordinates valid. |
| `gpsDistM` | The kernel's running `GPS_DISTANCE` total, or NaN. Only its differences are used. |
| `altM` | GPS altitude in metres, or NaN. Only calibration uses it, for the track's mean altitude. |

A reading is **good** when it has a fix, finite coordinates, and its HDOP is at most `maxHdop` (4.0), or unknown. Only good readings make position decisions.

### The calls the service makes (`Session`)

| When | Call |
|---|---|
| Start screen, each reading | `prime(sample)`; `primedPositionAt(now, lat, lon)` to look up a stored track as Start would |
| Start | `start(tMs, lane, table, &store)`. The store may be null; if given, it must outlive the run: it is also searched for tracks met on the way. |
| Each `GPS_LOCATION` reading (the first in a batch; the GPS sends one a second) | `events = update(sample)` |
| Pause menu | `pause(tMs)`, `resume(tMs)` |
| The lane (pause menu, or a hold of Lap) | `events = setLane(lane, tMs, &ok)`: a lane, or `kNoLane` (0) for the road (section 8) |
| Stop | `finish()`, then `storeOutcome(i, number)` for each of `visitedCount()`, passed to `TrackStore::applyRun()` (section 7.3) |

**Priming.** `prime()` keeps the last 8 good pre-run fixes. `primedPosition()` averages those from the last `primeWindowMs` (5 s) before the newest, each weighted by 1 / `hdopErrorM()` squared (the error taken as at least 1 m). `start()` averages those from the `primeWindowMs` before Start (`primedPositionAt()`), so fixes older than that count for nothing, looks that position up in the store with `findNear()` and makes it the origin of the Session's frame. With no primed fixes there is no lookup, and the frame's origin is the first good reading.

A `Tracker` can be used on its own, as the host tests do: `start(tMs, lane, table [, &storedModel])`, `events = update(sample, odometerM)` with the GPS distance run so far (an `Odometer`'s `metres()`), `pause(tMs)`, `resume(tMs)`, `setLane(lane)` and `storeOutcome()`.

### Events

`Session::update()` and `setLane()` return up to 16 events, oldest first (`finish()` returns none):

| Type | Meaning |
|---|---|
| `TrackEvent` | A Tracker event, in `track`. |
| `TrackJoined` | A known track noticed on the road and joined (section 10.3): `trackNumber` (0 if not stored) and `lane`, the lane it was joined on (section 8). A lane the runner sets raises none. |
| `SegmentChanged` | `from` and `segment`, at `tMs`. The time can be in the past: where the runner came onto the track or left it (section 10.6). |

Every event carries `tMs` and `totalM`, the road and track distance measured when it is raised. `tMs` can be earlier than that: a join is timed at the entry and an exit where the runner left, while its `totalM` is the total when the Session found it (for a join noticed on the road, before the replay that measures the track from the entry).

A Tracker event (`Tracker::Event`, up to 8 an update) carries its type, time, the Tracker's measured distance and its mode. Its types are `CalibrationLocked` (the first fit that passes the checks, on a track not stored: the calibration), `CalibrationRejected` (not a standard track) and `ModeChanged`.

### Getters (`Session`)

| Getter | Returns |
|---|---|
| `segment()` | None (before Start), Road or Track |
| `totalDistanceM()` | Road plus track. Never decreases. |
| `roadDistanceM()`, `trackDistanceM()` | The two parts |
| `trackNumber()`, `lane()` | The stored track in use (0 if not stored), the lane (`kNoLane` on the road) |
| `holdElevation()` | On a track with a model (fitted, or stored and being lined up): hold its altitude (the barometer applies on the road) |
| `lanePositions()`, `lanePosition(lat, lon)` | On a track measured on the line, and on the track: the latest reading placed on the runner's lane line, for the FIT records (none when the latest reading had no fix or a poor HDOP) |
| `segmentStartTotalM()` | The run's road and track segments closed before the current one |
| `autoJoins()` | Known tracks the run joined by itself so far (the GUI's notice) |
| `joinPoint(lat, lon)`, `joinTMs()` | The latest join |
| `visitedCount()`, `storeOutcome(i, number)`, `storeOutcome(number)` | The tracks visited, for the store (section 10.7) |
| `largestHoldM()` | The most the shown total has held above the measured one |
| `ringCount()` | Points in the ring of recent points (section 10.1) |
| `tracker()` | The Tracker, for its own getters |

### Getters (`Tracker`)

| Getter | Returns |
|---|---|
| `distanceM()` | The distance run on the track. Never decreases. |
| `measuredM()` | The distance measured: it steps back by a few metres where the runner turned off the track (section 6.3); `distanceM()` holds over it |
| `mode()`, `calibrationStage()`, `calibrationLaps()` | Section 6.4; laps of coverage calibration has seen |
| `onLine()` | The distance is measured on the lane line |
| `hasModel()`, `model()`, `lockedModel(out)` | The model in use; the locked fit, for the store |
| `lateralOffsetM()`, `offLanesM()` | The latest reading's offset from the runner's line, and how far it is outside the lanes |
| `isOffTrack()`, `hasLeft()`, `offTrackFromTMs()`, `offTrackFromM()` | Off the track, gone, and where the runner left (section 6.3) |
| `alignment()`, `visitCheck()`, `storedUnconfirmed()` | Lining up a stored track and checking it (section 7) |
| `driftOffset()`, `lanePosition(lat, lon)`, `frame()`, `lane()`, `calibrator()` | The rest of the state |

## 3. Lane tables

Lanes 1 to 8:

- **Lines.** Lane 1 is measured 0.30 m out from the kerb. Every other lane is measured 0.20 m out from its inner line, and lanes are 1.22 m wide, so lane n's line is `(n - 1) x 1.22 + 0.20` m from the kerb for n of 2 or more.
- **Lengths.** Only the bends differ between lanes, so lane n is `400 + 2 pi (offset n - 0.30)` m whatever the bend radius: 400.00, 407.04, 414.70, 422.37, 430.03, 437.70, 445.37 and 453.03 m.
- `lineOffsetM(lane)` gives each line's offset, which calibration and the lane line use.

## 4. Local frame

- **Projection.** Equirectangular round an origin, using the cosine of the origin's latitude and the mean Earth radius of 6,371,008.8 m. The origin subtraction is in `double`; the result is `float` metres, x east and y north.
- **Accuracy.** Against haversine over 0 to 1 km on every bearing, the worst error is 0.0045% at 56 degrees north and 0.00001% at the equator (`LocalFrame` tests).
- **Edges.** It handles the 180 degree meridian.
- **Sensor resolution.** The sensor's `float` coordinates resolve to about 0.4 m north-south at 56 degrees north.

Each Tracker has its own frame, with its origin at the first good reading it is given. The Session has another, for its ring of points (section 10.1).

## 5. GPS distance (`Odometer`)

GPS distance is the distance the run counts wherever the lane line is not in use: on the road, and on a track until a model of it is in use, or on a track that is not standard. The Session keeps one `Odometer` for the run and adds every reading to it.

- **The kernel's distance.** Each change in `gpsDistM` is a step. A step is cut to `maxSpeedMps` (12 m/s) over the time since the kernel's total last moved, so the real jump after a dropout is kept, but over no more than `Odometer::kCapSlackMs` (2 s) before the step's start (below), so a jump after standing still with a fix is cut. The kernel's distance comes on a tick of its own, so a reading can see no move and the next carry two steps; the 2 s cover that.
- **No kernel distance.** If `gpsDistM` is NaN, a step is the distance between good positions, cut the same way. A NaN drops the kernel reference, so a total that grew meanwhile is not counted twice when it returns.
- **Pauses.** Nothing counts while paused. A step across a pause counts only its share before the pause and after the resume (`PauseLog::activeShare()`), so with no reading in the pause its movement is not counted. A step runs from the last reading with a fix, or from when the GPS distance last moved if that was later: through a dropout the kernel's distance stays put and adds the way at the next fix, and that way is shared over the whole time since; with a fix and no move, the runner stood there, and the step starts afresh.

The Tracker is given the odometer with each reading and uses its steps: as the distance until the line starts, to predict where the runner got to across a gap in good readings, and for the share of a step after a resume (section 6.3).

The distance before the line is GPS distance, with whatever error GPS distance has. In the tests the generator's GPS distance reads about 12% over at running pace (section 12.1), and the distance before the line carries that.

## 6. Calibration and the lane line

The Tracker fits the track's shape and position to the GPS trace, then places readings on the runner's lane line.

### 6.1 The track model (`TrackModel`)

- **Shape.** Two straights and two semicircular bends. The kerb radius R may be 35 to 38 m, and each straight is `(400 - 2 pi (R + 0.30)) / 2` m, so lane 1 is always 400 m. A lane's line is the same shape at radius R plus its offset, so every lane's lap matches the lane table to under 0.01 m for any R.
- **What it holds.** Centre (local x, y), the heading of the straights in [0, 180) degrees, R, the running direction, the mean altitude of the fixes used, and the centre's latitude and longitude. `placeIn(frame)` puts a stored model into a run's frame.
- **Stations.** A station `tau` in [0, 4) names a place the same way in every lane: 0 to 1 the first straight, 1 to 2 the first bend, and so on, in the running direction.
- **Projection.** `project(p, lineOffset)` gives the distance along the line from station 0, the signed lateral offset (positive outward) and the station.

### 6.2 Calibration (`Calibrator`)

**Collecting.** Good fixes, in the Tracker's frame, are stored when the runner is `calSpacingM` (3 m) from the last stored point. A point is 6 bytes: decimetres as `int16`, the lane the runner had set, and its HDOP in twentieths. The buffer holds 512; when it fills, every other point is dropped and the spacing doubles, so it stays spread over the whole run. Points are not collected while paused, or while the runner is off the track, except on a stored track still to be confirmed (section 7.2). Collecting stops once the fit is locked or rejected.

Only readings taken while the runner moves on count. The Tracker keeps its last 16 good readings and compares the mean position of the newest five with that of the oldest five, from the tenth reading after Start or a resume: means of fewer readings leave too much of the noise in. The runner is moving on when the means are at least `calMovingMps` (1 m/s) times their time apart, on two readings in a row. The noise of a runner standing still goes every way and the means take most of it out, while running keeps on one way. When the runner moves on, the readings in that window not yet taken are collected too, oldest first, each with the lane set when it was taken, so collecting starts where the running did (`Tracker.ReadingsCollectedLateKeepTheLaneTheyWereTakenIn`). Without this, a runner who waits at the line after Start leaves a cluster of points whose noise sweeps round the calibration's centre like laps: each fit fails on the cluster, and the track is rejected at `calRejectLaps`. In `Tracker.StandingAtTheLineAfterStartIsNotTakenForLaps`, 300 s standing at 3 or 4 m noise or 600 s at 5 m, then 6 laps, locks in every run, as do walking laps at 1.4 m/s; on a stored track, `Tracker.StandingAtTheLineOfAStoredTrackKeepsIt` keeps the track after a stand of 2 to 7 minutes, with the line within 25 m at the end, in all 40 runs, and collects readings of the stand in no more than 2 of them. Readings taken off the line of a confirmed stored track, which are not collected, are passed over when the runner moves on back on the line (`Tracker.ReadingsOffTheLineOfAConfirmedTrackAreNotCollectedOnTheWayBack`).

**Coverage.** Every 8 points, the angle the points sweep round their centroid is summed. A closed loop adds a full turn whatever its shape; jogging back and forth cancels. A lap of coverage is a full turn with all of 36 angle bins visited. Its sign gives the running direction.

**The fit.** Each time coverage completes another lap, the template is fitted. Unknowns: centre x and y, heading, R, and the runner's mean distance outside their lane line.

- **Residual.** A point's signed distance from the kerb outline, less the line offset of the lane it was tagged with, less the runner's offset. Tagging each point with its lane means a lane change set on the watch does not bias the fit: a change from lane 1 to 4 halfway round lap 1, before the fit, shifted the locked centre by 0.016 m and R by -0.062 m on average over 100 pairs of runs, and moved the centre 0.30 m on average for a single run; the same change not set on the watch moved it 2.0 m (`Calibrator.LaneChangeDuringCalibrationDoesNotBiasTheFit`).
- **Start.** The centroid and main axis of the points (the eigenvector of their 2 x 2 covariance), with R = 36.5 m, at every fit.
- **Solver.** Levenberg-Marquardt on the 5 unknowns with analytic derivatives, inside iteratively reweighted least squares with Huber weights (k = 1.345 times a robust scale: 1.4826 times the median absolute residual, from a histogram so no residual buffer is needed), each times the point's `hdopWeight()`. The 5 x 5 normal equations are solved by Cholesky on the stack. At most 60 iterations.
- **Robustness.** Levenberg-Marquardt is stable from a rough start where plain Gauss-Newton can overshoot on the heading. Huber weights keep a lane change, a bad patch or a few wild readings from dragging the fit, and stay convex enough to converge from the centroid.
- **Noise on the bends.** A noisy point round a bend lands outside the line on average, by about variance / (2 x radius). The fit removes that bias using the robust scale; the mean signed R error at lock over 200 runs is -0.01 m with drift and -0.03 m without (`Calibrator.AccuracyAcrossNoiseHeadingsAndRadii`, `AccuracyWithoutDrift`).
- **What R rests on.** The runner's offset is free, so the template can take any stadium shape: R is set by where the straights end, not by the 400 m. R is therefore the noisiest of the four, and the radius check is what rejects most non-standard tracks.

**Stages.** One fit is the calibration. The first fit that passes the quality check (below) locks it: it is final, the line starts on it (section 6.3) and drift tracking starts. A fit that fails waits for the next lap of coverage, up to `calRejectLaps` (below). In `Calibrator.AccuracyAcrossNoiseHeadingsAndRadii` (200 runs at 2 to 5 m noise, seed set 0) 185 runs locked at lap 1 and 15 at lap 2. On a stored track the calibrator locks only from `calVisitLaps` (lap 3) of coverage; a fit that passes before then is a check (`Change::Checked`, section 7.2).

**Quality check.** A fit fails, checked in this order, when:

- **Coverage.** A twelfth of the fitted track has fewer than `minBinPoints` (2) points within 3 robust scales of it.
- **Radius at the edge.** R ends within 0.05 m of the edge of the search range, `fitRadiusMinM` to `fitRadiusMaxM` (32.5 to 39.75 m). The range is wider than 35 to 38 m so a real 35 m or 38 m track is not cut off by noise.
- **Residual.** The robust scale is over `maxScaleM` (9 m).
- **Shape.** The noise-corrected systematic residual is over `maxShapeM` (2.0 m). Residuals are averaged in 24 station bins; each bin's mean, less what noise alone gives it, shows where the track is the wrong shape.

A failed check before `calRejectLaps` (lap 3) waits for the next lap; the distance is GPS distance meanwhile. From lap 3 a failed check rejects the track as not standard.

**Margins** (`Calibrator.RejectionMargins`, seed set 0: the fits at laps 1 to 3, with R fitted on an opened range to see where it lands; for standard tracks, the first fit):

| | Standard tracks (R 35 and 38 m, 2 to 5 m noise, lanes 1 to 8) | Non-standard shapes, laps 1 to 3 |
|---|---|---|
| R, top edge 39.70 m | at most 39.47 m: 0.23 m inside | double bend 1.85 m beyond; park loop 4.89 m; 300 m track 12.03 m; circle 15.30 m |
| R, bottom edge 32.55 m | at least 33.32 m: 0.77 m inside | none come near it |
| Shape, limit 2.0 m | at most 1.51 m | park loop 0.39 m beyond; circle 0.71 m beyond |
| Scale, limit 9 m | at most 5.83 m | |

Of the 100 standard tracks, 92 passed at lap 1 and 8 at lap 2. Every one passed by lap 3 on seed sets 0 to 3; on sets 1 and 3 a first fit reached R 39.82 m and 39.79 m, beyond the top edge: it failed, and a later lap's fit passed.

The non-standard shapes are a 300 m track, an elongated lumpy 400 m loop, a 400 m circle, and a double-bend track with 60-degree arcs at 51.543, 34.000 and 51.543 m; each is rejected at lap 3 in every run at noise 0 to 5 m (`Calibrator.NonStandardShapesAreRejected`). The double bend is caught by R alone.

### 6.3 Measuring on the lane line

**Before the line.** The Tracker's distance is the odometer's: each reading's step is credited until the line starts, that reading's step included. What was measured before the line stays as it was; the line adds to it from there and never corrects it.

**When the line starts.** At the first good reading on the track (within the lanes, below), not paused, once a model is ready:

- On a track not stored, the locked fit: the first that passes the quality check, normally after one lap of coverage. A fit that fails before lap 3 waits for the next lap; from lap 3 a failed fit rejects the track (section 6.2).
- On a stored track, once it is lined up with the day's GPS (section 7.2).
- After a stored track is dropped, the visit's own fit: one that has already passed, as a check, or else the first that passes (section 7.2).

The line starts at that reading's position, with no credit for the start itself.

**Position.** Each good reading, less the tracked GPS offset (drift, below), is projected onto the current lane's line. Its position is kept as metres along the line, unwrapped (whole laps added), next to the prediction.

**Smoothing.** An alpha-beta filter on that position, `abAlpha` 0.5 and `abBeta` 0.12. The filter starts at the runner's speed along the line, from a line fit through the good readings of the last 5 s (`kSpeedWindowMs`). A reading further from the prediction than `outlierM` (20 m) times `hdopWiden()`, plus half `maxSpeedMps` times the time since the last reading used, is an outlier; three in a row restart the filter at the third.

**Distance.** A high-water mark on the smoothed position. Progress counts only past the furthest point reached, and only while the smoothed speed is at least `stillMps` (0.5 m/s), so noise, jogging back and forth and standing still add nothing; crediting is delayed, never lost. Each stretch counts on the line of the lane being run at the time. In `Tracker.StandingAndJoggingOnTheSpotAddAlmostNothing` (4 m noise, 5 runs each), standing for 2 minutes added at most 3.9 m and resting for 3 minutes at most 5.5 m.

**Gaps.** After a gap of over `maxCrossGapMs` (10 s) in good readings (a dropout, or a spell of HDOP over 4), the next reading is unwrapped next to where the odometer since the last good reading puts the runner, and taken as it is: the way covered is credited at once, no faster than `maxSpeedMps` over the gap, and the filter goes on at the average speed over the gap. The odometer says how far, not which way: when the reading fits that far back clearly better (by `outlierM`) than that far on, and running on to the same place would have taken more than 1.5 times the speed before the gap, or 4 m/s if that was slower (`kTurnPaceK`, `kTurnMinMps`; plus `outlierM`), and the way back (with what the direction watch had counted back before the gap) is at least `alignDirM` widened by the reading's HDOP, the runner turned round before the gap, and it is taken as the turn the direction watch below judges: the way back is credited (with what the watch had counted back before the gap), no faster than `maxSpeedMps`, the model is reversed there, and the watch starts again from that reading. The speed test is there because through a dropout the odometer adds only the chord, which fits a long way on as well as the short way back. Over a gap of readings that all had a fix but an HDOP over 4, the way credited is no more than the odometer over it: the kernel's distance sums those readings' noise, so it reads over rather than under, and a rest through such a spell is credited no further than Run credits it. A gap with a dropout in it is not held to the odometer, which adds only the chord there.

**Pauses.** At the pause, the way run since the last reading is credited at the smoothed speed, for up to `maxCrossGapMs` (at a second pause before the line has restarted after the first resume, the odometer's share run since that resume instead). When the last good reading is more than `maxCrossGapMs` before the pause (a gap still open: a dropout, or a spell of HDOP over 4), no reading places the runner, and the odometer over the gap is credited instead, no faster than `maxSpeedMps`, as Run counts it. The service pauses the Tracker at the stop of a run that is not paused, so the same holds at the end of the run. Nothing counts while paused. At the first reading on the track after the resume, the odometer's share of every step since the resume is credited (readings with no fix or a poor HDOP in between carry it on, and so does a second pause; a spell judged off the track drops it, the rejoin allowance standing for the way meanwhile), capped at `maxSpeedMps` over the active time since the resume. The line then runs on from that one reading: the high-water mark and the filter are both set there, ahead of the mark or behind it. As in Run, what was run before the pause and what is run from the resume both count, and the way between does not. That reading's GPS noise moves the distance by as much as it is off along the line (section 13).

**The lock.** On a track not stored the line starts on the locked fit, and drift tracking (below) starts from zero against it. After a stored track is dropped, the line can start on a fit that passed only as a check; the next fit that passes locks, and the runner is kept at the same place on the track and measured on from there on the locked fit, with nothing credited or taken back. Drift tracking starts from zero against it there.

**Lane changes.** `setLane()` keeps the runner's station and moves the measurement to the new lane's line. In `Tracker.LaneChange1To8AtHalfALapCreditsThePhysicalDistance` (lane 1 to 8 at half a lap, 20 runs) the error moved across the change by -0.43 m on average on a straight and +1.85 m on a bend.

**Off the track.** Off the track is outside the lanes, not off the runner's own line: a runner on another lane than the one set (section 8) is still on the track, and the distance is theirs to put right by setting the lane. The distance outside the lanes is measured from lane 1's line to the last lane's (`offLanesM()`).

- **Off.** `offTrackReadings` (3) readings in a row further than `offLanesM` (12 m) times `hdopWiden()` beyond the lanes mean the runner has left the track. Nothing is credited while off.
- **Where.** Progress goes back to the last reading within a third of `offTrackM` (5 m, times `hdopWiden()`) of the runner's own line whose raw position still moved along it, so the filter's momentum does not credit the turn away or the way across the other lanes. That reading counts only if it came within `kSafeMaxAgeMs` (20 s) of the reading that confirms the runner off, and only if it takes back less than 60 m (3 times `outlierM`). Without one, the runner left at the first reading off. `measuredM()` steps back; `distanceM()` holds.
- **Gone.** After `offTrackMs` (30 s) off, `hasLeft()` says so. Under a `Session` the visit ends there (section 10.5).
- **Back.** Within three quarters of `offLanesM` (9 m, times `hdopWiden()`) beyond the lanes for `rejoinReadings` (5) readings, the line restarts from the first of them: nowhere is the runner both off and back on. After a short spell (before `hasLeft()`, and under `offTrackMs` from going off to coming back), the way along the track is credited up to as far as running on at the speed when the runner went off would have gone; after a real absence, or a spell that lasted `offTrackMs` with no readings in it (an outage), none of it. A rejoin within `outlierM` plus that allowance ahead of the high-water mark is credited as the filter moves on; one behind it is not counted again up to the mark. A spell with a pause in it credits none of the way, and a resume still waiting when the runner comes back sets the line running on from the rejoin, ahead of the mark or behind it, as a resume on the track does.
- **While paused** nothing is judged: the counts start again from the resume, and a spell off that goes on after it counts towards `offTrackMs` from the resume.

**Drift tracking.** Once a fit is locked, or from the end of lining up with a stored model, heading and R stay fixed but a slowly varying 2D offset between GPS and the model is tracked. Each reading's lateral offset that adds progress measures that offset along the line's normal. Normal equations weighted by `hdopWeight()` over about the last lap are solved for a translation (a uniform shift of the runner's own line is the same all the way round and cancels out), with a weak prior that holds the offset where no direction has been seen. The offset moves towards the solution by at most `driftPerLapM` (1.5 m) a lap of progress. That limit sits between two things the synthetic tests show. The generator's random-walk GPS drift needs more than 1.0 m a lap: at 1.0 m the model fell over 10 m behind the trace in long runs, and runners were judged off the lanes. A runner holding a line 11 m inside lane 1 must not pull the model along: at 2.0 m a lap or more they pull it until they are judged off (`OffLanes.EdgeLanesLeaveOnceOrStay`). In `Tracker.GrowingDriftAfterLockIsTracked` (drift growing at 0.012 m/s over 20 laps, about 27 minutes, then an 80 m detour), no reading on the track was judged off it, the detour was caught, and the error since the lock was 5.8 m at the 95th percentile in the first 10 minutes and 5.4 m after (seed set 0).

**Not standard.** On rejection the mode is NotStandard, the line ends, and the distance is GPS distance from there; what was measured on the line stays.

### 6.4 Modes and stages

| `Tracker::mode()` | Meaning |
|---|---|
| `Calibrating` | No model in use: GPS distance, while calibration collects points. The mode on a track not stored until the line starts, and after a stored track is dropped (section 7.2) until the line starts on the visit's own fit. |
| `Calibrated` | A model is in use: on a track not stored, from the reading the line starts on; on a stored track, from Start (the distance is GPS distance while it is lined up, then the line: `onLine()` tells them apart). |
| `NotStandard` | Calibration found the track is not a standard 400 m track: GPS distance from then on, and calibration has stopped. |

`calibrationStage()` is None (no fit has locked), Locked, Supplied (a model given at Start) or Rejected. A Tracker started on the model of a track not stored, visited earlier in the run (section 10.3), also says Supplied, although its own calibration still runs and locks in the background.

### 6.5 Figures

**Calibration accuracy** (`Calibrator.AccuracyAcrossNoiseHeadingsAndRadii` and `AccuracyWithoutDrift`: 200 runs each, noise 2 to 5 m, random heading, location, start, lane, speed, R 35 to 38 m; seed set 0). The locked fit rests on about a lap: it locked at lap 1 in 185 runs of 200 with drift and 184 without, and at lap 2 in the rest.

| At lock | 95th percentile | Worst |
|---|---|---|
| Centre, against the true track, with drift | 2.13 m | 3.55 m |
| Centre, against where the drifting GPS trace was | 1.55 m | 2.49 m |
| Centre, no drift | 1.48 m | 2.04 m |
| Heading, with drift | 1.55 degrees | 2.14 degrees |
| Heading, no drift | 1.47 degrees | 2.03 degrees |
| R, with drift | 1.10 m | 1.80 m |
| R, no drift | 0.99 m | 1.81 m |

**What an R error costs** (`Calibrator.DistanceCostOfARadiusError`, distance on the line against the truth, 95th percentile): 0.24 m with R exact, 0.53 m with R 0.5 m out, 1.02 m at 0.75 m and 1.44 m at 1.0 m.

**Error after the line** (`Tracker.ErrorAfterTheLineAcrossNoise`: 20 runs of 8 laps each at each noise, |distance - (odometer at the line + true distance run since)| at every reading on the line, 95th percentile, seed set 0):

| Noise | Stored model | From scratch |
|---|---|---|
| 2 m | 4.9 m | 4.7 m |
| 3 m | 6.8 m | 8.0 m |
| 4 m | 8.9 m | 8.9 m |
| 5 m | 11.5 m | 9.8 m |

The error is counted from the line's first reading, so the noise of that reading is in every figure after it, and it is the error accumulated over the whole run on the line, not over a lap.

**When the line starts** (`TrackerSweep.TwoHundredRandomisedRuns`, seed set 0): from scratch, after 1.20 laps of running at the median and 1.93 at the 95th percentile; on a stored track, after 109 m at the median and 182 m at the 95th percentile.

## 7. Stored tracks and return visits

### 7.1 The track store (`TrackStore`)

**A record** (`TrackRecord`):

| Field | Meaning |
|---|---|
| `number` | "Track 2": 1 to 10, stable |
| `lat`, `lon` | Centre, `double` degrees, kept to 9 decimal places |
| `headingDeg`, `kerbRadiusM`, `clockwise`, `altM` | The model: heading in [0, 180), R, the direction it was last run, mean altitude (NaN if unknown) |
| `scaleM`, `shapeM` | Fit quality (the calibrator's robust scale and shape figures) |
| `firstSavedS`, `lastUsedS`, `uses` | UNIX seconds passed in by the caller (Oval reads no clock), and runs that used it |
| `fits` | Visits blended into the model: its weight in a blend |
| `lane` | The lane last run there, 0 if unknown: the lane a track joined by itself takes (section 8) |
| `version` | The format version it was written with |

**Numbers** are slots: Track n lives in slot n. Forgetting one leaves the others alone; a new track takes the lowest free number. When all 10 are in use, a new one replaces the least recently used (oldest `lastUsedS`; a tie goes to the earliest saved) and reuses its number, other than the tracks the same run used; `saveNew()` reports which one went.

| Call | What it does |
|---|---|
| `findNear(lat, lon, &dist, skip)` | The track whose centre is nearest, if within `storeNearM` (150 m); `skip` leaves one track out |
| `saveNew(model, quality, now, keep)` | Adds a track; returns its number and the one replaced, if any |
| `update(number, model, quality, now)` | Replaces the model, keeping the number and first date; counts as a use |
| `blend(number, model, quality, now)` | A visit that agreed: stored values move towards the visit's by 1 / (weight + 1), weight = visits so far, at most `storeBlendMaxWeight` (9). Headings blend across the 0/180 wrap. Counts as a use. |
| `touch(number, now)` | A use: `uses` plus one, and `lastUsedS` |
| `forget`, `list` | Remove one; all of them in number order |
| `apply(outcome, number, now)` | One visit's outcome (section 7.3). Says what changed and whether the file needs saving. |
| `applyRun(outcomes, numbers, n, now, out)` | A run's outcomes: the visits to stored tracks first, so a track the run used is touched before a new one takes the least recently used place |

**Recognition at Start.** The start screen looks the primed position (section 2) up with `findNear()` ("Track 2" or "New track"); `Session::start()` does the same lookup and supplies the stored model.

**The file.** One line per track, `key=value` words, after a header line:

```
trackrun-tracks v=1 count=10
track v=1 n=1 lat=55.950000375 lon=-3.190000000 hdg=131.7516 r=36.7960 cw=1 alt=835.64 scale=0.780 shape=0.156 fits=1 uses=1 first=1760000000 last=1760000000 crc=20b70a20
```

- **The format** reads in any text editor, parses with no heap and no JSON library, takes keys in any order, and lets a later version add keys that this one skips. The optional key `ln=` (the lane) is written only when known. A full store is about 1.7 KB (`kMaxSerialisedBytes` is 2,560).
- **Numbers** are written and read here, from integers in fixed decimals, so the watch needs no float `printf` or `strtod`. Values are rounded to the stored decimals as they enter the store (latitude and longitude 9, heading and R 4, altitude 2, quality 3) and read back with the same expression, so a round trip is bit-exact.
- **Damage.** A line is loaded only if it ends in a newline, its CRC-32 (of the line up to " crc=") matches, every required key (`n`, `lat`, `lon`, `hdg`, `r`, `cw`) is present and in range, and its number is not taken. A file cut off at any byte, garbled or empty gives an empty or partial store, never a crash. `load()` reports lines seen, tracks loaded, dropped lines by reason (cut off, CRC, bad field, duplicate), a missing header, and the version.
- **A later version** (header `v` above 1) loads every line with the version 1 keys, and the report says so (`newerVersion`). The service writes to a temporary file, moves the old one aside and renames the new one into its place (a rename does not overwrite on the watch). If the old one cannot be moved aside, the save fails and the old file stands; once it has moved, the save stands, and a temporary file that could not be renamed is taken and moved into place by the next load. It does not save over a later version's file: `tracks.txt`, or a `tracks.tmp` a later version left beside it. Until that file goes (a later version saving again, or by hand), the run's changes to the store are not saved.

### 7.2 Return visits: lining a stored track up with the day's GPS

The day's GPS can sit several metres from where it was when a track was stored, and drift tracking moves only 1.5 m a lap. A supplied model is therefore lined up first. While it is lined up, the distance is GPS distance.

**The offset.** While lining up, each time the calibrator stores a point, a free 2D offset between GPS and the stored model is fitted to all the points so far, each against its own lane's line: Gauss-Newton on the lateral offsets, Huber weights at `alignHuberM` (5 m) times `hdopWeight()`, a weak prior that holds a direction no point has faced yet, and steps of at most 10 m. It waits for 6 points (about 18 m). Each solve starts both from the last answer and from no offset; the better fit wins, and where they fit within 25% of each other the smaller offset wins (where a straight meets a bend two offsets can fit about as well).

**What is used.** Each direction of the offset (the eigenvectors of the points' normal matrix) is used in full beyond `alignSigHi` (5.5) standard errors, not at all within `alignSigLo` (3.5), and in proportion between. A day's offset of several metres is used whole; a track stored in the right place is not moved by noise.

**When it ends.** Once the runner has gone `alignMinM` (100 m) by GPS distance, the points face enough directions (the smaller eigenvalue of the sum of n nᵀ at least `alignCondFrac`, 0.2, of its trace: roughly the first bend), and no direction is undecided; in any case by `alignMaxM` (350 m). Drift tracking then takes over, seeded with the offset. The off-track check waits while lining up.

**The line** starts at the first reading on the track after lining up ends (section 6.3). There is no start line: the line runs from wherever the runner is.

**Running direction.** A stored track carries the direction it was calibrated in, and a fitted one the direction it was run in. While lining up, and on the line throughout, on any track, the runner's own movement along the track (lightly smoothed positions against the model's direction) is summed, but not while paused or judged off the track (the way off and back is not running along it), forward running counting for no more than `alignDirM` (30 m); at `alignDirM` against, net, the model is reversed. So a runner who turns round is judged to have done so after 30 to 60 m back, and jogging back and forth over less than that changes nothing. Judging it from raw movement keeps it clear of the offset still being lined up. On the line the runner stays where they are, the high-water mark is set there, and the way back from where they turned (the sum's fall from its highest) is credited. In `ReturnVisit.StoredTrackRunTheOtherWayRound` every run was reversed once, with or without a 35 m run-up behind the start; in `Tracker.TurningRoundIsCreditedTheOtherWay` three laps run back after four forward are credited 14 to 26 m short of the way moved, on a new track and on a stored one. The sum starts again when a stored track is dropped.

**A wrong pick.** From `alignMinM` on (or once the points span `alignMaxM`), an offset in use beyond `alignMaxOffsetM` (35 m), or a robust scale beyond `alignMaxScaleM` (9 m), means the stored track is not this one. The scale limit widens with the root mean square HDOP of the points above 1.0 (`kAlignScaleRefHdop`); with no HDOP it stays at 9 m.

**A turned neighbour.** A stored track 40 to 60 m away and turned 15 to 50 degrees can line up acceptably on offset and scale alone. Two checks catch it:

- **A turn test.** When lining up would end, the stored model is fitted again with a rotation about its centre as well as the offset (`solveTurn`: Gauss-Newton on the lateral offsets, Huber and HDOP weights, 8 steps of at most 5 degrees, a standard error from the normal equations and the robust scale). Turned 10 degrees or more and 4 standard errors (`kTurnLimitDeg`, `kTurnSigma`), on 200 m of points or more (`kTurnMinPathM`), by two tests in a row the same way round (`kTurnRuns`), it is another track. The test repeats every 10 points (`kTurnEvery`) until the track is confirmed.
- **The visit's first fit.** On a stored track the calibrator locks only from `calVisitLaps` (lap 3) of coverage (`setLockLaps()`); a fit that passes before then is a check (`Change::Checked`). At the first fit that passes after lining up, check or lock, the stored track lined up to all the points is compared with it: turned 10 degrees or more, it is dropped; otherwise it is confirmed. With no fit, two laps of coverage confirm it (`kConfirmLaps`); a rejected fit confirms it too.

Until a stored track is confirmed, calibration keeps collecting even while the runner is judged off the track. The model of a track not stored, visited earlier in the run, is the run's own fit, so it is confirmed from the start (`confirmOwnFit`).

**Dropping a stored track.** Lining up, the turn test and the first-fit check drop a stored track the same way (`abandonStored`): the mode goes back to Calibrating and calibration carries on as on a track not stored, from the points it has: from then on its first passing fit locks (`setLockLaps(1)`), and a visit check that had rejected is set aside (`reopen()`), so the next lap fits again. If the distance was already measured on the stored track's line, the distance since that line started, up to the reading before the drop, is made up to the GPS distance over the same span, and never taken down. The line starts again on the visit's own fit: at once on a fit that has already passed (a locked one raises `CalibrationLocked` and starts drift tracking, as at a lock), or else on the first that passes (section 6.3).

**Figures** (`ReturnVisit.DailyOffsetsAndStartsRoundTheLap`: 160 runs, offsets of 0 to 20 m at 8 bearings, starts round the lap and mid-bend, noise 2 to 5 m with drift, 4 laps each; seed set 0):

| Offset | Lined up after (mean, range) | Offset error when lined up, mean / 95th | Worst error on the line, 95th | Error on the line at the end, mean |
|---|---|---|---|---|
| 0 m | 131 m (100 to 207) | 1.41 / 3.17 m | 16.6 m | -2.1 m |
| 5 m | 153 m (100 to 353) | 1.31 / 3.32 m | 17.2 m | -1.6 m |
| 10 m | 141 m (100 to 358) | 1.34 / 2.81 m | 21.4 m | -2.1 m |
| 20 m | 132 m (100 to 199) | 1.53 / 2.82 m | 14.8 m | -0.3 m |

Over all 160 runs, |error| on the line at the end is 10.7 m at the 95th percentile. The error on the line is counted from the line's first reading. What is left of the offset after lining up moves the position along the line one way on one side of the track and the other way on the other, so the worst error comes partway round and mostly cancels by the end of a lap. Drift tracking takes the rest of the offset out at up to 1.5 m a lap.

**Neighbours** (`NeighbourSweep.TurnedNeighbourAt40And60m`, 300 runs a distance, seed sets 0 to 3): a neighbour turned 15 to 50 degrees was dropped in every run at 40 m and at 60 m. It was dropped after the distance was measured on its line in 77 to 87 runs of 300 at 40 m and 14 to 22 at 60 m; there, 300 to 367 m was measured on the wrong line on average, which the drop made up to GPS distance, 4.9 to 6.2 m more on average.

### 7.3 Checking a stored track on each visit, and saving the store

Calibration runs in the background on every run, a stored track included. On a stored track it changes nothing shown: it raises no calibration events.

**At the visit's lock** (the first fit that passes from `calVisitLaps`, lap 3, of coverage on, so it rests on more points than a new track's first fit) the visit's own fit V is compared with the stored track S after removing the day's offset (S is lined up with all of this run's points). Four figures: the heading and R differences, the centre difference, and how much worse S fits the visit's points than V does (the ratio of robust scales).

| | Heading | R | Centre | Scale ratio |
|---|---|---|---|---|
| Agrees (all of these): blend | ≤ 2 degrees | ≤ 1.0 m | ≤ 3 m | ≤ 1.25 |
| Clearly differs (any of these): replace | > 4 degrees | > 2.0 m | > 6 m | > 1.5 |

In between, the stored track stays and the visit counts as a use. When the visit clearly differs, the rest of the run also moves onto the visit's fit, keeping the runner's place.

**The outcome** (`Tracker::storeOutcome()`; the Session merges the visits, section 10.7):

| Kind | When | What `apply()` does |
|---|---|---|
| New | No stored track and the run locked; a wrong pick that locked more than `storeReplaceNearM` (50 m) from the picked track, or turned from it by more than `visitReplaceHeadingDeg` (4 degrees) | `saveNew()` |
| Updated | The visit agreed | `blend()` |
| Replaced | The visit clearly differed; or a wrong pick that locked within 50 m of the picked track with a heading within 4 degrees of it (the Tracker on its own; under a Session a dropped pick is a track not stored, section 10.7) | `update()`, keeping the number |
| Unchanged | A stored track was lined up and kept, and the visit never locked or was in between | `touch()` |
| None | No lock, and no stored track kept (none supplied, or the one supplied was dropped) | nothing |

`apply()` also records the lane last run there (`StoreOutcome::lane`, if known) on the track it saved, blended, replaced or touched. If the supplied track was forgotten meanwhile, `apply()` saves an Updated or Replaced fit as new.

**When the store is saved.** At the end of a run the service applies every visit's outcome (`TrackStore::applyRun()`) and writes `tracks.txt` when any of them changed the store. New, Updated and Replaced change the model; Unchanged changes the use count, the last-used date and the lane. So a run that lined up a stored track and kept it saves the file even when it never locked. Only a run whose every visit is None leaves the file alone. If the file cannot be written, the store goes back to what it held before the run.

**Figures** (seed set 0). Blending (`ReturnVisit.SameTrackOnLaterVisitsBlendsInAndSettles`: 10 sequences of 8 visits, each day with its own offset): 61 of 70 later visits agreed and were blended, and the other 9 were in between and left the stored track as it was; the stored centre's error against the true track fell from 4.08 m on average after the first visit (worst 7.27 m) to 1.35 m after the eighth (worst 3.23 m), and R from 0.46 to 0.20 m. In `ReturnVisit.ChangedTrackReplacesTheStoredOne`, a track stored at R 35 m and really 38 m differed by 2.71 to 2.93 m of R and was replaced every time; a stored heading 6 degrees out differed by 5.67 to 6.24 degrees and was replaced every time.

## 8. The lane: the runner's

The runner sets the lane. `Session::setLane(lane, tMs)` takes a lane (1 to 8) or `kNoLane` (0), from the start screen (as the lane given to `start()`), the pause menu or a hold of Lap on the run screen. The Session changes the lane by itself only when it joins a known track (below), and nothing measures which lane the runner is in.

| Where | A lane | `kNoLane` |
|---|---|---|
| Start | On a track from Start (section 10.2) | On the road from Start |
| On a track | A lane change from here: the Tracker keeps the runner's station and measures on the new lane's line (section 6.3) | Leaves the track here, or where the runner went off it if they have: the road from there (section 10.5) |
| On the road | Joins a track here (section 10.4) | Nothing changes |

- **The time.** `tMs` is the sensor clock at the press; a time before the latest reading is taken as the latest reading, and while paused it is the pause.
- **`ok`** is false for a lane not in the table. The events are those of the change: a `SegmentChanged` for a join or a leaving.
- **"No lane" on a track** keeps known tracks from being joined by themselves (section 10.3) until the runner has been away from every known track (a ring point with no known track's centre within `storeNearM`, 150 m), or sets a lane again. A warm-down or an infield session beside the track stays road. Once away, a join reaches back no further than that point.

There are two lanes to tell apart:

- **The runner's selected lane** is the one the runner set last: on the start screen, in the pause menu or by holding Lap ("No lane" included). The service keeps it in its settings (`lastLane`) and starts the next run with it.
- **The lane a track joined by itself takes** is the one last run on that track: the stored record's `lane`, or for a track visited earlier in the run the lane run there. A stored record with no lane takes the last lane run in this run (lane 1 before any). `TrackJoined` carries it, and the GUI shows the track and lane for a few seconds. It is the Session's lane for that visit, and the store records it as the lane last run there, but it is not the runner's selection: the service does not keep it for the next run. The runner changes it with `setLane()` like any lane, and a lane set then is the runner's.

## 9. HDOP as the precision figure

`getPrecision()` is HDOP, the horizontal dilution of precision: a unitless measure of the satellite geometry, about 1 when good and 2 or more when poor. Track Run reads it as HDOP, not as an accuracy in metres: the track logic treats it as HDOP throughout.

**The helpers** (in `Config.hpp`):

| Helper | Value | Used by |
|---|---|---|
| `hdopErrorM()` | HDOP x `uereM` (4 m); no HDOP: `unknownHdop` (1.5) x 4 = 6 m | The pre-run position's weights, 1 / error squared |
| `hdopRelError()` | The error over that of a reading with no HDOP: HDOP / 1.5, HDOP taken as at least 0.5; exactly 1 with no HDOP | `hdopWeight()`, `hdopWiden()` |
| `hdopWeight()` | 1 / `hdopRelError()` squared: 2.25 at HDOP 1, 1 at 1.5, 0.25 at 3, 0.14 at 4, at most 9 | Every weighted fit: calibration, lining up, the turn test, drift tracking |
| `hdopWiden()` | `hdopRelError()`, never below 1: 2 at HDOP 3, 2.67 at HDOP 4 | The off-track and rejoin distances, "close to the line", the outlier gate, the Session's exit distances |

- **`uereM`** is the app's assumed error per unit of HDOP. Every use in the track logic compares readings with each other, or with a reading with no HDOP, so it cancels out; it matters for converting version 1 traces and for anything that shows the error in metres.
- **A reading with no HDOP** has relative error and weight exactly 1, so a run with no HDOP is weighted evenly throughout. The golden file (section 12.5) pins this.
- **Distances only widen**, never tighten.
- **Left unweighted:** the calibrator's robust scale, shape and coverage checks (so their limits keep their meaning), the visit check's limits and `TrackStore`.

**Poor-HDOP spells** (`Hdop.PoorSpellsOnAStraightAndABend`: spells of HDOP 3 to 5 for 20, 40 and 60 s, on a straight and on a bend, in lap 2 and lap 5, 144 Tracker runs from scratch and on a stored track, seed sets 0 to 3): 44 to 48% of the spell readings were over HDOP 4 and dropped. Away from the spells (before a spell, and from 10 readings after it), the error on the line was 5.3 to 7.8 m at the 95th percentile. During a spell the distance on the line moves only on good readings and falls behind, by up to about 300 m at the end of a 60 s spell; at the first good reading after it, the way is credited at once (the gap rule, section 6.3). From the spell's start to 10 readings after it, Track Run's error averaged -0.3 to +0.4 m over the four seed sets and Run's (the odometer's) +23 to +26 m, and Track Run was never more than 4 m worse than Run. The error on the line at the end of the runs was 3.5 to 9.9 m at the 95th percentile.

## 10. Road and track in one run (`Session`)

Many runners run to the track as a warm-up, do their session, and run home, all as one activity. A `Session` treats a run as a sequence of segments, each Road or Track. Road distance is the odometer's GPS distance; track distance is what the Tracker measures.

### 10.1 A Session that owns a Tracker, and joins by replay

A Tracker's local frame is centred on its first reading, and the calibrator stores points as `int16` decimetres (plus or minus 3.2 km). A track 4 km from home cannot share a frame with home. So every track visit is a fresh `Tracker::start()` where the visit begins. A lane the runner sets starts it at the press. A known track the Session notices (section 10.3) is joined some seconds after the runner came onto it, so it is started back there:

- The Session keeps a **ring of recent points**: one every `ringSpacingM` (3 m) of odometer distance, from good readings while not paused, 376 points (about 1.13 km). Each is 12 bytes: decimetres in the Session's own frame, the time in whole milliseconds (two neighbours can be hours apart, across a pause), HDOP in twentieths, the odometer distance since the previous point in decimetres, up to 6.5 km (rounded with the error carried on, so the sum never drifts), and whether a reading with a poor HDOP or with no fix came since the previous point. A replay gives those to the fresh Tracker (`Tracker::gapReadings()`), so its gap rule treats a spell of poor readings as it did live.
- **The Session's frame** moves to the runner once three readings in a row are more than 2.5 km from its origin, and every ring point moves with it. One or two readings that far are a fix gone wild: they are not used as positions.
- With the ring it keeps the runner's last 32 pauses, resumes and lane changes on a track, so a replay gives its fresh Tracker each at its own time: paused time stays out of the replayed distance, and each stretch is measured on its own lane.
- To join a track at a ring point, the Session starts a fresh Tracker there and **replays** the points since, rebuilt as readings with their odometer distance. The Tracker sees a run that started at the join point.
- So a stored track is lined up with the day's GPS exactly as at Start, and a track not stored is calibrated exactly as from Start. No Tracker rule is duplicated.

**Totals.** Road distance is the odometer over the Road segments. Track distance is the sum of closed Track segments plus the current Tracker's distance. The shown total is road plus track and never decreases; where a correction would lower it (the Tracker's step back at an exit, an undone join), it holds until the measured total catches up.

### 10.2 Starting a run

- **No lane (`kNoLane`):** a Road segment from Start, with no Tracker. A known track met on the way is joined by itself (section 10.3); any other track when the runner sets a lane (section 10.4).
- **A lane, near a stored track** (`findNear` on the primed position): a Track segment from Start, the stored model supplied. If it is dropped while it is lined up and another stored track lies within `storeNearM` of where the visit began, the Session starts again on that one (`restartOther`, section 10.4). Otherwise the visit carries on as a track that is not stored.
- **A lane, no stored track nearby, or no primed fixes:** a Track segment from Start, on a track that is not stored: GPS distance from Start, and calibration learns the track as on any new track.

A run that starts on a track raises no `SegmentChanged` at Start; `segment()` says Track from the first call.

### 10.3 Arriving at a known track

A known track is a stored one, or one visited earlier in this run (kept with its model lined up with today's GPS, and preferred to its stored record). On the road the Session watches for one by itself, on every new ring point while not paused.

- **Near it:** on each new ring point, the nearest known centre within `storeNearM` (150 m). Nothing is tried within `joinRetryM` (200 m) of odometer distance after a cancelled or undone join.
- **On it:** the model is placed in the Session's frame and the newest points are projected onto its kerb line. Over the newest `joinConfirmM` (40 m) of path, the median offset from the kerb must be within the band, at least three quarters of the points in it, the net movement along the track at least `joinAlongFrac` (0.7) of the path, and the runner moving at `stillMps` or more. The band runs from 10 m inside the kerb (`joinMarginM` plus 4 m) to `joinMarginM` (6 m) beyond lane 8's outer edge, 15.8 m from the kerb. A pause between ring points, or ring points more than 20 s apart (`kJoinGapMs`: a GPS outage), end the stretch looked at.
- **The join point** is where the runner came onto their own line: back from the newest point while within the stretch's median offset, plus or minus 2.5 times the stretch's robust noise (at least 6 m); three stray points in a row, a pause, or ring points more than `kJoinGapMs` apart, end it. The band decides only whether the runner is on the track, not where they came on: a runner's line near its edge (lane 8 with a day's offset outward) still reaches back to the entry.
- **The entry.** The readings either side of the join point (up to 6 ring points before it, those within 30 m of the runner's line, and 10 after) are fitted with a hinge (`entryAt`): the lateral offset closes on the runner's line at a steady rate until time te, then stays on it; the station runs along two straight legs meeting at te. Only the approach's last 4 s are used (`kEntryLegS`), since a road can turn just before the track. te is searched from 3 s before the join point to 6 s after it (`kEntryLateS`), every 0.5 s and then every 0.05 s. It is used only for a clear slant: crossing at 0.5 m/s or more (`kEntrySlopeMps`) and fitting 16 times the noise better (`kEntrySigma2`) than "on one line at one speed". Otherwise the join point's own time stands.
- **The join:** road distance is closed at the entry; a Tracker is started there with the known model (reversed if the runner is going the other way) on the lane last run there (section 8), and the ring is replayed from the first point after it; `SegmentChanged` (timed at the entry) and `TrackJoined` are raised, and `autoJoins()` counts it.
- **If lining up drops the model** during the replay, the join is cancelled before anything is shown. If it drops it later (lining up, the turn test or the first-fit check), the join is undone: `SegmentChanged` back to Road with the same `tMs` as the join, and the road carries on as if it had not happened, its distance the odometer's. A stored track dropped as turned from the one run stands instead: the runner is on a track, another one, measured as a track that is not stored. A lane the runner sets on a joined track makes it the runner's: it is not undone.

### 10.4 A lane set on the road

The Session never takes a loop that is not a known track for a track by itself. A track that is not stored is joined only by the runner setting a lane (`joinHere()`):

- **Where:** at `tMs` (while paused, at the pause: nothing was run since). Road distance is closed at the odometer then, and `SegmentChanged` from Road to Track is raised at `tMs`. With no good reading in the last `kGoodFreshMs` (3 s), the lane waits and the join is made at the next good reading, after that reading's road distance; "No lane" before then cancels it.
- **Which track:** the known track whose centre is nearest the latest good reading, within `storeNearM` (150 m), with its model lined up with today's GPS as at Start (a track visited earlier in the run is its own fit, confirmed at once). With none, a track that is not stored: GPS distance from there, and calibration learns it as on a new track.
- **The lane** is the one set.
- **A wrong pick.** A stored track dropped while it is lined up is replaced by another stored track within `storeNearM` of where the visit began, if there is one: a fresh Tracker, started where and when the visit began on the lane then, then the ring's readings and the runner's pauses, resumes and lane changes since replayed (`restartOther`, once a visit; the same at Start). Otherwise the visit carries on as a track that is not stored. A pick the runner is clearly off (3 readings beyond `exitFarM`) while it is still being lined up, without having been on it since the lane was set (on another track beside it), is dropped at once (`Tracker::dropStoredPick()`): the visit carries on in the same way. A join the runner made is not undone, except by the runner: "No lane" before the next reading leaves no visit at all.
- **While paused** the Tracker starts paused at `tMs`, and runs from the resume.

### 10.5 Leaving a track

- **When.** With a model in use, the Tracker's off-track check decides (12 m beyond the lanes, 3 readings, widened by HDOP): the exit is confirmed once the Tracker has been off for `offTrackMs` (30 s), or sooner once 3 readings in a row are beyond `exitFarM` (50 m, also widened; no infield cut goes that far). While a stored track is still being lined up, when the Tracker's own check waits, the `exitFarM` rule alone applies. With no model (before the first fit, on a track that is not standard, or after a stored track is dropped with no fit yet), the runner has left once beyond `exitNoModelM` (250 m) from where the visit began.
- **Where.** The track segment ends where the runner was last on the track: the Tracker's `offTrackFromTMs()` (section 6.3); while lining up, the last reading within `offLanesM` (12 m times `hdopWiden()`) beyond the lanes; with no model, the last reading within `exitAwayM` (190 m) of where the visit began. The track keeps its measured distance up to there. The road segment starts there, at the odometer then, so the GPS distance over the confirmation window is road distance.
- **A short exit** (under the window) is left to the Tracker (section 6.3).
- **While paused** nothing leaves the track: a runner who walks off during a pause (to a tap, a bag) is judged afresh from the resume, when the rules above start counting again. Back on the track, the visit carries on.
- **"No lane"** from the runner leaves the track at `tMs`, at the odometer then, or where the runner went off the track if they have (section 8). The track keeps what was measured.
- **Rejoining the same track** after a confirmed exit is a fresh join, with the model as it was lined up today: it is lined up again, and the distance on its line starts again from the rejoin.
- **The lane** after leaving is `kNoLane`.

### 10.6 Segment times

- **Late segment changes.** `SegmentChanged` is timed where the runner came onto the track (some seconds back for a known track the Session notices; at the press for a lane the runner sets) or left it (up to 30 s back). It is never timed after the reading that raised it.
- **Undone joins.** A `SegmentChanged` from Track back to Road with the same `tMs` as the join before it means the join did not stand.
- **`segmentStartTotalM()`** is the run's total of the segments closed before the current one. A `SegmentChanged` event's own `totalM` is the total when it is raised (section 2), so it is not that figure.

### 10.7 Calibration, storing and several tracks

- Calibration, lining up and the visit check run only inside Track segments, since they are the Tracker's.
- Each track visited is remembered (up to `kMaxVisited`, 2): its store number (0 if not stored), the lane last run there, the distance run there, and its model lined up with today's GPS. At each exit and at `finish()`, the visit's store outcome is merged into its track's: an outcome with a model (New, Updated, Replaced) beats Unchanged, which beats None, and the later visit wins a tie. Visits to a track not stored are the same track when their centres are within `storeReplaceNearM` and heading and R within the "clearly differs" limits.
- **A track not stored.** A visit that locked is New, whatever model it started with, unless a stored track lies within `storeReplaceNearM` (50 m), with a heading within 4 degrees and R within 2 m of the fit: then it is Updated for that track (the nearest such track, if there are more). A visit that did not lock is None.
- **Ranking.** `storeOutcome(number)` gives the track run furthest; `storeOutcome(i, number)` each of `visitedCount()`. A third track in one run takes the place of the one run least, if it was run further; otherwise it is not remembered.

### 10.8 Figures

**Scenario tests** (`Session_test.cpp`, 1 to 6 seeds each; each starts with no lane unless it says otherwise; seed set 0). "The line's error" is the distance on the lane line against the true distance run over the same stretch.

| Test | Result |
|---|---|
| `RoadTrackRoadOnAStoredTrack`: 4 km road, 6 laps and 4 x 400 m, 4 km home, noise 3 to 5 m, no input | Joined and left by itself; the line's error at most 11.1 m over about 4.2 km |
| `RoadTrackRoadOnATrackNotStored`: the same on a track never stored, the lane set on arriving | GPS distance until the fit locks, then the line (error at most 6.3 m); stored as new |
| `ALaneSetOnTheRoadJoinsTheStoredTrackThere`: a lane set on arriving at a stored track | That stored track, on the lane set, from there |
| `NoLaneOnATrackIsTheRoadUntilAway`: "No lane" mid-lap, 2 more laps on the track, 400 m away and back | The road from the "No lane"; not joined again on the track; joined again on coming back |
| `NoLaneAtStartIsTheRoad`: no lane, 4 laps of a track not stored | Never a track; the total is the GPS distance |
| `StartWithALaneOnATrackNotStoredMatchesTracker`: a lane at Start, no store, a pause and a lane change | Equal to a Tracker on its own, reading for reading |
| `RoadOnlyNeverFindsATrack`: a park loop 4 times, roundabout laps, a figure of eight, an out-and-back, a car park | No join; the total is the GPS distance |
| `PathAlongsideTheTrackIsNotJoined`: 15 to 25 m outside lane 8 of a stored track | Never joined (12 runs) |
| `ToiletDetourIsRoadAndTheTrackJoinedAgain`: a 3-minute 300 m detour mid-session | The detour is road; the track joined again where the runner comes back onto it |
| `AJoinAfterAPauseOfHoursIsTimedRight`: a 2-hour pause 30 m before a stored track | The join timed where it happened; the two hours add nothing |
| `APauseJustAfterArrivingStaysOutOfTheDistance`: a 5-minute pause 20 m onto a stored track | The pause adds nothing to the track |
| `OneWildFixFarAwayChangesNothing`: one fix 5 km away just before a stored track | Joined and measured as without it |
| `APauseOffTheTrackKeepsTheVisit`: paused, 60 m walked off and back | One visit; the walk adds nothing |
| `LaneOnArrival`: a stored track last run in lane 3, and in lane 1 | Joined on the lane stored; lane 5 set after the notice stands from there; a runner in lane 8 on a track stored with lane 1 is measured on lane 1's line, 268 to 275 m short over 2.3 km (section 13) |
| `TrackNotStoredInLane8WithGpsDistanceOver`: lane 8, GPS distance 12% over, the lane set on arriving | The over-read stays in what was measured before the fit locked; on the line, the line's error at most 6.9 m |
| `NoLaneFromACarParkThenALaneOnTheTrack`: Start 100 m from a track, a jog onto it, the lane set, 6 laps | Joined where the lane was set; the line's error at most 4.8 m |

**The mixed sweep** (`SessionSweep.MixedRuns`, `TRACKRUN_SESSION_RUNS`, `TRACKRUN_SESSION_SEED`): 35% road to a stored track and back (joined and left by itself), 25% road to a track not stored and back (the lane set on arriving), 20% track only (a lane at Start, stored or not), 20% road only with no lane (with a park loop, roundabout, car park or figure of eight in 70% of them). Lanes 1 to 8, noise 2 to 5 m, a day's offset up to 5 m, road 600 to 2,500 m each way at 2.8 to 4 m/s, 3 to 7 laps and 120 to 280 m more at 3.5 to 6 m/s. `LargeDailyOffsets` is the same with offsets up to 20 m.

| 200 runs, seed sets 0 / 1 / 2 / 3 | Offsets to 5 m | Offsets to 20 m |
|---|---|---|
| Runs failed (false entries or exits, the line never or late, decreases) | 0 / 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| The line's error over a visit, 95th percentile of its size | 9.4 / 10.4 / 8.4 / 9.1 m | 9.7 / 9.7 / 9.0 / 10.9 m |
| The line starts, into a stored track's visit, median | 94 / 94 / 94 / 107 m | 98 / 99 / 95 / 98 m |
| The line starts, into a visit to a track not stored, median | 492 / 524 / 495 / 507 m | 517 / 543 / 523 / 541 m |
| Join placed from the true entry, median, 95th percentile | 0.0, 1.8 / 0.0, 1.3 / 0.0, 2.2 / 0.0, 1.2 s | 0.0, 30.6 / 0.0, 25.2 / 0.0, 29.7 / 0.0, 32.0 s |
| Exit placed from the true exit, median, 95th percentile | 0.7, 2.5 / 0.5, 2.7 / 0.4, 1.9 / 0.6, 2.3 s | 0.5, 3.3 / 0.5, 3.4 / 0.4, 2.2 / 0.3, 2.6 s |

A stored track is noticed (`TrackJoined`) 7.0 s after the true entry at the median and 33 s at the 95th percentile with offsets up to 5 m (seed set 0); with offsets of 15 to 20 m, 23 s at the median. Road distance against the route's true length carries the generator's GPS distance over-read.

## 11. Configuration

Every threshold the service can tune is in `Oval::Config`, so replayed traces can tune them without code changes. A few finer constants live in the `.cpp` files (`k...`, named where they are described above).

| Field | Default | Meaning |
|---|---|---|
| `maxHdop` | 4.0 | Readings with a higher HDOP make no position decision. 44 to 48% of the readings in a spell of HDOP 3 to 5 exceed it (section 9). |
| `unknownHdop` | 1.5 | HDOP taken for a reading with none; the reference the weights are relative to |
| `uereM` | 4 m | Metres of error per unit of HDOP |
| `primeWindowMs` | 5 s | Pre-run fixes this recent are averaged to look up a stored track at Start |
| `maxSpeedMps` | 12 m/s | A step of GPS distance faster than this is cut to it; also caps the filter's speed, the credit after a resume, and half of it widens the outlier gate per second |
| `calSpacingM` | 3 m | Calibration point spacing; doubles when the buffer is thinned |
| `calMovingMps` | 1 m/s | Calibration takes only readings taken moving on at least this (section 6.2) |
| `calRejectLaps` | 3 | From this lap of coverage on, a fit that fails the checks rejects the track; before it, the fit waits for the next lap |
| `calVisitLaps` | 3 | On a stored track the visit's fit locks only from this lap of coverage on; a fit that passes before is a check |
| `fitRadiusMinM`, `fitRadiusMaxM` | 32.5, 39.75 m | Search range for R; a fit on its edge is rejected |
| `maxShapeM` | 2.0 m | Noise-corrected shape mismatch limit; standard tracks' first fits at most 1.51 m (section 6.2) |
| `maxScaleM` | 9 m | Robust residual scale limit; standard tracks' first fits at most 5.83 m |
| `minBinPoints` | 2 | Points needed in each twelfth of the fitted track |
| `abAlpha`, `abBeta` | 0.5, 0.12 | Alpha-beta filter on the position along the line |
| `outlierM` | 20 m | Outlier gate, widened by HDOP, plus half `maxSpeedMps` times the time since the last reading used |
| `stillMps` | 0.5 m/s | Below this smoothed speed, progress waits; also the slowest a known track is joined at |
| `maxCrossGapMs` | 10 s | Good readings further apart are a gap, bridged by the odometer; also the longest the runner is taken to have run on from the last reading to a pause |
| `offTrackM` | 15 m | A third of it (5 m) from the runner's own line is "close to the line": where the runner was last on the track |
| `offLanesM` | 12 m | Off the track beyond the lanes; back within three quarters of it |
| `offTrackReadings`, `offTrackMs`, `rejoinReadings` | 3, 30 s, 5 | Readings in a row to be off; time off to have left; readings in a row to be back |
| `driftPerLapM` | 1.5 m | Drift tracking moves at most this a lap (section 6.3) |
| `storeNearM` | 150 m | A stored or known track is recognised this close |
| `storeReplaceNearM` | 50 m | A wrong pick's locked fit this close replaces the picked track; further, it is new. Also how close two visits' fits are to be the same track |
| `storeBlendMaxWeight` | 9 | A visit always counts at least 10% |
| `alignMinM`, `alignMaxM` | 100 m, 350 m | Lining up takes roughly the first bend, and ends by 350 m in any case |
| `alignCondFrac` | 0.2 | The points face enough directions: roughly the first bend |
| `alignHuberM` | 5 m | Down-weights readings far from the line while the offset settles |
| `alignMaxOffsetM`, `alignMaxScaleM` | 35 m, 9 m | Beyond these the stored track is a wrong pick; the scale limit widens with HDOP |
| `alignDirM` | 30 m | Running the track the other way round (net, against the model's direction): while a stored track is lined up, and on the line on any track |
| `alignSigLo`, `alignSigHi` | 3.5, 5.5 standard errors | How much of each direction of the offset is used |
| `visitAgreeHeadingDeg`, `visitAgreeRM`, `visitAgreeCentreM`, `visitAgreeScaleRatio` | 2 degrees, 1.0 m, 3 m, 1.25 | The visit agrees with the stored track: blend |
| `visitReplaceHeadingDeg`, `visitReplaceRM`, `visitReplaceCentreM`, `visitReplaceScaleRatio` | 4 degrees, 2.0 m, 6 m, 1.5 | The visit clearly differs: replace. Changed tracks in the tests measured at least 2.71 m of R or 5.67 degrees (seed set 0). |
| `joinMarginM` | 6 m | The join band beyond lane 8's outer edge (and 4 m more inside the kerb) |
| `joinConfirmM` | 40 m | Path along a known track to join it |
| `joinAlongFrac` | 0.7 | Moving along the track, not across it |
| `joinRetryM` | 200 m | No join after a cancelled or undone one for this much odometer distance |
| `exitFarM` | 50 m | Leaving sooner than 30 s when clearly away. The infield's middle is at most about 38 m inside the kerb. |
| `exitAwayM` | 190 m | No model: the track lies within this of where the visit began |
| `exitNoModelM` | 250 m | No model: this far from where the visit began has left the track. A 400 m track's far end is at most about 180 m from any point on it. |
| `ringSpacingM` | 3 m | Ring point spacing |

## 12. Tests

The host tests are in `Tests/Host/`; how to build and run them is in [README.md](../README.md). The default run (`trackrun-host-tests`) leaves out the `Targets` suite.

| File | What it covers |
|---|---|
| `LaneTable_test`, `LocalFrame_test`, `TrackModel_test` | Lane lengths and lines; the projection; the model's geometry |
| `Calibrator_test` | Calibration accuracy, rejection of non-standard shapes and its margins, lane changes during calibration, the cost of an R error |
| `Tracker_test` | The Tracker: the line from scratch and on a stored model, its error across noise, lane changes, leaving and rejoining, drift, standing and jogging, standing at the line after Start, pauses |
| `TrackerSweep_test` | Randomised Tracker runs (section 12.4) |
| `ReturnVisit_test` | Lining up, running direction, blending, replacing, wrong picks, a run that never locks, the primed position |
| `NeighbourSweep_test` | A turned neighbour picked by mistake (section 12.4), and the update's cost (`TRACKRUN_BENCH=1`) |
| `Hdop_test` | The golden file, the generator's HDOP, poor-HDOP spells |
| `Session_test`, `SessionSweep_test`, `LaneSetting_test` | Road and track in one run (section 10.8); the off-lanes rules; the lane setting |
| `TrackStore_test`, `TrackSource_test`, `TraceReplay_test`, `WatchTrace_test`, `RunModules_test`, `PortableRandom_test` | The store and its file; `Run::TrackSource`; the trace format; the run modules; the portable random numbers and maths |
| `ServiceFiles_test` (`trackrun-service-tests`) | The service's settings, summary, tracks file and trace |

### 12.1 The synthetic generator (`TraceGen`)

`TraceGen` moves a runner along the measurement line of a lane on a standard track, or along any closed path for the non-standard shapes. You choose the track's centre, orientation and bend radius, the lane, the start point, the speed (steady or varying, slower on bends) and the clock start (which can wrap during the run). The runner can also stand, jog back and forth, take a detour, change lane (declared or not), set the lane with no move, pause, drop out, leave the track and rejoin further on, and run road routes (`beginAt`, `road`, `joinTrack`, `leaveToRoad`). Road-like shapes: a roundabout, a figure of eight, a car park perimeter, an out-and-back and a park loop.

- **Positions** carry white noise per axis plus a random-walk drift, and an optional steady drift ramp. They are rounded to `float`, as the sensor gives them.
- **HDOP.** By default (`HdopModel::Realistic`) log HDOP wanders as a first-order autoregressive process (standard deviation 0.2, time constant 2 minutes) round 0.96, clamped to 0.7 to 1.5; its root mean square is about 1.0. Spells of poor HDOP for 20 to 60 s can be random (`hdopSpellsPerHour`, HDOP 2 to 5, off by default) or scripted (`poorHdop`, in a range the script gives); a spell's HDOP wanders within its range. Both the normal wander and a spell's HDOP are given to 0.1. A reading's white noise is the noise figure times its HDOP, so each test's overall noise band is kept. Bad readings (`badFixProb`) report HDOP 6 to 10, given to 0.1. Other models: no HDOP at all, a fixed figure (`Steady`, reported as set) for tests whose thresholds were set without HDOP, and a figure in metres for version 1 traces.
- **GPS distance** sums steps between the generator's own positions, with their own white jitter (`distJitterM`) and a scale factor (`distScale`), so over-read can be set apart from position noise. With the jitter `noisy()` gives (1.5 m), it reads about 12% over at running pace; summing the 3 to 5 m white noise of the positions instead would over-read by 40 to 100%.
- **Truth.** Track distance as forward progress along the line actually run, and on Session routes, per reading, track or road, the true road distance, the GPS distance on the road and the station.

`Replay` runs a trace through a `Tracker` (with its own `Odometer`, as the Session gives it) or a `Session`, with the trace's commands (pause, resume, the lane set; `TraceGen::Generator::setLane()` sets a lane, or "No lane", with no move) and a hook after each reading, and checks after every reading that the total never decreased. `Replay::lineErrors()` gives the Tracker's distance less what it should be: the odometer until the line started, then the true distance run since. `TraceCsv` reads and writes the trace format (docs/GPS_TRACE_FORMAT.md), so a recorded trace replays the same way.

### 12.2 Portable random numbers and maths

The tests give the same traces on every compiler and maths library:

- **`PortableRandom.hpp`.** The standard distributions are left to each library by the C++ standard, and MSVC and GCC give different uniforms and normals from the same `std::mt19937`. The portable versions take uniforms from 53 raw bits, integers by a 64-bit multiply-shift and normals by Marsaglia's polar method, with the same call shape as the standard classes. Each draw is its own statement, since the order of several draws in one argument list is the compiler's.
- **`PortableMath.hpp`.** `ln`, `exp`, `sin`, `cos`, `atan2` and `hypot` built only on `+ - * /`, `sqrt` and exact operations (Cody-Waite reduction with fdlibm's split constants, then short series). The generator and the sweeps' own geometry use them, and TraceGen has its own copy of the local-frame projection with the portable cosine.
- **Build flags.** `-ffp-contract=off` for GCC and Clang (a fused multiply-add rounds differently), and a static runtime for MinGW.
- `PortableRandom.PinnedValues`, `PortableMath.PinnedValues` and `PortableRandom.PinnedTrace` (a hash of a ten-lap trace with every kind of noise) pin the exact bits.

The track logic's own `float` maths (`atan2f`, `cosf` and the like) still differs in the last digit between C libraries, and the watch's library differs again. That is why the golden file compares within tolerances (section 12.5).

### 12.3 Seed sets

`TRACKRUN_SEED_SET=1`, `2` or `3` moves every randomised test onto another set of draws; 0, the default, is the suite's own. Some tests have limits set on draws that pass on set 0, and fail on another set:

| Seed set | Fails | Why |
|---|---|---|
| 2 | `Tracker.PauseMidRunCountsAsInRun` | The first reading after a resume moved the distance by 19.5 m, against a 12 m limit (section 13) |
| 2 | `TrackerSweep.StoredTracksWithDailyOffsets`, `ReturnVisit.DailyOffsetsAndStartsRoundTheLap` | A stored track lined up with part of its offset left: the runner judged off its lanes for a spell (section 13) |
| 3 | `NeighbourSweep.SessionEndsOnTheRightTrack` | One run of 20 keeps the neighbour as a use (section 13) |

Seed set 1 passes.

### 12.4 The sweeps

| Sweep | Size (default; at scale) | What it randomises |
|---|---|---|
| `TrackerSweep.TwoHundredRandomisedRuns` | 200; `TRACKRUN_SWEEP_RUNS`, `TRACKRUN_SWEEP_SEED` | Half from scratch, half with the true track stored and a random start: lane 1 to 8, 3 to 7 m/s, noise 2 to 5 m with drift, GPS distance scale 0.95 to 1.10, heading, R 35 to 38 m, location, clock start, 8 to 12 laps |
| `TrackerSweep.StoredTracksWithDailyOffsets` | 200; the same | All on a stored track, with a day's offset up to 20 m |
| `SessionSweep.MixedRuns`, `LargeDailyOffsets` | 200; `TRACKRUN_SESSION_RUNS`, `TRACKRUN_SESSION_SEED` | Section 10.8 |
| `NeighbourSweep.TurnedNeighbourAt40And60m` | 300 a distance; `TRACKRUN_NEIGHBOUR_RUNS` | Section 7.2 |
| `NeighbourSweep.SessionEndsOnTheRightTrack` | 20 | A warm-up track W 40 m from the main track M, turned 30 degrees, picked at Start: with W only stored the run is a new track, with both it ends on M |

In the 200-run sweeps, seed sets 0 to 3: no Tracker sweep run failed, no standard track was rejected, and with no day's offset no runner was judged off the track. On a stored track with offsets up to 20 m, no right track was dropped and no direction was reversed; on seed set 2, 1 run of 200 was judged off the track (section 13).

**At 5,000 runs**, seed sets 0 / 1 / 2 / 3:

| | |
|---|---|
| Tracker: runs failed (the line late or never, a stored track dropped, a decrease) | 1 / 2 / 6 / 1 |
| Tracker: standard tracks rejected | 0 / 0 / 0 / 0 |
| Tracker: runs judged off the track at some point | 3 / 2 / 5 / 1 |
| Tracker: error after the line, 95th percentile | 9.0 / 9.1 / 9.1 / 9.0 m |
| Stored tracks with offsets to 20 m: right tracks dropped as wrong picks | 1 / 1 / 0 / 1 |
| Stored tracks with offsets to 20 m: runs judged off the track at some point | 8 / 15 / 12 / 12 |
| Stored tracks with offsets to 20 m: offset error when lined up, 95th percentile | 3.3 / 3.3 / 3.4 / 3.3 m |
| Stored tracks with offsets to 20 m: error after the line, 95th percentile | 9.7 / 9.8 / 9.9 / 9.6 m |
| Mixed runs, offsets to 5 m: runs failed | 12 / 10 / 9 / 13 |
| Mixed runs, offsets to 20 m: runs failed | 13 / 10 / 13 / 8 |
| Neighbours: dropped after measuring on their line, of 5,000 at 40 m / at 60 m | 1,231 / 1,256 / 1,270 / 1,298; 340 / 301 / 334 / 315 |

Most failed mixed runs started the line late (after more than the sweep allows into the visit); a few had a false entry or exit. No sweep at any size had a decrease of the total. Every neighbour was dropped.

**Limits set on 200 runs.** The sweeps' limits are set on their default size, and at 5,000 runs their tails go beyond some of them on every seed set:

- `TrackerSweep.TwoHundredRandomisedRuns`: the worst final error, limit 20 m (20.9 to 24.4 m); the worst error on the line, limit 40 m, on seed sets 0 and 2 (43.6 m and 49.8 m); and the counts of failed runs and of runs judged off the track, limit 0 (above).
- `TrackerSweep.StoredTracksWithDailyOffsets`: the worst error on the line, limit 50 m (56 to 193 m); the worst final error, limit 22 m (22.6 to 40.3 m); and the counts of failed runs, right tracks dropped and runs judged off the track, limit 0 (above).
- `SessionSweep.MixedRuns` and `LargeDailyOffsets`: the count of failed runs, limit 0 (above).

`NeighbourSweep.TurnedNeighbourAt40And60m` stays within its limits at 5,000 runs.

### 12.5 The Targets suite and the golden file

**Targets** are goals the track logic does not meet yet, with their thresholds kept. They run and print their figures, outside the default run: `TRACKRUN_TARGETS=1 ctest --test-dir Tests/Host/build -C Release -L targets -V`, or `trackrun-host-tests --gtest_filter=Targets.*`. Figures from seed set 0:

| Target | Where it stands |
|---|---|
| `CalibrationRadiusWithin0_5mAtLock` (and `WithoutDrift`) | 76 of 200 runs 0.5 m or more out with drift (95th percentile 1.10 m), 66 of 200 without (0.99 m) |
| `CalibrationHeadingWithin1DegreeAtLock` (and `WithoutDrift`) | 95th percentile 1.55 degrees with drift, 1.47 without |
| `ErrorAfterTheLineStoredModelWithin5mAt3mNoise` | 95th percentile 6.8 m |
| `ErrorAfterTheLineFromScratchWithin5mAt3mNoise` | 95th percentile 8.0 m |

**The golden file.** `Hdop.NoHdopAtAllMatchesGolden` runs three scenarios with no HDOP (a Tracker from scratch with a pause and a lane change; a Tracker on a stored track with a day's offset and a move of four lanes the runner sets; a Session from the road onto a track, a lane set there, five laps and away) and compares every event and segment change, where the line started, and the distances at every third reading with `Tests/Host/data/hdop_unknown_golden.txt` (771 lines). Indices, event types, modes, segments and stages must match exactly, metres within 1 mm and times within 1 ms: the C libraries' `float` maths differs in the last digit between Windows' UCRT and glibc. It runs on seed set 0 only.

### 12.6 The rule for changes

A change to the distance, calibration or segment logic needs the default run on seed sets 0 to 3 **and** the 5,000-run sweeps on all four, each compared with a "before" binary built from the previous commit on the same test tree. A default run alone can pass a change that breaks other draws; comparing run by run on the same traces shows exactly what moved.

## 13. Known limits

From the synthetic tests. Noise figures are white noise per axis at HDOP 1.

**GPS distance**

- **The distance before the line is GPS distance**, with whatever error GPS distance has: the generator models it reading about 12% over at running pace. On a track not stored that is the first lap or more (the line starts 492 to 524 m into the visit at the median in the mixed sweeps, and up to about 1.4 km in the 5,000-run sweeps); on a stored track, the 100 to 350 m of lining up. Nothing measured there is corrected later. In `ReturnVisit.WrongPickOfANearbyTrack`, where the line on the visit's own fit started after 470 to 910 m, the final total was 40 to 96 m over the distance run.
- **A track that is not standard** is measured by GPS distance throughout.
- **A pause inside a dropout.** With the kernel's distance staying put through a dropout, the way run between a resume and a second pause in the same dropout comes as one step at the next fix, shared by active time over a span that includes the second pause: in `Tracker.ASecondPauseBeforeTheLineRestartsCreditsTheRunBetweenOnce` run that way (30 s pauses, 54 m and 36 m run in the dropout), about 50 m of the 90 m was not credited at the median. With the distance counting on through the dropout it is credited. The way run between a dropout's start and a pause inside it is not credited: the pause credits the odometer only to the last reading, and the kernel's distance adds the way at the next fix, while paused or in a step the resume shares out. Run, which leaves out what the distance adds while paused, does not count it either. In a synthetic run on the simulator and on a watch (a pause 15 s into a dropout, the fix back in the pause), about 70 m was not credited.

**On the line**

- **A resume anchors on a single reading.** The first reading on the track after a resume sets where the line runs on from, so its GPS noise moves the distance by as much as it is off along the line: by -6.6 to +2.5 m in `Tracker.PauseMidRunCountsAsInRun` on seed set 0 (3 m noise), and by 19.5 m in one run on seed set 2.
- **R within 0.5 m at lock** is not reached in 76 of 200 runs with drift (section 12.5). The calibration rests on one fit, normally after one lap of coverage, and R rests on where the straights end. An R error of 0.5 m adds about 0.3 m to the error on the line, 1.0 m about 1.2 m (section 6.5).
- **The centre is only as good as the GPS over the lap the calibration rests on**: with drift, up to 3.5 m from the true track in `Calibrator.AccuracyAcrossNoiseHeadingsAndRadii` (seed set 0). Drift tracking then follows the trace.
- **Error after the line within 5 m (95th percentile) at 3 m noise** is not reached: 6.8 m on a stored model, 8.0 m from scratch, accumulated over 8 laps.
- **A lane change set on a bend** is counted on the new line from the moment it is set, before the runner has moved across.
- **A short cut across the infield** (under 30 s off the track) is credited as far as the runner's speed would have taken them on the track, so as not to lose distance to a false alarm.
- **A dropout of over about 270 m on the line** with the kernel's distance staying put through it is placed a lap out: the chord the odometer adds at the next fix is short across the track whichever lap the runner is on, so the reading is unwrapped next to the wrong lap, and the lap is lost (331 m short in a 280 m dropout on a new track, 406 m in a 300 m one on a stored track). `Tracker.ALongGpsDropoutRunningOnIsNotTurningRound` runs 215 to 265 m. With the distance counting on through the dropout it is placed right.
- **A long spell of HDOP over 4** holds the distance on the line, as a dropout does: up to about 300 m behind at the end of a 60 s spell; the way is credited at the first good reading after it, placed by the odometer over the spell.
- **A rest through a long spell of HDOP over 4 counts as Run counts it.** The kernel's distance still has a fix through such a spell, and sums its positions' noise while the runner stands. The line credits no more than that, but past half a lap of it the first good reading after the spell is placed a lap on, and about a lap is credited, as Run credits it. In synthetic traces with the distance's jitter at 1.5 m a reading (the tests' default), a 90 s rest at HDOP 4.5 to 6 added no lap and a 150 s rest a lap in every run, the kernel's distance having over-read by about 400 m; at 0.4 m of jitter, a 300 s rest added none and a 600 s rest a lap in every run.
- **A turn just before or inside a long gap can be missed.** The gap's turn test (section 6.3) needs the reading after the gap to fit the way back clearly better than the way on. A runner who turns round a few seconds before a 60 s gap, or inside a long spell of HDOP over 4, can be placed on the way on instead, and the way back is not credited: in synthetic traces, over a poor spell Track Run was 70 to 200 m short where Run (counting the poor readings' positions) was 45 to 90 m over, and over a 60 s dropout Track Run was 185 to 200 m short where Run (the chord) was 130 to 155 m short.

**Stored tracks**

- **A stored track lined up with a few metres of offset left** can leave the runner judged off its lanes for a spell, mostly in lanes 1, 7 and 8 at over 4 m noise: the distance holds while off, and the rejoin allowance (section 6.3) then credits the way only as far as the speed before would have gone. In the 5,000-run sweeps with offsets up to 20 m, 8 to 15 runs a seed set were judged off the track at some point. The error on the line reached up to 193 m while a runner was judged off, and the worst final error was 40 m. On seed set 2, one 200-run sweep run lined up with 1.0 m and 0.6 m of a 6.9 m and -1.1 m offset and fell 117 m behind before it caught up, and one `ReturnVisit` run (20 m offset) was 185 m from the truth.
- **A day's offset in the undecided band** (3.5 to 5.5 standard errors) is applied in part while lining up; drift tracking finishes it at 1.5 m a lap.
- **A right track dropped as a wrong pick**: 0 or 1 in 5,000 runs a seed set, at the noisy end. Its distance from then on is GPS distance until the line starts on the visit's own fit.
- **A wrongly picked stored track measured on its line until it is dropped** has that stretch made up to GPS distance (section 7.2): 77 to 87 runs in 300 for a neighbour 40 m away, 337 to 351 m measured on the wrong line on average.
- **Store outcomes at the edges.** In `NeighbourSweep.SessionEndsOnTheRightTrack` (20 runs a seed set), one run on seed set 3, with only the neighbour stored, keeps the neighbour: it is touched as used (Unchanged), no new track is saved, and the total is 260 m over the distance run.

**Road and track**

- **A join is known late:** about 7 s at the median after the runner comes onto a stored track, 33 s at the 95th percentile, longer with a large day's offset (23 s at the median at 15 to 20 m). Segment changes are timed at the entry all the same; with offsets up to 20 m the join is placed 25 to 32 s from the true entry at the 95th percentile.
- **A join noticed after a pause is placed at the resume.** The search for where the runner came onto the track stops at a pause, and at ring points more than `kJoinGapMs` (20 s) apart (a GPS outage), so a runner who paused on the way onto the track joins it from the first point after the pause.
- **A stored lane far from the runner's.** A track joined by itself takes the lane last run there. A runner on another lane stays on the track, and is measured on the lane taken until they set theirs: in lane 8 on a track stored with lane 1, 268 to 275 m short over 2.3 km (`Session.LaneOnArrival`). Their leaving is placed at the first reading off, since no reading is close to the line of the lane taken.
- **A lane set on the road** joins at the press: the line starts at the first reading on the track once the model is ready.
- **The replay's cost falls in one reading**: a join the Session notices replays the readings since the runner came onto the track, with the calibrator's fits. `NeighbourSweep.UpdateTiming` (`TRACKRUN_BENCH=1`, Release) times it on the PC.

**The noisy end**

- **Noise beyond about 5 m an axis**, or day offsets of 10 to 20 m that drift tracking cannot follow, give a failed run in a few in 5,000 (section 12.4).
- **The sweeps' limits are set on 200 runs.** At 5,000 runs the tails of `TrackerSweep.TwoHundredRandomisedRuns`, `TrackerSweep.StoredTracksWithDailyOffsets` and the two `SessionSweep` tests go beyond some of them on every seed set: the worst errors on the line and at the end, and the counts of failed runs and runs judged off the track that must be zero (section 12.4).
- **`uereM` and the link between HDOP and noise** are assumptions of the app and of the generator (noise is the noise figure times HDOP); recorded traces in format version 2 carry the HDOP to check them.
- **Version 1 traces** are converted assuming their figure was metres.

## 14. Memory and stack

ARM `sizeof` (GCC for Cortex-M33, `-Os`, hard float):

| Class | Bytes |
|---|---|
| `Session` (everything) | 10,200 |
| of which `Tracker` | 4,368 |
| of which the ring (376 points of 12 bytes) | 4,512 |
| of which the rest (odometer, pauses, frame, lane table, the acts, visited tracks, join state, the latest good reading, primed fixes) | 1,320 |
| `Tracker`: `Calibrator` (3,072 of it the 512 points) | 3,464 |
| `Config` (held by `Tracker` and `Calibrator`) | 204 |
| `Odometer`, `PauseLog` | 48, 80 |
| `TrackModel` | 48 |
| `TrackStore` | 568 |
| `TrackRecord`, `StoreOutcome` | 56, 64 |
| `Session::Events` (returned by value), `Session::Event` | 516, 32 |
| `Tracker::Events`, `Tracker::Event` | 132, 16 |

Everything is static or a member; nothing large is on the stack. To measure again, compile a file that names `sizeof` of each class in a template argument (for example `template <unsigned long...> struct Show; Show<sizeof(Oval::Session)> s;`) with `arm-none-eabi-g++ -std=c++17 -mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16 -Os -fsyntax-only` and the `Software/Libs/Header` include path: the error message gives the sizes.

**Stack** (`-fstack-usage`, the same flags). The deepest chain is a reading that joins a known track, whose replay runs a calibrator fit: `Session::update` 96, `roadStep` 88, `nearStep` 464, `joinKnown` 96, `replay` 288, `Tracker::update` 56, `Calibrator::add` 56, `runFit` 152, `fit` 536, `residualScale` 360, `evaluate` 56: about 2.2 KB, plus the 516-byte `Session::Events` in the caller's frame. `entryAt` (528 bytes) runs before the replay, not under it. A restart on another stored track (`restartOther`, 360) runs under `trackStep` (184), with the same Tracker and calibrator chain below it. An ordinary reading on a track runs through `trackStep` and `lineReading` (96). The service runs on the SDK's default service stack, 10 KB (`UNA_APP_SERVICE_STACK_SIZE` in `cmake/una-app.cmake`), with the rest of the service's own calls above this chain.
