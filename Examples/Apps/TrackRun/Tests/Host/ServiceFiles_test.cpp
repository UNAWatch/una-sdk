// The service's own files with the SDK's in-memory kernel (its host test
// support): Track Run's settings and summary fields, the stored tracks file
// saved atomically, and the GPS trace file.

#include "ActivitySummarySerializer.hpp"
#include "GpsTraceWriter.hpp"
#include "KernelTestDoubles.hpp"
#include "Settings.hpp"
#include "SettingsSerializer.hpp"
#include "TrackStoreFile.hpp"

#include "Oval/TrackModel.hpp"
#include "Oval/TrackStore.hpp"
#include "SDK/UnaLogger/Logger.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using SDK::TestSupport::KernelFixture;

// ---------------------------------------------------------------------------
// Settings and the summary
// ---------------------------------------------------------------------------

TEST(ServiceSettings, TheLaneAndItsShortcutRoundTrip)
{
    KernelFixture fx;
    SettingsSerializer ser(fx.kernel, "settings.json");
    Settings a {};
    EXPECT_EQ(a.lastLane, 1u) << "lane 1 by default";
    EXPECT_TRUE(a.laneHoldEn) << "the shortcut on by default";
    EXPECT_EQ(a.alertDistanceId, Settings::Alerts::Distance::ID_M_400) << "a 400 m auto-lap by default";
    a.lastLane   = 0;   // "No lane"
    a.laneHoldEn = false;
    a.alertDistanceId = Settings::Alerts::Distance::ID_M_1600;
    ASSERT_TRUE(ser.save(a));
    Settings b {};
    ASSERT_TRUE(ser.load(b));
    EXPECT_EQ(b.lastLane, 0u);
    EXPECT_FALSE(b.laneHoldEn);
    EXPECT_EQ(b.alertDistanceId, Settings::Alerts::Distance::ID_M_1600);
    EXPECT_FLOAT_EQ(Settings::Alerts::Distance::toMeters(b.alertDistanceId, true), 1600.0f) << "metres on any watch";
}

TEST(ServiceSettings, ALaneOutOfRangeLoadsAsLaneOne)
{
    KernelFixture fx;
    fx.fileSystem.seedFile("settings.json", "{\"version\":1,\"last_lane\":9}");
    SettingsSerializer ser(fx.kernel, "settings.json");
    Settings s {};
    s.lastLane = 5;
    ASSERT_TRUE(ser.load(s));
    EXPECT_EQ(s.lastLane, 1u);
}

TEST(ServiceSummary, TrackRunFieldsRoundTripAndAnOldFileLoads)
{
    KernelFixture fx;
    ActivitySummarySerializer ser(fx.kernel, "summary.json");
    ActivitySummary a {};
    a.time     = 600;
    a.distance = 2864.5f;
    a.laps.push_back({ 86, 400.0f, 0.21f });
    TrackRunSummary& tr = a.trackRun;
    tr.trackNumber = 4;
    tr.savedNumber = 3;
    tr.onTrack     = true;
    tr.notStandard = true;
    tr.calLocked   = true;
    tr.laneMin     = 1;
    tr.laneMax     = 3;
    tr.laneLast    = 2;
    tr.roadM       = 1200.5f;
    tr.trackM      = 1664.0f;
    ASSERT_TRUE(ser.save(a));

    ActivitySummary b {};
    ASSERT_TRUE(ser.load(b));
    ASSERT_EQ(b.laps.size(), 1u);
    EXPECT_EQ(b.trackRun.trackNumber, 4u);
    EXPECT_EQ(b.trackRun.savedNumber, 3u);
    EXPECT_TRUE(b.trackRun.onTrack);
    EXPECT_TRUE(b.trackRun.notStandard);
    EXPECT_TRUE(b.trackRun.calLocked);
    EXPECT_EQ(b.trackRun.laneMin, 1u);
    EXPECT_EQ(b.trackRun.laneMax, 3u);
    EXPECT_EQ(b.trackRun.laneLast, 2u);
    EXPECT_FLOAT_EQ(b.trackRun.roadM, 1200.5f);
    EXPECT_FLOAT_EQ(b.trackRun.trackM, 1664.0f);

    // A summary with no Track Run keys: the defaults, not what was there.
    fx.fileSystem.seedFile("summary.json",
        "{\"utc\":1,\"time\":60,\"distance\":400.0,\"lap_count\":1,\"laps\":[{\"dur\":60,\"dist\":400.0,\"pace\":0.15}]}");
    ActivitySummary c {};
    c.trackRun.laneMax     = 9;
    c.trackRun.trackNumber = 7;
    c.trackRun.notStandard = true;
    ASSERT_TRUE(ser.load(c));
    ASSERT_EQ(c.laps.size(), 1u);
    EXPECT_EQ(c.trackRun.laneMax, 0u);
    EXPECT_EQ(c.trackRun.trackNumber, 0u);
    EXPECT_FALSE(c.trackRun.notStandard);
    EXPECT_FALSE(c.trackRun.onTrack);
}

