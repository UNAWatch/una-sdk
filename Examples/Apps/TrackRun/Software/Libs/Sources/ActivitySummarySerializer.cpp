/**
 ******************************************************************************
 * @file    ActivitySummarySerializer.cpp
 * @date    08-04-2025
 * @author  Denys Saienko <denys.saienko@droid-technologies.com>
 * @brief   Serializes/Deserializes summary data to a file.
 ******************************************************************************
 *
 ******************************************************************************
 */

#include "ActivitySummarySerializer.hpp"

#include <algorithm>
#include <cassert>
#include <cinttypes>
#include <cstdlib>

#include "SDK/JSON/JsonStreamWriter.hpp"
#include "SDK/JSON/JsonStreamReader.hpp"

#define LOG_MODULE_PRX      "ActivitySummarySerializer"
#define LOG_MODULE_LEVEL    LOG_LEVEL_DEBUG
#include "SDK/UnaLogger/Logger.h"

namespace
{
// The most laps a summary holds: save() writes no more, and load() rejects a
// file that claims more as corrupt.
constexpr uint32_t kMaxLaps = 500;
} // namespace

ActivitySummarySerializer::ActivitySummarySerializer(const SDK::Kernel& kernel,
    const char* pathToFile) :
    mKernel(kernel), mPath(pathToFile)
{
    assert(pathToFile != nullptr);
}

bool ActivitySummarySerializer::save(const ActivitySummary& summary)
{
    const char* slash = strrchr(mPath, '/');
    if (slash) {
        char buff[SDK::Interface::IFileSystem::skMaxPathLen]{ };
        snprintf(buff, sizeof(buff), "%.*s", static_cast<int>(slash - mPath), mPath);
        // Create dir
        if (!mKernel.fs.mkdir(buff)) {
            return false;
        }
    }

    std::unique_ptr<SDK::Interface::IFile> file = mKernel.fs.file(mPath);

    if (!file) {
        return false;
    }

    if (!file->open(true, true)) {
        file.reset();
        return false;
    }

    SDK::JsonStreamWriter writer(file.get());

    writer.startMap();

    writer.add("utc", static_cast<uint32_t>(summary.utc));
    writer.add("time", static_cast<uint32_t>(summary.time));
    writer.add("distance", summary.distance);
    writer.add("speed_avg", summary.speedAvg);
    writer.add("elevation", summary.elevation);
    writer.add("pace_avg", summary.paceAvg);
    writer.add("hr_max", summary.hrMax);
    writer.add("hr_avg", summary.hrAvg);

    const uint8_t* points = reinterpret_cast<const uint8_t*>(summary.map.points.data());
    writer.addHexString("map", points, summary.map.points.size() * 2);

    // No more laps than load() accepts; the activity file keeps them all.
    const size_t lapCount = std::min(summary.laps.size(), static_cast<size_t>(kMaxLaps));
    writer.add("lap_count", static_cast<uint32_t>(lapCount));
    writer.startArray("laps");
    for (size_t i = 0; i < lapCount; ++i) {
        const LapSummary& lap = summary.laps[i];
        writer.startMap();
        writer.add("dur",  static_cast<uint32_t>(lap.duration));
        writer.add("dist", lap.distance);
        writer.add("pace", lap.paceAvg);
        writer.endMap();
    }
    writer.endArray();

    // Track Run
    const TrackRunSummary& tr = summary.trackRun;
    writer.add("tr_track", static_cast<uint32_t>(tr.trackNumber));
    writer.add("tr_saved", static_cast<uint32_t>(tr.savedNumber));
    writer.add("tr_on_track", tr.onTrack);
    writer.add("tr_not_std", tr.notStandard);
    writer.add("tr_locked", tr.calLocked);
    writer.add("tr_lane_min", static_cast<uint32_t>(tr.laneMin));
    writer.add("tr_lane_max", static_cast<uint32_t>(tr.laneMax));
    writer.add("tr_lane_last", static_cast<uint32_t>(tr.laneLast));
    writer.add("tr_road_m", tr.roadM);
    writer.add("tr_track_m", tr.trackM);

    writer.endMap();

    // Close the file even when a write or the flush failed.
    const bool written = !writer.isError();
    const bool flushed = file->flush();
    const bool closed  = file->close();
    if (!written || !flushed || !closed) {
        LOG_ERROR("Can't write %s\n", mPath);
        return false;
    }
    return true;
}

