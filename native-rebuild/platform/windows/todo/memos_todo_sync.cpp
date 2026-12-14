#include "platform/windows/todo/memos_todo_sync.h"

#include "apps/shell/todo_session.h"
#include "core/calendar/calendar_date.h"
#include "core/todo/ddl_metadata.h"
#include "core/todo/todo_time.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/todo/windows_local_time.h"
#include "vendor/nlohmann/json.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace lume::platform::windows {
namespace {

using Json = nlohmann::json;
namespace fs = std::filesystem;

constexpr std::size_t kMaxHttpResponseBytes = 8 * 1024 * 1024;
constexpr std::size_t kMaxTitleBytes = 400;
constexpr std::size_t kMaxNotesBytes = 2000;

std::wstring Utf8ToWide(std::string_view input) {
    if (input.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring output(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), output.data(), needed);
    return output;
}

std::string Trim(std::string_view value) {
    std::size_t start = 0;
    while (start < value.size() && (value[start] == ' ' || value[start] == '\t' || value[start] == '\r' || value[start] == '\n'))
        ++start;
    std::size_t end = value.size();
    while (end > start && (value[end - 1] == ' ' || value[end - 1] == '\t' || value[end - 1] == '\r' || value[end - 1] == '\n'))
        --end;
    return std::string(value.substr(start, end - start));
}

std::string AsciiLower(std::string_view value) {
    std::string out(value.size(), '\0');
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto ch = static_cast<unsigned char>(value[i]);
        out[i] = static_cast<char>(std::tolower(ch));
    }
    return out;
}

std::string StripLeadingHash(std::string_view tag) {
    auto cleaned = Trim(tag);
    while (!cleaned.empty() && cleaned.front() == '#') cleaned.erase(cleaned.begin());
    return cleaned;
}

std::string TruncateUtf8(std::string value, std::size_t maxBytes) {
    if (value.size() <= maxBytes) return value;
    std::size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(value[cut]) & 0xC0) == 0x80) --cut;
    value.resize(cut);
    return value;
}

std::vector<std::string> SplitLines(std::string_view text) {
    std::vector<std::string> lines;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const auto nl = text.find('\n', pos);
        std::string_view line = nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        lines.emplace_back(line);
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    return lines;
}

std::string JoinLines(const std::vector<std::string> &lines) {
    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i) out.push_back('\n');
        out += lines[i];
    }
    return out;
}

std::string UrlEncodeComponent(std::string_view input) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size() * 3);
    for (const unsigned char ch : input) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%');
            out.push_back(kHex[ch >> 4]);
            out.push_back(kHex[ch & 0x0F]);
        }
    }
    return out;
}

bool IsTagDelimiter(unsigned char ch) {
    return ch <= 0x20 || ch == ',' || ch == ';' || ch == ')' || ch == ']' || ch == '}' || ch == '>' || ch == '"';
}

bool TagMatchesFilter(std::string_view candidate, const std::vector<std::string> &filters) {
    const auto cand = AsciiLower(StripLeadingHash(candidate));
    if (cand.empty()) return false;
    for (const auto &rawFilter : filters) {
        const auto filter = AsciiLower(StripLeadingHash(rawFilter));
        if (filter.empty()) continue;
        if (cand == filter) return true;
        if (cand.size() > filter.size() && cand.compare(0, filter.size(), filter) == 0 && cand[filter.size()] == '/')
            return true;
    }
    return false;
}

std::vector<std::string> ExtractInlineTags(std::string_view text) {
    std::vector<std::string> tags;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '#') continue;
        if (i > 0 && !IsTagDelimiter(static_cast<unsigned char>(text[i - 1]))) continue;
        if (i + 1 >= text.size() || IsTagDelimiter(static_cast<unsigned char>(text[i + 1])) || text[i + 1] == '#')
            continue;
        std::size_t end = i + 1;
        while (end < text.size() && !IsTagDelimiter(static_cast<unsigned char>(text[end]))) ++end;
        tags.emplace_back(text.substr(i + 1, end - i - 1));
        i = end;
    }
    return tags;
}

std::string StripConfiguredTags(std::string_view text, const std::vector<std::string> &filters) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '#' && (i == 0 || IsTagDelimiter(static_cast<unsigned char>(text[i - 1])))) {
            std::size_t end = i + 1;
            while (end < text.size() && !IsTagDelimiter(static_cast<unsigned char>(text[end]))) ++end;
            const auto tag = text.substr(i + 1, end - i - 1);
            if (!tag.empty() && (TagMatchesFilter(tag, filters) || AsciiLower(tag).rfind("due/", 0) == 0)) {
                i = end;
                while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
                continue;
            }
        }
        out.push_back(text[i]);
        ++i;
    }
    return Trim(out);
}

std::string StripMarkdownInline(std::string_view input) {
    std::string s = Trim(input);
    // Strip leading blockquote '>' or ATX heading '### ' (but never '#tag').
    while (!s.empty() && s.front() == '>') {
        s.erase(0, 1);
        s = Trim(s);
    }
    {
        std::size_t hashes = 0;
        while (hashes < s.size() && hashes < 6 && s[hashes] == '#') ++hashes;
        if (hashes > 0 && hashes < s.size() && (s[hashes] == ' ' || s[hashes] == '\t')) {
            s = Trim(std::string_view(s).substr(hashes));
        }
    }
    // Convert [label](url) -> label.
    for (;;) {
        const auto openB = s.find('[');
        if (openB == std::string::npos) break;
        const auto closeB = s.find("](", openB + 1);
        if (closeB == std::string::npos) break;
        const auto closeP = s.find(')', closeB + 2);
        if (closeP == std::string::npos) break;
        const std::string label = s.substr(openB + 1, closeB - openB - 1);
        s.replace(openB, closeP - openB + 1, label);
    }
    // Unwrap paired delimiters: **, __, ~~, `
    auto unwrapPaired = [](std::string &text, std::string_view delim) {
        std::size_t pos = 0;
        while ((pos = text.find(delim, pos)) != std::string::npos) {
            const auto close = text.find(delim, pos + delim.size());
            if (close == std::string::npos) break;
            if (close > pos + delim.size()) {
                text.erase(close, delim.size());
                text.erase(pos, delim.size());
                pos = close - delim.size();
            } else {
                pos = close + delim.size();
            }
        }
    };
    unwrapPaired(s, "***");
    unwrapPaired(s, "**");
    unwrapPaired(s, "__");
    unwrapPaired(s, "~~");
    unwrapPaired(s, "`");
    // Unwrap single *italic* only when non-space inside.
    {
        std::size_t pos = 0;
        while ((pos = s.find('*', pos)) != std::string::npos) {
            const auto close = s.find('*', pos + 1);
            if (close == std::string::npos) break;
            if (close > pos + 1 && s[pos + 1] != ' ' && s[close - 1] != ' ') {
                s.erase(close, 1);
                s.erase(pos, 1);
                pos = close - 1;
            } else {
                pos = close + 1;
            }
        }
    }
    return Trim(s);
}

