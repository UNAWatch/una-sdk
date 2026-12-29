#ifndef SDK_FIT_ACTIVITY_SESSION_HPP
#define SDK_FIT_ACTIVITY_SESSION_HPP


#include "SDK/Fit/FitWriter.hpp"
#include "SDK/Fit/RecordingMarker.hpp"
#include "SDK/Messages/MessageGuard.hpp"
#include "SDK/Messages/SessionMessages.hpp"
#include <cstring>
#include <ctime>
#include <type_traits>
#include <vector>

namespace SDK::Fit {

// One checkpoint per app sandbox. The recording marker still owns crash
// recovery. The presence of this file prevents recovery from finalizing a
// deliberately suspended recording. Publish last, remove before appending.
class ActivitySession {
    using FS = Interface::IFileSystem;
    static constexpr auto slot = Session::checkpoint;
    static constexpr auto temp = "Activity/.suspending";
    static constexpr uint32_t schema = 0x554e4101;
    static constexpr size_t limit = 32768;

    // Only named scalar fields are persisted. Never copy padding, pointers or
    // implementation-specific vector storage into the file.
    struct Archive {
        std::vector<char> bytes;
        size_t pos = 0;
        bool reading = false;
        bool valid = true;

        bool atEnd() const { return reading && pos == bytes.size(); }

        template<class T> void field(T& value) {
            static_assert(std::is_arithmetic_v<T>);
            if (!valid || pos + sizeof(T) > (reading ? bytes.size() : limit)) {
                valid = false;
                return;
            }
            if (reading) {
                if constexpr (std::is_same_v<T, bool>) {
                    value = bytes[pos] != 0;
                } else {
                    std::memcpy(&value, bytes.data() + pos, sizeof(T));
                }
            } else {
                const auto* p = reinterpret_cast<const char*>(&value);
                bytes.insert(bytes.end(), p, p + sizeof(T));
            }
            pos += sizeof(T);
        }

        template<class... T> void operator()(T&... values) { (field(values), ...); }

        template<class T, class F> void list(std::vector<T>& items, F visit) {
            uint32_t n = items.size();
            field(n);
            if (!valid || n > 2048 || (reading && n > (bytes.size() - pos) / 8)) {
                valid = false;
                return;
            }
            if (reading) items.resize(n);
            for (auto& item : items) visit(item);
        }
    };

    static uint32_t checksum(const char* data, size_t n) {
        uint32_t h = 2166136261u;
        while (n--) h = (h ^ static_cast<uint8_t>(*data++)) * 16777619u;
        return h;
    }

    static bool store(FS& fs, Archive& a) {
        if (!a.valid || pending(fs)) return false;
        uint32_t hash = checksum(a.bytes.data(), a.pos);
        a(hash);
        auto f = fs.file(temp);
        if (!a.valid || !f || !f->open(true, true)) return false;
        size_t n = 0;
        bool ok = f->write(a.bytes.data(), a.pos, n) && n == a.pos && f->flush();
        return f->close() && ok && fs.rename(temp, slot);
    }

    // A rejected checkpoint must not block every subsequent launch.
    // Remove only the resume slot. The existing interrupted-recording
    // path owns the marker and staged bytes on the next start. A failed
    // removal leaves everything in place for a retry.
    static bool reject(FS& fs) {
        consume(fs);
        return false;
    }

    static bool load(FS& fs, Archive& a) {
        auto f = fs.file(slot);
        if (!f || !f->open(false)) return false;
        const size_t len = f->size();
        size_t n = 0;
        uint32_t hash = 0;
        if (len < 16 || len > limit) {
            if (!f->close()) return false;
            return reject(fs);
        }
        a.bytes.resize(len);
        const bool ok = f->read(a.bytes.data(), len, n) && n == len;
        if (!f->close() || !ok) return false;
        std::memcpy(&hash, a.bytes.data() + len - sizeof(hash), sizeof(hash));
        a.bytes.resize(len - sizeof(hash));
        a.reading = true;
        if (hash != checksum(a.bytes.data(), a.bytes.size())) return reject(fs);
        return true;
    }

