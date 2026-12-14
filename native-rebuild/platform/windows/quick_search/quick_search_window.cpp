#include "platform/windows/quick_search/quick_search_window.h"

#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/material/glass_scope.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/organizer/organizer_icons.h"
#include "platform/windows/quick_search/file_search_engine.h"
#include "platform/windows/radial/radial_shortcut.h"
#include "platform/windows/widget_ui/direct_write_edit.h"
#include "platform/windows/widget_ui/direct_write_text.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/ui_font.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include "platform/windows/widget_ui/widget_corner.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "vendor/nlohmann/json.hpp"

#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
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

constexpr wchar_t kHostClass[] = L"LumeQuickSearchHost";
constexpr wchar_t kEditorProp[] = L"LumeQuickSearchEditor";

constexpr UINT kMsgToggle = WM_APP + 0x741;
constexpr UINT kMsgDismiss = WM_APP + 0x742;
constexpr UINT kMsgSearchDone = WM_APP + 0x743;
constexpr UINT kMsgIconsReady = WM_APP + 0x744;
constexpr UINT kMsgPresentEditor = WM_APP + 0x745;

constexpr UINT_PTR kTimerDebounce = 1;
constexpr UINT_PTR kTimerCaret = 2;
constexpr UINT_PTR kTimerToast = 3;
constexpr UINT_PTR kTimerConfigPoll = 4;
constexpr UINT_PTR kTimerIconRetry = 5;
constexpr UINT_PTR kTimerWarmupRefresh = 6;

constexpr float kPanelWidth = 640.f;
constexpr float kPanelHeight = 460.f;
constexpr float kCornerRadius = 22.f;

constexpr float kHeaderY = 14.f;
constexpr float kSearchPillX = 22.f;
constexpr float kSearchPillY = 50.f;
constexpr float kSearchPillH = 38.f;
constexpr float kListTop = 98.f;
constexpr float kListBottom = 424.f;
constexpr float kRowHeight = 46.f;

constexpr UINT kMenuOpen = 51001;
constexpr UINT kMenuReveal = 51002;
constexpr UINT kMenuCopyPath = 51003;
constexpr UINT kMenuRunAdmin = 51004;
constexpr UINT kMenuLaunchEverything = 51005;

struct HotkeySpec {
    unsigned vk = 'F';
    bool ctrl = true;
    bool alt = false;
    bool shift = false;
    bool win = false;
};

struct QuickSearchConfig {
    bool enabled = true;
    std::string hotkeyText = "Ctrl+F";
    HotkeySpec hotkey{};
    bool desktopOnly = true;
    int maxResults = 80;
    bool preferEverything = true;
    std::string everythingPath;
    bool autoStartEverything = true;
    std::vector<std::string> localFallbackPaths;
};

std::wstring Utf8ToWide(std::string_view input) {
    if (input.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring output(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), output.data(), needed);
    return output;
}

std::string AsciiLower(std::string_view input) {
    std::string out(input.size(), '\0');
    for (std::size_t i = 0; i < input.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(input[i])));
    }
    return out;
}

std::string TrimAscii(std::string_view value) {
    std::size_t s = 0;
    while (s < value.size() && static_cast<unsigned char>(value[s]) <= 0x20) ++s;
    std::size_t e = value.size();
    while (e > s && static_cast<unsigned char>(value[e - 1]) <= 0x20) --e;
    return std::string(value.substr(s, e - s));
}

HotkeySpec ParseHotkey(std::string_view raw) {
    HotkeySpec spec{};
    spec.ctrl = false;
    spec.alt = false;
    spec.shift = false;
    spec.win = false;
    spec.vk = 0;

    std::size_t pos = 0;
    while (pos <= raw.size()) {
        const auto plus = raw.find('+', pos);
        const auto part = AsciiLower(TrimAscii(plus == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, plus - pos)));
        if (part == "ctrl" || part == "control") spec.ctrl = true;
        else if (part == "alt" || part == "menu") spec.alt = true;
        else if (part == "shift") spec.shift = true;
        else if (part == "win" || part == "meta" || part == "super") spec.win = true;
        else if (part == "space") spec.vk = VK_SPACE;
        else if (part == "tab") spec.vk = VK_TAB;
        else if (part == "enter" || part == "return") spec.vk = VK_RETURN;
        else if (part.size() == 1 && part[0] >= 'a' && part[0] <= 'z') spec.vk = static_cast<unsigned>('A' + (part[0] - 'a'));
        else if (part.size() == 1 && part[0] >= '0' && part[0] <= '9') spec.vk = static_cast<unsigned>(part[0]);
        else if (part.size() >= 2 && part[0] == 'f') {
            try {
                const int fn = std::stoi(part.substr(1));
                if (fn >= 1 && fn <= 24) spec.vk = static_cast<unsigned>(VK_F1 + fn - 1);
            } catch (...) {}
        }
        if (plus == std::string_view::npos) break;
        pos = plus + 1;
    }
    if (spec.vk == 0 || (!spec.ctrl && !spec.alt && !spec.shift && !spec.win)) {
        spec = HotkeySpec{'F', true, false, false, false};
    }
    return spec;
}

std::string DetectDefaultEverythingPath() {
    static const wchar_t *kCandidates[] = {
        L"C:\\Program Files\\Everything\\Everything.exe",
        L"C:\\Program Files\\Everything 1.5a\\Everything64.exe",
        L"C:\\Program Files (x86)\\Everything\\Everything.exe",
        L"D:\\Program Files\\Everything\\Everything.exe",
    };
    std::error_code ec;
    for (const auto *candidate : kCandidates) {
        if (fs::is_regular_file(candidate, ec)) {
            return fs::path(candidate).u8string();
        }
    }
    for (const wchar_t *exeName : {L"Everything.exe", L"Everything64.exe"}) {
        wchar_t buf[MAX_PATH]{};
        const DWORD len = SearchPathW(nullptr, exeName, nullptr, MAX_PATH, buf, nullptr);
        if (len > 0 && len < MAX_PATH) {
            return fs::path(buf).u8string();
        }
    }
    return {};
}

std::string DefaultConfigJson() {
    Json j;
    j["version"] = 1;
    j["enabled"] = true;
    j["hotkey"] = "Ctrl+F";
    j["desktopOnly"] = true;
    j["maxResults"] = 80;
    j["preferEverything"] = true;
    j["everythingPath"] = DetectDefaultEverythingPath();
    j["autoStartEverything"] = true;
    j["localFallbackPaths"] = Json::array();
    return j.dump(2) + "\n";
}

bool WriteUtf8Atomic(const fs::path &path, const std::string &content) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    const auto temp = fs::path(path.wstring() + L".tmp");
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out) return false;
    }
    return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

QuickSearchConfig LoadConfig(const fs::path &path) {
    QuickSearchConfig cfg;
    cfg.everythingPath = DetectDefaultEverythingPath();
    std::ifstream in(path, std::ios::binary);
    if (!in) return cfg;
    std::ostringstream ss;
    ss << in.rdbuf();
    const auto j = Json::parse(ss.str(), nullptr, false);
    if (!j.is_object()) return cfg;
    if (j.contains("enabled") && j["enabled"].is_boolean()) cfg.enabled = j["enabled"].get<bool>();
    if (j.contains("hotkey") && j["hotkey"].is_string()) {
        cfg.hotkeyText = TrimAscii(j["hotkey"].get<std::string>());
        cfg.hotkey = ParseHotkey(cfg.hotkeyText);
    }
    if (j.contains("desktopOnly") && j["desktopOnly"].is_boolean()) cfg.desktopOnly = j["desktopOnly"].get<bool>();
    if (j.contains("maxResults") && j["maxResults"].is_number_integer()) {
        cfg.maxResults = std::clamp(j["maxResults"].get<int>(), 10, 200);
    }
    if (j.contains("preferEverything") && j["preferEverything"].is_boolean()) {
        cfg.preferEverything = j["preferEverything"].get<bool>();
    }
    if (j.contains("everythingPath") && j["everythingPath"].is_string()) {
        cfg.everythingPath = TrimAscii(j["everythingPath"].get<std::string>());
    }
    if (j.contains("autoStartEverything") && j["autoStartEverything"].is_boolean()) {
        cfg.autoStartEverything = j["autoStartEverything"].get<bool>();
    }
    if (j.contains("localFallbackPaths") && j["localFallbackPaths"].is_array()) {
        for (const auto &entry : j["localFallbackPaths"]) {
            if (entry.is_string()) {
                auto p = TrimAscii(entry.get<std::string>());
                if (!p.empty()) cfg.localFallbackPaths.push_back(std::move(p));
            }
        }
    }
    return cfg;
}