// ---------------------------------------------------------------------------
// The stored tracks file
// ---------------------------------------------------------------------------

namespace {

Oval::TrackStore storeWith(int n)
{
    Oval::TrackStore st;
    for (int i = 0; i < n; ++i) {
        const Oval::TrackModel m = Oval::TrackModel::fromGeo(55.95 + 0.01 * i, -3.19, 20.0f * i, 36.5f, false, 50.0f);
        Oval::FitQuality q;
        q.scaleM = 2.0f;
        st.saveNew(m, q, 1791936000u + i);
    }
    return st;
}

} // namespace

TEST(ServiceTracksFile, SavedAtomicallyAndLoadedBack)
{
    KernelFixture fx;
    TrackStoreFile file(fx.kernel);
    Oval::TrackStore empty;
    const char* from = "x";
    const Oval::TrackStore::LoadReport r0 = file.load(empty, &from);
    EXPECT_EQ(from, nullptr) << "no file yet";
    EXPECT_EQ(r0.loaded, 0u);

    const Oval::TrackStore one = storeWith(1);
    EXPECT_EQ(file.save(one), TrackStoreFile::SaveResult::Saved);
    EXPECT_TRUE(fx.fileSystem.exist(TrackStoreFile::kPath));
    EXPECT_FALSE(fx.fileSystem.exist(TrackStoreFile::kTmpPath));
    EXPECT_FALSE(fx.fileSystem.exist(TrackStoreFile::kBakPath));

    const Oval::TrackStore three = storeWith(3);
    EXPECT_EQ(file.save(three), TrackStoreFile::SaveResult::Saved) << "over an existing file";
    EXPECT_FALSE(fx.fileSystem.exist(TrackStoreFile::kTmpPath));
    EXPECT_FALSE(fx.fileSystem.exist(TrackStoreFile::kBakPath));
    Oval::TrackStore back;
    const Oval::TrackStore::LoadReport r = file.load(back, &from);
    EXPECT_STREQ(from, TrackStoreFile::kPath);
    EXPECT_EQ(r.loaded, 3u);
    EXPECT_EQ(back.count(), 3u);

    // Interrupted after moving the old file aside: the .bak is loaded.
    const std::string text = fx.fileSystem.readFile(TrackStoreFile::kPath);
    fx.fileSystem.remove(TrackStoreFile::kPath);
    fx.fileSystem.seedFile(TrackStoreFile::kBakPath, text);
    Oval::TrackStore rec;
    TrackStoreFile file2(fx.kernel);
    EXPECT_EQ(file2.load(rec, &from).loaded, 3u);
    EXPECT_STREQ(from, TrackStoreFile::kBakPath);
    EXPECT_TRUE(fx.fileSystem.fileExistsAt(TrackStoreFile::kPath)) << "put back in place";
    EXPECT_FALSE(fx.fileSystem.fileExistsAt(TrackStoreFile::kBakPath));

    // Interrupted before the new file took its place: the .tmp (written in
    // full first) is newer than the .bak, and is put in place at once, so
    // the next save (which rewrites the .tmp) cannot lose it.
    const Oval::TrackStore four = storeWith(4);
    char buf[Oval::TrackStore::kMaxSerialisedBytes];
    const size_t n4 = four.serialise(buf, sizeof buf);
    fx.fileSystem.remove(TrackStoreFile::kPath);
    fx.fileSystem.seedFile(TrackStoreFile::kBakPath, text);
    fx.fileSystem.seedFile(TrackStoreFile::kTmpPath, std::string(buf, n4));
    Oval::TrackStore rec2;
    TrackStoreFile file3(fx.kernel);
    EXPECT_EQ(file3.load(rec2, &from).loaded, 4u);
    EXPECT_STREQ(from, TrackStoreFile::kTmpPath);
    EXPECT_TRUE(fx.fileSystem.fileExistsAt(TrackStoreFile::kPath));
    EXPECT_FALSE(fx.fileSystem.fileExistsAt(TrackStoreFile::kTmpPath));
    Oval::TrackStore again;
    TrackStoreFile file3b(fx.kernel);
    EXPECT_EQ(file3b.load(again, &from).loaded, 4u);
    EXPECT_STREQ(from, TrackStoreFile::kPath);

    // A damaged tracks.txt gives way to a whole file.
    fx.fileSystem.seedFile(TrackStoreFile::kPath, "garbage\n");
    Oval::TrackStore rec3;
    TrackStoreFile file4(fx.kernel);
    EXPECT_EQ(file4.load(rec3, &from).loaded, 3u);
    EXPECT_STREQ(from, TrackStoreFile::kBakPath);
    EXPECT_FALSE(fx.fileSystem.fileExistsAt(TrackStoreFile::kBakPath)) << "the damaged file gave way to it";
    Oval::TrackStore rec3b;
    TrackStoreFile file4b(fx.kernel);
    EXPECT_EQ(file4b.load(rec3b, &from).loaded, 3u);
    EXPECT_STREQ(from, TrackStoreFile::kPath);

    // A whole tracks.txt with no track (the last one forgotten) is taken as
    // it is, never passed over for an older backup.
    const Oval::TrackStore none;
    const size_t n0 = none.serialise(buf, sizeof buf);
    ASSERT_GT(n0, 0u);
    fx.fileSystem.seedFile(TrackStoreFile::kPath, std::string(buf, n0));
    fx.fileSystem.seedFile(TrackStoreFile::kBakPath, text);
    Oval::TrackStore rec4;
    TrackStoreFile file5(fx.kernel);
    EXPECT_EQ(file5.load(rec4, &from).loaded, 0u);
    EXPECT_STREQ(from, TrackStoreFile::kPath);

    // No whole file: the one with the most tracks, not the first found.
    fx.fileSystem.seedFile(TrackStoreFile::kPath, "garbage\n");
    fx.fileSystem.seedFile(TrackStoreFile::kBakPath, text.substr(0, text.size() - 10)); // the last line cut off
    Oval::TrackStore rec5;
    TrackStoreFile file6(fx.kernel);
    EXPECT_EQ(file6.load(rec5, &from).loaded, 2u);
    EXPECT_STREQ(from, TrackStoreFile::kBakPath);
}

