#include "platform/windows/quick_search/file_search_engine.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <deque>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <utility>

namespace lume::platform::windows {
namespace {

// ---- Everything 1.4 / 1.5a official Win32 IPC protocol constants & wire structs ----
constexpr wchar_t kEverythingIpcClass14[] = L"EVERYTHING_TASKBAR_NOTIFICATION";
constexpr wchar_t kEverythingIpcClass15[] = L"EVERYTHING_TASKBAR_NOTIFICATION_(1.5a)";

constexpr WPARAM kEvIpcIsDbLoaded = 409;
constexpr ULONG_PTR kEvIpcCopyDataQuery2W = 18;

constexpr DWORD kEvIpcQuery2RequestName = 0x00000001u;
constexpr DWORD kEvIpcQuery2RequestPath = 0x00000002u;
constexpr DWORD kEvIpcQuery2RequestSize = 0x00000010u;
constexpr DWORD kEvIpcQuery2RequestDateModified = 0x00000040u;

constexpr DWORD kEvIpcSortRunCountDescending = 26u;
constexpr DWORD kEvIpcSortDateModifiedDescending = 14u;
constexpr DWORD kEvIpcSortNameAscending = 1u;

constexpr DWORD kEvIpcFolderFlag = 0x00000001u;
constexpr DWORD kEvIpcDriveFlag = 0x00000002u;

#pragma pack(push, 1)
struct EverythingIpcQuery2 {
    DWORD reply_hwnd;
    DWORD reply_copydata_message;
    DWORD search_flags;
    DWORD offset;
    DWORD max_results;
    DWORD request_flags;
    DWORD sort_type;
};

struct EverythingIpcItem2 {
    DWORD flags;
    DWORD data_offset;
};

struct EverythingIpcList2 {
    DWORD totitems;
    DWORD numitems;
    DWORD offset;
    DWORD request_flags;
    DWORD sort_type;
};
#pragma pack(pop)

constexpr std::size_t kMaxLocalIndexItems = 220000;
constexpr UINT kIpcReplyToken = 0x4C554D45u;  // 'LUME'

std::wstring ToLowerWide(std::wstring_view input) {
    std::wstring out(input.size(), L'\0');
    for (std::size_t i = 0; i < input.size(); ++i) {
        out[i] = static_cast<wchar_t>(std::towlower(input[i]));
    }
    return out;
}

std::wstring TrimWide(std::wstring_view input) {
    std::size_t s = 0;
    while (s < input.size() && std::iswspace(input[s])) ++s;
    std::size_t e = input.size();
    while (e > s && std::iswspace(input[e - 1])) --e;
    return std::wstring(input.substr(s, e - s));
}

std::vector<std::wstring> SplitTokens(std::wstring_view text) {
    std::vector<std::wstring> tokens;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::iswspace(text[i])) ++i;
        if (i >= text.size()) break;
        const std::size_t start = i;
        while (i < text.size() && !std::iswspace(text[i])) ++i;
        tokens.emplace_back(ToLowerWide(text.substr(start, i - start)));
    }
    return tokens;
}

bool HasAppExtension(std::wstring_view lowerName) {
    auto endsWith = [&](std::wstring_view ext) {
        return lowerName.size() >= ext.size() &&
               lowerName.compare(lowerName.size() - ext.size(), ext.size(), ext) == 0;
    };
    return endsWith(L".exe") || endsWith(L".lnk") || endsWith(L".msi") ||
           endsWith(L".bat") || endsWith(L".cmd") || endsWith(L".ps1") ||
           endsWith(L".appref-ms");
}