struct EditorDib {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    std::uint32_t *pixels = nullptr;
    EditorDib(int width, int height) {
        dc = CreateCompatibleDC(nullptr);
        if (!dc) return;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bitmap) {
            previous = SelectObject(dc, bitmap);
            pixels = static_cast<std::uint32_t *>(bits);
        }
    }
    ~EditorDib() {
        if (previous) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
    EditorDib(const EditorDib &) = delete;
    EditorDib &operator=(const EditorDib &) = delete;
};

void Outline(WidgetCanvas &canvas, WidgetRect r, float radius, float alpha, float thickness, std::uint32_t rgb = 0xffffff) {
    constexpr float pi = 3.14159265358979323846f;
    const float cx[] = {r.x + r.width - radius, r.x + r.width - radius, r.x + radius, r.x + radius};
    const float cy[] = {r.y + radius, r.y + r.height - radius, r.y + r.height - radius, r.y + radius};
    float firstX = 0, firstY = 0, previousX = 0, previousY = 0;
    for (unsigned corner = 0; corner < 4; ++corner) {
        for (unsigned step = 0; step <= 12; ++step) {
            const float angle = (-.5f + static_cast<float>(corner) * .5f + static_cast<float>(step) / 24.f) * pi;
            const float x = cx[corner] + std::cos(angle) * radius;
            const float y = cy[corner] + std::sin(angle) * radius;
            if (!corner && !step) {
                firstX = x;
                firstY = y;
            } else {
                canvas.Line(previousX, previousY, x, y, rgb, alpha, thickness);
            }
            previousX = x;
            previousY = y;
        }
    }
    canvas.Line(previousX, previousY, firstX, firstY, rgb, alpha, thickness);
}

void DrawSearchGlyph(WidgetCanvas &canvas, float x, float y, float size, float alpha) {
    const float scale = size / 24.f;
    const float stroke = 1.85f * scale;
    Outline(canvas, {x + 4.f * scale, y + 4.f * scale, 13.f * scale, 13.f * scale}, 6.5f * scale, alpha, stroke);
    canvas.Line(x + 16.f * scale, y + 16.f * scale, x + 21.f * scale, y + 21.f * scale, 0xffffff, alpha, stroke);
}

void DrawOrganizerGlyph(WidgetCanvas &canvas, float x, float y, float size, float alpha) {
    const float scale = size / 24.f;
    for (unsigned i = 0; i < 4; ++i) {
        const WidgetRect cell{x + (3.f + static_cast<float>(i % 2) * 11.f) * scale,
                              y + (3.f + static_cast<float>(i / 2) * 11.f) * scale, 7.f * scale, 7.f * scale};
        Outline(canvas, cell, 2.f * scale, alpha, 1.6f * scale);
    }
}

void DrawFallbackIcon(WidgetCanvas &canvas, WidgetRect r, bool isFolder) {
    const auto rgb = isFolder ? 0xe9c366u : 0xe6edf9u;
    canvas.Rounded({r.x + r.width * .14f, r.y + r.height * .08f, r.width * .72f, r.height * .84f},
                   r.width * .15f, rgb, .95f);
    if (!isFolder) {
        for (unsigned row = 0; row < 3; ++row) {
            canvas.Line(r.x + r.width * .30f, r.y + r.height * (.37f + row * .15f),
                        r.x + r.width * (row == 2 ? .55f : .70f), r.y + r.height * (.37f + row * .15f),
                        0x8b9aba, .95f, 1.4f);
        }
    }
}

std::wstring FitEllipsis(WidgetCanvas &canvas, std::wstring text, float maxWidth, float size,
                         WidgetTextWeight weight = WidgetTextWeight::Normal) {
    if (text.empty() || maxWidth <= 12.f) return {};
    if (canvas.MeasureText(text, size, weight) <= maxWidth) return text;
    std::size_t low = 0, high = text.size();
    while (low < high) {
        const auto mid = (low + high + 1) / 2;
        if (canvas.MeasureText(text.substr(0, mid) + L"…", size, weight) <= maxWidth) low = mid;
        else high = mid - 1;
    }
    if (low && text[low - 1] >= 0xd800 && text[low - 1] <= 0xdbff) --low;
    return text.substr(0, low) + L"…";
}

