#include "core/clock/clock_controller.h"
#include <algorithm>
#include <cmath>
#include <utility>
namespace lume::clock {
ClockController::ClockController(settings::ClockSettings initial, IClockRuntime& runtime, Save save)
    : state_(std::move(initial)), runtime_(runtime), save_(std::move(save)) {
    // A clock still set to a retired style shows its replacement from now on.
    state_.style = StyleName(Shown(ParseStyle(state_.style)));
}
bool ClockController::Restore() {
    const bool ok = runtime_.Apply(state_.enabled, ParseStyle(state_.style), state_.Active());
    error_ = ok ? "" : "runtime";
    return ok;
}
bool ClockController::Handle(Action action) {
    if (action.type == ActionType::Center || action.type == ActionType::CenterHorizontal) {
        if (!Running()) return false;
        error_ = "";
        if (action.type == ActionType::Center) runtime_.Center(); else runtime_.CenterHorizontally();
        return *error_ == '\0';
    }
    auto next = state_;
    auto& p = next.Active();
    switch (action.type) {
    case ActionType::Enable:
        if (action.value != 0 && action.value != 1) return false;
        next.enabled = action.value != 0; break;
    case ActionType::SelectStyle:
        if (action.value < 0 || static_cast<std::size_t>(action.value) >= kStyleCount) return false;
        if (Retired(static_cast<Style>(action.value))) return false;
        next.style = StyleName(static_cast<Style>(action.value));
        next.Active().x = state_.Active().x;
        next.Active().y = state_.Active().y;
        if (!ValidMaterial(static_cast<Style>(action.value), next.Active().material)) next.Active().material = kMaterialLiquid;
        break;
    case ActionType::Scale:
        if (action.value < kMinScalePercent || action.value > 300 || action.value % 10 != 0) return false;
        if (p.width && IsCard(ParseStyle(next.style))) {
            // Clamp the setting itself so returning the size slider to its previous
            // value also returns the card to its previous dimensions at a size limit.
            const int minScale = 10 * static_cast<int>(std::ceil(
                static_cast<double>(p.scale * kCardMinExtent) / (10 * std::min(p.width, p.height))));
            const int maxScale = 10 * (p.scale * kCardMaxExtent / (10 * std::max(p.width, p.height)));
            action.value = std::clamp(action.value, minScale, maxScale);
            const double factor = static_cast<double>(action.value) / p.scale;
            p.width = static_cast<int>(std::lround(p.width * factor));
            p.height = static_cast<int>(std::lround(p.height * factor));
        }
        p.scale = action.value;
        if (!IsCard(ParseStyle(next.style)) || (!p.width && !p.height)) p.legacySize = false;
        break;
    case ActionType::Position: p.x = action.value; p.y = action.secondary; break;
    case ActionType::Bounds:
        if (!IsCard(ParseStyle(next.style)) || p.locked ||
            !ValidCardExtent(action.width) || !ValidCardExtent(action.height)) return false;
        p.x = action.value; p.y = action.secondary;
        p.width = action.width; p.height = action.height;
        break;
    case ActionType::ScaleAndPosition:
        if (IsCard(ParseStyle(next.style)) || action.scale < kMinScalePercent || action.scale > 300 || action.scale % 10 != 0) return false;
        p.x = action.value; p.y = action.secondary;
        if (p.legacySize) {
            action.scale = ((action.scale * 8 + 50) / 100) * 10;
            p.legacySize = false;
        }
        p.scale = action.scale;
        break;
    case ActionType::Color: p.color = action.value; p.alpha = action.secondary; p.customColor = true; break;
    case ActionType::Lock:
        if (action.value != 0 && action.value != 1) return false;
        p.locked = action.value != 0; break;
    case ActionType::Material:
        if (!ValidMaterial(ParseStyle(next.style), action.value)) return false;
        p.material = action.value; break;
    case ActionType::Font:
        if (!ValidFontFamily(action.text)) return false;
        p.fontFamily = std::move(action.text); break;
    case ActionType::Reset: {
        const auto defaults = DefaultProfiles()[Index(ParseStyle(next.style))];
        p.scale = defaults.scale;
        p.color = defaults.color;
        p.alpha = defaults.alpha;
        p.customColor = defaults.customColor;
        p.material = defaults.material;
        p.legacySize = defaults.legacySize;
        p.width = defaults.width;
        p.height = defaults.height;
        p.fontFamily.clear();
        break;
    }
    default: return false;
    }
    if (!ValidAppearance(next.Active()) || !ValidMaterial(ParseStyle(next.style), next.Active().material)) return false;
    if (!runtime_.Apply(next.enabled, ParseStyle(next.style), next.Active())) {
        error_ = runtime_.Apply(state_.enabled, ParseStyle(state_.style), state_.Active()) ? "runtime" : "rollback";
        return false;
    }
    if (!save_(next)) {
        error_ = runtime_.Apply(state_.enabled, ParseStyle(state_.style), state_.Active()) ? "save" : "rollback";
        return false;
    }
    state_ = std::move(next);
    error_ = "";
    return true;
}
void ClockController::Shutdown() { runtime_.Shutdown(); }
}