TEST(ServiceTracksFile, AFailedSaveLeavesTheOldStoreToLoad)
{
    // A save that fails leaves no newer tracks.tmp for the next start to
    // take: the service keeps the old store, and so does the file.
    KernelFixture fx;
    TrackStoreFile file(fx.kernel);
    ASSERT_EQ(file.save(storeWith(1)), TrackStoreFile::SaveResult::Saved);
    fx.fileSystem.failRenames = true;
    EXPECT_EQ(file.save(storeWith(3)), TrackStoreFile::SaveResult::Failed);
    fx.fileSystem.failRenames = false;
    EXPECT_FALSE(fx.fileSystem.exist(TrackStoreFile::kTmpPath));
    {
        // The old store is still the one to load.
        Oval::TrackStore old;
        TrackStoreFile   reread(fx.kernel);
        EXPECT_EQ(reread.load(old).loaded, 1u);
    }
    // Lost too: say the start before had been interrupted.
    fx.fileSystem.remove(TrackStoreFile::kPath);
    Oval::TrackStore back;
    const char* from = nullptr;
    TrackStoreFile file2(fx.kernel);
    file2.load(back, &from);
    EXPECT_EQ(back.count(), 0u) << "not the unsaved store";
}

TEST(ServiceTracksFile, AMainFileThatCannotBeReadIsLeftAndNotSavedOver)
{
    // tracks.txt is there but cannot be read (an I/O error; here a folder of
    // that name): the older copy loads for the run, tracks.txt is not
    // replaced by it, and nothing is saved over it.
    KernelFixture fx;
    TrackStoreFile seed(fx.kernel);
    ASSERT_EQ(seed.save(storeWith(3)), TrackStoreFile::SaveResult::Saved);
    const std::string text = fx.fileSystem.readFile(TrackStoreFile::kPath);
    fx.fileSystem.remove(TrackStoreFile::kPath);
    fx.fileSystem.seedFile(TrackStoreFile::kBakPath, text);
    ASSERT_TRUE(fx.fileSystem.mkdir(TrackStoreFile::kPath));

    TrackStoreFile file(fx.kernel);
    Oval::TrackStore st;
    const char* from = nullptr;
    EXPECT_EQ(file.load(st, &from).loaded, 3u);
    EXPECT_STREQ(from, TrackStoreFile::kBakPath);
    EXPECT_TRUE(fx.fileSystem.exist(TrackStoreFile::kPath)) << "left as it is";
    EXPECT_TRUE(fx.fileSystem.fileExistsAt(TrackStoreFile::kBakPath)) << "not moved over it";
    EXPECT_EQ(file.save(storeWith(4)), TrackStoreFile::SaveResult::Failed);
    EXPECT_EQ(fx.fileSystem.readFile(TrackStoreFile::kBakPath), text) << "the copy untouched";
}

