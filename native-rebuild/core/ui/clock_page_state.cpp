#include "core/ui/clock_page_state.h"
#include <cmath>
#include <cstdint>
namespace lume::ui {
namespace {
std::wstring Utf8ToWide(std::string_view input) {
    std::wstring out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        const auto c = static_cast<unsigned char>(input[i]);
        std::uint32_t cp = 0;
        if (c < 0x80) { cp = c; ++i; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < input.size()) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(input[i + 1]) & 0x3Fu);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < input.size()) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(input[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(input[i + 2]) & 0x3Fu);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < input.size()) {
            cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(input[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(input[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(input[i + 3]) & 0x3Fu);
            i += 4;
        } else { ++i; continue; }
        if (cp <= 0xFFFFu) out.push_back(static_cast<wchar_t>(cp));
        else if (cp <= 0x10FFFFu) {
            cp -= 0x10000u;
            out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
        }
    }
    return out;
}
}
std::optional<clock::Action> ClockActionForPage(PageCommand command) {
    using A = clock::ActionType;
    switch (command) {
    case PageCommand::ClockEnable: return clock::Action{A::Enable,1};
    case PageCommand::ClockDisable: return clock::Action{A::Enable,0};
    case PageCommand::ClockWelfare: return clock::Action{A::SelectStyle,0};
    case PageCommand::ClockMond: return clock::Action{A::SelectStyle,1};
    case PageCommand::ClockInsideDream: return clock::Action{A::SelectStyle,2};
    case PageCommand::ClockSimple: return clock::Action{A::SelectStyle,5};
    case PageCommand::ClockLargeDate: return clock::Action{A::SelectStyle,6};
    case PageCommand::ClockAnalogClassic: return clock::Action{A::SelectStyle,7};
    case PageCommand::ClockDigitalCard: return clock::Action{A::SelectStyle,8};
    case PageCommand::ClockAnalogMinimal: return clock::Action{A::SelectStyle,9};
    case PageCommand::ClockAnalogSquare: return clock::Action{A::SelectStyle,10};
    case PageCommand::ClockCityCard: return clock::Action{A::SelectStyle,11};
    case PageCommand::ClockMaterialNone: return clock::Action{A::Material,clock::kMaterialNone};
    case PageCommand::ClockMaterialLiquid: return clock::Action{A::Material,clock::kMaterialLiquid};
    case PageCommand::ClockMaterialAcrylic: return clock::Action{A::Material,clock::kMaterialAcrylic};
    case PageCommand::ClockMaterialFrosted: return clock::Action{A::Material,clock::kMaterialFrosted};
    case PageCommand::ClockReset: return clock::Action{A::Reset};
    case PageCommand::ClockCenter: return clock::Action{A::Center};
    case PageCommand::ClockCenterHorizontal: return clock::Action{A::CenterHorizontal};
    default:
        if (command >= PageCommand::ClockScaleFirst && command <= PageCommand::ClockScaleLast) {
            // The slider moves in single percents; sizes are kept in tens.
            const int percent = clock::kMinScalePercent + static_cast<int>(command) - static_cast<int>(PageCommand::ClockScaleFirst);
            return clock::Action{A::Scale, (percent + 5) / 10 * 10};
        }
        return std::nullopt;
    }
}
std::wstring ClockPageState(const clock::ClockController& controller) {
    const auto& clock = controller.Snapshot();
    const auto& p = clock.Active();
    const auto boolean = [](bool value) { return value ? L"true" : L"false"; };
    const std::string error(controller.Error());
    const std::wstring cardSize = clock::IsCard(clock::ParseStyle(clock.style))
        ? L",\"width\":" + std::to_wstring(std::lround(clock::CardWidth(p))) +
          L",\"height\":" + std::to_wstring(std::lround(clock::CardHeight(p))) : L"";
    return std::wstring(L"{\"version\":1,\"type\":\"settings\",\"clock\":{\"enabled\":") + boolean(clock.enabled) +
        L",\"style\":\"" + std::wstring(clock.style.begin(), clock.style.end()) + L"\",\"running\":" + boolean(controller.Running()) +
        L",\"x\":" + std::to_wstring(p.x) + L",\"y\":" + std::to_wstring(p.y) + L",\"scale\":" + std::to_wstring(clock::CurrentScalePercent(p, clock::ParseStyle(clock.style))) +
        cardSize + L",\"color\":" + std::to_wstring(p.color) + L",\"alpha\":" + std::to_wstring(p.alpha) +
        L",\"customColor\":" + boolean(p.customColor) + L",\"locked\":" + boolean(p.locked) +
        L",\"material\":\"" + (p.material == clock::kMaterialLiquid ? L"liquid-glass" : p.material == clock::kMaterialFrosted ? L"frosted-glass" : p.material == clock::kMaterialAcrylic ? L"acrylic" : L"none") +
        L"\",\"font\":\"" + Utf8ToWide(p.fontFamily) + L"\"},\"saved\":" + boolean(error.empty()) +
        L",\"error\":\"" + std::wstring(error.begin(), error.end()) + L"\"}";
}
}
