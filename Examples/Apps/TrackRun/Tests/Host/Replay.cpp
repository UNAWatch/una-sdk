// Runs a trace through Oval::Tracker or Oval::Session. See Replay.hpp.

#include "Replay.hpp"

#include "Oval/Odometer.hpp"
#include "Oval/PauseLog.hpp"

#include <cmath>
#include <limits>

namespace Replay {

// ---------------------------------------------------------------------------
// Oval::Tracker
// ---------------------------------------------------------------------------

TrackerResult runTracker(const TraceGen::Trace& tr, const Oval::LaneTable& table, const Oval::Config& cfg,
                         const Oval::TrackModel* supplied,
                         const std::function<void(size_t, Oval::Tracker&)>& hook)
{
    using Oval::Tracker;
    TrackerResult r;
    Tracker t(cfg);
    // The odometer, as the Session keeps it.
    Oval::Odometer   odo;
    Oval::PauseLog   pauses;
    Oval::LocalFrame frame;
    bool             paused = false;
    size_t nextCmd = 0;
    float  last    = 0.0f;

    auto record = [&](const Tracker::Events& ev, size_t i) {
        for (uint8_t k = 0; k < ev.count; ++k) {
            const Tracker::Event& e = ev.items[k];
            r.events.push_back(e);
            r.eventSample.push_back(i);
            switch (e.type) {
            case Tracker::EventType::CalibrationLocked:
                r.lockedAt = i;
                t.lockedModel(r.lockedModel);
                break;
            case Tracker::EventType::CalibrationRejected:
                r.rejectedAt = i;
                break;
            case Tracker::EventType::ModeChanged:
                break;
            }
        }
    };

    auto commands = [&](size_t before) {
        for (; nextCmd < tr.commands.size() && tr.commands[nextCmd].beforeSample <= before; ++nextCmd) {
            const TraceGen::Command& c = tr.commands[nextCmd];
            switch (c.kind) {
            case TraceGen::CmdKind::Pause:
                if (!paused) {
                    paused = true;
                    pauses.pause(c.tMs);
                }
                t.pause(c.tMs);
                break;
            case TraceGen::CmdKind::Resume:
                if (paused) {
                    paused = false;
                    pauses.resume(c.tMs);
                }
                t.resume(c.tMs);
                break;
            case TraceGen::CmdKind::SetLane:  t.setLane(c.lane); break;
            }
        }
    };

    for (size_t i = 0; i < tr.samples.size(); ++i) {
        if (i < tr.startIndex) {
            r.total.push_back(0.0f);
            r.odo.push_back(0.0f);
            r.mode.push_back(static_cast<uint8_t>(t.mode()));
            r.onLine.push_back(0);
            r.lateral.push_back(std::numeric_limits<float>::quiet_NaN());
            continue;
        }
        if (i == tr.startIndex) {
            t.start(tr.startMs, tr.startLane, table, supplied);
        }
        commands(i);
        const Oval::Sample& s = tr.samples[i];
        const bool good = s.fix && std::isfinite(s.lat) && std::isfinite(s.lon) && !(s.hdop > cfg.maxHdop);
        if (good && !frame.hasOrigin()) {
            frame.setOrigin(s.lat, s.lon);
        }
        odo.add(s, good, good ? frame.toLocal(s.lat, s.lon) : Oval::Vec2(), pauses, paused, cfg.maxSpeedMps);
        const float odoM = static_cast<float>(odo.metres());
        record(t.update(s, odoM), i);

        const float total = t.distanceM();
        if (total < last) {
            ++r.decreases;
            if (last - total > r.worstDecrease) {
                r.worstDecrease = last - total;
            }
        }
        last = total;
        r.total.push_back(total);
        r.odo.push_back(odoM);
        r.mode.push_back(static_cast<uint8_t>(t.mode()));
        r.onLine.push_back(t.onLine() ? 1 : 0);
        r.lateral.push_back(t.hasLateralOffset() ? t.lateralOffsetM() : std::numeric_limits<float>::quiet_NaN());
        if (r.lineAt == SIZE_MAX && t.onLine()) {
            r.lineAt = i;
        }
        if (r.alignedAt == SIZE_MAX && (t.alignment().done || t.alignment().abandoned)) {
            r.alignedAt = i;
        }
        if (hook) {
            hook(i, t);
        }
    }
    if (tr.samples.size() > tr.startIndex) {
        commands(tr.samples.size()); // after the last reading
    }
    r.finalTotal = t.distanceM();
    r.finalMode  = t.mode();
    r.finalStage = t.calibrationStage();
    r.frame      = t.frame();
    r.alignment  = t.alignment();
    r.visit      = t.visitCheck();
    r.outcome    = t.storeOutcome();
    return r;
}

double expectedTotal(const TraceGen::Trace& tr, const TrackerResult& r, size_t i)
{
    if (r.lineAt == SIZE_MAX || i < r.lineAt) {
        return r.odo[i];
    }
    return r.total[r.lineAt] + (tr.truePhysM[i] - tr.truePhysM[r.lineAt]);
}

std::vector<double> lineErrors(const TraceGen::Trace& tr, const TrackerResult& r)
{
    std::vector<double> out;
    if (r.lineAt == SIZE_MAX) {
        return out;
    }
    for (size_t i = r.lineAt + 1; i < tr.samples.size(); ++i) {
        out.push_back(static_cast<double>(r.total[i]) - expectedTotal(tr, r, i));
    }
    return out;
}

Oval::TrackModel shiftedModel(const Oval::TrackModel& m, double eastM, double northM)
{
    Oval::LocalFrame f;
    f.setOrigin(m.centreLat(), m.centreLon());
    double lat = 0.0, lon = 0.0;
    f.toLatLon(Oval::Vec2{static_cast<float>(eastM), static_cast<float>(northM)}, lat, lon);
    return Oval::TrackModel::fromGeo(lat, lon, m.headingDeg(), m.kerbRadiusM(), m.clockwise(), m.altitudeM());
}

Oval::TrackModel truthModel(const TraceGen::Track& track)
{
    return Oval::TrackModel::fromGeo(track.centreLat, track.centreLon, track.headingDeg, track.kerbRadiusM,
                                     false, 50.0f);
}

// ---------------------------------------------------------------------------
// Oval::Session
// ---------------------------------------------------------------------------

SessionResult runSession(const TraceGen::Trace& tr, const Oval::LaneTable& table, const Oval::Config& cfg,
                         const Oval::TrackStore* store,
                         const std::function<void(size_t, Oval::Session&)>& hook)
{
    using Oval::Session;
    SessionResult r;
    Session s(cfg);
    size_t nextCmd = 0;
    float  last    = 0.0f;

    auto record = [&](const Session::Events& ev, size_t i) {
        for (uint8_t k = 0; k < ev.count; ++k) {
            const Session::Event& e = ev.items[k];
            r.events.push_back(e);
            r.eventSample.push_back(i);
            switch (e.type) {
            case Session::EventType::TrackJoined:
                r.joins.push_back(e);
                r.joinSample.push_back(i);
                break;
            case Session::EventType::SegmentChanged:
                r.changes.push_back(e);
                r.changeSample.push_back(i);
                break;
            case Session::EventType::TrackEvent:
                break;
            }
        }
    };

    auto commands = [&](size_t before, size_t i) {
        for (; nextCmd < tr.commands.size() && tr.commands[nextCmd].beforeSample <= before; ++nextCmd) {
            const TraceGen::Command& c = tr.commands[nextCmd];
            switch (c.kind) {
            case TraceGen::CmdKind::Pause:    s.pause(c.tMs); break;
            case TraceGen::CmdKind::Resume:   s.resume(c.tMs); break;
            case TraceGen::CmdKind::SetLane:  record(s.setLane(c.lane, c.tMs), i); break;
            }
        }
    };

    for (size_t i = 0; i < tr.samples.size(); ++i) {
        if (i < tr.startIndex) {
            s.prime(tr.samples[i]);
            r.total.push_back(0.0f);
            r.road.push_back(0.0f);
            r.track.push_back(0.0f);
            r.segment.push_back(0);
            r.onLine.push_back(0);
            r.hold.push_back(0);
            continue;
        }
        if (i == tr.startIndex) {
            s.start(tr.startMs, tr.startLane, table, store);
        }
        commands(i, i);
        record(s.update(tr.samples[i]), i);

        const float total = s.totalDistanceM();
        if (total < last) {
            ++r.decreases;
            if (last - total > r.worstDecrease) {
                r.worstDecrease = last - total;
            }
        }
        last = total;
        r.total.push_back(total);
        r.road.push_back(s.roadDistanceM());
        r.track.push_back(s.trackDistanceM());
        r.segment.push_back(static_cast<uint8_t>(s.segment()));
        r.onLine.push_back(s.segment() == Session::Segment::Track && s.tracker().isRunning()
                                   && s.tracker().onLine()
                               ? 1
                               : 0);
        r.hold.push_back(s.holdElevation() ? 1 : 0);
        if (r.trackNumbers.empty() || r.trackNumbers.back() != s.trackNumber()) {
            r.trackNumbers.push_back(s.trackNumber());
        }
        if (hook) {
            hook(i, s);
        }
    }
    const size_t lastSample = tr.samples.empty() ? 0 : tr.samples.size() - 1;
    if (tr.samples.size() > tr.startIndex) {
        commands(tr.samples.size(), lastSample); // after the last reading
    }
    record(s.finish(), lastSample);
    r.finalTotal   = s.totalDistanceM();
    r.finalRoad    = s.roadDistanceM();
    r.finalTrack   = s.trackDistanceM();
    r.largestHold  = s.largestHoldM();
    r.autoJoins    = s.autoJoins();
    r.finalStage   = s.tracker().calibrationStage();
    r.outcome      = s.storeOutcome(r.outcomeNumber);
    r.visited      = s.visitedCount();
    return r;
}

} // namespace Replay