namespace {

/** The in-memory file system with faults on chosen paths: renames from them
 *  fail, and reads of them fail (the file is there and opens), every read or
 *  from the Nth read of the path on. It counts the write-mode opens of each
 *  path. */
class FaultyFileSystem : public SDK::TestSupport::InMemoryFileSystem {
public:
    class UnreadableFile : public InMemoryFile {
    public:
        UnreadableFile(InMemoryFileSystem& fs, std::string path) : InMemoryFile(fs, std::move(path)) {}
        bool read(char* buff, size_t btr, size_t& br) override
        {
            (void)buff;
            (void)btr;
            br = 0;
            return false;
        }
    };

    class CountedFile : public InMemoryFile {
    public:
        CountedFile(FaultyFileSystem& fs, std::string path) : InMemoryFile(fs, path), mFaulty(fs), mPath(std::move(path)) {}
        bool open(bool wMode = false, bool override = false) override
        {
            if (wMode) {
                ++mFaulty.writeOpens[canonicalPath(mPath)];
            }
            return InMemoryFile::open(wMode, override);
        }

        bool read(char* buff, size_t btr, size_t& br) override
        {
            const std::string p = canonicalPath(mPath);
            const int         n = ++mFaulty.reads[p];
            const auto        from = mFaulty.failReadsFrom.find(p);
            if (from != mFaulty.failReadsFrom.end() && n >= from->second) {
                br = 0;
                return false;
            }
            return InMemoryFile::read(buff, btr, br);
        }

    private:
        FaultyFileSystem& mFaulty;
        std::string       mPath;
    };

    std::unique_ptr<SDK::Interface::IFile> file(const char* path) override
    {
        const std::string p = path != nullptr ? path : "";
        if (failReads.count(canonicalPath(p)) != 0) {
            return std::make_unique<UnreadableFile>(*this, p);
        }
        return std::make_unique<CountedFile>(*this, p);
    }

    bool rename(const char* oldPath, const char* newPath) override
    {
        if (oldPath != nullptr && failRenamesFrom.count(canonicalPath(oldPath)) != 0) {
            return false;
        }
        return InMemoryFileSystem::rename(oldPath, newPath);
    }

    bool remove(const char* path) override
    {
        if (path != nullptr && failRemoves.count(canonicalPath(path)) != 0) {
            return false;
        }
        return InMemoryFileSystem::remove(path);
    }

    std::set<std::string>      failRenamesFrom; ///< canonicalPath()
    std::set<std::string>      failRemoves;     ///< canonicalPath()
    std::set<std::string>      failReads;       ///< canonicalPath()
    std::map<std::string, int> failReadsFrom;   ///< canonicalPath(): the first read (1 on) that fails
    std::map<std::string, int> reads;           ///< canonicalPath(): reads so far
    std::map<std::string, int> writeOpens;      ///< canonicalPath()
};

/** Every message logged, one per line. */
class CapturingLogger : public SDK::TestSupport::StubLogger {
public:
    void mvprintf(const char* level, const char* module_name, const char* func, int line, const char* fmt,
                  va_list args) override
    {
        (void)level;
        (void)module_name;
        (void)func;
        (void)line;
        char buf[512];
        std::vsnprintf(buf, sizeof buf, fmt, args);
        text += buf;
    }

    std::string text;
};

/** A kernel on the faulty file system, its log captured while it lives. */
struct FaultyKernel {
    SDK::TestSupport::StubSystem    system;
    CapturingLogger                 logger;
    SDK::TestSupport::StubAppMemory memory;
    SDK::TestSupport::StubAppComm   comm;
    FaultyFileSystem                fileSystem;
    SDK::Kernel                     kernel{system, logger, memory, comm, fileSystem};

    FaultyKernel() { Logger_init(logger); }
    ~FaultyKernel() { Logger_deinit(logger); }

    std::string path(const char* p) const { return SDK::TestSupport::InMemoryFileSystem::canonicalPath(p); }
};

std::string serialised(const Oval::TrackStore& st)
{
    char buf[Oval::TrackStore::kMaxSerialisedBytes];
    return std::string(buf, st.serialise(buf, sizeof buf));
}

} // namespace