std::string CleanDisplayText(std::string_view text, const std::vector<std::string> &filters) {
    return StripMarkdownInline(StripConfiguredTags(text, filters));
}

struct CheckboxMatch {
    std::string indent;
    char bullet = '-';
    bool completed = false;
    std::string body;
};

std::optional<CheckboxMatch> ParseCheckboxLine(std::string_view line) {
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    if (i + 5 > line.size()) return std::nullopt;
    const char bullet = line[i];
    if (bullet != '-' && bullet != '*' && bullet != '+') return std::nullopt;
    if (line[i + 1] != ' ' || line[i + 2] != '[') return std::nullopt;
    const char mark = line[i + 3];
    if (mark != ' ' && mark != 'x' && mark != 'X') return std::nullopt;
    if (line[i + 4] != ']') return std::nullopt;
    if (i + 5 < line.size() && line[i + 5] != ' ' && line[i + 5] != '\t') return std::nullopt;
    CheckboxMatch match;
    match.indent = std::string(line.substr(0, i));
    match.bullet = bullet;
    match.completed = (mark == 'x' || mark == 'X');
    match.body = i + 5 < line.size() ? Trim(line.substr(i + 5)) : std::string{};
    return match;
}

std::string NormalizeMemoName(std::string_view raw) {
    auto s = Trim(raw);
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    if (s.rfind("memos/", 0) == 0) return s;
    if (!s.empty()) return "memos/" + s;
    return {};
}

bool IsDirectLanHost(std::string_view host) {
    const auto lower = AsciiLower(host);
    if (lower == "localhost" || lower == "::1") return true;
    if (lower.rfind("127.", 0) == 0 || lower.rfind("10.", 0) == 0 || lower.rfind("100.", 0) == 0 ||
        lower.rfind("192.168.", 0) == 0 || lower.rfind("26.", 0) == 0)
        return true;
    if (lower.rfind("172.", 0) == 0) {
        int second = 0;
        if (std::sscanf(lower.c_str() + 4, "%d", &second) == 1 && second >= 16 && second <= 31) return true;
    }
    return false;
}

struct ParsedUrl {
    bool https = false;
    std::string host;
    INTERNET_PORT port = 80;
    std::string basePath;
};

std::optional<ParsedUrl> ParseBaseUrl(std::string_view raw) {
    auto url = Trim(raw);
    if (url.empty()) return std::nullopt;
    ParsedUrl out;
    if (url.rfind("https://", 0) == 0) {
        out.https = true;
        out.port = 443;
        url.erase(0, 8);
    } else if (url.rfind("http://", 0) == 0) {
        out.https = false;
        out.port = 80;
        url.erase(0, 7);
    } else {
        return std::nullopt;
    }
    const auto slash = url.find('/');
    std::string authority = slash == std::string::npos ? url : url.substr(0, slash);
    if (slash != std::string::npos) {
        out.basePath = url.substr(slash);
        while (!out.basePath.empty() && out.basePath.back() == '/') out.basePath.pop_back();
    }
    if (authority.empty()) return std::nullopt;
    const auto colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(']') == std::string::npos) {
        out.host = authority.substr(0, colon);
        try {
            const int parsedPort = std::stoi(authority.substr(colon + 1));
            if (parsedPort <= 0 || parsedPort > 65535) return std::nullopt;
            out.port = static_cast<INTERNET_PORT>(parsedPort);
        } catch (...) {
            return std::nullopt;
        }
    } else {
        out.host = authority;
    }
    if (out.host.empty()) return std::nullopt;
    return out;
}

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string error;
};

struct WinHttpHandle {
    HINTERNET value = nullptr;
    explicit WinHttpHandle(HINTERNET h = nullptr) : value(h) {}
    ~WinHttpHandle() {
        if (value) WinHttpCloseHandle(value);
    }
    WinHttpHandle(const WinHttpHandle &) = delete;
    WinHttpHandle &operator=(const WinHttpHandle &) = delete;
};

HttpResponse SendHttp(const ParsedUrl &base, const std::string &token, std::wstring_view method,
                      std::string_view pathAndQuery, const std::string &body = {}) {
    HttpResponse resp;
    const DWORD accessType = IsDirectLanHost(base.host) ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    WinHttpHandle session(WinHttpOpen(L"LumeMemosSync/1.0", accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.value) {
        resp.error = "WinHttpOpen failed (" + std::to_string(GetLastError()) + ")";
        return resp;
    }
    WinHttpSetTimeouts(session.value, 5000, 5000, 10000, 10000);
    const auto hostW = Utf8ToWide(base.host);
    WinHttpHandle connect(WinHttpConnect(session.value, hostW.c_str(), base.port, 0));
    if (!connect.value) {
        resp.error = "WinHttpConnect failed (" + std::to_string(GetLastError()) + ")";
        return resp;
    }
    std::string fullPath = base.basePath;
    if (!pathAndQuery.empty() && pathAndQuery.front() != '/') fullPath.push_back('/');
    fullPath.append(pathAndQuery.data(), pathAndQuery.size());
    const auto pathW = Utf8ToWide(fullPath);
    const DWORD flags = base.https ? WINHTTP_FLAG_SECURE : 0;
    WinHttpHandle request(WinHttpOpenRequest(connect.value, std::wstring(method).c_str(), pathW.c_str(), nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!request.value) {
        resp.error = "WinHttpOpenRequest failed (" + std::to_string(GetLastError()) + ")";
        return resp;
    }
    std::wstring headers = L"Accept: application/json\r\n";
    if (!token.empty()) headers += L"Authorization: Bearer " + Utf8ToWide(token) + L"\r\n";
    if (!body.empty()) headers += L"Content-Type: application/json; charset=utf-8\r\n";
    WinHttpAddRequestHeaders(request.value, headers.c_str(), static_cast<DWORD>(headers.size()),
                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);

    const LPVOID payload = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char *>(body.data());
    const DWORD payloadSize = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0, payload, payloadSize, payloadSize, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) {
        resp.error = "HTTP request failed (" + std::to_string(GetLastError()) + ")";
        return resp;
    }
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        resp.status = static_cast<int>(status);
    }
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available) || available == 0) break;
        if (resp.body.size() + available > kMaxHttpResponseBytes) {
            resp.error = "HTTP response exceeded size limit";
            return resp;
        }
        const auto offset = resp.body.size();
        resp.body.resize(offset + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.value, resp.body.data() + offset, available, &read)) {
            resp.error = "WinHttpReadData failed (" + std::to_string(GetLastError()) + ")";
            return resp;
        }
        resp.body.resize(offset + read);
        if (read == 0) break;
    }
    return resp;
}

