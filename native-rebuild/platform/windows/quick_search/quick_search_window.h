#pragma once

#include <windows.h>
#include <memory>
#include <string>

namespace lume::platform::windows {

// Global fast file search overlay (Ctrl+F by default).
// Reuses Lume's Organizer visual language: LumeGlass liquid-glass panel +
// secondary glass search pill + DirectWriteEdit IME input + OrganizerIconCache.
// Powered by native Everything IPC with a custom C++ local-index fallback.
class QuickSearchSession final {
  public:
    QuickSearchSession(HINSTANCE instance, std::string configPath);
    ~QuickSearchSession();

    QuickSearchSession(const QuickSearchSession &) = delete;
    QuickSearchSession &operator=(const QuickSearchSession &) = delete;

    void EnsureConfigTemplate() const;
    bool Start();
    void Shutdown();
    void Toggle();
    void Dismiss();
    bool Visible() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows
