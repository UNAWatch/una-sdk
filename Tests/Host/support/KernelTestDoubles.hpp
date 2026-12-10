#pragma once

#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "SDK/Kernel/Kernel.hpp"
#include "SDK/Interfaces/IAppComm.hpp"
#include "SDK/Interfaces/IAppMemory.hpp"
#include "SDK/Interfaces/IFileSystem.hpp"
#include "SDK/Interfaces/ILogger.hpp"
#include "SDK/Interfaces/ISystem.hpp"

namespace SDK::TestSupport {

class StubSystem : public SDK::Interface::ISystem {
public:
    void exit(int status = 0) override;
    uint32_t getTimeMs() override;
    void delay(uint32_t ms) override;
    void yield() override;

    int lastExitStatus = 0;
    uint32_t nowMs = 0;
};

class StubLogger : public SDK::Interface::ILogger {
public:
    void printf(const char *format, ...) override;
    void vprintf(const char *format, va_list args) override;
    void mvprintf(const char *level, const char *module_name, const char *func, int line, const char *fmt, va_list args) override;
};

class StubAppMemory : public SDK::Interface::IAppMemory {
public:
    void* malloc(size_t size) override;
    void free(void* ptr) override;
    void* realloc(void* ptr, size_t size) override;
};

class StubAppComm : public SDK::Interface::IAppComm {
public:
    uint32_t getProcessId() const override;
    bool getMessage(SDK::MessageBase*& msg, uint32_t timeoutMs = 0xFFFFFFFF) override;
    void sendResponse(SDK::MessageBase* msg) override;
    void releaseMessage(SDK::MessageBase* msg) override;
    bool sendMessage(SDK::MessageBase* msg, uint32_t timeoutMs = 0) override;

protected:
    void* allocateMessage(size_t size) override;
};

struct InMemoryFileEntry {
    std::string content;
    bool exists = false;
    uint64_t created = 0;
};

class InMemoryFileSystem : public SDK::Interface::IFileSystem {
public:
    class InMemoryFile : public SDK::Interface::IFile {
    public:
        InMemoryFile(InMemoryFileSystem& fs, std::string path);
        ~InMemoryFile() override = default;

        void setPath(const char* path) override;
        const char* getPath() const override;
        bool exist() const override;
        bool rename(const char* newPath) override;
        bool remove() override;

        size_t size() const override;
        bool open(bool wMode = false, bool override = false) override;
        bool isOpen() const override;
        bool close() override;
        bool read(char* buff, size_t btr, size_t& br) override;
        bool write(const char* buff, size_t btw, size_t& bw) override;
        bool seek(size_t offset) override;
        bool truncate(size_t offset) override;
        bool flush() override;
        size_t getPosition() const override;

    private:
        InMemoryFileSystem& mFs;
        std::string mGivenPath;
        std::string mCanonicalPath;
        bool mOpen = false;
        bool mWriteMode = false;
        size_t mPos = 0;
    };

    /// Lists the files directly under its path, and the folders their
    /// paths imply, as they are when open() is called.
    class InMemoryDirectory : public SDK::Interface::IDirectory {
    public:
        InMemoryDirectory(InMemoryFileSystem& fs, std::string path);
        ~InMemoryDirectory() override = default;

        void setPath(const char* path) override;
        const char* getPath() const override;
        bool exist() const override;
        bool rename(const char* newPath) override;
        bool remove() override;

        bool create() override;
        bool open() override;
        bool isOpen() const override;
        bool readNext(SDK::Interface::IFileSystem::ObjectInfo& item, bool reset = false) override;
        bool close() override;

    private:
        struct Entry {
            std::string name;
            bool        isDir = false;
            size_t      size  = 0;
            uint64_t    created = 0;
        };

        InMemoryFileSystem& mFs;
        std::string         mGivenPath;
        std::string         mCanonicalPath;
        bool                mOpen = false;
        std::vector<Entry>  mEntries;
        size_t              mCursor = 0;

        void snapshot();
    };

