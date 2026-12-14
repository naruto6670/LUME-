#pragma once
#include "apps/shell/material_selection_request.h"
#include "core/countdown/countdown_event.h"
#include "core/settings/file_store.h"
#include "core/ui/page_bridge.h"
#include "core/widget/widget_preferences.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
namespace lume::shell {
// A countdown to one day on the desktop: a holiday that comes round by itself
// or a title and date of the user's own. The event and the style are kept
// beside the window preferences in "<path>.event".
class CountdownSession final {
public:
    using Notify=std::function<void(const std::wstring&,bool)>;
    // Opens the editor for a title and date over owner; save is called with
    // what the user confirmed and answers whether it could be kept.
    using Editor=std::function<void(HWND owner,const countdown::Event& current,std::function<bool(std::string title,int date)> save)>;
    CountdownSession(HINSTANCE,std::string path,Notify,std::function<void()> settings,settings::IFileStore* files=nullptr);
    ~CountdownSession();
    bool Restore();
    void SetMaterialSelectionHandler(MaterialSelectionHandler);
    void SetCreateHandler(std::function<void()>);
    void SetGlassScope(uint32_t scope);
    void SetEditor(Editor);
    // owner: the window the colour pickers and the editor open over.
    std::optional<std::wstring> HandlePage(ui::PageCommand,HWND owner);
    std::wstring State()const;
    void Shutdown();
    bool Running()const;
    HWND Handle()const;
    const widget::Preferences& Snapshot()const;
    const countdown::Event& Event()const;
    // Transient runtime override (e.g. tracking the nearest incomplete DDL) without overwriting disk preferences.
    void SetExternalOverride(std::optional<countdown::Event> event);
    // Verification: the day the widget takes as today.
    void SetTodayForTest(std::function<calendar::Date()>);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
