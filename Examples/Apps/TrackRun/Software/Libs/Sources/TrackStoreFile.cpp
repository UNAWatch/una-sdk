/**
 ******************************************************************************
 * @file    TrackStoreFile.cpp
 * @brief   The stored tracks file, loaded and saved atomically.
 ******************************************************************************
 */

#include "TrackStoreFile.hpp"

#include <memory>

#define LOG_MODULE_PRX      "TrackStoreFile"
#define LOG_MODULE_LEVEL    LOG_LEVEL_INFO
#include "SDK/UnaLogger/Logger.h"

bool TrackStoreFile::readAll(const char* path, size_t& len)
{
    len = 0;
    if (!mKernel.fs.exist(path)) {
        return false;
    }
    std::unique_ptr<SDK::Interface::IFile> f = mKernel.fs.file(path);
    if (!f || !f->open(false, false)) {
        return false;
    }
    // A store is at most kMaxSerialisedBytes; anything beyond is not read
    // (TrackStore::load counts a cut-off last line).
    // A read that fails is a file not read, whatever it gave; a short read
    // at the end of the file is not a failure.
    size_t got = 0;
    const bool ok = f->read(mBuf, sizeof(mBuf), got);
    f->close();
    len = ok ? got : 0;
    return ok;
}

Oval::TrackStore::LoadReport TrackStoreFile::load(Oval::TrackStore& store, const char** fromPath)
{
    mRecovered = nullptr;
    mMainUnread = false;
    // save() writes .tmp in full before it moves tracks.txt aside, so with
    // tracks.txt missing .tmp is the newer store and .bak the older. A file
    // whose header or lines are damaged is passed over for a whole one; a
    // whole file with no track (the last one forgotten) is taken as it is.
    // With none whole, the one that loads the most tracks.
    static const char* const kTry[] = {kPath, kTmpPath, kBakPath};
    const char* from  = nullptr;
    size_t      len   = 0;
    int         which = -1; // 0: tracks.txt, else a fallback
    int         best  = -1; // with none whole: the most tracks, the first on a tie
    uint32_t    bestN = 0;
    const char* unread = nullptr; // the newest store, there but not read
    // tracks.txt, or the tracks.tmp that stands for it (tracks.txt missing):
    // the newest store. One there but not read (an I/O error, not damage
    // that was checked) is not replaced, nor saved over, this time.
    auto newest = [&](int i) { return i == 0 || (i == 1 && !mKernel.fs.exist(kPath)); };
    Oval::TrackStore::LoadReport rep;
    for (int i = 0; i < 3; ++i) {
        const bool read = readAll(kTry[i], len);
        if (!read || len == 0) {
            if (!read && unread == nullptr && mKernel.fs.exist(kTry[i]) && newest(i)) {
                unread = kTry[i];
            }
            continue;
        }
        rep = store.load(mBuf, len);
        if (best < 0 || rep.loaded > bestN) {
            best  = i;
            bestN = static_cast<uint32_t>(rep.loaded);
        }
        if (rep.newerVersion || (rep.headerOk && rep.dropped() == 0 && rep.loaded == rep.expected)) {
            from  = kTry[i];
            which = i;
            break;
        }
    }
    if (from == nullptr && best >= 0 && readAll(kTry[best], len)) {
        from  = kTry[best];
        which = best;
        rep   = store.load(mBuf, len);
    } else if (from == nullptr) {
        // The best one read once but not again: nothing loads, and if it was
        // the newest store it is not saved over.
        if (unread == nullptr && best >= 0 && newest(best)) {
            unread = kTry[best];
        }
        rep = store.load(mBuf, 0);
    }
    mNewer = rep.newerVersion;
    if (which == 0 && !mNewer) {
        // tracks.txt is whole, but a tracks.tmp beside it (a save cut off
        // before tracks.txt moved) may be a newer version's: saving would
        // write over it, so it counts as the file.
        size_t tmpLen = 0;
        if (readAll(kTmpPath, tmpLen) && tmpLen > 0) {
            const Oval::TrackStore::LoadReport tmpRep = store.load(mBuf, tmpLen);
            mNewer = tmpRep.newerVersion;
            if (readAll(kPath, len)) {
                rep = store.load(mBuf, len); // tracks.txt's tracks, as chosen
            } else {
                // tracks.txt cannot be read again: the store holds
                // tracks.tmp's, and says so; tracks.txt is not saved over.
                rep    = tmpRep;
                from   = kTmpPath;
                len    = tmpLen;
                which  = 1;
                unread = kPath;
            }
        }
    }
    mMainUnread = unread != nullptr;
    mUnreadPath = unread;
    if (fromPath != nullptr) {
        *fromPath = from;
    }
    if (from == nullptr && unread != nullptr) {
        LOG_WARNING("No stored tracks loaded: [%s] could not be read and is left as it is\n", unread);
    } else if (from == nullptr) {
        LOG_INFO("No stored tracks file: no tracks yet\n");
    } else {
        LOG_INFO("Stored tracks [%s]: %u bytes, header %u, version %u%s, %u loaded of %u expected, %u lines\n",
                 from, static_cast<unsigned>(len), rep.headerOk ? 1u : 0u, rep.version,
                 rep.newerVersion ? " (newer: will not be saved over)" : "", rep.loaded, rep.expected,
                 rep.lines);
        if (rep.dropped() > 0 || rep.otherLines > 0) {
            LOG_WARNING("Stored tracks dropped: %u cut off, %u bad CRC, %u bad field, %u duplicate; %u other lines\n",
                        rep.truncated, rep.badChecksum, rep.badField, rep.duplicate, rep.otherLines);
        }
        if (unread != nullptr) {
            LOG_WARNING("Stored tracks from [%s]: [%s] could not be read and is left as it is\n", from, unread);
        } else if (which > 0) {
            LOG_WARNING("Stored tracks recovered from [%s] (a save was interrupted)\n", from);
            // Put in place, so the next save (which rewrites tracks.tmp and
            // clears tracks.bak) cannot lose the only good copy.
            mRecovered = from;
            promoteRecovered();
        }
    }
    return rep;
}