    template<class Service> static void fields(Service& s, Archive& a) {
        auto& writer = s.mActivityWriter;
        a(writer.mLapCounter, writer.mLastFlushUtc);
        writer.mFit->sessionFields(a);
        s.mTimeCounter.sessionFields(a);
        s.mDistanceCounter.sessionFields(a);
        s.mSpeedCounter.sessionFields(a);
        s.mHrCounter.sessionFields(a);
        s.mAltitudeCounter.sessionFields(a);
        s.mTrackMapBuilder.sessionFields(a);
        a(s.mSessionNotEmpty, s.mLapNotEmpty, s.mPausedLapUtc,
          s.mLapPauseCarrySec, s.mTrackData.lapNum);
        s.sportFields(a);
    }

public:
    // These transitions run on the service thread. Keep the slot while
    // browsing the prompt so closing the app never finalizes a parked track.
    template<class Service> static void park(Service& s, bool allowed) {
        using State = decltype(s.mTrackState);
        if (s.mTrackState != State::PAUSED || !allowed ||
            (!s.mAwaitingResume && !suspend(s))) {
            send_msg<Session::Signal<Session::Failed>>(s.mKernel);
            return;
        }
        if (s.mAwaitingResume) s.mActivityWriter.closePending();
        s.mLeaving = true;
        s.mTrackState = State::INACTIVE;
        s.disconnect();
        if (s.mAwaitingResume) {
            send_msg<Session::Signal<Session::Kept>>(s.mKernel);
        } else {
            send_msg<Session::Signal<Session::Stored>>(s.mKernel);
        }
    }

    template<class Service> static bool claim(Service& s) {
        if (s.mLeaving) return false;
        if (!s.mAwaitingResume) return true;
        if (!consume(s.mKernel.fs)) {
            send_msg<Session::Signal<Session::Failed>>(s.mKernel);
            return false;
        }
        s.mAwaitingResume = false;
        return true;
    }

    template<class Service> static bool reopenPaused(Service& s, std::time_t utc) {
        if (!restore(s)) return false;
        using State = decltype(s.mTrackState);
        s.mAwaitingResume = true;
        s.mTrackState = State::PAUSED;
        s.mTimeCounter.add(utc);
        s.mDistanceCounter.rebaseNextSample();
        s.mAltitudeCounter.rebaseNextSample();
        return true;
    }

    static bool pending(FS& fs) { return fs.exist(slot); }
    static bool consume(FS& fs) { return fs.remove(slot); }

    template<class Service> static bool suspend(Service& s) {
        auto& w = s.mActivityWriter;
        auto& fs = s.mKernel.fs;
        if (!w.mFit || !w.mFit->ok() || !w.mFile || !w.mFile->flush()) return false;
        const auto* path = w.mFile->getPath();
        if (!path || pending(fs)) return false;
        uint32_t version = schema, end = w.mFile->getPosition();
        uint32_t id = checksum(path, std::strlen(path));
        if (!w.mMarker.write(path, end)) return false;
        Archive a;
        a(version, id, end);
        fields(s, a);
        if (!store(fs, a)) return false;
        w.mFit.reset();
        // Even if close fails the checkpoint is durable. Do not append more.
        w.mFile->close();
        return true;
    }

    template<class Service> static bool restore(Service& s) {
        auto& w = s.mActivityWriter;
        auto& fs = s.mKernel.fs;
        Archive a;
        std::string path;
        uint32_t end = 0, version = 0, id = 0, expected = 0;
        if (!load(fs, a)) return false;
        bool ioError = false;
        if (!w.mMarker.read(path, end, &ioError)) return ioError ? false : reject(fs);
        a(version, id, expected);
        if (version != schema || expected != end || end < 14 ||
            id != checksum(path.data(), path.size()) || path.size() < 4 ||
            path.compare(path.size() - 4, 4, ".rsm") != 0) return reject(fs);
        if (!fs.exist(path.c_str())) return reject(fs);
        auto file = fs.file(path.c_str());
        if (!file || !file->open(false)) return false;
        char header[14]{};
        size_t n = 0;
        if (file->size() != end) {
            if (!file->close()) return false;
            return reject(fs);
        }
        const bool ok = file->read(header, sizeof(header), n) && n == sizeof(header);
        if (!file->close() || !ok) return false;
        if (header[0] != 14 || std::memcmp(header + 4, "\0\0\0\0.FIT", 8) != 0) {
            return reject(fs);
        }
        w.mFile = std::move(file);
        w.mFit = std::make_unique<FitWriter>(*w.mFile);
        fields(s, a);
        if (!a.valid || a.pos != a.bytes.size() || !w.mFit->ok()) return reject(fs);
        if (!w.mFile->open(true, false)) return false;
        if (!w.mFile->seek(end)) {
            w.mFile->close();
            return false;
        }
        return true;
    }
};

} // namespace SDK::Fit

#endif // SDK_FIT_ACTIVITY_SESSION_HPP