bool ReadFileUtf8(const fs::path &path, std::string &out) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::ostringstream ss;
    ss << input.rdbuf();
    out = ss.str();
    return true;
}

bool WriteFileUtf8Atomic(const fs::path &path, const std::string &content) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    const auto temp = fs::path(path.wstring() + L".tmp");
    {
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!output) return false;
    }
    return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

struct SyncLink {
    std::string taskId;
    std::string remoteId;
    std::string memoName;
    bool isCheckbox = false;
    int lineIndex = -1;
    std::string lastTitle;
    bool lastCompleted = false;
};

struct PulledItem {
    todo::RemoteTodoItem item;
    bool isCheckbox = false;
    int lineIndex = -1;
};

bool IsOnlyTagsLine(std::string_view line) {
    const auto trimmed = Trim(line);
    if (trimmed.empty()) return true;
    std::size_t i = 0;
    bool sawTag = false;
    while (i < trimmed.size()) {
        while (i < trimmed.size() && (trimmed[i] == ' ' || trimmed[i] == '\t')) ++i;
        if (i >= trimmed.size()) break;
        if (trimmed[i] != '#') return false;
        ++i;
        const std::size_t start = i;
        while (i < trimmed.size() && !IsTagDelimiter(static_cast<unsigned char>(trimmed[i]))) ++i;
        if (i == start) return false;
        sawTag = true;
    }
    return sawTag;
}

std::string EnsureDdlNoteHeader(std::string notes, const std::optional<todo::DdlInfo> &ddl, calendar::Date today) {
    if (!ddl) return notes;
    const auto parsedFromNotes = todo::ParseDdlFromNotes(notes, today);
    const bool matchesDate = parsedFromNotes && parsedFromNotes->date == ddl->date;
    const bool matchesTime =
        !ddl->HasExplicitTime() ||
        (parsedFromNotes && parsedFromNotes->hour == ddl->hour && parsedFromNotes->minute == ddl->minute);
    if (matchesDate && matchesTime) return notes;
    const std::string header = "DDL: " + ddl->FormatIso();
    return notes.empty() ? header : (header + "\n" + notes);
}

std::string DefaultConfigJson() {
    Json j;
    j["version"] = 1;
    j["enabled"] = false;
    j["baseUrl"] = "http://localhost:5230";
    j["accessToken"] = "";
    j["tags"] = Json::array({"DDL"});
    j["includeAllCheckboxes"] = false;
    j["bidirectional"] = true;
    j["pushNewLocalTasks"] = true;
    j["dateMode"] = "today";
    j["highlightDdlUrgency"] = true;
    j["syncCountdownWithNextDdl"] = true;
    j["pollIntervalSeconds"] = 30;
    j["defaultVisibility"] = "PRIVATE";
    return j.dump(2) + "\n";
}

MemosSyncConfig LoadConfigFile(const fs::path &path) {
    MemosSyncConfig cfg;
    std::string bytes;
    if (!ReadFileUtf8(path, bytes)) return cfg;
    try {
        const auto j = Json::parse(bytes);
        if (!j.is_object()) return cfg;
        if (j.contains("enabled") && j["enabled"].is_boolean()) cfg.enabled = j["enabled"].get<bool>();
        if (j.contains("baseUrl") && j["baseUrl"].is_string()) cfg.baseUrl = Trim(j["baseUrl"].get<std::string>());
        if (j.contains("accessToken") && j["accessToken"].is_string())
            cfg.accessToken = Trim(j["accessToken"].get<std::string>());
        if (j.contains("tags") && j["tags"].is_array()) {
            std::vector<std::string> parsed;
            for (const auto &entry : j["tags"]) {
                if (entry.is_string()) {
                    const auto t = StripLeadingHash(entry.get<std::string>());
                    if (!t.empty()) parsed.push_back(t);
                }
            }
            if (!parsed.empty()) cfg.tags = std::move(parsed);
        }
        if (j.contains("includeAllCheckboxes") && j["includeAllCheckboxes"].is_boolean())
            cfg.includeAllCheckboxes = j["includeAllCheckboxes"].get<bool>();
        if (j.contains("bidirectional") && j["bidirectional"].is_boolean())
            cfg.bidirectional = j["bidirectional"].get<bool>();
        if (j.contains("pushNewLocalTasks") && j["pushNewLocalTasks"].is_boolean())
            cfg.pushNewLocalTasks = j["pushNewLocalTasks"].get<bool>();
        if (j.contains("dateMode") && j["dateMode"].is_string()) {
            const auto mode = j["dateMode"].get<std::string>();
            if (mode == "today" || mode == "parsed") cfg.dateMode = mode;
        }
        if (j.contains("highlightDdlUrgency") && j["highlightDdlUrgency"].is_boolean())
            cfg.highlightDdlUrgency = j["highlightDdlUrgency"].get<bool>();
        if (j.contains("syncCountdownWithNextDdl") && j["syncCountdownWithNextDdl"].is_boolean())
            cfg.syncCountdownWithNextDdl = j["syncCountdownWithNextDdl"].get<bool>();
        if (j.contains("pollIntervalSeconds") && j["pollIntervalSeconds"].is_number_integer()) {
            cfg.pollIntervalSeconds = std::clamp(j["pollIntervalSeconds"].get<int>(), 5, 3600);
        }
        if (j.contains("defaultVisibility") && j["defaultVisibility"].is_string()) {
            const auto vis = j["defaultVisibility"].get<std::string>();
            if (vis == "PRIVATE" || vis == "PROTECTED" || vis == "PUBLIC") cfg.defaultVisibility = vis;
        }
    } catch (...) {
        diag::Log("memos-sync", "Failed to parse memos-sync.json; using defaults");
    }
    return cfg;
}

std::map<std::string, SyncLink> LoadLinksByTask(const fs::path &path) {
    std::map<std::string, SyncLink> out;
    std::string bytes;
    if (!ReadFileUtf8(path, bytes)) return out;
    try {
        const auto j = Json::parse(bytes);
        if (!j.is_object() || !j.contains("links") || !j["links"].is_array()) return out;
        for (const auto &entry : j["links"]) {
            if (!entry.is_object()) continue;
            SyncLink link;
            link.taskId = entry.value("taskId", "");
            link.remoteId = entry.value("remoteId", "");
            link.memoName = entry.value("memoName", "");
            link.isCheckbox = entry.value("isCheckbox", false);
            link.lineIndex = entry.value("lineIndex", -1);
            link.lastTitle = entry.value("lastTitle", "");
            link.lastCompleted = entry.value("lastCompleted", false);
            if (!link.taskId.empty() && !link.remoteId.empty() && !link.memoName.empty()) {
                out[link.taskId] = std::move(link);
            }
        }
    } catch (...) {}
    return out;
}

void SaveLinks(const fs::path &path, const std::map<std::string, SyncLink> &links) {
    Json arr = Json::array();
    for (const auto &[taskId, link] : links) {
        arr.push_back({
            {"taskId", link.taskId},
            {"remoteId", link.remoteId},
            {"memoName", link.memoName},
            {"isCheckbox", link.isCheckbox},
            {"lineIndex", link.lineIndex},
            {"lastTitle", link.lastTitle},
            {"lastCompleted", link.lastCompleted},
        });
    }
    Json root = {{"version", 1}, {"links", std::move(arr)}};
    WriteFileUtf8Atomic(path, root.dump(2) + "\n");
}

bool MemoMatchesConfig(const Json &memo, const MemosSyncConfig &cfg, const std::vector<std::string> &lines) {
    if (memo.contains("state") && memo["state"].is_string()) {
        const auto st = memo["state"].get<std::string>();
        if (!st.empty() && st != "NORMAL" && st != "STATE_NORMAL") return false;
    }
    if (memo.contains("tags") && memo["tags"].is_array()) {
        for (const auto &t : memo["tags"]) {
            if (t.is_string() && TagMatchesFilter(t.get<std::string>(), cfg.tags)) return true;
        }
    }
    const auto content = memo.value("content", "");
    for (const auto &tag : ExtractInlineTags(content)) {
        if (TagMatchesFilter(tag, cfg.tags)) return true;
    }
    if (cfg.includeAllCheckboxes) {
        for (const auto &line : lines) {
            if (ParseCheckboxLine(line).has_value()) return true;
        }
    }
    return false;
}

std::vector<PulledItem> ParseMemoToItems(const Json &memo, const MemosSyncConfig &cfg, calendar::Date today) {
    std::vector<PulledItem> result;
    const auto memoName = NormalizeMemoName(memo.value("name", ""));
    if (memoName.empty()) return result;
    const auto content = memo.value("content", "");
    const auto updatedAt = memo.value("updateTime", "");
    const auto lines = SplitLines(content);
    if (!MemoMatchesConfig(memo, cfg, lines)) return result;

    const auto memoDdl = todo::ParseDdlFromMemo(content, today);

    // Scan for Markdown checkboxes first.
    std::vector<std::size_t> checkboxLineIndices;
    for (std::size_t idx = 0; idx < lines.size(); ++idx) {
        if (ParseCheckboxLine(lines[idx]).has_value()) checkboxLineIndices.push_back(idx);
    }

    // For a single-checkbox memo (standard #DDL card layout), preserve the remaining
    // descriptive lines (deadline, location, remarks) as clean task notes.
    std::string sharedNotes;
    if (checkboxLineIndices.size() == 1) {
        for (std::size_t idx = 0; idx < lines.size(); ++idx) {
            if (idx == checkboxLineIndices.front()) continue;
            if (IsOnlyTagsLine(lines[idx])) continue;
            const auto cleaned = CleanDisplayText(lines[idx], cfg.tags);
            if (cleaned.empty()) continue;
            if (!sharedNotes.empty()) sharedNotes.push_back('\n');
            sharedNotes += cleaned;
        }
    }

    int cbIndex = 0;
    for (const std::size_t idx : checkboxLineIndices) {
        const auto cb = ParseCheckboxLine(lines[idx]);
        if (!cb) continue;
        auto title = CleanDisplayText(cb->body, cfg.tags);
        if (title.empty()) title = StripMarkdownInline(cb->body);
        if (title.empty()) continue;
        const auto lineDdl = todo::ParseDdlFromMemo(cb->body, today);
        const auto effectiveDdl = lineDdl ? lineDdl : memoDdl;

        PulledItem pulled;
        pulled.isCheckbox = true;
        pulled.lineIndex = static_cast<int>(idx);
        pulled.item.remoteId = memoName + "#cb:" + std::to_string(cbIndex++);
        pulled.item.sourceMemo = memoName;
        pulled.item.title = TruncateUtf8(std::move(title), kMaxTitleBytes);
        pulled.item.notes = TruncateUtf8(EnsureDdlNoteHeader(sharedNotes, effectiveDdl, today), kMaxNotesBytes);
        pulled.item.completed = cb->completed;
        pulled.item.remoteUpdatedAt = updatedAt;
        if (cfg.dateMode == "parsed" && effectiveDdl) {
            pulled.item.day = effectiveDdl->date;
        }
        if (cfg.highlightDdlUrgency && effectiveDdl) {
            pulled.item.color = todo::UrgencyColor(*effectiveDdl, today, cb->completed);
        }
        result.push_back(std::move(pulled));
    }
    if (!result.empty()) return result;

    // No checkbox lines: treat the entire tagged memo as one todo item.
    std::string title;
    std::string notes;
    int titleLine = -1;
    for (std::size_t idx = 0; idx < lines.size(); ++idx) {
        if (IsOnlyTagsLine(lines[idx])) continue;
        const auto cleaned = CleanDisplayText(lines[idx], cfg.tags);
        if (cleaned.empty()) continue;
        if (title.empty()) {
            title = cleaned;
            titleLine = static_cast<int>(idx);
        } else {
            if (!notes.empty()) notes.push_back('\n');
            notes += cleaned;
        }
    }
    if (title.empty()) return result;
    PulledItem pulled;
    pulled.isCheckbox = false;
    pulled.lineIndex = titleLine;
    pulled.item.remoteId = memoName + "#memo";
    pulled.item.sourceMemo = memoName;
    pulled.item.title = TruncateUtf8(std::move(title), kMaxTitleBytes);
    pulled.item.notes = TruncateUtf8(EnsureDdlNoteHeader(std::move(notes), memoDdl, today), kMaxNotesBytes);
    pulled.item.completed = false;
    pulled.item.remoteUpdatedAt = updatedAt;
    if (cfg.dateMode == "parsed" && memoDdl) {
        pulled.item.day = memoDdl->date;
    }
    if (cfg.highlightDdlUrgency && memoDdl) {
        pulled.item.color = todo::UrgencyColor(*memoDdl, today, false);
    }
    result.push_back(std::move(pulled));
    return result;
}

int LocateCheckboxLine(const std::vector<std::string> &lines, int hintLine, const std::string &lastTitle,
                       const std::vector<std::string> &tags) {
    if (hintLine >= 0 && static_cast<std::size_t>(hintLine) < lines.size()) {
        if (const auto cb = ParseCheckboxLine(lines[static_cast<std::size_t>(hintLine)])) {
            const auto cleaned = CleanDisplayText(cb->body, tags);
            if (lastTitle.empty() || cleaned == lastTitle || StripMarkdownInline(cb->body) == lastTitle) return hintLine;
        }
    }
    // Fallback: locate by title match in case lines shifted.
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (const auto cb = ParseCheckboxLine(lines[i])) {
            const auto cleaned = CleanDisplayText(cb->body, tags);
            if (!lastTitle.empty() && (cleaned == lastTitle || StripMarkdownInline(cb->body) == lastTitle))
                return static_cast<int>(i);
        }
    }
    if (hintLine >= 0 && static_cast<std::size_t>(hintLine) < lines.size() &&
        ParseCheckboxLine(lines[static_cast<std::size_t>(hintLine)]).has_value()) {
        return hintLine;
    }
    return -1;
}

int CountCheckboxes(const std::vector<std::string> &lines) {
    int count = 0;
    for (const auto &line : lines) {
        if (ParseCheckboxLine(line).has_value()) ++count;
    }
    return count;
}

}  // namespace

struct MemosTodoSync::Impl {
    struct OutboundOp {
        todo::LocalTodoMutation mutation;
        std::optional<SyncLink> link;
    };

    fs::path configPath;
    fs::path mapPath;
    std::function<void()> wakeUi;

    std::mutex mutex;
    std::condition_variable cv;
    bool running = false;
    bool stop = false;
    std::thread worker;

    MemosSyncConfig config;
    std::optional<fs::file_time_type> configMtime;
    std::map<std::string, SyncLink> linksByTask;  // Guarded by mutex

    std::deque<OutboundOp> outbound;
    bool hasPulledSnapshot = false;
    std::vector<PulledItem> pulledSnapshot;
    std::vector<SyncLink> createdMappings;
    std::vector<std::string> removedTaskIds;

    std::string lastError;
    bool loggedMissingToken = false;

    Impl(std::string cfgPath, std::string mpPath)
        : configPath(fs::u8path(cfgPath)), mapPath(fs::u8path(mpPath)) {}

    void EnsureTemplate() const {
        std::error_code ec;
        if (!configPath.empty() && !fs::exists(configPath, ec)) {
            WriteFileUtf8Atomic(configPath, DefaultConfigJson());
        }
    }

    void ReloadConfigLocked() {
        std::error_code ec;
        if (configPath.empty() || !fs::exists(configPath, ec)) return;
        const auto mtime = fs::last_write_time(configPath, ec);
        if (ec) return;
        if (configMtime && *configMtime == mtime) return;
        config = LoadConfigFile(configPath);
        configMtime = mtime;
        loggedMissingToken = false;
        diag::Log("memos-sync", "Loaded memos-sync.json: enabled=" + std::string(config.enabled ? "true" : "false") +
                                    " baseUrl=" + config.baseUrl +
                                    " tokenSet=" + std::string(config.accessToken.empty() ? "false" : "true") +
                                    " tags=" + std::to_string(config.tags.size()));
    }

    void NotifyUi() {
        std::function<void()> cb;
        {
            std::lock_guard lock(mutex);
            cb = wakeUi;
        }
        if (cb) cb();
    }

    bool PullOnce(const MemosSyncConfig &cfg, std::vector<PulledItem> &outItems) {
        const auto parsed = ParseBaseUrl(cfg.baseUrl);
        if (!parsed) {
            RecordError("Invalid baseUrl in memos-sync.json");
            return false;
        }
        WindowsLocalTime localTime;
        const auto localNow = localTime.ToLocal(WindowsLocalTime::NowMillis());
        const calendar::Date today = localNow ? localNow->date : calendar::Date{2026, 1, 1};

        std::string pageToken;
        outItems.clear();
        for (int page = 0; page < 5; ++page) {
            std::string path = "/api/memos?pageSize=100";
            if (!pageToken.empty()) path += "&pageToken=" + UrlEncodeComponent(pageToken);
            const auto resp = SendHttp(*parsed, cfg.accessToken, L"GET", path);
            if (!resp.error.empty()) {
                RecordError("GET /api/memos error: " + resp.error);
                return false;
            }
            if (resp.status < 200 || resp.status >= 300) {
                RecordError("GET /api/memos HTTP " + std::to_string(resp.status) + ": " +
                            resp.body.substr(0, 160));
                return false;
            }
            try {
                const auto j = Json::parse(resp.body);
                if (j.contains("memos") && j["memos"].is_array()) {
                    for (const auto &memo : j["memos"]) {
                        if (!memo.is_object()) continue;
                        auto items = ParseMemoToItems(memo, cfg, today);
                        for (auto &it : items) outItems.push_back(std::move(it));
                    }
                }
                pageToken = j.value("nextPageToken", "");
                if (pageToken.empty()) break;
            } catch (const std::exception &ex) {
                RecordError(std::string("Parse /api/memos JSON failed: ") + ex.what());
                return false;
            }
        }
        ClearError();
        return true;
    }