TEST(ServiceTracksFile, ASaveLeftInTracksTmpIsMovedInBeforeTheNextSave)
{
    // The last step of a save (tracks.tmp to tracks.txt) fails: the save
    // stands, with tracks.txt aside as tracks.bak. The next save moves
    // tracks.tmp into place before it writes a new one, so a failure in that
    // save cannot lose the store tracks.tmp held.
    FaultyKernel k;
    TrackStoreFile file(k.kernel);
    ASSERT_EQ(file.save(storeWith(1)), TrackStoreFile::SaveResult::Saved);
    k.fileSystem.failRenamesFrom.insert(k.path(TrackStoreFile::kTmpPath));
    EXPECT_EQ(file.save(storeWith(3)), TrackStoreFile::SaveResult::Saved);
    EXPECT_FALSE(k.fileSystem.fileExistsAt(k.path(TrackStoreFile::kPath)));
    EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kTmpPath), serialised(storeWith(3)));
    k.fileSystem.failRenamesFrom.clear();

    // The next save fails as it writes tracks.tmp.
    k.fileSystem.failWritesAfterBytes = k.fileSystem.bytesWritten;
    EXPECT_EQ(file.save(storeWith(2)), TrackStoreFile::SaveResult::Failed);
    k.fileSystem.failWritesAfterBytes = static_cast<size_t>(-1);
    EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kPath), serialised(storeWith(3)))
        << "moved into place before tracks.tmp was written again";
    {
        Oval::TrackStore back;
        const char*      from = nullptr;
        TrackStoreFile   reread(k.kernel);
        EXPECT_EQ(reread.load(back, &from).loaded, 3u);
        EXPECT_STREQ(from, TrackStoreFile::kPath);
    }

    // And a save that goes through replaces it.
    EXPECT_EQ(file.save(storeWith(2)), TrackStoreFile::SaveResult::Saved);
    EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kPath), serialised(storeWith(2)));
    EXPECT_FALSE(k.fileSystem.fileExistsAt(k.path(TrackStoreFile::kTmpPath)));
    EXPECT_FALSE(k.fileSystem.fileExistsAt(k.path(TrackStoreFile::kBakPath)));
}

TEST(ServiceTracksFile, ASaveLeftInTracksTmpThatCannotBeMovedInIsNotWrittenOver)
{
    // As above, and tracks.tmp still cannot be moved in at the next save: it
    // is the only copy of the newest store, so that save fails before it
    // opens tracks.tmp.
    FaultyKernel k;
    TrackStoreFile file(k.kernel);
    ASSERT_EQ(file.save(storeWith(1)), TrackStoreFile::SaveResult::Saved);
    k.fileSystem.failRenamesFrom.insert(k.path(TrackStoreFile::kTmpPath));
    ASSERT_EQ(file.save(storeWith(3)), TrackStoreFile::SaveResult::Saved);

    k.fileSystem.writeOpens.clear();
    EXPECT_EQ(file.save(storeWith(2)), TrackStoreFile::SaveResult::Failed);
    EXPECT_EQ(k.fileSystem.writeOpens[k.path(TrackStoreFile::kTmpPath)], 0) << "tracks.tmp not opened";
    EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kTmpPath), serialised(storeWith(3))) << "nor changed";
    EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kBakPath), serialised(storeWith(1)));
}

TEST(ServiceTracksFile, AnUnreadableTracksTmpStandingForTracksTxtBlocksSaving)
{
    // tracks.txt missing and tracks.tmp there but not read (a read error):
    // tracks.tmp may be the newest store, so nothing is saved over it, and
    // the log names it.
    {
        FaultyKernel k;
        k.fileSystem.seedFile(TrackStoreFile::kTmpPath, serialised(storeWith(3)));
        k.fileSystem.seedFile(TrackStoreFile::kBakPath, serialised(storeWith(1)));
        k.fileSystem.failReads.insert(k.path(TrackStoreFile::kTmpPath));
        TrackStoreFile   file(k.kernel);
        Oval::TrackStore st;
        const char*      from = nullptr;
        EXPECT_EQ(file.load(st, &from).loaded, 1u);
        EXPECT_STREQ(from, TrackStoreFile::kBakPath) << "tracks.bak, for the run";
        EXPECT_NE(k.logger.text.find("[tracks.tmp] could not be read"), std::string::npos) << k.logger.text;
        EXPECT_TRUE(k.fileSystem.fileExistsAt(k.path(TrackStoreFile::kBakPath))) << "not moved into place";
        EXPECT_EQ(file.save(storeWith(4)), TrackStoreFile::SaveResult::Failed);
        EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kTmpPath), serialised(storeWith(3))) << "untouched";
        EXPECT_FALSE(k.fileSystem.fileExistsAt(k.path(TrackStoreFile::kPath)));
    }
    {
        // With no other copy: nothing loads.
        FaultyKernel k;
        k.fileSystem.seedFile(TrackStoreFile::kTmpPath, serialised(storeWith(3)));
        k.fileSystem.failReads.insert(k.path(TrackStoreFile::kTmpPath));
        TrackStoreFile   file(k.kernel);
        Oval::TrackStore st;
        const char*      from = "x";
        EXPECT_EQ(file.load(st, &from).loaded, 0u);
        EXPECT_EQ(from, nullptr);
        EXPECT_NE(k.logger.text.find("No stored tracks loaded: [tracks.tmp] could not be read"), std::string::npos)
            << k.logger.text;
        EXPECT_EQ(file.save(storeWith(4)), TrackStoreFile::SaveResult::Failed);
        EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kTmpPath), serialised(storeWith(3))) << "untouched";
    }
}

