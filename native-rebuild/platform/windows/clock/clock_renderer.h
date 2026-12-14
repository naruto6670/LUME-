#pragma once
#include "core/clock/clock_types.h"
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows {
struct ClockFontOption {
    std::string family;
    std::string group;  // "custom", "bundled", or "system"
};
struct ClockBitmap {
    unsigned width = 0;
    unsigned height = 0;
    int originX = 0;
    int originY = 0;
    // With a material the whole bitmap is the widget's rounded body.
    bool panel = false;
    float cornerRadius = 0;  // DIP
    std::vector<std::uint32_t> pixels;
};
// Owns DirectWrite private font collections (bundled + optional Data/fonts).
// Pixels are top-down premultiplied BGRA, suitable for UpdateLayeredWindow.
class ClockRenderer final {
public:
    ClockRenderer();
    ~ClockRenderer();
    bool Initialize();
    // Reloads user-supplied .ttf/.otf/.ttc files under Data/fonts without restarting Lume.
    void ReloadCustomFonts();
    // Whose corner radius a panel takes (glass_scope.h); 12 is the time widget's own.
    void SetGlassScope(std::uint32_t scope) { glassScope_ = scope; }
    bool Render(clock::Style style, const clock::Appearance& appearance,
                const SYSTEMTIME& time, unsigned dpi, ClockBitmap& bitmap, bool interactive = false);

    // Path to Data/fonts beside the executable (created on demand when user opens it).
    static std::filesystem::path CustomFontsDirectory();
    // Enumerates Data/fonts custom families, bundled art families, and curated installed system fonts.
    static std::vector<ClockFontOption> AvailableFonts();
private:
    struct State;
    std::unique_ptr<State> state_;
    std::uint32_t glassScope_ = 12;
};
} // namespace lume::platform::windows
