// Runs a trace through Oval::Tracker or Oval::Session the way the service
// will, with pause, resume and lane changes applied in between, and records
// the distance after every reading.
//
// Host only.
#pragma once

#include "TraceGen.hpp"

#include "Oval/Config.hpp"
#include "Oval/LaneTable.hpp"
#include "Oval/TrackModel.hpp"
#include "Oval/Tracker.hpp"
#include "Oval/Session.hpp"
#include "Oval/TrackStore.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace Replay {

// ---------------------------------------------------------------------------
// Oval::Tracker
// ---------------------------------------------------------------------------

struct TrackerResult {
    std::vector<Oval::Tracker::Event> events;      // every event, in order
    std::vector<size_t>               eventSample; // the reading that raised each

    std::vector<float>   total;    // distanceM() after each reading (0 before Start)
    std::vector<float>   odo;      // the odometer given with each reading (0 before Start)
    std::vector<uint8_t> mode;     // mode() after each reading
    std::vector<uint8_t> onLine;   // onLine() after each reading
    std::vector<float>   lateral;  // lateralOffsetM() after each reading (NaN if none)
    size_t decreases     = 0;
    float  worstDecrease = 0.0f;
    float  finalTotal    = 0.0f;

    Oval::Tracker::Mode     finalMode  = Oval::Tracker::Mode::Calibrating;
    Oval::Tracker::CalStage finalStage = Oval::Tracker::CalStage::None;
    size_t lockedAt      = SIZE_MAX;  // reading of each calibration event
    size_t rejectedAt    = SIZE_MAX;
    size_t lineAt        = SIZE_MAX;  // the first reading measured on the line
    Oval::TrackModel lockedModel;
    Oval::LocalFrame frame;

    // Stored tracks
    Oval::Tracker::Alignment  alignment;      // at the end of the run
    Oval::Tracker::VisitCheck visit;
    Oval::StoreOutcome        outcome;        // storeOutcome() at the end
    size_t                    alignedAt = SIZE_MAX; // the reading at which lining up ended
};

// Runs a trace through a Tracker as the service will, with an odometer kept
// as the Session keeps it. hook, if given, is called after each reading's
// update() with the reading's index.
TrackerResult runTracker(const TraceGen::Trace& tr,
                         const Oval::LaneTable& table = Oval::LaneTable::outdoor(),
                         const Oval::Config& cfg = Oval::Config(),
                         const Oval::TrackModel* supplied = nullptr,
                         const std::function<void(size_t, Oval::Tracker&)>& hook = nullptr);

// What the Tracker's distance should be at reading i: the odometer until the
// line started (reading r.lineAt), then the true distance run on the track
// since. With no line, the odometer.
double expectedTotal(const TraceGen::Trace& tr, const TrackerResult& r, size_t i);

// The Tracker's distance less expectedTotal(), at each reading from the
// first after the line started to the last (empty with no line).
std::vector<double> lineErrors(const TraceGen::Trace& tr, const TrackerResult& r);

// The true track as a stored model, for "starting anywhere" tests.
Oval::TrackModel truthModel(const TraceGen::Track& track);

// A stored model moved east and north by these metres. Storing the true
// track moved by minus the day's GPS offset is the same as today's GPS
// (primed fixes included) being offset from where it was stored.
Oval::TrackModel shiftedModel(const Oval::TrackModel& m, double eastM, double northM);

// ---------------------------------------------------------------------------
// Oval::Session
// ---------------------------------------------------------------------------

struct SessionResult {
    std::vector<Oval::Session::Event> events;      // every event, in order
    std::vector<size_t>               eventSample; // the reading that raised each
    std::vector<Oval::Session::Event> joins;       // TrackJoined
    std::vector<size_t>               joinSample;
    std::vector<Oval::Session::Event> changes;     // SegmentChanged
    std::vector<size_t>               changeSample;

    std::vector<float>   total;   // totalDistanceM() after each reading (0 before Start)
    std::vector<float>   road;
    std::vector<float>   track;
    std::vector<uint8_t> segment;
    std::vector<uint8_t> onLine;  // the Tracker measures on the line
    std::vector<uint8_t> hold;    // holdElevation()
    std::vector<uint8_t> trackNumbers; // trackNumber() from Start, each change once
    size_t decreases     = 0;
    float  worstDecrease = 0.0f;
    float  finalTotal    = 0.0f;
    float  finalRoad     = 0.0f;
    float  finalTrack    = 0.0f;
    float  largestHold   = 0.0f;
    uint16_t autoJoins   = 0;           // joins the Session noticed by itself

    Oval::Tracker::CalStage finalStage = Oval::Tracker::CalStage::None;
    Oval::StoreOutcome      outcome;        // storeOutcome(number) after finish()
    uint8_t                 outcomeNumber = 0;
    uint8_t                 visited       = 0;
};

// Runs a trace through a Session as the service will: the trace's SetLane
// commands are the runner's lane (0: "No lane"). hook, if given, is called
// after each reading's update().
SessionResult runSession(const TraceGen::Trace& tr,
                         const Oval::LaneTable& table = Oval::LaneTable::outdoor(),
                         const Oval::Config& cfg = Oval::Config(),
                         const Oval::TrackStore* store = nullptr,
                         const std::function<void(size_t, Oval::Session&)>& hook = nullptr);

} // namespace Replay
