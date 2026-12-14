#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows {

enum class FileSearchFilter {
    All = 0,
    Folders = 1,
    Files = 2,
    Apps = 3,
};

struct FileSearchItem {
    std::wstring name;
    std::wstring directory;
    std::wstring fullPath;
    bool isFolder = false;
    std::uint64_t sizeBytes = 0;
    std::uint64_t modifiedFileTime = 0;
};

struct FileSearchResult {
    std::vector<FileSearchItem> items;
    std::uint32_t totalMatches = 0;
    double elapsedMs = 0.0;
    std::string engine;  // "everything", "local", "local-indexing"
    std::size_t localIndexedCount = 0;
    bool everythingAvailable = false;
};

// Dual-engine fast file search:
//   1. Primary: Native Win32 Everything IPC (WM_COPYDATA / EVERYTHING_IPC_QUERY2), 1-5ms across all drives.
//   2. Fallback: Custom lazy multi-threaded C++ in-memory index using FindFirstFileExW(LARGE_FETCH),
//      completely bypassing Windows Search. Consumes zero memory/CPU while Everything is running.
class FileSearchEngine final {
  public:
    FileSearchEngine();
    ~FileSearchEngine();

    FileSearchEngine(const FileSearchEngine &) = delete;
    FileSearchEngine &operator=(const FileSearchEngine &) = delete;

    void SetPreferEverything(bool prefer);
    void SetExtraLocalRoots(std::vector<std::wstring> roots);
    void Shutdown();

    bool IsEverythingReady() const;

    // Executes a synchronous search (intended to be called from a dedicated worker thread).
    FileSearchResult Search(const std::wstring &query, FileSearchFilter filter, std::uint32_t maxResults = 80);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows
