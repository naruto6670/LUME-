#pragma once

#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <string_view>
#include <vector>

namespace lume::platform::windows::user_data {
namespace fs = std::filesystem;

// Users can select an existing folder. Only the files owned by these stores
// travel with the profile. In particular, never recurse through an arbitrary
// folder, the WebView2 profile, shell shortcuts, or a wallpaper library.
inline bool Digits(std::wstring_view value) {
    return !value.empty() && value.find_first_not_of(L"0123456789") == value.npos;
}
inline bool Strip(std::wstring_view& name, std::wstring_view suffix) {
    if (name.size() < suffix.size() || name.substr(name.size() - suffix.size()) != suffix) return false;
    name.remove_suffix(suffix.size());
    return true;
}
inline bool OwnedFile(std::wstring_view name, std::wstring_view folder) {
    // A quarantined to-do store is also a durable "do not create a blank
    // replacement" marker, even when no main file survived.
    const auto corrupt = name.rfind(L".corrupt.");
    if (corrupt != name.npos && Digits(name.substr(corrupt + 9))) name = name.substr(0, corrupt);
    else Strip(name, L".corrupt");
    Strip(name, L".bak");
    if (folder == L"todo-data\\local")
        return name == L"todo-data.json" || name == L"todo-outbox.json" || name == L"reminder-ledger.json" ||
               name == L"memos-sync-map.json";
    if (folder == L"dynamic-island-preferences.json.tools.images")
        return Strip(name, L".bin") && Digits(name);

    static constexpr std::wstring_view files[]{
        L"application-settings.json", L"diagnostics.json", L"glass-settings.json", L"update-notification.json",
        L"dock-preferences.json", L"organizer-preferences.json", L"radial-preferences.json",
        L"desktop-icons-preferences.json", L"taskbar-state.json", L"minimize-animation-preferences.json",
        L"dynamic-island-preferences.json", L"dynamic-island-preferences.json.tools",
        L"dynamic-island-preferences.json.tools-settings", L"dynamic-island-preferences-notifications.json",
        L"dynamic-island-preferences-reminder-history.json", L"dynamic-island-preferences-island-message.json",
        L"dynamic-island-preferences-display.json", L"weather-display.json", L"weather-location.json",
        L"weather-providers.json", L"notes.json", L"notes-widget.json", L"music-preferences.json", L"memos-sync.json",
        L"quick-search.json"
    };
    if (std::find(std::begin(files), std::end(files), name) != std::end(files)) return true;
    static constexpr std::wstring_view widgets[]{
        L"ui-preferences.json", L"calendar-preferences.json", L"performance-preferences.json",
        L"pomodoro-preferences.json", L"countdown-preferences.json", L"moments-preferences.json",
        L"spectrum-preferences.json", L"almanac-preferences.json", L"today-todo-preferences.json",
        L"weather-preferences.json", L"music-widget.json"
    };
    for (const auto suffix : {L".paused", L".timer", L".event", L".media", L".look"})
        if (Strip(name, suffix)) break;
    constexpr std::wstring_view instance = L".instance-";
    const auto at = name.find(instance);
    if (at != name.npos) {
        if (!Strip(name, L".json") || !Digits(name.substr(at + instance.size()))) return false;
        name = name.substr(0, at);
    }
    return std::find(std::begin(widgets), std::end(widgets), name) != std::end(widgets);
}

inline bool Inventory(const fs::path& root, std::vector<fs::path>& files) {
    for (const auto* folder : {L"", L"todo-data\\local", L"dynamic-island-preferences.json.tools.images"}) {
        fs::path directory = root;
        bool missing = false;
        for (const auto& part : fs::path(folder)) {
            directory /= part;
            const auto attributes = GetFileAttributesW(directory.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) {
                if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND) return false;
                missing = true;
                break;
            }
            if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        }
        if (missing) continue;
        std::error_code ec;
        for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
            const auto leaf = it->path().filename();
            auto name = leaf.wstring();
            CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
            if (!OwnedFile(name, folder)) continue;
            const auto attributes = GetFileAttributesW(it->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                return false;
            files.push_back(fs::path(folder) / leaf);
        }
        if (ec) return false;
    }
    return true;
}
}  // namespace lume::platform::windows::user_data