bool ShouldSkipDirectoryName(std::wstring_view lowerName) {
    return lowerName == L"$recycle.bin" || lowerName == L"system volume information" ||
           lowerName == L"winsxs" || lowerName == L"servicing" || lowerName == L"installer" ||
           lowerName == L"node_modules" || lowerName == L".git" || lowerName == L".vs" ||
           lowerName == L"__pycache__" || lowerName == L"cmakefiles" || lowerName == L"temp" ||
           lowerName == L"tmp" || lowerName == L"cache" || lowerName == L"code cache" ||
           lowerName == L"gpucache" || lowerName == L"msocache" || lowerName == L"perflogs" ||
           lowerName == L"recovery" || lowerName == L"windowsapps";
}

HWND FindEverythingWindow() {
    if (const HWND h14 = FindWindowW(kEverythingIpcClass14, nullptr)) return h14;
    return FindWindowW(kEverythingIpcClass15, nullptr);
}

bool IsEverythingDbLoaded(HWND evHwnd) {
    if (!evHwnd) return false;
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(evHwnd, WM_USER, kEvIpcIsDbLoaded, 0, SMTO_ABORTIFHUNG, 150, &result)) {
        return false;
    }
    return result != 0;
}

struct IpcReplyBuffer {
    bool received = false;
    std::uint32_t totalMatches = 0;
    std::vector<FileSearchItem> items;
};

void ParseEverythingList2(const std::byte *bytes, std::size_t size, IpcReplyBuffer &out) {
    if (!bytes || size < sizeof(EverythingIpcList2)) return;
    EverythingIpcList2 header{};
    std::memcpy(&header, bytes, sizeof(header));
    out.totalMatches = header.totitems;

    const std::size_t itemsOffset = sizeof(EverythingIpcList2);
    const std::size_t maxCount = std::min<std::size_t>(header.numitems, 512u);
    if (itemsOffset + maxCount * sizeof(EverythingIpcItem2) > size) return;

    out.items.reserve(maxCount);
    for (std::size_t i = 0; i < maxCount; ++i) {
        EverythingIpcItem2 meta{};
        std::memcpy(&meta, bytes + itemsOffset + i * sizeof(EverythingIpcItem2), sizeof(meta));
        std::size_t cursor = meta.data_offset;
        if (cursor >= size) continue;

        auto readLenPrefixedWide = [&](std::wstring &dest) -> bool {
            if (cursor + sizeof(DWORD) > size) return false;
            DWORD len = 0;
            std::memcpy(&len, bytes + cursor, sizeof(DWORD));
            cursor += sizeof(DWORD);
            const std::size_t byteLen = static_cast<std::size_t>(len) * sizeof(wchar_t);
            // Everything appends a null terminator after the UTF-16 code units.
            if (cursor + byteLen + sizeof(wchar_t) > size) return false;
            dest.assign(reinterpret_cast<const wchar_t *>(bytes + cursor), len);
            cursor += byteLen + sizeof(wchar_t);
            return true;
        };

        FileSearchItem item;
        item.isFolder = (meta.flags & (kEvIpcFolderFlag | kEvIpcDriveFlag)) != 0;
        if (!readLenPrefixedWide(item.name)) continue;
        if (!readLenPrefixedWide(item.directory)) continue;

        if (cursor + sizeof(std::uint64_t) <= size) {
            std::int64_t rawSize = 0;
            std::memcpy(&rawSize, bytes + cursor, sizeof(rawSize));
            if (rawSize > 0) item.sizeBytes = static_cast<std::uint64_t>(rawSize);
            cursor += sizeof(std::uint64_t);
        }
        if (cursor + sizeof(std::uint64_t) <= size) {
            std::memcpy(&item.modifiedFileTime, bytes + cursor, sizeof(std::uint64_t));
            cursor += sizeof(std::uint64_t);
        }

        if (item.directory.empty()) {
            item.fullPath = item.name;
        } else if (item.directory.back() == L'\\') {
            item.fullPath = item.directory + item.name;
        } else {
            item.fullPath = item.directory + L"\\" + item.name;
        }
        out.items.push_back(std::move(item));
    }
    out.received = true;
}

