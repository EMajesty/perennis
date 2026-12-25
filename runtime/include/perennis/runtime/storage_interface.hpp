#pragma once

#include <cstddef>
#include <cstdint>

namespace perennis::runtime {

constexpr size_t kMaxFileNameLen = 64u;
constexpr size_t kMaxFilePathLen = 128u;

enum class StorageStatus : uint8_t {
    Ok = 0,
    NotMounted,
    NotFound,
    IoError,
    EndOfDirectory,
};

struct DirEntry {
    char     name[kMaxFileNameLen];
    uint32_t size_bytes;
    bool     is_directory;
};

/**
 * Minimal synchronous file/directory abstraction.
 * Implemented via libDaisy FatFS on Daisy Seed/Seed3 and POSIX/in-memory on desktop.
 * Must NEVER be called from the real-time audio callback!
 */
class IStorage {
  public:
    virtual ~IStorage() = default;

    virtual bool IsMounted() const = 0;

    /** Directory listing (single active scan at a time) */
    virtual StorageStatus OpenDir(const char* path) = 0;
    virtual StorageStatus NextDirEntry(DirEntry& out_entry) = 0;
    virtual void          CloseDir() = 0;

    /** File reading (single active file handle at a time) */
    virtual StorageStatus OpenFileRead(const char* path, uint32_t& out_size) = 0;
    virtual StorageStatus ReadFile(void* dst, size_t bytes, size_t& out_read) = 0;
    virtual void          CloseFile() = 0;
};

} // namespace perennis::runtime