size_t TrackStoreFile::serialise(const Oval::TrackStore& store, const char*& buf)
{
    buf = mBuf;
    return store.serialise(mBuf, sizeof(mBuf));
}

bool TrackStoreFile::promoteRecovered()
{
    if (mRecovered == nullptr) {
        return true;
    }
    // A main file there failed the checks the recovered copy passed: it
    // gives way (rename never overwrites).
    if (mKernel.fs.exist(kPath) && !mKernel.fs.remove(kPath)) {
        LOG_ERROR("Stored tracks: cannot remove the damaged [%s]\n", kPath);
        return false;
    }
    if (!mKernel.fs.rename(mRecovered, kPath)) {
        LOG_ERROR("Stored tracks: cannot move [%s] to [%s]\n", mRecovered, kPath);
        return false;
    }
    mRecovered = nullptr;
    return true;
}

TrackStoreFile::SaveResult TrackStoreFile::save(const Oval::TrackStore& store)
{
    if (mNewer) {
        LOG_WARNING("Stored tracks not saved: the file was written by a newer version\n");
        return SaveResult::SkippedNewer;
    }
    if (mMainUnread) {
        LOG_ERROR("Stored tracks not saved: [%s] could not be read at the start\n", mUnreadPath);
        return SaveResult::Failed;
    }
    if (!promoteRecovered()) {
        // The only good copy is still a side file the steps below rewrite.
        LOG_ERROR("Stored tracks not saved: the recovered copy is not in place\n");
        return SaveResult::Failed;
    }
    const size_t len = store.serialise(mBuf, sizeof(mBuf));
    if (len == 0) {
        LOG_ERROR("Stored tracks: serialise failed\n");
        return SaveResult::Failed;
    }

    // 1. The new store in full, beside the old one.
    {
        std::unique_ptr<SDK::Interface::IFile> f = mKernel.fs.file(kTmpPath);
        if (!f || !f->open(true, true)) {
            LOG_ERROR("Stored tracks: cannot open [%s]\n", kTmpPath);
            return SaveResult::Failed;
        }
        size_t wrote = 0;
        const bool ok = f->write(mBuf, len, wrote) && wrote == len && f->flush();
        f->close();
        if (!ok) {
            LOG_ERROR("Stored tracks: write to [%s] failed\n", kTmpPath);
            mKernel.fs.remove(kTmpPath);
            return SaveResult::Failed;
        }
    }
    // 2. The old one aside (rename never overwrites here).
    const bool hadOld = mKernel.fs.exist(kPath);
    if (hadOld) {
        if (mKernel.fs.exist(kBakPath)) {
            mKernel.fs.remove(kBakPath);
        }
        if (!mKernel.fs.rename(kPath, kBakPath)) {
            LOG_ERROR("Stored tracks: cannot move [%s] aside\n", kPath);
            // The old file is untouched and whole, so a load takes it before
            // any tracks.tmp; the caller keeps the old store. tracks.tmp goes
            // if it can (a later save writes it afresh in any case).
            mKernel.fs.remove(kTmpPath);
            return SaveResult::Failed;
        }
    }
    // 3. The new one in place. With tracks.txt moved aside, the whole
    // tracks.tmp is the store: a load takes it before tracks.bak, as after a
    // crash here, and moves it into place. So the save stands even if this
    // rename fails, and nothing is undone.
    if (!mKernel.fs.rename(kTmpPath, kPath)) {
        LOG_WARNING("Stored tracks: [%s] left in place of [%s], moved in at the next start\n", kTmpPath, kPath);
        mRecovered = kTmpPath; // a later save moves it in first, never writes over it
        return SaveResult::Saved;
    }
    // 4. Tidy up.
    if (hadOld) {
        mKernel.fs.remove(kBakPath);
    }
    LOG_INFO("Stored tracks saved: %u tracks, %u bytes\n", store.count(), static_cast<unsigned>(len));
    return SaveResult::Saved;
}
