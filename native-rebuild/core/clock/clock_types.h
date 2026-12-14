#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace lume::clock {
// From AnalogClassic on they are square card clocks. CityCard shows the time,
// the time zone's city and the date.
// SevenSegment and Pixel are retired: their slots stay so that saved profiles
// keep their places, and a clock still set to one of them shows Simple.
enum class Style { Welfare, Mond, InsideDream, SevenSegment, Pixel, Simple, LargeDate,
                   AnalogClassic, DigitalCard, AnalogMinimal, AnalogSquare, CityCard };
constexpr std::size_t kStyleCount = 12;
constexpr int kMaterialNone = 0;
constexpr int kMaterialLiquid = 1;
constexpr int kMaterialFrosted = 2;
constexpr int kMaterialAcrylic = 3;
constexpr int kMinScalePercent = 40;
struct Appearance {
    int x = 789;
    int y = 348;
    int scale = 100;
    int color = 0xffffff;
    int alpha = 255;
    bool customColor = false;
    bool locked = false;
    int material = kMaterialNone;
    bool legacySize = false;
    // Both zero until the user resizes a card. Explicit dimensions are in DIP.
    int width = 0;
    int height = 0;
    // Empty means "use style default". Otherwise a bundled, Data/fonts, or Windows family name.
    std::string fontFamily;
};
constexpr std::size_t kMaxFontFamilyBytes = 120;
inline bool ValidFontFamily(std::string_view value) {
    if (value.size() > kMaxFontFamilyBytes) return false;
    for (const unsigned char ch : value) {
        if (ch < 0x20 || ch == '"' || ch == '\\' || ch == 0x7f) return false;
    }
    return true;
}
constexpr int kCardMinExtent = 76;  // A legacy 152-DIP card at the minimum 50% scale.
constexpr int kCardMaxExtent = 720;
constexpr bool ValidCardExtent(int extent) { return extent >= kCardMinExtent && extent <= kCardMaxExtent; }
constexpr float DefaultCardExtent(const Appearance& appearance) {
    return (appearance.legacySize ? 152.0f : 190.0f) * (static_cast<float>(appearance.scale) / 100.0f);
}
constexpr float CardWidth(const Appearance& appearance) {
    return appearance.width ? static_cast<float>(appearance.width) : DefaultCardExtent(appearance);
}
constexpr float CardHeight(const Appearance& appearance) {
    return appearance.height ? static_cast<float>(appearance.height) : DefaultCardExtent(appearance);
}
// Create asks for another time widget; like OpenSettings it is answered by
// the widget's session, not its controller.
enum class ActionType { Enable, SelectStyle, Scale, Position, Color, Lock, Reset, Center, OpenSettings, Material, CenterHorizontal, Create, Bounds, ScaleAndPosition, Font };
struct Action { ActionType type; int value = 0; int secondary = 0; int width = 0; int height = 0; int scale = 0; std::string text; };
using Profiles = std::array<Appearance, kStyleCount>;
constexpr std::size_t Index(Style style) { return static_cast<std::size_t>(style); }
constexpr bool IsCard(Style style) { return Index(style) >= Index(Style::AnalogClassic) && Index(style) < kStyleCount; }
constexpr int CurrentScalePercent(const Appearance& appearance, Style style) {
    const bool usesLegacyDefault = appearance.legacySize &&
        (!IsCard(style) || (appearance.width == 0 && appearance.height == 0));
    return usesLegacyDefault ? ((appearance.scale * 8 + 50) / 100) * 10 : appearance.scale;
}
constexpr bool Retired(Style style) { return style == Style::SevenSegment || style == Style::Pixel; }
// The style shown for a saved one. Names still parse to their own slot: the
// settings file lists a profile under every name, retired ones included.
constexpr Style Shown(Style style) { return Retired(style) ? Style::Simple : style; }
constexpr bool ShowsSeconds(Style style) {
    return style == Style::Simple || style == Style::LargeDate ||
        style == Style::AnalogClassic || style == Style::AnalogMinimal || style == Style::AnalogSquare;
}
constexpr bool ValidMaterial(Style style, int material) {
    return Index(style) < kStyleCount && material >= kMaterialNone && material <= kMaterialAcrylic;
}
inline bool ValidStyle(std::string_view value) {
    return value == "welfare" || value == "mond" || value == "insideDream" || value == "sevenSegment" ||
        value == "pixel" || value == "simple" || value == "largeDate" || value == "analogClassic" ||
        value == "digitalCard" || value == "analogMinimal" || value == "analogSquare" || value == "cityCard";
}
inline Profiles DefaultProfiles() {
    return {{{789,348,100,0xffffff,255,false,false,kMaterialLiquid}, {532,288,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,220,100,0xffffff,255,false,false,kMaterialLiquid}, {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid}, {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid}, {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid}, {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid}}};
}
inline Style ParseStyle(std::string_view value) {
    return value == "mond" ? Style::Mond : value == "insideDream" ? Style::InsideDream :
        value == "sevenSegment" ? Style::SevenSegment : value == "pixel" ? Style::Pixel :
        value == "simple" ? Style::Simple : value == "largeDate" ? Style::LargeDate :
        value == "analogClassic" ? Style::AnalogClassic : value == "digitalCard" ? Style::DigitalCard :
        value == "analogMinimal" ? Style::AnalogMinimal : value == "analogSquare" ? Style::AnalogSquare :
        value == "cityCard" ? Style::CityCard : Style::Welfare;
}
inline const char* StyleName(Style style) {
    return style == Style::Mond ? "mond" : style == Style::InsideDream ? "insideDream" :
        style == Style::SevenSegment ? "sevenSegment" : style == Style::Pixel ? "pixel" :
        style == Style::Simple ? "simple" : style == Style::LargeDate ? "largeDate" :
        style == Style::AnalogClassic ? "analogClassic" : style == Style::DigitalCard ? "digitalCard" :
        style == Style::AnalogMinimal ? "analogMinimal" : style == Style::AnalogSquare ? "analogSquare" :
        style == Style::CityCard ? "cityCard" : "welfare";
}
inline bool ValidAppearance(const Appearance& value) {
    return value.x >= -32768 && value.x <= 32767 && value.y >= -32768 && value.y <= 32767 &&
        value.scale >= kMinScalePercent && value.scale <= 300 && value.scale % 10 == 0 &&
        value.color >= 0 && value.color <= 0xffffff && value.alpha >= 0 && value.alpha <= 255 &&
        value.material >= kMaterialNone && value.material <= kMaterialAcrylic &&
        ValidFontFamily(value.fontFamily) &&
        ((value.width == 0 && value.height == 0) || (ValidCardExtent(value.width) && ValidCardExtent(value.height)));
}
}  // namespace lume::clock