TEST(ServiceTracksFile, AnUnreadableTracksTmpBesideAWholeTracksTxtDoesNotBlockSaving)
{
    // tracks.txt is there and whole: it is the newest store, and a tracks.tmp
    // that cannot be read beside it is not.
    FaultyKernel k;
    k.fileSystem.seedFile(TrackStoreFile::kPath, serialised(storeWith(2)));
    k.fileSystem.seedFile(TrackStoreFile::kTmpPath, serialised(storeWith(3)));
    k.fileSystem.failReads.insert(k.path(TrackStoreFile::kTmpPath));
    TrackStoreFile   file(k.kernel);
    Oval::TrackStore st;
    const char*      from = nullptr;
    EXPECT_EQ(file.load(st, &from).loaded, 2u);
    EXPECT_STREQ(from, TrackStoreFile::kPath);
    EXPECT_EQ(k.logger.text.find("could not be read"), std::string::npos) << k.logger.text;
    EXPECT_EQ(file.save(storeWith(4)), TrackStoreFile::SaveResult::Saved);
    EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kPath), serialised(storeWith(4)));
}

TEST(ServiceTracksFile, ABestFileThatReadsOnceButNotAgainIsNotSavedOver)
{
    // The only file is not whole (its last line cut off) and loads the most
    // tracks, but reading it again to load it fails: nothing loads. When it
    // is tracks.txt, or a tracks.tmp standing for a missing tracks.txt, it
    // may be the newest store: nothing is saved over it, and the log names
    // it. tracks.bak is not the newest store, and the save goes ahead.
    const std::string whole = serialised(storeWith(3));
    const std::string cut   = whole.substr(0, whole.size() - 5);
    for (const char* path : {TrackStoreFile::kPath, TrackStoreFile::kTmpPath, TrackStoreFile::kBakPath}) {
        SCOPED_TRACE(path);
        const bool newest = std::strcmp(path, TrackStoreFile::kBakPath) != 0;
        FaultyKernel k;
        k.fileSystem.seedFile(path, cut);
        k.fileSystem.failReadsFrom[k.path(path)] = 2;
        TrackStoreFile   file(k.kernel);
        Oval::TrackStore st;
        const char*      from = "x";
        EXPECT_EQ(file.load(st, &from).loaded, 0u);
        EXPECT_EQ(from, nullptr);
        EXPECT_EQ(k.fileSystem.reads[k.path(path)], 2) << "read once, then failed";
        const std::string named = std::string("[") + path + "] could not be read";
        if (newest) {
            EXPECT_NE(k.logger.text.find("No stored tracks loaded: " + named), std::string::npos) << k.logger.text;
            k.logger.text.clear();
            EXPECT_EQ(file.save(storeWith(4)), TrackStoreFile::SaveResult::Failed);
            EXPECT_NE(k.logger.text.find(named + " at the start"), std::string::npos) << k.logger.text;
            EXPECT_EQ(k.fileSystem.readFile(path), cut) << "untouched";
            if (std::strcmp(path, TrackStoreFile::kPath) != 0) {
                EXPECT_FALSE(k.fileSystem.fileExistsAt(k.path(TrackStoreFile::kPath)));
            }
        } else {
            EXPECT_EQ(k.logger.text.find("could not be read"), std::string::npos) << k.logger.text;
            EXPECT_EQ(file.save(storeWith(4)), TrackStoreFile::SaveResult::Saved);
            EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kPath), serialised(storeWith(4)));
        }
    }
}

TEST(ServiceTracksFile, ATracksTmpBesideAWholeTracksTxtIsReadForItsHeaderOnly)
{
    // tracks.txt is whole, and a tracks.tmp beside it (a save cut off before
    // it moved in) is read to see whose it is: only its header counts. The
    // store keeps tracks.txt's tracks, tracks.txt is read once (a second
    // read failing changes nothing), and a tracks.tmp of this version is
    // saved over; a later version's is not.
    for (int newer = 0; newer < 2; ++newer) {
        FaultyKernel k;
        k.fileSystem.seedFile(TrackStoreFile::kPath, serialised(storeWith(2)));
        std::string tmp = serialised(storeWith(3));
        if (newer != 0) {
            tmp.replace(tmp.find("v=1"), 3, "v=2"); // the header's version
        }
        k.fileSystem.seedFile(TrackStoreFile::kTmpPath, tmp);
        k.fileSystem.failReadsFrom[k.path(TrackStoreFile::kPath)] = 2;
        TrackStoreFile   file(k.kernel);
        Oval::TrackStore st;
        const char*      from = nullptr;
        EXPECT_EQ(file.load(st, &from).loaded, 2u) << newer;
        EXPECT_STREQ(from, TrackStoreFile::kPath);
        EXPECT_EQ(st.count(), 2u) << "tracks.txt's tracks";
        EXPECT_EQ(k.fileSystem.reads[k.path(TrackStoreFile::kPath)], 1) << "read once";
        EXPECT_EQ(file.newerVersion(), newer != 0);
        if (newer != 0) {
            EXPECT_EQ(file.save(storeWith(4)), TrackStoreFile::SaveResult::SkippedNewer);
            EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kTmpPath), tmp) << "a later version's, kept";
        } else {
            EXPECT_EQ(file.save(storeWith(4)), TrackStoreFile::SaveResult::Saved);
            EXPECT_EQ(k.fileSystem.readFile(TrackStoreFile::kPath), serialised(storeWith(4)));
        }
    }
}