LRESULT CALLBACK IpcReplyWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_COPYDATA) {
        const auto *cds = reinterpret_cast<const COPYDATASTRUCT *>(lparam);
        auto *reply = reinterpret_cast<IpcReplyBuffer *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (cds && reply && cds->dwData == kIpcReplyToken && cds->lpData && cds->cbData > 0) {
            ParseEverythingList2(static_cast<const std::byte *>(cds->lpData), cds->cbData, *reply);
            return TRUE;
        }
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

int FuzzySubsequenceScore(std::wstring_view haystack, std::wstring_view needle) {
    if (needle.empty() || needle.size() > haystack.size()) return 0;
    std::size_t hi = 0;
    int consecutive = 0;
    int score = 0;
    for (std::size_t ni = 0; ni < needle.size(); ++ni) {
        const wchar_t ch = needle[ni];
        bool found = false;
        while (hi < haystack.size()) {
            if (haystack[hi] == ch) {
                found = true;
                if (hi == 0 || haystack[hi - 1] == L' ' || haystack[hi - 1] == L'_' ||
                    haystack[hi - 1] == L'-' || haystack[hi - 1] == L'.') {
                    score += 18;
                } else {
                    score += 6;
                }
                score += consecutive * 5;
                ++consecutive;
                ++hi;
                break;
            }
            consecutive = 0;
            ++hi;
        }
        if (!found) return 0;
    }
    return score;
}

int RankResultItem(const FileSearchItem &item, const std::vector<std::wstring> &tokens) {
    const auto lowerName = ToLowerWide(item.name);
    const auto lowerDir = ToLowerWide(item.directory);
    int score = 0;
    if (tokens.empty()) {
        score = item.isFolder ? 20 : (HasAppExtension(lowerName) ? 35 : 10);
    } else {
        for (const auto &tok : tokens) {
            if (tok.empty() || tok.find(L':') != std::wstring::npos) continue;
            const auto pos = lowerName.find(tok);
            if (pos != std::wstring::npos) {
                if (lowerName == tok) score += 260;
                else if (pos == 0) score += 160;
                else if (pos > 0 && (lowerName[pos - 1] == L' ' || lowerName[pos - 1] == L'_' || lowerName[pos - 1] == L'-')) score += 110;
                else score += 75;
            } else if (const int fuzzy = FuzzySubsequenceScore(lowerName, tok); fuzzy > 0) {
                score += 40 + std::min(fuzzy, 60);
            } else if (lowerDir.find(tok) != std::wstring::npos) {
                score += 15;
            }
        }
    }
    if (HasAppExtension(lowerName)) score += 18;
    if (item.isFolder) score += 10;
    // Gently deprioritize deep OS/cache/build internals so user files surface first.
    if (lowerDir.rfind(L"c:\\windows\\", 0) == 0 || lowerDir.find(L"\\appdata\\") != std::wstring::npos ||
        lowerDir.find(L"\\node_modules\\") != std::wstring::npos || lowerDir.find(L"\\winsxs\\") != std::wstring::npos ||
        lowerDir.find(L"\\$recycle.bin") != std::wstring::npos) {
        score -= 45;
    }
    score -= static_cast<int>(std::min<std::size_t>(item.name.size(), 60u)) / 5;
    return score;
}

bool QueryEverythingIpc(const std::wstring &rawQuery, FileSearchFilter filter, std::uint32_t maxResults,
                        FileSearchResult &outResult) {
    const HWND evHwnd = FindEverythingWindow();
    if (!evHwnd || !IsEverythingDbLoaded(evHwnd)) return false;

    std::wstring trimmed = TrimWide(rawQuery);
    std::wstring query = trimmed;
    if (filter == FileSearchFilter::Folders) {
        query = query.empty() ? L"folder:" : (L"folder: " + query);
    } else if (filter == FileSearchFilter::Files) {
        query = query.empty() ? L"file:" : (L"file: " + query);
    } else if (filter == FileSearchFilter::Apps) {
        constexpr wchar_t kAppExt[] = L"ext:exe;lnk;msi;bat;cmd;ps1";
        query = query.empty() ? std::wstring(kAppExt) : (std::wstring(kAppExt) + L" " + query);
    }

    static std::atomic<bool> classRegistered{false};
    constexpr wchar_t kReplyClass[] = L"LumeEverythingIpcReply";
    if (!classRegistered.exchange(true)) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = IpcReplyWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kReplyClass;
        RegisterClassW(&wc);
    }

    IpcReplyBuffer reply;
    // Use a regular hidden top-level window (not HWND_MESSAGE) and explicitly allow WM_COPYDATA.
    const HWND replyHwnd = CreateWindowExW(0, kReplyClass, L"", 0, 0, 0, 0, 0,
                                           nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!replyHwnd) return false;
    ChangeWindowMessageFilterEx(replyHwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    SetWindowLongPtrW(replyHwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&reply));

    const DWORD clampedMax = std::clamp<DWORD>(maxResults, 1u, 200u);
    const DWORD fetchCount = std::min<DWORD>(240u, std::max<DWORD>(clampedMax * 3u, 120u));
    const std::size_t queryChars = query.size() + 1;
    std::vector<std::byte> packet(sizeof(EverythingIpcQuery2) + queryChars * sizeof(wchar_t));
    EverythingIpcQuery2 q{};
    q.reply_hwnd = static_cast<DWORD>(reinterpret_cast<std::uintptr_t>(replyHwnd));
    q.reply_copydata_message = kIpcReplyToken;
    q.search_flags = 0;
    q.offset = 0;
    q.max_results = fetchCount;
    q.request_flags = kEvIpcQuery2RequestName | kEvIpcQuery2RequestPath |
                      kEvIpcQuery2RequestSize | kEvIpcQuery2RequestDateModified;
    q.sort_type = trimmed.empty() ? kEvIpcSortRunCountDescending : kEvIpcSortDateModifiedDescending;

    std::memcpy(packet.data(), &q, sizeof(q));
    std::memcpy(packet.data() + sizeof(q), query.c_str(), queryChars * sizeof(wchar_t));

    COPYDATASTRUCT cds{};
    cds.dwData = kEvIpcCopyDataQuery2W;
    cds.cbData = static_cast<DWORD>(packet.size());
    cds.lpData = packet.data();

    DWORD_PTR sendResult = 0;
    const auto t0 = std::chrono::steady_clock::now();
    const LRESULT sent = SendMessageTimeoutW(evHwnd, WM_COPYDATA, reinterpret_cast<WPARAM>(replyHwnd),
                                             reinterpret_cast<LPARAM>(&cds), SMTO_ABORTIFHUNG, 600, &sendResult);

    if (sent && !reply.received) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        MSG msg{};
        while (!reply.received && std::chrono::steady_clock::now() < deadline) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!reply.received) MsgWaitForMultipleObjectsEx(0, nullptr, 5, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }
    const auto t1 = std::chrono::steady_clock::now();
    DestroyWindow(replyHwnd);

    if (!reply.received) return false;

    // Re-rank fetched candidates so exact/prefix/user files rise above deep system noise.
    if (!trimmed.empty() && reply.items.size() > 1) {
        const auto tokens = SplitTokens(trimmed);
        std::vector<std::pair<int, std::size_t>> scored;
        scored.reserve(reply.items.size());
        for (std::size_t i = 0; i < reply.items.size(); ++i) {
            scored.emplace_back(RankResultItem(reply.items[i], tokens), i);
        }
        const std::size_t keep = std::min<std::size_t>(reply.items.size(), clampedMax);
        std::partial_sort(scored.begin(), scored.begin() + static_cast<std::ptrdiff_t>(keep), scored.end(),
                          [&](const auto &a, const auto &b) {
                              if (a.first != b.first) return a.first > b.first;
                              return reply.items[a.second].modifiedFileTime > reply.items[b.second].modifiedFileTime;
                          });
        std::vector<FileSearchItem> ranked;
        ranked.reserve(keep);
        for (std::size_t i = 0; i < keep; ++i) {
            ranked.push_back(std::move(reply.items[scored[i].second]));
        }
        reply.items = std::move(ranked);
    } else if (reply.items.size() > clampedMax) {
        reply.items.resize(clampedMax);
    }

    outResult.items = std::move(reply.items);
    outResult.totalMatches = reply.totalMatches;
    outResult.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    outResult.engine = "everything";
    outResult.everythingAvailable = true;
    return true;
}