    bool FetchMemoContent(const ParsedUrl &base, const std::string &token, const std::string &memoName,
                          std::string &outContent) {
        const auto resp = SendHttp(base, token, L"GET", "/api/" + memoName);
        if (!resp.error.empty() || resp.status < 200 || resp.status >= 300) {
            RecordError("GET /api/" + memoName + " failed (HTTP " + std::to_string(resp.status) + ") " + resp.error);
            return false;
        }
        try {
            const auto j = Json::parse(resp.body);
            outContent = j.value("content", "");
            return true;
        } catch (...) {
            return false;
        }
    }

    bool PatchMemoContent(const ParsedUrl &base, const std::string &token, const std::string &memoName,
                          const std::string &newContent) {
        const std::string payload = Json{{"content", newContent}}.dump();
        const auto resp = SendHttp(base, token, L"PATCH", "/api/" + memoName + "?updateMask=content", payload);
        if (!resp.error.empty() || resp.status < 200 || resp.status >= 300) {
            RecordError("PATCH /api/" + memoName + " content failed (HTTP " + std::to_string(resp.status) + ") " +
                        resp.error + " " + resp.body.substr(0, 160));
            return false;
        }
        return true;
    }

    bool ArchiveMemo(const ParsedUrl &base, const std::string &token, const std::string &memoName) {
        const std::string payload = Json{{"state", "ARCHIVED"}}.dump();
        const auto resp = SendHttp(base, token, L"PATCH", "/api/" + memoName + "?updateMask=state", payload);
        if (!resp.error.empty() || resp.status < 200 || resp.status >= 300) {
            RecordError("PATCH /api/" + memoName + " archive failed (HTTP " + std::to_string(resp.status) + ") " +
                        resp.error);
            return false;
        }
        return true;
    }

    void ProcessOutboundOp(const MemosSyncConfig &cfg, const OutboundOp &op) {
        if (!cfg.bidirectional) return;
        const auto parsed = ParseBaseUrl(cfg.baseUrl);
        if (!parsed) return;

        const auto &m = op.mutation;
        if (m.type == todo::CommandType::Add) {
            if (!cfg.pushNewLocalTasks || !m.after) return;
            const std::string primaryTag = cfg.tags.empty() ? "DDL" : StripLeadingHash(cfg.tags.front());
            std::string content = "#" + primaryTag + "\n- [" + (m.after->completed ? "x" : " ") + "] " + m.after->title;
            if (!m.after->notes.empty()) content += "\n" + m.after->notes;
            const std::string payload = Json{{"content", content}, {"visibility", cfg.defaultVisibility}}.dump();
            const auto resp = SendHttp(*parsed, cfg.accessToken, L"POST", "/api/memos", payload);
            if (!resp.error.empty() || resp.status < 200 || resp.status >= 300) {
                RecordError("POST /api/memos failed (HTTP " + std::to_string(resp.status) + ") " + resp.error);
                return;
            }
            try {
                const auto j = Json::parse(resp.body);
                const auto memoName = NormalizeMemoName(j.value("name", ""));
                if (!memoName.empty()) {
                    SyncLink link;
                    link.taskId = m.taskId;
                    link.memoName = memoName;
                    link.remoteId = memoName + "#cb:0";
                    link.isCheckbox = true;
                    link.lineIndex = 1;
                    link.lastTitle = m.after->title;
                    link.lastCompleted = m.after->completed;
                    {
                        std::lock_guard lock(mutex);
                        linksByTask[link.taskId] = link;
                        SaveLinks(mapPath, linksByTask);
                    }
                    diag::Log("memos-sync", "Created remote memo " + memoName + " for local task " + m.taskId);
                }
            } catch (...) {}
            return;
        }

        if (!op.link) return;
        SyncLink link = *op.link;

        if (m.type == todo::CommandType::Delete) {
            std::string content;
            if (!FetchMemoContent(*parsed, cfg.accessToken, link.memoName, content)) return;
            auto lines = SplitLines(content);
            if (!link.isCheckbox || CountCheckboxes(lines) <= 1) {
                if (ArchiveMemo(*parsed, cfg.accessToken, link.memoName)) {
                    diag::Log("memos-sync", "Archived remote memo " + link.memoName);
                }
            } else {
                const int target = LocateCheckboxLine(lines, link.lineIndex, link.lastTitle, cfg.tags);
                if (target >= 0) {
                    lines.erase(lines.begin() + target);
                    PatchMemoContent(*parsed, cfg.accessToken, link.memoName, JoinLines(lines));
                }
            }
            {
                std::lock_guard lock(mutex);
                linksByTask.erase(link.taskId);
                SaveLinks(mapPath, linksByTask);
            }
            return;
        }

        if (m.type == todo::CommandType::Complete || m.type == todo::CommandType::Restore ||
            m.type == todo::CommandType::Update) {
            if (!m.after) return;
            std::string content;
            if (!FetchMemoContent(*parsed, cfg.accessToken, link.memoName, content)) return;
            auto lines = SplitLines(content);
            bool modified = false;

            if (link.isCheckbox) {
                const int idx = LocateCheckboxLine(lines, link.lineIndex, link.lastTitle, cfg.tags);
                if (idx >= 0) {
                    auto cb = ParseCheckboxLine(lines[static_cast<std::size_t>(idx)]);
                    if (cb) {
                        const char mark = m.after->completed ? 'x' : ' ';
                        const std::string bodyText =
                            (m.type == todo::CommandType::Update && !m.after->title.empty()) ? m.after->title : cb->body;
                        lines[static_cast<std::size_t>(idx)] =
                            cb->indent + std::string(1, cb->bullet) + " [" + std::string(1, mark) + "] " + bodyText;
                        link.lineIndex = idx;
                        link.lastTitle = m.after->title;
                        link.lastCompleted = m.after->completed;
                        modified = true;
                    }
                }
            } else {
                // Non-checkbox tagged memo: convert title line to a checkbox when toggling completion,
                // or replace the title line when editing title.
                int idx = link.lineIndex;
                if (idx < 0 || static_cast<std::size_t>(idx) >= lines.size()) {
                    idx = 0;
                    for (std::size_t i = 0; i < lines.size(); ++i) {
                        if (!StripConfiguredTags(lines[i], cfg.tags).empty()) {
                            idx = static_cast<int>(i);
                            break;
                        }
                    }
                }
                if (idx >= 0 && static_cast<std::size_t>(idx) < lines.size()) {
                    // Preserve any inline tags that were on this line.
                    const auto existingTags = ExtractInlineTags(lines[static_cast<std::size_t>(idx)]);
                    std::string tagSuffix;
                    for (const auto &t : existingTags) {
                        if (TagMatchesFilter(t, cfg.tags)) tagSuffix += " #" + t;
                    }
                    if (m.type == todo::CommandType::Complete || m.type == todo::CommandType::Restore) {
                        const char mark = m.after->completed ? 'x' : ' ';
                        lines[static_cast<std::size_t>(idx)] =
                            std::string("- [") + mark + "] " + m.after->title + tagSuffix;
                        link.isCheckbox = true;
                        link.remoteId = link.memoName + "#cb:0";
                        link.lineIndex = idx;
                        link.lastTitle = m.after->title;
                        link.lastCompleted = m.after->completed;
                        modified = true;
                    } else if (m.type == todo::CommandType::Update && !m.after->title.empty()) {
                        lines[static_cast<std::size_t>(idx)] = m.after->title + tagSuffix;
                        link.lineIndex = idx;
                        link.lastTitle = m.after->title;
                        modified = true;
                    }
                }
            }

            if (modified && PatchMemoContent(*parsed, cfg.accessToken, link.memoName, JoinLines(lines))) {
                std::lock_guard lock(mutex);
                linksByTask[link.taskId] = link;
                SaveLinks(mapPath, linksByTask);
                diag::Log("memos-sync", "Synced local change to " + link.memoName +
                                            " (completed=" + std::string(link.lastCompleted ? "true" : "false") + ")");
            }
        }
    }