TEST(ServiceTracksFile, AGarbageAltitudeIsStoredAsNone)
{
    // A finite altitude too large to write in the store's digits would make
    // the track's line unreadable: it is kept as none.
    Oval::TrackStore st;
    const Oval::TrackModel m = Oval::TrackModel::fromGeo(55.95, -3.19, 20.0f, 36.5f, false, 3.0e12f);
    Oval::FitQuality q;
    q.scaleM = 2.0f;
    ASSERT_NE(st.saveNew(m, q, 1791936000u).number, 0u);
    char buf[Oval::TrackStore::kMaxSerialisedBytes];
    const size_t n = st.serialise(buf, sizeof buf);
    Oval::TrackStore back;
    EXPECT_EQ(back.load(buf, n).loaded, 1u);
    const Oval::TrackRecord* rec = back.find(1);
    ASSERT_NE(rec, nullptr);
    EXPECT_TRUE(std::isnan(rec->altM)) << "kept as none";
}

TEST(ServiceTracksFile, ANewerVersionIsNeverSavedOver)
{
    KernelFixture fx;
    const Oval::TrackStore one = storeWith(1);
    char buf[Oval::TrackStore::kMaxSerialisedBytes];
    const size_t n = one.serialise(buf, sizeof buf);
    std::string text(buf, n);
    text.replace(text.find("v=1"), 3, "v=2"); // the header's version
    fx.fileSystem.seedFile(TrackStoreFile::kPath, text);
    TrackStoreFile file(fx.kernel);
    Oval::TrackStore st;
    const Oval::TrackStore::LoadReport r = file.load(st);
    EXPECT_TRUE(r.newerVersion);
    EXPECT_TRUE(file.newerVersion());
    EXPECT_EQ(file.save(storeWith(2)), TrackStoreFile::SaveResult::SkippedNewer);
    EXPECT_EQ(fx.fileSystem.readFile(TrackStoreFile::kPath), text) << "untouched";
}

// ---------------------------------------------------------------------------
// The GPS trace file
// ---------------------------------------------------------------------------

TEST(ServiceTrace, PairsWithTheFitFileAndHoldsTheStore)
{
    KernelFixture fx;
    GpsTraceWriter tw(fx.kernel);
    Run::TraceFormat::Row pre;
    pre.tMs = 1000u; pre.fix = true; pre.lat = 55.9; pre.lon = -3.2; pre.hdop = 4.1f; pre.mode = "pre"; pre.lane = 2;
    tw.preRun(pre);
    TrackStoreFile sf(fx.kernel);
    const Oval::TrackStore st = storeWith(2);
    const char* text = nullptr;
    const size_t len = sf.serialise(st, text);
    ASSERT_TRUE(tw.open("Activity/202610/activity_20261013T150108.fit", 1500u, 2, "1.0.0-test", text, len, 0.25f));
    EXPECT_STREQ(tw.path(), "Activity/202610/trace_20261013T150108.csv");
    Run::TraceFormat::Row r = pre;
    r.tMs = 2000u; r.mode = "gps"; r.trackDistM = 3.5f; r.lap = 0; r.segment = "track";
    tw.row(r);
    tw.action("lap_press", 2500u);
    tw.close();
    const std::string csv = fx.fileSystem.readFile("Activity/202610/trace_20261013T150108.csv");
    EXPECT_EQ(csv.rfind("# trackrun-gps-trace v2\n", 0), 0u) << csv;
    EXPECT_NE(csv.find("# start_ms=1500\n"), std::string::npos);
    EXPECT_NE(csv.find("# hdop_scale=0.2500\n"), std::string::npos);
    size_t stores = 0;
    for (size_t p = csv.find("# store=track "); p != std::string::npos; p = csv.find("# store=track ", p + 1)) {
        ++stores;
    }
    EXPECT_EQ(stores, 2u);
    EXPECT_NE(csv.find("t_ms,fix,lat,lon,alt_m,hdop,gps_dist_m,track_dist_m,lap,mode,lane,segment\n"), std::string::npos);
    EXPECT_NE(csv.find("1000,1,55.9000000,-3.2000000,,4.10,,,,pre,2,\n"), std::string::npos) << csv;
    EXPECT_NE(csv.find("2000,1,55.9000000,-3.2000000,,4.10,,3.50,0,gps,2,track\n"), std::string::npos) << csv;
    EXPECT_NE(csv.find("# lap_press=2500\n"), std::string::npos);
}