// ---- Custom lazy C++ fast local index fallback (zero Windows Search) ----
struct LocalEntry {
    std::wstring name;
    std::wstring lowerName;
    std::wstring directory;
    std::wstring lowerDir;
    bool isFolder = false;
    std::uint64_t sizeBytes = 0;
    std::uint64_t modifiedFileTime = 0;
};

void AddKnownFolder(REFKNOWNFOLDERID id, std::vector<std::wstring> &roots) {
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)) && path) {
        roots.emplace_back(path);
        CoTaskMemFree(path);
    }
}

std::vector<std::wstring> CollectLocalRoots(const std::vector<std::wstring> &extraRoots) {
    std::vector<std::wstring> raw;
    // Highest-priority user & launcher folders first so results appear within milliseconds.
    AddKnownFolder(FOLDERID_Desktop, raw);
    AddKnownFolder(FOLDERID_Downloads, raw);
    AddKnownFolder(FOLDERID_Documents, raw);
    AddKnownFolder(FOLDERID_StartMenu, raw);
    AddKnownFolder(FOLDERID_CommonStartMenu, raw);
    AddKnownFolder(FOLDERID_Pictures, raw);
    AddKnownFolder(FOLDERID_Videos, raw);
    AddKnownFolder(FOLDERID_Music, raw);
    AddKnownFolder(FOLDERID_Profile, raw);
    for (const auto &extra : extraRoots) {
        if (!extra.empty()) raw.push_back(extra);
    }
    // Also add fixed non-system drives (D:, E:, etc.) and C: top levels.
    const DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(drives & (1u << i))) continue;
        wchar_t root[4] = {static_cast<wchar_t>(L'A' + i), L':', L'\\', L'\0'};
        if (GetDriveTypeW(root) == DRIVE_FIXED) {
            raw.emplace_back(root);
        }
    }

    std::vector<std::wstring> unique;
    std::set<std::wstring> seen;
    for (auto &r : raw) {
        while (r.size() > 3 && r.back() == L'\\') r.pop_back();
        const auto key = ToLowerWide(r);
        if (!key.empty() && seen.insert(key).second) unique.push_back(std::move(r));
    }
    return unique;
}

}  // namespace

