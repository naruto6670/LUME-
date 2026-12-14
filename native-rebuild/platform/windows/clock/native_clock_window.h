#pragma once

#include "core/clock/clock_types.h"
#include "core/widget/widget_registry.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/widget_ui/widget_snap_controller.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <functional>
#include <cstdint>
#include <memory>
#include <optional>

namespace lume::platform::windows {
class ClockRenderer;
class NativeClockWindow final : public widget::IWidget {
public:
    NativeClockWindow(HINSTANCE instance, std::function<void(clock::Action)> handler);
    ~NativeClockWindow() override;
    NativeClockWindow(const NativeClockWindow&) = delete;
    NativeClockWindow& operator=(const NativeClockWindow&) = delete;
    bool Configure(clock::Style style, const clock::Appearance& appearance);
    bool Start() override;
    void Stop() override;
    void Suspend() override;
    void Resume() override;
    void Dispose() override;
    HWND Handle() const { return window_; }
    // Whose glass settings and corner radius this time widget uses. The
    // material is attached again with the new scope on the next paint.
    void SetGlassScope(std::uint32_t scope) {
        if (glassScope_ == scope) return;
        glassScope_ = scope; attachedRadius_ = -1;
        if (window_ && !suspended_) Paint();
    }
    bool IsRunning() const { return window_ != nullptr && !suspended_; }
    void ReloadCustomFonts();
    void Center();
    void CenterHorizontally();

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    bool Paint();
    void ArmRefreshTimer();
    void ShowMenu(POINT position);
    void Dispatch(clock::Action action);
    void ClearSnapGuides();
    unsigned ResizeEdges(POINT client) const;
    void PreviewResize(POINT client);
    void EndResize(bool accept);
    POINT Constrain(POINT position, SIZE size) const;
    void UpdateMaterial(float cornerRadius);
    HINSTANCE instance_;
    std::function<void(clock::Action)> handler_;
    HWND window_ = nullptr;
    clock::Style style_ = clock::Style::Welfare;
    clock::Appearance appearance_;
    std::unique_ptr<ClockRenderer> renderer_;
    std::unique_ptr<WidgetCanvas> acrylicCanvas_;
    WidgetBitmap acrylicBackground_;
    std::uint32_t glassScope_ = 12;  // glass_scope::Clock
    WidgetMaterialRuntime material_;
    int attachedMaterial_ = clock::kMaterialNone;
    float attachedRadius_ = 0;
    SIZE attachedSize_{};
    bool suspended_ = false;
    bool disposed_ = false;
    bool dragging_ = false;
    bool menuOpen_ = false;
    POINT dragCursor_{};
    POINT dragOrigin_{};
    struct ResizeGesture {
        unsigned edges;
        RECT startBounds;
        POINT startCursor;
        clock::Appearance preview;
    };
    std::optional<ResizeGesture> resize_;
    UINT dpi_ = 96;
    SIZE size_{};
    POINT contentOffset_{};
    float cornerRadius_ = 0;
    unsigned snapEdges_=0;
    HWND snapSource_=nullptr;
    WidgetSnapController dragSnap_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
} // namespace lume::platform::windows