TEST(ServiceTrace, ADiscardedRunLeavesNoTrace)
{
    KernelFixture fx;
    GpsTraceWriter tw(fx.kernel);
    ASSERT_TRUE(tw.open("Activity/202610/activity_20261013T150108.fit", 1500u, 2, "1.0.0-test", nullptr, 0, 0.0f));
    Run::TraceFormat::Row r;
    r.tMs = 2000u; r.fix = true; r.lat = 55.9; r.lon = -3.2; r.mode = "gps"; r.lane = 2;
    tw.row(r);
    ASSERT_TRUE(fx.fileSystem.fileExistsAt("Activity/202610/trace_20261013T150108.csv"));
    tw.discard();
    EXPECT_FALSE(tw.isOpen());
    EXPECT_FALSE(fx.fileSystem.fileExistsAt("Activity/202610/trace_20261013T150108.csv"));
}

TEST(ServiceTrace, ATraceThatCouldNotBeDeletedIsDeletedAtTheNextStart)
{
    // A discarded run's trace that cannot be deleted then is kept apart from
    // the next run's: deleted at the next start, which keeps its own.
    FaultyKernel k;
    Run::TraceFormat::Row r;
    r.tMs = 2000u; r.fix = true; r.lat = 55.9; r.lon = -3.2; r.mode = "gps"; r.lane = 2;
    const char* a = "Activity/202610/trace_20261013T150108.csv";
    const char* b = "Activity/202610/trace_20261013T160000.csv";
    GpsTraceWriter tw(k.kernel);
    ASSERT_TRUE(tw.open("Activity/202610/activity_20261013T150108.fit", 1500u, 2, "1.0.0-test", nullptr, 0, 0.0f));
    tw.row(r);
    k.fileSystem.failRemoves.insert(k.path(a));
    tw.discard();
    ASSERT_TRUE(k.fileSystem.fileExistsAt(a)) << "could not be deleted";
    k.fileSystem.failRemoves.clear();
    ASSERT_TRUE(tw.open("Activity/202610/activity_20261013T160000.fit", 1500u, 2, "1.0.0-test", nullptr, 0, 0.0f));
    tw.row(r);
    tw.close();
    EXPECT_FALSE(k.fileSystem.fileExistsAt(a)) << "the discarded run's trace, deleted at the next start";
    EXPECT_TRUE(k.fileSystem.fileExistsAt(b)) << "the next run's, kept";
}

TEST(ServiceTrace, ADiscardAfterAWriteErrorStillDeletesTheTrace)
{
    KernelFixture fx;
    Run::TraceFormat::Row r;
    r.tMs = 2000u; r.fix = true; r.lat = 55.9; r.lon = -3.2; r.mode = "gps"; r.lane = 2;

    // A first run's trace, closed at its stop.
    GpsTraceWriter tw(fx.kernel);
    ASSERT_TRUE(tw.open("Activity/202610/activity_20261013T150108.fit", 1500u, 2, "1.0.0-test", nullptr, 0, 0.0f));
    tw.row(r);
    tw.close();
    ASSERT_TRUE(fx.fileSystem.fileExistsAt("Activity/202610/trace_20261013T150108.csv"));

    // The next run's trace: the card fills, a row fails and the writer stops.
    ASSERT_TRUE(tw.open("Activity/202610/activity_20261013T160000.fit", 1500u, 2, "1.0.0-test", nullptr, 0, 0.0f));
    fx.fileSystem.failWritesAfterBytes = fx.fileSystem.bytesWritten;
    for (int i = 0; i < 200; ++i) {
        r.tMs += 1000u;
        tw.row(r);
    }
    fx.fileSystem.failWritesAfterBytes = static_cast<size_t>(-1);
    EXPECT_FALSE(tw.isOpen()) << "stopped by the write error";
    ASSERT_TRUE(fx.fileSystem.fileExistsAt("Activity/202610/trace_20261013T160000.csv"));
    // That run is discarded: its partial trace goes with it.
    tw.discard();
    EXPECT_FALSE(fx.fileSystem.fileExistsAt("Activity/202610/trace_20261013T160000.csv"));
    // A third run with no trace of its own, discarded: the first run's stays.
    tw.discard();
    EXPECT_TRUE(fx.fileSystem.fileExistsAt("Activity/202610/trace_20261013T150108.csv"));
}