    bool mkdir(const char* path) override;
    std::unique_ptr<SDK::Interface::IFile> file(const char* path) override;
    std::unique_ptr<SDK::Interface::IDirectory> dir(const char* path) override;
    bool exist(const char* path) const override;
    bool remove(const char* path) override;
    bool rename(const char* oldPath, const char* newPath) override;
    bool copy(const char* oldPath, const char* newPath) override;
    bool objectInfo(const char* path, ObjectInfo& item) const override;

    bool seedFile(const std::string& path, std::string content);
    std::string readFile(const std::string& path) const;

    static std::string canonicalPath(const std::string& path);
    static std::string parentOf(const std::string& path);
    static std::string baseNameOf(const std::string& path);

    bool fileExistsAt(const std::string& canonical) const;
    bool canHoldFileAt(const std::string& canonical) const;
    bool directoryExists(const std::string& path) const;

    /// Keyed by canonicalPath().
    std::unordered_map<std::string, InMemoryFileEntry> files;

    /// Explicitly created directories only; directoryExists() also counts
    /// those implied by a path beneath them.
    std::set<std::string> directories;

    /// Either spelling of a path, "/a.txt" or "a.txt", reads the same count.
    class PathCounts {
    public:
        size_t& operator[](const std::string& path);
        size_t at(const std::string& path) const;
        size_t count(const std::string& path) const;

    private:
        std::unordered_map<std::string, size_t> mCounts;
    };

    // -- Test instrumentation -------------------------------------------------
    /// Number of successful flush() calls, keyed by file path.
    PathCounts flushCounts;
    /// Currently-open handle count, keyed by file path: a successful open()
    /// increments, close() of an open handle decrements. Destroying a handle
    /// does NOT decrement (mirrors IFile: destructors do not close), so tests
    /// can assert no handle -- and thus no FatFs lock slot -- is leaked.
    PathCounts openHandles;
    /// Total bytes written across all files (successful writes only).
    size_t bytesWritten = 0;
    /// Once bytesWritten reaches this threshold, subsequent write() calls fail
    /// (simulates a storage write error). Defaults to "never fail".
    size_t failWritesAfterBytes = static_cast<size_t>(-1);
    /// When set, the write() that crosses failWritesAfterBytes stores the bytes
    /// up to the threshold before failing (a short write that leaves a torn
    /// record), instead of storing nothing.
    bool tornWriteAtFailure = false;
    /// A write-mode open() targeting a path ending with this suffix fails without
    /// creating/touching the entry (simulates a storage error scoped to one file
    /// kind, e.g. the auxiliary ".json" summary). Empty = never fail.
    std::string failWriteOpenSuffix;
    /// When set, every rename() fails and changes nothing.
    bool failRenames = false;
    /// Fault hook: when set, consulted before an open handle's close() with the
    /// file path; returning false makes that close() fail and leaves the handle
    /// OPEN (FatFs f_close semantics: a sync failure keeps the FIL valid and
    /// its lock-table entry held). Unset = closes never fail.
    std::function<bool(const std::string& path)> closeGate;
    /// Fault hook: when set, consulted before an open handle's flush() with the
    /// file path; returning false makes that flush() fail. Unset = flushes
    /// never fail.
    std::function<bool(const std::string& path)> flushGate;
    /// Fault hook: when set, consulted before a file is removed, with its path;
    /// returning false makes the remove fail and changes nothing. Unset =
    /// removes never fail.
    std::function<bool(const std::string& path)> removeGate;

private:
    uint64_t mNextCreated = 1;
    std::unordered_map<std::string, uint64_t> mDirectoryCreated;

    uint64_t nextCreated() { return mNextCreated++; }
    uint64_t createdForNewDirectory(const std::string& canonical);
};

struct KernelFixture {
    StubSystem system;
    StubLogger logger;
    StubAppMemory memory;
    StubAppComm comm;
    InMemoryFileSystem fileSystem;
    SDK::Kernel kernel;

    KernelFixture();
};

} // namespace SDK::TestSupport