bool ActivitySummarySerializer::load(ActivitySummary& summary)
{
    std::unique_ptr<SDK::Interface::IFile> file = mKernel.fs.file(mPath);

    if (!file) {
        return false;
    }

    if (!file->exist()) {
        file.reset();
        return false;
    }

    if (!file->open(false, false)) {
        file.reset();
        return false;
    }

    size_t fileSize = file->size();
    if (fileSize == 0) { // Check for adequate size
        file->close();
        file.reset();
        return false;
    }

    char* buffer = new (std::nothrow)char[fileSize];
    if (buffer == nullptr) {
        file->close();
        file.reset();
        return false;
    }

    size_t read = 0;
    bool status = file->read(buffer, fileSize, read) && (read == fileSize);

    file->close();
    file.reset();

    if (!status) {
        delete[] buffer;
        return false;
    }

    SDK::JsonStreamReader reader(buffer, fileSize);

    if (!reader.validate()) {
        LOG_ERROR("JSON is invalid\n");
        delete[] buffer;
        return false;
    }

    // Checked before anything is read, so a rejected file leaves the summary
    // as it was. Laps beyond what the "laps" array holds are not read.
    uint32_t lapCount = 0;
    reader.get("lap_count", lapCount);
    if (lapCount > kMaxLaps) {
        LOG_ERROR("Summary claims %" PRIu32 " laps\n", lapCount);
        delete[] buffer;
        return false;
    }
    size_t lapsInArray = 0;
    if (!reader.getArrayLength("laps", lapsInArray)) {
        lapsInArray = 0;
    }
    lapCount = std::min(lapCount, static_cast<uint32_t>(lapsInArray));

    // If any fields are missing, just ignore it.

#if defined(SIMULATOR)
#if defined(_USE_32BIT_TIME_T)
    uint32_t tmp = 0;
#else
    uint64_t tmp = 0;
#endif
    // get() leaves its output alone when the key is missing, so assign only
    // on success: a missing "utc" must not inherit "time".
    if (reader.get("time", tmp)) {
        summary.time = static_cast<time_t>(tmp);
    }
    if (reader.get("utc", tmp)) {
        summary.utc = static_cast<time_t>(tmp);
    }
#else
    reader.get("time", summary.time);
    reader.get("utc", summary.utc);
#endif
    reader.get("distance", summary.distance);
    reader.get("speed_avg", summary.speedAvg);
    reader.get("elevation", summary.elevation);
    reader.get("pace_avg", summary.paceAvg);
    reader.get("hr_max", summary.hrMax);
    reader.get("hr_avg", summary.hrAvg);

    // Laps
    summary.laps.clear();
    summary.laps.reserve(lapCount);
    for (uint32_t i = 0; i < lapCount; ++i) {
        char query[32];
        LapSummary lap{};

        uint32_t dur = 0;
        snprintf(query, sizeof(query), "laps[%" PRIu32 "].dur", i);
        reader.get(query, dur);
        lap.duration = static_cast<time_t>(dur);

        snprintf(query, sizeof(query), "laps[%" PRIu32 "].dist", i);
        reader.get(query, lap.distance);

        snprintf(query, sizeof(query), "laps[%" PRIu32 "].pace", i);
        reader.get(query, lap.paceAvg);

        summary.laps.push_back(lap);
    }

    // Track Run. Any key missing: its default.
    TrackRunSummary& tr = summary.trackRun;
    tr = TrackRunSummary{};
    uint32_t u = 0;
    if (reader.get("tr_track", u))     { tr.trackNumber = static_cast<uint8_t>(u); }
    if (reader.get("tr_saved", u))     { tr.savedNumber = static_cast<uint8_t>(u); }
    reader.get("tr_on_track", tr.onTrack);
    reader.get("tr_not_std", tr.notStandard);
    reader.get("tr_locked", tr.calLocked);
    if (reader.get("tr_lane_min", u))  { tr.laneMin = static_cast<uint8_t>(u); }
    if (reader.get("tr_lane_max", u))  { tr.laneMax = static_cast<uint8_t>(u); }
    if (reader.get("tr_lane_last", u)) { tr.laneLast = static_cast<uint8_t>(u); }
    reader.get("tr_road_m", tr.roadM);
    reader.get("tr_track_m", tr.trackM);

#if 1
    // Track map as HEX-String
    const char* hexStr = nullptr;
    size_t hexStrLen = 0;

    summary.map.points.clear();
    if (reader.get("map", hexStr, hexStrLen) && hexStrLen % 4 == 0) {
        summary.map.points.reserve(hexStrLen / 4);
        for (size_t i = 0; i < hexStrLen / 4; i++) {
            SDK::TrackMapScreen::Point point{ };
            char xstr[3] = { hexStr[i * 4], hexStr[i * 4 + 1], 0 };
            char ystr[3] = { hexStr[i * 4 + 2], hexStr[i * 4 + 3], 0 };
            point.x = static_cast<uint8_t>(strtol(xstr, nullptr, 16));
            point.y = static_cast<uint8_t>(strtol(ystr, nullptr, 16));
            summary.map.points.push_back(point);
        }
    }
#endif


    delete[] buffer;

    return true;
}