    void RecordError(const std::string &msg) {
        if (lastError != msg) {
            lastError = msg;
            diag::Log("memos-sync", msg);
        }
    }

    void ClearError() {
        if (!lastError.empty()) {
            diag::Log("memos-sync", "Recovered from previous sync error");
            lastError.clear();
        }
    }

    void WorkerLoop() {
        auto nextPull = std::chrono::steady_clock::now();
        for (;;) {
            MemosSyncConfig currentCfg;
            std::optional<OutboundOp> nextOp;
            bool shouldPull = false;

            {
                std::unique_lock lock(mutex);
                ReloadConfigLocked();
                currentCfg = config;
                const auto now = std::chrono::steady_clock::now();
                const auto waitUntil =
                    currentCfg.enabled && !currentCfg.accessToken.empty()
                        ? nextPull
                        : now + std::chrono::seconds(10);

                if (outbound.empty() && now < waitUntil) {
                    cv.wait_until(lock, waitUntil, [this] { return stop || !outbound.empty(); });
                }
                if (stop) break;
                ReloadConfigLocked();
                currentCfg = config;
                if (!outbound.empty()) {
                    nextOp = std::move(outbound.front());
                    outbound.pop_front();
                } else if (std::chrono::steady_clock::now() >= nextPull) {
                    shouldPull = true;
                }
            }

            if (!currentCfg.enabled || currentCfg.accessToken.empty()) {
                if (currentCfg.enabled && currentCfg.accessToken.empty() && !loggedMissingToken) {
                    loggedMissingToken = true;
                    diag::Log("memos-sync", "Waiting for accessToken in memos-sync.json");
                }
                nextPull = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                continue;
            }

            if (nextOp) {
                ProcessOutboundOp(currentCfg, *nextOp);
                // After draining outbound writes, schedule a gentle refresh soon.
                nextPull = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                continue;
            }

            if (shouldPull) {
                std::vector<PulledItem> items;
                const bool ok = PullOnce(currentCfg, items);
                nextPull = std::chrono::steady_clock::now() +
                           std::chrono::seconds(std::max(5, currentCfg.pollIntervalSeconds));
                if (ok) {
                    bool notify = false;
                    {
                        std::lock_guard lock(mutex);
                        if (outbound.empty()) {
                            pulledSnapshot = std::move(items);
                            hasPulledSnapshot = true;
                            notify = true;
                        }
                    }
                    if (notify) NotifyUi();
                }
            }
        }
    }
};

MemosTodoSync::MemosTodoSync(std::string configPath, std::string mapPath)
    : impl_(std::make_unique<Impl>(std::move(configPath), std::move(mapPath))) {}

MemosTodoSync::~MemosTodoSync() { Stop(); }

void MemosTodoSync::EnsureConfigTemplate() const { impl_->EnsureTemplate(); }

bool MemosTodoSync::SyncCountdownEnabled() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->config.enabled && impl_->config.syncCountdownWithNextDdl;
}

void MemosTodoSync::Start(std::function<void()> wakeUi) {
    impl_->EnsureTemplate();
    std::lock_guard lock(impl_->mutex);
    if (impl_->running) return;
    impl_->wakeUi = std::move(wakeUi);
    impl_->linksByTask = LoadLinksByTask(impl_->mapPath);
    impl_->stop = false;
    impl_->running = true;
    impl_->worker = std::thread([this] { impl_->WorkerLoop(); });
}

void MemosTodoSync::Stop() {
    {
        std::lock_guard lock(impl_->mutex);
        if (!impl_->running) return;
        impl_->stop = true;
        impl_->wakeUi = {};
    }
    impl_->cv.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();
    std::lock_guard lock(impl_->mutex);
    impl_->running = false;
}

void MemosTodoSync::OnLocalMutation(const todo::LocalTodoMutation &mutation) {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->running || !impl_->config.enabled || !impl_->config.bidirectional || impl_->config.accessToken.empty())
        return;
    Impl::OutboundOp op;
    op.mutation = mutation;
    const auto found = impl_->linksByTask.find(mutation.taskId);
    if (found != impl_->linksByTask.end()) {
        op.link = found->second;
    } else if (mutation.type != todo::CommandType::Add) {
        // Local-only task not linked to Memos: do not push updates/deletes.
        return;
    }
    impl_->outbound.push_back(std::move(op));
    impl_->cv.notify_one();
}