struct FileSearchEngine::Impl {
    std::atomic<bool> preferEverything{true};
    std::atomic<bool> stop{false};

    std::mutex configMutex;
    std::vector<std::wstring> extraRoots;

    // Lazy local index state (only allocated when fallback is actually needed).
    std::mutex indexMutex;
    std::vector<LocalEntry> entries;
    std::atomic<bool> indexStarted{false};
    std::atomic<bool> indexComplete{false};
    std::thread indexThread;

    ~Impl() { Shutdown(); }

    void Shutdown() {
        stop = true;
        if (indexThread.joinable()) indexThread.join();
    }

    void EnsureLocalIndexStarted() {
        if (indexStarted.exchange(true)) return;
        std::vector<std::wstring> extra;
        {
            std::lock_guard lock(configMutex);
            extra = extraRoots;
        }
        indexThread = std::thread([this, extra = std::move(extra)] {
            BuildLocalIndex(extra);
        });
    }

    void BuildLocalIndex(const std::vector<std::wstring> &extra) {
        const auto roots = CollectLocalRoots(extra);
        struct QueueItem {
            std::wstring path;
            int depth = 0;
        };
        std::deque<QueueItem> queue;
        std::set<std::wstring> visitedDirs;
        for (const auto &r : roots) {
            const auto key = ToLowerWide(r);
            if (visitedDirs.insert(key).second) queue.push_back({r, 0});
        }

        std::vector<LocalEntry> batch;
        batch.reserve(1024);
        std::size_t totalIndexed = 0;

        auto flushBatch = [&] {
            if (batch.empty()) return;
            std::lock_guard lock(indexMutex);
            entries.insert(entries.end(), std::make_move_iterator(batch.begin()),
                           std::make_move_iterator(batch.end()));
            batch.clear();
        };

        while (!stop && !queue.empty() && totalIndexed < kMaxLocalIndexItems) {
            auto current = std::move(queue.front());
            queue.pop_front();

            // Limit recursion depth on C:\ root to avoid huge system trees while still scanning user/data drives deeply.
            const auto lowerCur = ToLowerWide(current.path);
            const bool isWindowsTree = lowerCur.rfind(L"c:\\windows", 0) == 0 ||
                                       lowerCur.rfind(L"c:\\programdata", 0) == 0;
            const int maxDepth = isWindowsTree ? 2 : 7;
            if (current.depth > maxDepth) continue;

            std::wstring pattern = current.path;
            if (!pattern.empty() && pattern.back() != L'\\') pattern.push_back(L'\\');
            pattern.push_back(L'*');

            WIN32_FIND_DATAW fd{};
            HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd,
                                            FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (hFind == INVALID_HANDLE_VALUE) continue;

            do {
                if (stop) break;
                const wchar_t *fname = fd.cFileName;
                if (fname[0] == L'.' && (fname[1] == L'\0' || (fname[1] == L'.' && fname[2] == L'\0'))) continue;

                const bool isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                const bool isReparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                std::wstring name(fname);
                std::wstring lowerName = ToLowerWide(name);

                if (isDir && ShouldSkipDirectoryName(lowerName)) continue;

                LocalEntry entry;
                entry.name = std::move(name);
                entry.lowerName = std::move(lowerName);
                entry.directory = current.path;
                entry.lowerDir = lowerCur;
                entry.isFolder = isDir;
                entry.sizeBytes = (static_cast<std::uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
                entry.modifiedFileTime =
                    (static_cast<std::uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                    fd.ftLastWriteTime.dwLowDateTime;

                if (isDir && !isReparse && current.depth < maxDepth) {
                    std::wstring childPath = current.path;
                    if (!childPath.empty() && childPath.back() != L'\\') childPath.push_back(L'\\');
                    childPath += entry.name;
                    const auto childKey = ToLowerWide(childPath);
                    if (visitedDirs.insert(childKey).second) {
                        queue.push_back({std::move(childPath), current.depth + 1});
                    }
                }

                batch.push_back(std::move(entry));
                ++totalIndexed;
                const std::size_t flushThreshold = totalIndexed < 512 ? 64u : 1024u;
                if (batch.size() >= flushThreshold) flushBatch();
            } while (!stop && totalIndexed < kMaxLocalIndexItems && FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }
        flushBatch();
        indexComplete = true;
    }

    FileSearchResult SearchLocal(const std::wstring &rawQuery, FileSearchFilter filter, std::uint32_t maxResults) {
        EnsureLocalIndexStarted();
        const auto t0 = std::chrono::steady_clock::now();
        const auto tokens = SplitTokens(rawQuery);

        struct Scored {
            std::size_t idx = 0;
            int score = 0;
        };
        std::vector<Scored> matches;
        std::size_t totalIndexed = 0;
        std::vector<FileSearchItem> outItems;

        {
            std::lock_guard lock(indexMutex);
            totalIndexed = entries.size();
            matches.reserve(std::min<std::size_t>(entries.size(), 1024u));
            for (std::size_t i = 0; i < entries.size(); ++i) {
                const auto &e = entries[i];
                if (filter == FileSearchFilter::Folders && !e.isFolder) continue;
                if (filter == FileSearchFilter::Files && e.isFolder) continue;
                if (filter == FileSearchFilter::Apps && (e.isFolder || !HasAppExtension(e.lowerName))) continue;

                int score = 0;
                if (tokens.empty()) {
                    score = e.isFolder ? 20 : (HasAppExtension(e.lowerName) ? 30 : 10);
                } else {
                    bool allMatch = true;
                    for (const auto &tok : tokens) {
                        const auto namePos = e.lowerName.find(tok);
                        if (namePos != std::wstring::npos) {
                            if (namePos == 0) score += (e.lowerName == tok ? 200 : 120);
                            else score += 60;
                        } else if (const int fuzzy = FuzzySubsequenceScore(e.lowerName, tok); fuzzy > 0) {
                            score += 30 + std::min(fuzzy, 50);
                        } else if (e.lowerDir.find(tok) != std::wstring::npos) {
                            score += 15;
                        } else {
                            allMatch = false;
                            break;
                        }
                    }
                    if (!allMatch) continue;
                    if (HasAppExtension(e.lowerName)) score += 12;
                    if (e.isFolder) score += 8;
                    score -= static_cast<int>(std::min<std::size_t>(e.name.size(), 60u)) / 4;
                }
                matches.push_back({i, score});
            }

            const std::size_t keep = std::min<std::size_t>(matches.size(), std::clamp<std::uint32_t>(maxResults, 1u, 200u));
            std::partial_sort(matches.begin(), matches.begin() + static_cast<std::ptrdiff_t>(keep), matches.end(),
                              [&](const Scored &a, const Scored &b) {
                                  if (a.score != b.score) return a.score > b.score;
                                  return entries[a.idx].modifiedFileTime > entries[b.idx].modifiedFileTime;
                              });

            outItems.reserve(keep);
            for (std::size_t k = 0; k < keep; ++k) {
                const auto &e = entries[matches[k].idx];
                FileSearchItem item;
                item.name = e.name;
                item.directory = e.directory;
                item.fullPath = (!e.directory.empty() && e.directory.back() == L'\\')
                                    ? (e.directory + e.name)
                                    : (e.directory + L"\\" + e.name);
                item.isFolder = e.isFolder;
                item.sizeBytes = e.sizeBytes;
                item.modifiedFileTime = e.modifiedFileTime;
                outItems.push_back(std::move(item));
            }
        }

        const auto t1 = std::chrono::steady_clock::now();
        FileSearchResult res;
        res.items = std::move(outItems);
        res.totalMatches = static_cast<std::uint32_t>(matches.size());
        res.elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        res.engine = indexComplete.load() ? "local" : "local-indexing";
        res.localIndexedCount = totalIndexed;
        res.everythingAvailable = false;
        return res;
    }
};

FileSearchEngine::FileSearchEngine() : impl_(std::make_unique<Impl>()) {}
FileSearchEngine::~FileSearchEngine() = default;

void FileSearchEngine::SetPreferEverything(bool prefer) { impl_->preferEverything = prefer; }

void FileSearchEngine::SetExtraLocalRoots(std::vector<std::wstring> roots) {
    std::lock_guard lock(impl_->configMutex);
    impl_->extraRoots = std::move(roots);
}

void FileSearchEngine::Shutdown() { impl_->Shutdown(); }

bool FileSearchEngine::IsEverythingReady() const {
    const HWND h = FindEverythingWindow();
    return h && IsEverythingDbLoaded(h);
}

FileSearchResult FileSearchEngine::Search(const std::wstring &query, FileSearchFilter filter, std::uint32_t maxResults) {
    if (impl_->preferEverything.load()) {
        FileSearchResult evResult;
        if (QueryEverythingIpc(query, filter, maxResults, evResult)) {
            return evResult;
        }
    }
    return impl_->SearchLocal(query, filter, maxResults);
}

}  // namespace lume::platform::windows