std::wstring FormatSize(std::uint64_t bytes, bool isFolder) {
    if (isFolder) return L"文件夹";
    wchar_t buf[32]{};
    if (bytes < 1024ull) {
        std::swprintf(buf, 32, L"%llu B", static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024ull * 1024ull) {
        std::swprintf(buf, 32, L"%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else if (bytes < 1024ull * 1024ull * 1024ull) {
        std::swprintf(buf, 32, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::swprintf(buf, 32, L"%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

bool ContainsRect(WidgetRect r, float x, float y) {
    return r.width > 0 && r.height > 0 && x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
}

bool CopyTextToClipboard(HWND owner, const std::wstring &text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        return false;
    }
    if (void *dst = GlobalLock(mem)) {
        std::memcpy(dst, text.c_str(), bytes);
        GlobalUnlock(mem);
    }
    SetClipboardData(CF_UNICODETEXT, mem);
    CloseClipboard();
    return true;
}

bool IsExecutableFile(const std::wstring &path) {
    const auto dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = path.substr(dot);
    for (auto &ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
    return ext == L".exe" || ext == L".bat" || ext == L".cmd" || ext == L".msi";
}

bool OpenFileItem(HWND owner, const std::wstring &path, bool asAdmin = false) {
    if (path.empty()) return false;
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.hwnd = owner;
    sei.lpVerb = asAdmin ? L"runas" : L"open";
    sei.lpFile = path.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

bool RevealInExplorer(HWND owner, const std::wstring &path) {
    if (path.empty()) return false;
    const std::wstring args = L"/select,\"" + path + L"\"";
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.hwnd = owner;
    sei.lpVerb = L"open";
    sei.lpFile = L"explorer.exe";
    sei.lpParameters = args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

std::wstring GetEditText(HWND edit) {
    if (!edit) return {};
    const int len = GetWindowTextLengthW(edit);
    if (len <= 0 || len > 512) return {};
    std::wstring text(static_cast<std::size_t>(len) + 1, L'\0');
    text.resize(static_cast<std::size_t>(GetWindowTextW(edit, text.data(), len + 1)));
    return text;
}

bool IsDesktopSurfaceForeground(HWND fg) {
    if (!fg) return true;
    if (IsRadialDesktopWindow(fg)) return true;
    HWND root = GetAncestor(fg, GA_ROOT);
    if (!root) root = fg;
    wchar_t cls[64]{};
    GetClassNameW(root, cls, 64);
    // Allow when the desktop shell/taskbar is focused (e.g. after Win+D or clicking empty taskbar).
    if (wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) {
        return true;
    }
    // Allow when a Lume desktop widget/Dock/Island holds focus, while excluding the manager settings window.
    DWORD pid = 0;
    GetWindowThreadProcessId(root, &pid);
    if (pid == GetCurrentProcessId() && wcscmp(cls, L"LumePageWindow") != 0 &&
        wcscmp(cls, L"LumeWebViewWindow") != 0) {
        return true;
    }
    return false;
}

}  // namespace

struct QuickSearchSession::Impl {
    static thread_local Impl *hookSelf;

    HINSTANCE instance = nullptr;
    fs::path configPath;
    std::optional<fs::file_time_type> configMtime;
    QuickSearchConfig config;

    // UI window & material state (UI thread only)
    HWND host = nullptr;
    HWND editor = nullptr;
    WNDPROC editorOrigProc = nullptr;
    HFONT editorFont = nullptr;
    UINT dpi = 96;
    UINT editorDpi = 0;
    bool visible = false;
    bool menuOpen = false;
    bool composing = false;
    bool editorPainting = false;
    bool editorPaintPending = false;
    bool editorCaretVisible = true;
    UINT editorCaretInterval = 0;
    COLORREF editorMatte = RGB(0, 0, 0);

    WidgetCanvas canvas;
    LayeredSurface surface;
    WidgetMaterialRuntime material;
    LumeMaterialParameters lastMaterial{};
    OrganizerIconCache icons{OrganizerIconCache::Loader{}, true, 96};

    // Search presentation state (UI thread only)
    std::wstring query;
    FileSearchFilter filter = FileSearchFilter::All;
    FileSearchResult result;
    int selectedIndex = 0;
    int hoverIndex = -1;
    int hoverTab = -1;
    bool hoverClear = false;
    float scroll = 0.f;
    std::wstring toastText;
    ULONGLONG toastUntil = 0;
    bool everythingAutoLaunched = false;

    // Async search worker
    FileSearchEngine engine;
    std::mutex searchMutex;
    std::condition_variable searchCv;
    std::thread searchThread;
    bool searchStop = false;
    bool searchHasRequest = false;
    std::uint64_t searchSeq = 0;
    std::wstring pendingQuery;
    FileSearchFilter pendingFilter = FileSearchFilter::All;
    int pendingMaxResults = 80;

    std::mutex resultMutex;
    std::uint64_t completedSeq = 0;
    FileSearchResult completedResult;
    bool hasCompletedResult = false;

    // Global keyboard hook thread
    std::thread hookThread;
    std::atomic<DWORD> hookThreadId{0};
    std::atomic<bool> hookEnabled{true};
    std::atomic<bool> hookDesktopOnly{true};
    std::atomic<unsigned> hookVk{'F'};
    std::atomic<unsigned> hookMods{2u};  // bit0=Alt, bit1=Ctrl, bit2=Shift, bit3=Win
    std::atomic<HWND> hookTarget{nullptr};
    std::atomic<bool> hookOverlayVisible{false};
    bool hookConsumedDown = false;

    Impl(HINSTANCE inst, std::string cfgPath) : instance(inst), configPath(fs::u8path(cfgPath)) {}

    ~Impl() { Shutdown(); }

    void EnsureTemplate() const {
        std::error_code ec;
        if (!configPath.empty() && !fs::exists(configPath, ec)) {
            WriteUtf8Atomic(configPath, DefaultConfigJson());
        }
    }

    void ApplyConfig(const QuickSearchConfig &next) {
        config = next;
        hookEnabled = cfgEnabled();
        hookDesktopOnly = config.desktopOnly;
        hookVk = config.hotkey.vk;
        unsigned mods = 0;
        if (config.hotkey.alt) mods |= 1u;
        if (config.hotkey.ctrl) mods |= 2u;
        if (config.hotkey.shift) mods |= 4u;
        if (config.hotkey.win) mods |= 8u;
        hookMods = mods;
        engine.SetPreferEverything(config.preferEverything);
        std::vector<std::wstring> extra;
        for (const auto &p : config.localFallbackPaths) {
            auto w = Utf8ToWide(p);
            if (!w.empty()) extra.push_back(std::move(w));
        }
        engine.SetExtraLocalRoots(std::move(extra));
    }

    bool cfgEnabled() const { return config.enabled; }

    void ReloadConfigIfChanged(bool initial = false) {
        std::error_code ec;
        if (configPath.empty() || !fs::exists(configPath, ec)) {
            if (initial) ApplyConfig(QuickSearchConfig{});
            return;
        }
        const auto mtime = fs::last_write_time(configPath, ec);
        if (ec) return;
        if (!initial && configMtime && *configMtime == mtime) return;
        configMtime = mtime;
        ApplyConfig(LoadConfig(configPath));
        diag::Log("quick-search", "Loaded quick-search.json: enabled=" + std::string(config.enabled ? "true" : "false") +
                                      " hotkey=" + config.hotkeyText +
                                      " desktopOnly=" + std::string(config.desktopOnly ? "true" : "false") +
                                      " preferEverything=" + std::string(config.preferEverything ? "true" : "false"));
    }

    static unsigned CurrentModifiers() {
        unsigned mods = 0;
        if (GetAsyncKeyState(VK_MENU) & 0x8000) mods |= 1u;
        if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= 2u;
        if (GetAsyncKeyState(VK_SHIFT) & 0x8000) mods |= 4u;
        if ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) mods |= 8u;
        return mods;
    }

    static LRESULT CALLBACK LowLevelKeyboardProc(int code, WPARAM wparam, LPARAM lparam) {
        auto *self = hookSelf;
        if (code < 0 || !self) return CallNextHookEx(nullptr, code, wparam, lparam);
        const auto &kb = *reinterpret_cast<const KBDLLHOOKSTRUCT *>(lparam);
        if (kb.flags & LLKHF_INJECTED) return CallNextHookEx(nullptr, code, wparam, lparam);

        const bool down = (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN);
        const bool up = (wparam == WM_KEYUP || wparam == WM_SYSKEYUP);
        if (!down && !up) return CallNextHookEx(nullptr, code, wparam, lparam);

        const unsigned targetVk = self->hookVk.load();
        if (kb.vkCode != targetVk) return CallNextHookEx(nullptr, code, wparam, lparam);

        if (up) {
            if (self->hookConsumedDown) {
                self->hookConsumedDown = false;
                return 1;
            }
            return CallNextHookEx(nullptr, code, wparam, lparam);
        }

        if (!self->hookEnabled.load()) return CallNextHookEx(nullptr, code, wparam, lparam);
        if (CurrentModifiers() != self->hookMods.load()) return CallNextHookEx(nullptr, code, wparam, lparam);

        const bool currentlyVisible = self->hookOverlayVisible.load();
        if (!currentlyVisible && self->hookDesktopOnly.load()) {
            const HWND fg = GetForegroundWindow();
            if (!IsDesktopSurfaceForeground(fg)) {
                return CallNextHookEx(nullptr, code, wparam, lparam);
            }
        }

        if (const HWND target = self->hookTarget.load()) {
            if (!self->hookConsumedDown) {
                self->hookConsumedDown = true;
                AllowSetForegroundWindow(GetCurrentProcessId());
                PostMessageW(target, kMsgToggle, 0, 0);
            }
            return 1;
        }
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }

    bool Start() {
        if (host) return true;
        EnsureTemplate();
        ReloadConfigIfChanged(true);

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_DBLCLKS;
        wc.hInstance = instance;
        wc.lpfnWndProc = HostWndProc;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kHostClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

        host = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kHostClass, L"Lume 快速搜索",
                               WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!host) return false;
        window_layer::Register(host, window_layer::Kind::Popup);
        SetTimer(host, kTimerConfigPoll, 10000, nullptr);

        // Start async search worker thread.
        searchStop = false;
        searchThread = std::thread([this] { SearchWorkerLoop(); });

        // Start global keyboard hook thread.
        hookTarget = host;
        hookThread = std::thread([this] {
            hookSelf = this;
            MSG msg{};
            PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
            hookThreadId = GetCurrentThreadId();
            HHOOK hHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, GetModuleHandleW(nullptr), 0);
            if (hHook) {
                while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                UnhookWindowsHookEx(hHook);
            }
            hookThreadId = 0;
            hookSelf = nullptr;
        });

        diag::Log("quick-search", "QuickSearch started (hotkey=" + config.hotkeyText + ")");
        return true;
    }

    void Shutdown() {
        hookEnabled = false;
        hookTarget = nullptr;
        hookOverlayVisible = false;
        if (hookThread.joinable()) {
            const DWORD tid = hookThreadId.load();
            if (tid) PostThreadMessageW(tid, WM_QUIT, 0, 0);
            hookThread.join();
        }
        {
            std::lock_guard lock(searchMutex);
            searchStop = true;
        }
        searchCv.notify_all();
        if (searchThread.joinable()) searchThread.join();
        engine.Shutdown();
        icons.Stop();
        DestroyEditor();
        material.Detach();
        if (host) {
            KillTimer(host, kTimerDebounce);
            KillTimer(host, kTimerToast);
            KillTimer(host, kTimerConfigPoll);
            KillTimer(host, kTimerIconRetry);
            KillTimer(host, kTimerWarmupRefresh);
            DestroyWindow(host);
            host = nullptr;
        }
        surface.Release();
    }

    void SearchWorkerLoop() {
        for (;;) {
            std::uint64_t seq = 0;
            std::wstring q;
            FileSearchFilter f = FileSearchFilter::All;
            int maxRes = 80;
            {
                std::unique_lock lock(searchMutex);
                searchCv.wait(lock, [this] { return searchStop || searchHasRequest; });
                if (searchStop) break;
                seq = searchSeq;
                q = pendingQuery;
                f = pendingFilter;
                maxRes = pendingMaxResults;
                searchHasRequest = false;
            }
            auto res = engine.Search(q, f, static_cast<std::uint32_t>(maxRes));
            {
                std::lock_guard lock(resultMutex);
                if (seq >= completedSeq) {
                    completedSeq = seq;
                    completedResult = std::move(res);
                    hasCompletedResult = true;
                }
            }
            if (host) PostMessageW(host, kMsgSearchDone, 0, 0);
        }
    }

    void ScheduleSearch(bool immediate) {
        if (!host) return;
        KillTimer(host, kTimerDebounce);
        if (immediate) {
            DispatchSearchNow();
        } else {
            SetTimer(host, kTimerDebounce, 18, nullptr);
        }
    }

    void DispatchSearchNow() {
        if (!host) return;
        if (config.preferEverything && config.autoStartEverything && !everythingAutoLaunched &&
            !engine.IsEverythingReady() && !config.everythingPath.empty()) {
            everythingAutoLaunched = true;
            const auto evWide = Utf8ToWide(config.everythingPath);
            std::error_code ec;
            if (fs::is_regular_file(evWide, ec)) {
                ShellExecuteW(nullptr, L"open", evWide.c_str(), L"-startup", nullptr, SW_SHOWNORMAL);
            }
        }
        {
            std::lock_guard lock(searchMutex);
            ++searchSeq;
            pendingQuery = query;
            pendingFilter = filter;
            pendingMaxResults = config.maxResults;
            searchHasRequest = true;
        }
        searchCv.notify_one();
    }

    // ---- Geometry helpers (DIP) ----
    WidgetRect FilterTabRect(int idx) const {
        static constexpr float widths[] = {48.f, 60.f, 48.f, 48.f};
        float x = kPanelWidth - 22.f;
        for (int i = 3; i >= 0; --i) {
            x -= widths[i];
            if (i == idx) return {x, kHeaderY, widths[i], 28.f};
            x -= 4.f;
        }
        return {};
    }

    WidgetRect SearchPillRect() const {
        return {kSearchPillX, kSearchPillY, kPanelWidth - kSearchPillX * 2.f, kSearchPillH};
    }

    WidgetRect ClearButtonRect() const {
        const auto pill = SearchPillRect();
        return {pill.x + pill.width - 30.f, pill.y + 7.f, 24.f, 24.f};
    }

    WidgetRect EditorRectDip() const {
        const auto pill = SearchPillRect();
        return {pill.x + 38.f, pill.y + 5.f, pill.width - 74.f, pill.height - 10.f};
    }

    WidgetRect ViewportRect() const {
        return {16.f, kListTop, kPanelWidth - 32.f, kListBottom - kListTop};
    }

    float MaxScroll() const {
        const float content = static_cast<float>(result.items.size()) * kRowHeight;
        return std::max(0.f, content - (kListBottom - kListTop));
    }

    void EnsureSelectedVisible() {
        if (selectedIndex < 0 || selectedIndex >= static_cast<int>(result.items.size())) return;
        const float rowTop = static_cast<float>(selectedIndex) * kRowHeight;
        const float rowBottom = rowTop + kRowHeight;
        const float viewH = kListBottom - kListTop;
        if (rowTop < scroll) scroll = rowTop;
        else if (rowBottom > scroll + viewH) scroll = rowBottom - viewH;
        scroll = std::clamp(scroll, 0.f, MaxScroll());
    }

    // ---- Transparent DirectWriteEdit (same dual-pass technique as Organizer) ----
    void RequestEditorPaint() {
        if (editor && !editorPaintPending) {
            editorPaintPending = true;
            PostMessageW(editor, kMsgPresentEditor, 0, 0);
        }
    }

    bool PresentEditor() {
        if (!editor || editorPainting) return false;
        RECT rect{};
        GetClientRect(editor, &rect);
        const int width = rect.right, height = rect.bottom;
        if (width <= 0 || height <= 0) return false;
        EditorDib black(width, height), white(width, height);
        if (!black.pixels || !white.pixels) return false;

        const bool focused = (GetFocus() == editor) && !composing;
        const auto blink = GetCaretBlinkTime();
        const UINT interval = (focused && blink && blink != INFINITE) ? std::max(250u, blink) : 0;
        if (interval != editorCaretInterval) {
            KillTimer(editor, kTimerCaret);
            editorCaretInterval = interval;
            editorCaretVisible = true;
            if (interval) SetTimer(editor, kTimerCaret, interval, nullptr);
        }

        editorPainting = true;
        for (int pass = 0; pass < 2; ++pass) {
            auto &dib = pass ? white : black;
            editorMatte = pass ? RGB(255, 255, 255) : RGB(0, 0, 0);
            FillRect(dib.dc, &rect, static_cast<HBRUSH>(GetStockObject(pass ? WHITE_BRUSH : BLACK_BRUSH)));
            CallWindowProcW(editorOrigProc, editor, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dib.dc),
                            PRF_CLIENT | PRF_ERASEBKGND);
            if (!GetWindowTextLengthW(editor) && !composing) {
                RECT textRect{};
                SendMessageW(editor, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&textRect));
                textRect.top = rect.top;
                textRect.bottom = rect.bottom;
                const BYTE ch = pass ? 255 : 148;
                direct_write::Style style;
                style.size = 13.5f * static_cast<float>(editorDpi ? editorDpi : 96) / 96.f;
                style.flags = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_LEFT;
                direct_write::Draw(dib.dc, L"搜索全盘文件、文件夹或应用...", textRect, RGB(ch, ch, ch), style);
            }
            GUITHREADINFO caret{};
            caret.cbSize = sizeof(caret);
            if (focused && editorCaretVisible && GetGUIThreadInfo(GetCurrentThreadId(), &caret) &&
                caret.hwndCaret == editor) {
                FillRect(dib.dc, &caret.rcCaret, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            }
        }
        editorPainting = false;
        GdiFlush();

        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto index = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
                const auto b = black.pixels[index], w = white.pixels[index];
                int alpha = 0;
                for (const int shift : {0, 8, 16}) {
                    alpha = std::max(alpha, 255 - static_cast<int>((w >> shift) & 255) + static_cast<int>((b >> shift) & 255));
                }
                alpha = std::clamp(alpha, 0, 255);
                auto pixel = static_cast<std::uint32_t>(alpha) << 24;
                for (const int shift : {0, 8, 16}) {
                    pixel |= static_cast<std::uint32_t>(std::min(static_cast<int>((b >> shift) & 255), alpha)) << shift;
                }
                if (!(pixel >> 24)) pixel = 0x01000000u;
                black.pixels[index] = pixel;
            }
        }
        POINT origin{};
        SIZE size{width, height};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        return UpdateLayeredWindow(editor, nullptr, nullptr, &size, black.dc, &origin, 0, &blend, ULW_ALPHA) != FALSE;
    }

    void PositionEditor() {
        if (!editor || !host) return;
        const auto rect = EditorRectDip();
        const float scale = static_cast<float>(dpi) / 96.f;
        POINT origin{static_cast<LONG>(std::lround(rect.x * scale)), static_cast<LONG>(std::lround(rect.y * scale))};
        ClientToScreen(host, &origin);
        const int w = std::max(1, static_cast<int>(std::lround(rect.width * scale)));
        const int h = std::max(1, static_cast<int>(std::lround(rect.height * scale)));
        SetWindowPos(editor, HWND_TOPMOST, origin.x, origin.y, w, h, SWP_NOACTIVATE);

        if (editorDpi != dpi) {
            editorDpi = dpi;
            HFONT next = CreateFontW(-MulDiv(14, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                     DEFAULT_PITCH, ui_font::Family(L"搜索"));
            if (next) {
                SendMessageW(editor, WM_SETFONT, reinterpret_cast<WPARAM>(next), FALSE);
                if (editorFont) DeleteObject(editorFont);
                editorFont = next;
            }
            const int pad = MulDiv(2, static_cast<int>(dpi), 96);
            SendMessageW(editor, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(pad, pad));
        }
        RequestEditorPaint();
    }

    bool EnsureEditor() {
        if (editor && IsWindow(editor)) return true;
        editor = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TOPMOST, L"EDIT", query.c_str(),
                                 WS_POPUP | ES_AUTOHSCROLL, 0, 0, 1, 1, host, nullptr, instance, nullptr);
        if (!editor) return false;
        window_layer::Register(editor, window_layer::Kind::Editor, host);
        if (!direct_write_edit::Attach(editor)) {
            DestroyWindow(editor);
            editor = nullptr;
            return false;
        }
        SetPropW(editor, kEditorProp, reinterpret_cast<HANDLE>(this));
        editorOrigProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(editor, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditorWndProc)));
        SendMessageW(editor, EM_SETLIMITTEXT, 240, 0);
        editorDpi = 0;
        PositionEditor();
        PresentEditor();
        return true;
    }

    void DestroyEditor() {
        if (editor) {
            KillTimer(editor, kTimerCaret);
            RemovePropW(editor, kEditorProp);
            DestroyWindow(editor);
            editor = nullptr;
            editorOrigProc = nullptr;
        }
        if (editorFont) {
            DeleteObject(editorFont);
            editorFont = nullptr;
        }
        editorDpi = 0;
        editorPaintPending = false;
        editorCaretInterval = 0;
        composing = false;
    }

    void ShowToast(std::wstring text) {
        toastText = std::move(text);
        toastUntil = GetTickCount64() + 1800;
        if (host) SetTimer(host, kTimerToast, 1850, nullptr);
        Paint();
    }

    void RefreshIcons() {
        if (!visible || !host) return;
        std::vector<std::wstring> paths;
        const std::size_t first = static_cast<std::size_t>(std::max(0.f, scroll / kRowHeight));
        const std::size_t count = std::min<std::size_t>(result.items.size(), first + 18);
        paths.reserve(count > first ? count - first : 0);
        for (std::size_t i = first; i < count; ++i) {
            paths.push_back(result.items[i].fullPath);
        }
        const HWND target = host;
        if (icons.SetPaths(paths, [target] {
                if (target) PostMessageW(target, kMsgIconsReady, 0, 0);
            }, OrganizerIconPixelsForDpi(dpi))) {
            SetTimer(host, kTimerIconRetry, 450, nullptr);
        }
    }

    void UpdateMaterial() {
        if (!host || !visible) return;
        const auto pill = SearchPillRect();
        LumeMaterialParameters params{};
        params.size = sizeof(LumeMaterialParameters);
        params.owner = host;
        params.frosted = 0;  // Liquid glass (LumeGlass.dll)
        params.cornerRadius = widget_corner::Resolve(glass_scope::Organizer, kCornerRadius, 1.f);
        params.contactX = -.55f;
        params.contactY = -.80f;
        params.studioScope = glass_scope::Organizer;
        params.panelCount = 1;
        params.panels[0] = {pill.x, pill.y, pill.width, pill.height, pill.height * 0.5f};
        SubmitMaterial(material, params, lastMaterial);
    }

    void Paint() {
        if (!host || !visible) return;
        if (!canvas.Begin(kPanelWidth, kPanelHeight, dpi)) return;

        const bool glassReady = (material.State() == WidgetMaterialState::Ready);
        const float radius = widget_corner::Resolve(glass_scope::Organizer, kCornerRadius, 1.f);
        // Subtle dark glass backing (stronger when LumeGlass falls back).
        canvas.Rounded({0, 0, kPanelWidth, kPanelHeight}, radius, 0x12151e, glassReady ? 0.28f : 0.88f);
        Outline(canvas, {0.5f, 0.5f, kPanelWidth - 1.f, kPanelHeight - 1.f}, radius - 0.5f,
                glassReady ? 0.22f : 0.30f, 1.f, 0xffffff);

        // Header: Organizer-style 2x2 grid glyph + title + filter tabs.
        DrawOrganizerGlyph(canvas, 22.f, kHeaderY + 6.f, 16.f, 0.85f);
        canvas.Text(L"快速搜索", {46.f, kHeaderY, 160.f, 28.f}, 14.f, 0xffffff, 0.96f,
                    WidgetTextWeight::Semibold, WidgetTextAlign::Left);

        static constexpr const wchar_t *kTabLabels[] = {L"全部", L"文件夹", L"文件", L"应用"};
        for (int i = 0; i < 4; ++i) {
            const auto tabRect = FilterTabRect(i);
            const bool active = (static_cast<int>(filter) == i);
            const bool hot = (hoverTab == i);
            if (active || hot) {
                canvas.Rounded(tabRect, 9.f, 0xffffff, active ? 0.18f : 0.08f);
            }
            if (active) {
                Outline(canvas, {tabRect.x + .5f, tabRect.y + .5f, tabRect.width - 1.f, tabRect.height - 1.f},
                        8.5f, 0.32f, 1.f, 0xffffff);
            }
            canvas.Text(kTabLabels[i], tabRect, 12.f, 0xffffff, active ? 0.98f : 0.70f,
                        active ? WidgetTextWeight::Semibold : WidgetTextWeight::Normal, WidgetTextAlign::Center);
        }

        // Search pill capsule (matching Organizer's glass pill).
        const auto pill = SearchPillRect();
        canvas.Rounded(pill, pill.height * 0.5f, 0x0d1018, glassReady ? 0.26f : 0.50f);
        Outline(canvas, {pill.x + .5f, pill.y + .5f, pill.width - 1.f, pill.height - 1.f},
                pill.height * 0.5f - .5f, 0.22f, 1.f, 0xffffff);
        DrawSearchGlyph(canvas, pill.x + 12.f, pill.y + 10.f, 18.f, 0.85f);

        if (!query.empty()) {
            const auto clr = ClearButtonRect();
            if (hoverClear) canvas.Rounded(clr, 12.f, 0xffffff, 0.14f);
            const float cx = clr.x + clr.width * 0.5f, cy = clr.y + clr.height * 0.5f;
            canvas.Line(cx - 4.f, cy - 4.f, cx + 4.f, cy + 4.f, 0xffffff, 0.72f, 1.4f);
            canvas.Line(cx + 4.f, cy - 4.f, cx - 4.f, cy + 4.f, 0xffffff, 0.72f, 1.4f);
        }

        // Results list viewport.
        const auto vp = ViewportRect();
        if (result.items.empty()) {
            const std::wstring emptyTitle = query.empty()
                ? (result.engine == "local-indexing" ? L"正在建立高速本地索引..." : L"输入文件名、后缀或关键词即可秒搜")
                : (result.engine == "local-indexing" ? L"正在索引磁盘，请稍候..." : L"没有找到匹配的文件");
            const std::wstring emptySub = result.everythingAvailable
                ? L"支持多关键词空格分隔，以及 ext:pdf / folder: 等 Everything 语法"
                : L"未检测到 Everything 运行，已自动启用内置高速本地引擎";
            canvas.Text(emptyTitle, {vp.x, vp.y + 110.f, vp.width, 24.f}, 14.f, 0xffffff, 0.82f,
                        WidgetTextWeight::Medium, WidgetTextAlign::Center);
            canvas.Text(emptySub, {vp.x, vp.y + 138.f, vp.width, 20.f}, 11.5f, 0xffffff, 0.48f,
                        WidgetTextWeight::Normal, WidgetTextAlign::Center);
        } else if (canvas.PushClip(vp)) {
            const std::size_t first = static_cast<std::size_t>(std::max(0.f, std::floor(scroll / kRowHeight)));
            const std::size_t last = std::min<std::size_t>(
                result.items.size(),
                static_cast<std::size_t>(std::ceil((scroll + vp.height) / kRowHeight)) + 1);
            for (std::size_t i = first; i < last; ++i) {
                const auto &item = result.items[i];
                const float y = vp.y + static_cast<float>(i) * kRowHeight - scroll;
                const WidgetRect row{vp.x + 2.f, y + 2.f, vp.width - 4.f, kRowHeight - 4.f};
                const bool chosen = (static_cast<int>(i) == selectedIndex);
                const bool hot = (static_cast<int>(i) == hoverIndex);
                if (chosen || hot) {
                    // Exact Organizer selection/hover visual language.
                    const std::uint32_t rgb = chosen ? 0x99d1ffu : 0xcce8ffu;
                    canvas.Rounded(row, 10.f, rgb, chosen ? (hot ? 0.34f : 0.26f) : 0.14f);
                    Outline(canvas, {row.x + .5f, row.y + .5f, row.width - 1.f, row.height - 1.f},
                            9.5f, chosen ? 0.58f : 0.30f, 1.f, rgb);
                }

                const WidgetRect iconRect{row.x + 10.f, row.y + (row.height - 30.f) * 0.5f, 30.f, 30.f};
                const auto bmp = icons.Find(item.fullPath);
                if (!canvas.ImageBitmap(bmp, iconRect)) {
                    DrawFallbackIcon(canvas, iconRect, item.isFolder);
                }

                const std::wstring sizeStr = FormatSize(item.sizeBytes, item.isFolder);
                const float sizeW = std::max(54.f, std::ceil(canvas.MeasureText(sizeStr, 10.5f)) + 8.f);
                const float textX = iconRect.x + iconRect.width + 12.f;
                const float textW = std::max(60.f, (row.x + row.width - sizeW - 12.f) - textX);

                const auto nameFit = FitEllipsis(canvas, item.name, textW, 13.5f, WidgetTextWeight::Semibold);
                const auto dirFit = FitEllipsis(canvas, item.directory, textW, 10.5f, WidgetTextWeight::Normal);
                canvas.Text(nameFit, {textX, row.y + 4.f, textW, 19.f}, 13.5f, 0xffffff, 0.96f,
                            WidgetTextWeight::Semibold, WidgetTextAlign::Left);
                canvas.Text(dirFit, {textX, row.y + 23.f, textW, 16.f}, 10.5f, 0xffffff, 0.52f,
                            WidgetTextWeight::Normal, WidgetTextAlign::Left);
                canvas.Text(sizeStr, {row.x + row.width - sizeW - 8.f, row.y + 12.f, sizeW, 18.f},
                            10.5f, 0xffffff, chosen ? 0.78f : 0.48f, WidgetTextWeight::Normal, WidgetTextAlign::Right);
            }
            canvas.PopClip();
        }

        // Bottom subtle divider + status bar.
        canvas.Line(20.f, kListBottom + 2.f, kPanelWidth - 20.f, kListBottom + 2.f, 0xffffff, 0.10f, 1.f);
        const float footY = kListBottom + 7.f;
        const bool showingToast = !toastText.empty() && GetTickCount64() < toastUntil;
        if (showingToast) {
            canvas.Text(toastText, {22.f, footY, 260.f, 22.f}, 11.f, 0x7ce89e, 0.96f,
                        WidgetTextWeight::Semibold, WidgetTextAlign::Left);
        } else {
            wchar_t statusBuf[128]{};
            if (result.engine == "everything") {
                std::swprintf(statusBuf, 128, L"Everything · %u 项 · %.1f ms", result.totalMatches, result.elapsedMs);
            } else if (result.engine == "local-indexing") {
                std::swprintf(statusBuf, 128, L"本地索引中 (%zu) · %u 项 · %.1f ms",
                              result.localIndexedCount, result.totalMatches, result.elapsedMs);
            } else if (result.engine == "local") {
                std::swprintf(statusBuf, 128, L"本地引擎 (%zu) · %u 项 · %.1f ms",
                              result.localIndexedCount, result.totalMatches, result.elapsedMs);
            } else {
                std::swprintf(statusBuf, 128, L"快捷键 %ls", Utf8ToWide(config.hotkeyText).c_str());
            }
            canvas.Text(statusBuf, {22.f, footY, 270.f, 22.f}, 10.5f, 0xffffff, 0.56f,
                        WidgetTextWeight::Normal, WidgetTextAlign::Left);
        }
        canvas.Text(L"Enter 打开 · Ctrl+Enter 定位 · Ctrl+C 复制 · Tab 筛选 · Esc 关闭",
                    {280.f, footY, kPanelWidth - 302.f, 22.f}, 10.f, 0xffffff, 0.44f,
                    WidgetTextWeight::Normal, WidgetTextAlign::Right);

        WidgetBitmap bitmap;
        if (canvas.Finish(bitmap)) {
            surface.Present(host, bitmap);
        }
    }

    void ShowOverlay() {
        if (!host) return;
        ReloadConfigIfChanged(false);

        POINT cursor{};
        GetCursorPos(&cursor);
        HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        RECT work{0, 0, 1920, 1080};
        if (mon && GetMonitorInfoW(mon, &mi)) work = mi.rcWork;

        UINT monDpi = 96;
        if (const HWND shell = GetShellWindow()) {
            const UINT candidate = GetDpiForWindow(host);
            if (candidate >= 96) monDpi = candidate;
            (void)shell;
        }
        // Position first so Windows computes exact monitor DPI for mixed-DPI setups.
        const int approxX = work.left + ((work.right - work.left) - 640) / 2;
        const int approxY = work.top + static_cast<int>((work.bottom - work.top) * 0.20);
        SetWindowPos(host, HWND_TOPMOST, approxX, approxY, 640, 460, SWP_NOACTIVATE);
        dpi = GetDpiForWindow(host);
        if (dpi < 96) dpi = monDpi;

        const float scale = static_cast<float>(dpi) / 96.f;
        const int pxW = static_cast<int>(std::lround(kPanelWidth * scale));
        const int pxH = static_cast<int>(std::lround(kPanelHeight * scale));
        const int x = work.left + ((work.right - work.left) - pxW) / 2;
        const int y = work.top + std::max(48, static_cast<int>((work.bottom - work.top) * 0.18));
        SetWindowPos(host, HWND_TOPMOST, x, y, pxW, pxH, SWP_NOACTIVATE);

        visible = true;
        hookOverlayVisible = true;
        UpdateMaterial();
        Paint();
        ShowWindow(host, SW_SHOW);

        // Reliably bring search overlay to foreground even when invoked via global hook.
        const HWND fg = GetForegroundWindow();
        const DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        const DWORD myTid = GetCurrentThreadId();
        const bool attached = (fgTid != 0 && fgTid != myTid) && (AttachThreadInput(myTid, fgTid, TRUE) != FALSE);
        SetForegroundWindow(host);
        if (EnsureEditor()) {
            PositionEditor();
            ShowWindow(editor, SW_SHOW);
            SetWindowPos(editor, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            SetFocus(editor);
            SendMessageW(editor, EM_SETSEL, 0, -1);
            RequestEditorPaint();
        }
        if (attached) AttachThreadInput(myTid, fgTid, FALSE);

        ScheduleSearch(true);
    }

    void HideOverlay() {
        if (!visible) return;
        visible = false;
        hookOverlayVisible = false;
        menuOpen = false;
        hoverIndex = -1;
        hoverTab = -1;
        hoverClear = false;
        KillTimer(host, kTimerDebounce);
        KillTimer(host, kTimerIconRetry);
        KillTimer(host, kTimerWarmupRefresh);
        if (editor) ShowWindow(editor, SW_HIDE);
        if (host) ShowWindow(host, SW_HIDE);
        material.Detach();
        lastMaterial = {};
        icons.Suspend();
    }

    void ToggleOverlay() {
        if (visible) HideOverlay();
        else ShowOverlay();
    }

    void ActivateSelected(bool revealOnly = false, bool asAdmin = false) {
        if (selectedIndex < 0 || selectedIndex >= static_cast<int>(result.items.size())) return;
        const std::wstring path = result.items[static_cast<std::size_t>(selectedIndex)].fullPath;
        HideOverlay();
        if (revealOnly) RevealInExplorer(nullptr, path);
        else OpenFileItem(nullptr, path, asAdmin);
    }

    void CopySelectedPath() {
        if (selectedIndex < 0 || selectedIndex >= static_cast<int>(result.items.size())) return;
        const std::wstring &path = result.items[static_cast<std::size_t>(selectedIndex)].fullPath;
        if (CopyTextToClipboard(host, path)) {
            ShowToast(L"✓ 已复制完整路径");
        }
    }

    void ShowContextMenu(POINT screenPt) {
        if (selectedIndex < 0 || selectedIndex >= static_cast<int>(result.items.size())) return;
        const auto &item = result.items[static_cast<std::size_t>(selectedIndex)];
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, kMenuOpen, L"打开\tEnter");
        AppendMenuW(menu, MF_STRING, kMenuReveal, L"打开所在文件夹\tCtrl+Enter");
        AppendMenuW(menu, MF_STRING, kMenuCopyPath, L"复制完整路径\tCtrl+C");
        if (!item.isFolder && IsExecutableFile(item.fullPath)) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, kMenuRunAdmin, L"以管理员身份运行");
        }
        if (!result.everythingAvailable && !config.everythingPath.empty()) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, kMenuLaunchEverything, L"启动 Everything 加速搜索");
        }
        menuOpen = true;
        const UINT cmd = static_cast<UINT>(TrackPopupMenuEx(
            menu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_RIGHTBUTTON,
            screenPt.x, screenPt.y, host, nullptr));
        menuOpen = false;
        DestroyMenu(menu);

        if (cmd == kMenuOpen) ActivateSelected(false, false);
        else if (cmd == kMenuReveal) ActivateSelected(true, false);
        else if (cmd == kMenuCopyPath) CopySelectedPath();
        else if (cmd == kMenuRunAdmin) ActivateSelected(false, true);
        else if (cmd == kMenuLaunchEverything) {
            const auto evWide = Utf8ToWide(config.everythingPath);
            ShellExecuteW(nullptr, L"open", evWide.c_str(), L"-startup", nullptr, SW_SHOWNORMAL);
            ShowToast(L"正在启动 Everything...");
        }
    }

    void CycleFilter(bool reverse) {
        int next = static_cast<int>(filter) + (reverse ? 3 : 1);
        filter = static_cast<FileSearchFilter>(next % 4);
        selectedIndex = 0;
        scroll = 0.f;
        Paint();
        ScheduleSearch(true);
    }

    int RowAtPoint(float dipX, float dipY) const {
        const auto vp = ViewportRect();
        if (!ContainsRect(vp, dipX, dipY)) return -1;
        const int idx = static_cast<int>(std::floor((dipY - vp.y + scroll) / kRowHeight));
        if (idx < 0 || idx >= static_cast<int>(result.items.size())) return -1;
        return idx;
    }

    int TabAtPoint(float dipX, float dipY) const {
        for (int i = 0; i < 4; ++i) {
            if (ContainsRect(FilterTabRect(i), dipX, dipY)) return i;
        }
        return -1;
    }

    // ---- Window Procedures ----
    static LRESULT CALLBACK EditorWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
        auto *self = reinterpret_cast<Impl *>(GetPropW(hwnd, kEditorProp));
        if (!self) return DefWindowProcW(hwnd, msg, wparam, lparam);
        const auto orig = self->editorOrigProc;

        if (msg == kMsgPresentEditor) {
            self->editorPaintPending = false;
            self->PresentEditor();
            return 0;
        }
        if (msg == WM_TIMER && wparam == kTimerCaret) {
            self->editorCaretVisible = !self->editorCaretVisible;
            self->RequestEditorPaint();
            return 0;
        }
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            self->RequestEditorPaint();
            return 0;
        }
        if (msg == WM_ERASEBKGND) return 1;
        if (msg == WM_IME_STARTCOMPOSITION) self->composing = true;
        if (msg == WM_IME_ENDCOMPOSITION) self->composing = false;

        if (msg == WM_KEYDOWN && !self->composing) {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wparam == VK_ESCAPE) {
                self->HideOverlay();
                return 0;
            }
            if (wparam == VK_RETURN) {
                self->ActivateSelected(ctrl, false);
                return 0;
            }
            if (wparam == VK_UP) {
                if (!self->result.items.empty()) {
                    self->selectedIndex = std::max(0, self->selectedIndex - 1);
                    self->EnsureSelectedVisible();
                    self->Paint();
                    self->RefreshIcons();
                }
                return 0;
            }
            if (wparam == VK_DOWN) {
                if (!self->result.items.empty()) {
                    self->selectedIndex = std::min(static_cast<int>(self->result.items.size()) - 1, self->selectedIndex + 1);
                    self->EnsureSelectedVisible();
                    self->Paint();
                    self->RefreshIcons();
                }
                return 0;
            }
            if (wparam == VK_PRIOR || wparam == VK_NEXT) {
                if (!self->result.items.empty()) {
                    const int step = 6 * (wparam == VK_PRIOR ? -1 : 1);
                    self->selectedIndex = std::clamp(self->selectedIndex + step, 0,
                                                     static_cast<int>(self->result.items.size()) - 1);
                    self->EnsureSelectedVisible();
                    self->Paint();
                    self->RefreshIcons();
                }
                return 0;
            }
            if (wparam == VK_TAB) {
                self->CycleFilter(shift);
                return 0;
            }
            if (ctrl && wparam == 'C') {
                DWORD selStart = 0, selEnd = 0;
                SendMessageW(hwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
                if (selStart == selEnd && !self->result.items.empty()) {
                    self->CopySelectedPath();
                    return 0;
                }
            }
        }
        if (msg == WM_CHAR && (wparam == VK_TAB || wparam == VK_RETURN || wparam == VK_ESCAPE)) {
            return 0;
        }
        if (msg == WM_MOUSEWHEEL) {
            SendMessageW(self->host, msg, wparam, lparam);
            return 0;
        }

        if (msg == WM_KILLFOCUS && self->visible && !self->menuOpen) {
            const HWND nextFocus = reinterpret_cast<HWND>(wparam);
            if (nextFocus != self->host && nextFocus != self->editor) {
                PostMessageW(self->host, kMsgDismiss, 0, 0);
            }
        }
        const LRESULT res = CallWindowProcW(orig, hwnd, msg, wparam, lparam);
        if (msg == WM_CHAR || msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_PASTE || msg == WM_CUT ||
            msg == WM_CLEAR || msg == WM_IME_COMPOSITION || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
            msg == WM_MOUSEMOVE || msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == EM_SETSEL) {
            if (msg == WM_SETFOCUS) self->editorCaretVisible = true;
            if (msg == WM_CHAR || msg == WM_KEYUP || msg == WM_PASTE || msg == WM_CUT || msg == WM_CLEAR ||
                msg == WM_IME_COMPOSITION) {
                const auto nextText = GetEditText(hwnd);
                if (nextText != self->query) {
                    self->query = nextText;
                    self->selectedIndex = 0;
                    self->scroll = 0.f;
                    self->Paint();
                    self->ScheduleSearch(false);
                }
            }
            self->RequestEditorPaint();
        }
        return res;
    }

    static LRESULT CALLBACK HostWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
        auto *self = reinterpret_cast<Impl *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<Impl *>(reinterpret_cast<CREATESTRUCTW *>(lparam)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return TRUE;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wparam, lparam);

        switch (msg) {
        case kMsgToggle:
            self->ToggleOverlay();
            return 0;
        case kMsgDismiss:
            self->HideOverlay();
            return 0;
        case kMsgSearchDone: {
            bool updated = false;
            {
                std::lock_guard lock(self->resultMutex);
                if (self->hasCompletedResult) {
                    self->result = std::move(self->completedResult);
                    self->hasCompletedResult = false;
                    updated = true;
                }
            }
            if (updated && self->visible) {
                if (self->result.items.empty()) self->selectedIndex = -1;
                else self->selectedIndex = std::clamp(self->selectedIndex, 0, static_cast<int>(self->result.items.size()) - 1);
                self->scroll = std::clamp(self->scroll, 0.f, self->MaxScroll());
                self->Paint();
                self->RefreshIcons();
                const bool needsWarmup = (self->result.engine == "local-indexing") ||
                    (self->config.preferEverything && !self->result.everythingAvailable && self->everythingAutoLaunched);
                if (needsWarmup) SetTimer(hwnd, kTimerWarmupRefresh, 900, nullptr);
                else KillTimer(hwnd, kTimerWarmupRefresh);
            }
            return 0;
        }
        case kMsgIconsReady:
            if (self->visible) self->Paint();
            return 0;
        case LumeMaterialStatusChangedMessage:
            if (self->visible) self->Paint();
            return 0;
        case WM_TIMER:
            if (wparam == kTimerDebounce) {
                KillTimer(hwnd, kTimerDebounce);
                self->DispatchSearchNow();
            } else if (wparam == kTimerToast) {
                KillTimer(hwnd, kTimerToast);
                self->toastText.clear();
                self->Paint();
            } else if (wparam == kTimerConfigPoll) {
                self->ReloadConfigIfChanged(false);
            } else if (wparam == kTimerIconRetry) {
                if (!self->visible || !self->icons.RetryMissing()) KillTimer(hwnd, kTimerIconRetry);
            } else if (wparam == kTimerWarmupRefresh) {
                if (!self->visible) KillTimer(hwnd, kTimerWarmupRefresh);
                else self->DispatchSearchNow();
            }
            return 0;
        case WM_CTLCOLOREDIT:
            SetTextColor(reinterpret_cast<HDC>(wparam), RGB(255, 255, 255));
            SetBkColor(reinterpret_cast<HDC>(wparam), self->editorMatte);
            return reinterpret_cast<LRESULT>(GetStockObject(
                self->editorMatte == RGB(255, 255, 255) ? WHITE_BRUSH : BLACK_BRUSH));
        case WM_ACTIVATE: {
            const WORD state = LOWORD(wparam);
            const HWND other = reinterpret_cast<HWND>(lparam);
            if (state == WA_INACTIVE && self->visible && !self->menuOpen) {
                if (other != self->editor && other != self->host) {
                    self->HideOverlay();
                }
            }
            return 0;
        }
        case WM_MOVE:
            self->PositionEditor();
            return 0;
        case WM_DPICHANGED: {
            self->dpi = HIWORD(wparam);
            const auto *suggested = reinterpret_cast<const RECT *>(lparam);
            if (suggested) {
                SetWindowPos(hwnd, HWND_TOPMOST, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOACTIVATE);
            }
            self->UpdateMaterial();
            self->PositionEditor();
            self->Paint();
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const short delta = GET_WHEEL_DELTA_WPARAM(wparam);
            const float next = std::clamp(self->scroll - static_cast<float>(delta) * 0.55f, 0.f, self->MaxScroll());
            if (std::abs(next - self->scroll) > 0.5f) {
                self->scroll = next;
                self->Paint();
                self->RefreshIcons();
                const bool needsWarmup = (self->result.engine == "local-indexing") ||
                    (self->config.preferEverything && !self->result.everythingAvailable && self->everythingAutoLaunched);
                if (needsWarmup) SetTimer(hwnd, kTimerWarmupRefresh, 900, nullptr);
                else KillTimer(hwnd, kTimerWarmupRefresh);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            const float scale = static_cast<float>(self->dpi) / 96.f;
            const float dx = static_cast<float>(GET_X_LPARAM(lparam)) / scale;
            const float dy = static_cast<float>(GET_Y_LPARAM(lparam)) / scale;
            const int nextRow = self->RowAtPoint(dx, dy);
            const int nextTab = self->TabAtPoint(dx, dy);
            const bool nextClear = !self->query.empty() && ContainsRect(self->ClearButtonRect(), dx, dy);
            if (nextRow != self->hoverIndex || nextTab != self->hoverTab || nextClear != self->hoverClear) {
                self->hoverIndex = nextRow;
                self->hoverTab = nextTab;
                self->hoverClear = nextClear;
                self->Paint();
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            const float scale = static_cast<float>(self->dpi) / 96.f;
            const float dx = static_cast<float>(GET_X_LPARAM(lparam)) / scale;
            const float dy = static_cast<float>(GET_Y_LPARAM(lparam)) / scale;

            if (!self->query.empty() && ContainsRect(self->ClearButtonRect(), dx, dy)) {
                self->query.clear();
                if (self->editor) {
                    SetWindowTextW(self->editor, L"");
                    SetFocus(self->editor);
                    self->RequestEditorPaint();
                }
                self->selectedIndex = 0;
                self->scroll = 0.f;
                self->Paint();
                self->ScheduleSearch(true);
                return 0;
            }
            if (const int tab = self->TabAtPoint(dx, dy); tab >= 0) {
                self->filter = static_cast<FileSearchFilter>(tab);
                self->selectedIndex = 0;
                self->scroll = 0.f;
                self->Paint();
                self->ScheduleSearch(true);
                if (self->editor) SetFocus(self->editor);
                return 0;
            }
            if (ContainsRect(self->SearchPillRect(), dx, dy)) {
                if (self->editor) SetFocus(self->editor);
                return 0;
            }
            if (const int row = self->RowAtPoint(dx, dy); row >= 0) {
                self->selectedIndex = row;
                self->Paint();
                if (self->editor) SetFocus(self->editor);
                return 0;
            }
            if (dy < kSearchPillY) {
                ReleaseCapture();
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                self->PositionEditor();
                if (self->editor) SetFocus(self->editor);
                return 0;
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            const float scale = static_cast<float>(self->dpi) / 96.f;
            const float dx = static_cast<float>(GET_X_LPARAM(lparam)) / scale;
            const float dy = static_cast<float>(GET_Y_LPARAM(lparam)) / scale;
            if (const int row = self->RowAtPoint(dx, dy); row >= 0) {
                self->selectedIndex = row;
                self->ActivateSelected(false, false);
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            const float scale = static_cast<float>(self->dpi) / 96.f;
            const float dx = static_cast<float>(GET_X_LPARAM(lparam)) / scale;
            const float dy = static_cast<float>(GET_Y_LPARAM(lparam)) / scale;
            if (const int row = self->RowAtPoint(dx, dy); row >= 0) {
                self->selectedIndex = row;
                self->Paint();
                POINT pt{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                ClientToScreen(hwnd, &pt);
                self->ShowContextMenu(pt);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wparam == VK_ESCAPE) {
                self->HideOverlay();
                return 0;
            }
            break;
        default:
            break;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
};

thread_local QuickSearchSession::Impl *QuickSearchSession::Impl::hookSelf = nullptr;

QuickSearchSession::QuickSearchSession(HINSTANCE instance, std::string configPath)
    : impl_(std::make_unique<Impl>(instance, std::move(configPath))) {}

QuickSearchSession::~QuickSearchSession() { Shutdown(); }

void QuickSearchSession::EnsureConfigTemplate() const { impl_->EnsureTemplate(); }
bool QuickSearchSession::Start() { return impl_->Start(); }
void QuickSearchSession::Shutdown() { impl_->Shutdown(); }
void QuickSearchSession::Toggle() {
    if (impl_->host) PostMessageW(impl_->host, kMsgToggle, 0, 0);
}
void QuickSearchSession::Dismiss() {
    if (impl_->host) PostMessageW(impl_->host, kMsgDismiss, 0, 0);
}
bool QuickSearchSession::Visible() const { return impl_->visible; }

bool IsDesktopSurfaceForeground(HWND fg) {
    if (!fg) return true;
    if (IsRadialDesktopWindow(fg)) return true;
    HWND root = GetAncestor(fg, GA_ROOT);
    if (!root) root = fg;
    wchar_t cls[64]{};
    GetClassNameW(root, cls, 64);
    // Allow when the desktop shell/taskbar is focused (e.g. after Win+D or clicking empty taskbar).
    if (wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
        wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) {
        return true;
    }
    // Allow when a Lume desktop widget/Dock/Island holds focus, while excluding the manager settings window.
    DWORD pid = 0;
    GetWindowThreadProcessId(root, &pid);
    if (pid == GetCurrentProcessId() && wcscmp(cls, L"LumePageWindow") != 0 &&
        wcscmp(cls, L"LumeWebViewWindow") != 0) {
        return true;
    }
    return false;
}

}  // namespace lume::platform::windows