void MemosTodoSync::DrainOnUiThread(shell::TodoSession &session) {
    std::vector<PulledItem> pulled;
    MemosSyncConfig cfg;
    {
        std::lock_guard lock(impl_->mutex);
        if (!impl_->hasPulledSnapshot || !impl_->outbound.empty()) return;
        pulled = std::move(impl_->pulledSnapshot);
        impl_->hasPulledSnapshot = false;
        cfg = impl_->config;
    }

    auto snapshot = session.Read();
    if (!snapshot.writable) return;

    const auto now = WindowsLocalTime::NowMillis();
    const auto localNow = session.Time().ToLocal(now);
    const calendar::Date today = localNow ? localNow->date : calendar::Date{2026, 1, 1};

    std::map<std::string, todo::TaskView> existingById;
    for (const auto &task : snapshot.tasks) {
        if (!task.deletedAt && !task.projected) existingById[task.id] = task;
    }

    std::map<std::string, SyncLink> links;
    {
        std::lock_guard lock(impl_->mutex);
        links = impl_->linksByTask;
    }

    std::map<std::string, std::string> taskByRemoteId;
    for (const auto &[taskId, link] : links) {
        taskByRemoteId[link.remoteId] = taskId;
    }

    std::set<std::string> seenRemoteIds;
    bool linksChanged = false;
    int addedCount = 0, updatedCount = 0, removedCount = 0;

    for (const auto &entry : pulled) {
        const auto &remote = entry.item;
        seenRemoteIds.insert(remote.remoteId);

        const calendar::Date targetDay = (cfg.dateMode == "parsed" && remote.day) ? *remote.day : today;
        const auto defaultSched = todo::DefaultSchedule(targetDay, now, session.Time());

        const auto mappedIt = taskByRemoteId.find(remote.remoteId);
        if (mappedIt != taskByRemoteId.end()) {
            const std::string taskId = mappedIt->second;
            auto &link = links[taskId];
            link.isCheckbox = entry.isCheckbox;
            link.lineIndex = entry.lineIndex;
            link.memoName = remote.sourceMemo;

            const auto taskIt = existingById.find(taskId);
            if (taskIt != existingById.end()) {
                const auto &current = taskIt->second;
                bool changedAny = false;
                const bool colorNeedsUpdate = remote.color.has_value() && current.color != *remote.color;
                const bool dayNeedsUpdate = (!current.day || *current.day != targetDay);
                if (current.title != remote.title || current.notes != remote.notes || colorNeedsUpdate || dayNeedsUpdate) {
                    todo::Command cmd;
                    cmd.scope = snapshot.scope;
                    cmd.type = todo::CommandType::Update;
                    cmd.id = taskId;
                    cmd.patch.title = remote.title;
                    cmd.patch.notes = remote.notes;
                    if (remote.color) cmd.patch.color = *remote.color;
                    if (dayNeedsUpdate) cmd.patch.schedule = defaultSched;
                    const auto res = session.DispatchFromSync(cmd);
                    if (res.ok) {
                        snapshot = res.snapshot;
                        changedAny = true;
                    }
                }
                if (current.completed != remote.completed) {
                    todo::Command cmd;
                    cmd.scope = snapshot.scope;
                    cmd.type = remote.completed ? todo::CommandType::Complete : todo::CommandType::Restore;
                    cmd.id = taskId;
                    const auto res = session.DispatchFromSync(cmd);
                    if (res.ok) {
                        snapshot = res.snapshot;
                        changedAny = true;
                    }
                }
                if (link.lastTitle != remote.title || link.lastCompleted != remote.completed) {
                    link.lastTitle = remote.title;
                    link.lastCompleted = remote.completed;
                    linksChanged = true;
                }
                if (changedAny) ++updatedCount;
                continue;
            }
            // Mapped local task disappeared; recreate it below.
            links.erase(taskId);
            linksChanged = true;
        }

        // Add new task from Memos.
        std::set<std::string> prevIds;
        for (const auto &t : snapshot.tasks) prevIds.insert(t.id);

        todo::Command addCmd;
        addCmd.scope = snapshot.scope;
        addCmd.type = todo::CommandType::Add;
        addCmd.patch.title = remote.title;
        addCmd.patch.notes = remote.notes;
        addCmd.patch.schedule = defaultSched;
        if (remote.color) addCmd.patch.color = *remote.color;
        const auto addRes = session.DispatchFromSync(addCmd);
        if (!addRes.ok) continue;
        snapshot = addRes.snapshot;

        std::string createdId;
        for (const auto &t : snapshot.tasks) {
            if (!t.deletedAt && prevIds.find(t.id) == prevIds.end()) {
                createdId = t.id;
                break;
            }
        }
        if (createdId.empty()) continue;

        if (remote.completed) {
            todo::Command compCmd;
            compCmd.scope = snapshot.scope;
            compCmd.type = todo::CommandType::Complete;
            compCmd.id = createdId;
            const auto compRes = session.DispatchFromSync(compCmd);
            if (compRes.ok) snapshot = compRes.snapshot;
        }

        SyncLink link;
        link.taskId = createdId;
        link.remoteId = remote.remoteId;
        link.memoName = remote.sourceMemo;
        link.isCheckbox = entry.isCheckbox;
        link.lineIndex = entry.lineIndex;
        link.lastTitle = remote.title;
        link.lastCompleted = remote.completed;
        links[createdId] = std::move(link);
        linksChanged = true;
        ++addedCount;
    }

    // Remove locally mapped tasks that were archived/deleted/untagged on Memos.
    std::vector<std::string> staleTaskIds;
    for (const auto &[taskId, link] : links) {
        if (seenRemoteIds.find(link.remoteId) == seenRemoteIds.end()) {
            staleTaskIds.push_back(taskId);
        }
    }
    for (const auto &taskId : staleTaskIds) {
        if (existingById.find(taskId) != existingById.end()) {
            todo::Command delCmd;
            delCmd.scope = snapshot.scope;
            delCmd.type = todo::CommandType::Delete;
            delCmd.id = taskId;
            const auto res = session.DispatchFromSync(delCmd);
            if (res.ok) {
                snapshot = res.snapshot;
                ++removedCount;
            }
        }
        links.erase(taskId);
        linksChanged = true;
    }

    if (linksChanged) {
        std::lock_guard lock(impl_->mutex);
        impl_->linksByTask = links;
        SaveLinks(impl_->mapPath, impl_->linksByTask);
    }
    if (addedCount || updatedCount || removedCount) {
        diag::Log("memos-sync", "Synced from Memos: +" + std::to_string(addedCount) +
                                    " ~" + std::to_string(updatedCount) +
                                    " -" + std::to_string(removedCount) +
                                    " (total remote=" + std::to_string(pulled.size()) + ")");
    }
}

}  // namespace lume::platform::windows
