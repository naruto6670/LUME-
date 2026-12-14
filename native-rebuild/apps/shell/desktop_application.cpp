#include "apps/shell/desktop_application.h"
#include "platform/windows/folia_runtime_download.h"
#include "apps/shell/desktop_service_lifecycle.h"
#include "platform/windows/text_util.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/ui_stall_trace.h"
#include "apps/shell/calendar_session.h"
#include "platform/windows/music_desktop_controls.h"
#include "platform/windows/calendar/todo_sheet_window.h"
#include "platform/windows/control_center/control_center_window.h"
#include "core/todo/todo_time.h"
#include "apps/shell/performance_session.h"
#include "apps/shell/pomodoro_session.h"
#include "apps/shell/countdown_session.h"
#include "core/todo/ddl_metadata.h"
#include "apps/shell/moments_session.h"
#include "apps/shell/balanced_game_policy.h"
#include "apps/shell/spectrum_session.h"
#include "apps/shell/resource_snapshot.h"
#include "apps/shell/almanac_session.h"
#include "apps/shell/today_todo_session.h"
#include "apps/shell/weather_session.h"
#include "platform/windows/weather/weather_view.h"
#include "apps/shell/organizer_session.h"
#include "apps/shell/desktop_icons_session.h"
#include "apps/shell/taskbar_session.h"
#include "apps/shell/minimize_animation_session.h"
#include "apps/shell/music_preferences_session.h"
#include "apps/shell/music_library_coordinator.h"
#include "apps/shell/notes_session.h"
#include "core/settings/json_settings_codec.h"
#include "core/settings/settings_store.h"
#include "apps/shell/diagnostic_operations.h"
#include "apps/shell/diagnostic_job_session.h"
#include "apps/shell/self_check.h"
#include "core/application_settings/application_settings.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "apps/shell/island_adapter.h"
#include "apps/shell/island_media_adapter.h"
#include "apps/shell/material_capture_permission.h"
#include "apps/shell/material_capture_permission_session.h"
#include "apps/shell/todo_board.h"
#include "platform/windows/quick_search/quick_search_window.h"
#include "platform/windows/todo/memos_todo_sync.h"
#include "apps/shell/glass_settings_session.h"
#include "apps/shell/external_lyrics.h"
#include "core/ui/clock_page_state.h"
#include "core/ui/system_feature_page_commands.h"
#include "core/ui/music_library_protocol.h"
#include "platform/windows/clock_runtime.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/webview_page_window.h"
#include "platform/windows/reminder/local_reminder_runtime.h"
#include "platform/windows/shell_activation.h"
#include "platform/windows/music_system_fonts.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "platform/windows/widget_ui/LumeWidgetPositionEditor.h"
#include "apps/shell/picker_graphics.h"
#include "apps/shell/widget_instances.h"
#include "apps/shell/clock_session.h"
#include <objbase.h>
#include <array>
#include <filesystem>
#include <deque>
#include <set>
#include <map>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <optional>
#include <thread>
#include <shellapi.h>
#include <shlobj.h>
#include <utility>
#include <type_traits>

namespace lume::shell {
using namespace platform::windows;
namespace {
using lume::text::Utf8;
using lume::text::Wide;
TaskbarPaths TaskbarConfiguration(const DesktopApplicationOptions& options) {
    auto paths=options.taskbarPaths;
    // Customized offline build: built-in taskbar disabled (using standalone TranslucentTB);
    // keep allowSystemEffects false so TaskbarSession never installs global WinEvent hooks.
    paths.allowSystemEffects=false;
    return paths;
}
MinimizeAnimationScope AnimationScope(const DesktopApplicationOptions& options) {
    if(!options.verification)return {};
    auto scope=options.verificationMinimizeScope;
    // An omitted verification fixture must never install desktop-wide hooks.
    if(!scope.threadId){scope.threadId=GetCurrentThreadId();scope.processId=GetCurrentProcessId();}
    return scope;
}
WallpaperSessionOptions WallpaperOptions(const DesktopApplicationOptions& options,
    const application_settings::Preferences::PerformanceSettings& performanceSettings,
    std::function<void(std::string,std::string)> downloaded,
    std::function<void(std::string,std::string,std::function<void(std::string)>)> authorize) {
    auto wallpaper=options.wallpaperOptions;
    wallpaper.verification=options.verification;
    wallpaper.performanceSettings=performanceSettings;
    if(!wallpaper.downloadCompleted)wallpaper.downloadCompleted=std::move(downloaded);
    if(!options.verification)wallpaper.authorizeDownload=std::move(authorize);
    return wallpaper;
}
ApplicationSettingsOptions SettingsOptions(const DesktopApplicationOptions& options) {
    auto settings=options.applicationSettings;settings.verification=options.verification;return settings;
}
AccountSessionOptions AccountOptions(const DesktopApplicationOptions& options) {
    auto account=options.accountOptions;account.verification=options.verification;return account;
}
MusicSessionOptions MusicOptions(const DesktopApplicationOptions& options,
                                 std::function<void()> wake) {
    auto music = options.music;
    if (!music.wake) music.wake = std::move(wake);
    return music;
}
MusicProviderAccountOptions MusicAccountOptions(const DesktopApplicationOptions& options,
                                                std::function<void()> wake) {
    if(!options.verification||!options.verificationBuiltInMusic)return {};
    auto accounts = options.musicAccounts;
    accounts.verification = options.verification;
    accounts.wake = std::move(wake);
    return accounts;
}
MusicBackgroundSessionOptions MusicBackgroundOptions(const DesktopApplicationOptions& options,
                                                      std::function<void()> wake) {
    if(!options.verification||!options.verificationBuiltInMusic)return {};
    auto background = options.musicBackground;
    background.verification = options.verification;
    background.initiallyVisible = false;
    background.wake = std::move(wake);
    if(background.wallpaperLibraryRoot.empty())background.wallpaperLibraryRoot=options.wallpaperOptions.root;
    return background;
}
MusicFontAssetSessionOptions MusicFontOptions(const DesktopApplicationOptions& options,
                                             std::function<std::vector<std::string>()> selected) {
    if(!options.verification||!options.verificationBuiltInMusic)return {};
    auto fonts=options.musicFonts;
    fonts.verification=options.verification;
    if(!fonts.selectedFamilies)fonts.selectedFamilies=std::move(selected);
    return fonts;
}
UpdateNotificationOptions UpdateOptions(const DesktopApplicationOptions& options,
                                       UpdateNotificationSession::RequestCheck check,
                                       std::function<bool(const update_notification::Notice&)> show,
                                       std::function<bool(const update_notification::Notice&)> automatic,
                                       std::function<bool()> enabled) {
    auto notifications=options.updateNotification;notifications.verification=options.verification;
    // Only an explicitly injected update transport may drive a verification schedule.
    if(options.verification&&options.applicationSettings.testPorts.updates&&!notifications.testPorts.requestCheck)
        notifications.testPorts.requestCheck=std::move(check);
    if(!notifications.showInApp)notifications.showInApp=std::move(show);
    if(!notifications.showAutomatic)notifications.showAutomatic=std::move(automatic);
    if(!notifications.automaticEnabled)notifications.automaticEnabled=std::move(enabled);
    return notifications;
}
}
struct DesktopApplication::State {
    bool BuiltInMusicEnabled()const{return options.verification&&options.verificationBuiltInMusic;}
    void DrainMaterialCapturePermission() {
        const auto result=materialPermission.Drain();
        if(exiting||!result)return;
        if(result->native)DispatchNativeMaterial(*result->native,true);
        else Dispatch(result->command,true,result->target);
    }
    void DispatchNativeMaterial(NativeMaterialRequest request,bool permissionChecked=false){
        if(exiting)return;
        if(!permissionChecked&&materialPermission.Defer(request,thread,options.verification))return;
        if(request.target==NativeMaterialTarget::Note){
            if(const auto message=notes.HandleMaterialSelection(request))Post(*message);
        } else if(request.target==NativeMaterialTarget::MusicDesktop){
            if(const auto message=musicDesktop.HandleMaterialSelection(request))Post(*message);
            // An added music widget answers for its own window; the page shows the first only.
            else for(auto& extra:musicDesktopExtras)if(extra&&extra->HandleMaterialSelection(request))break;
        }
        Wake();
    }
    // Both desktop entry points use the same editor and TodoSession.
    void OpenIslandTodoEditor(const std::string& id,calendar::Date day,HWND sourceWindow=nullptr){
        if(exiting||!todos)return;
        if(islandEditor.IsOpen()){SetForegroundWindow(islandEditor.Handle());return;}
        const auto snapshot=todos->Read();
        if(!snapshot.writable)return;
        const auto& time=todos->Time();const auto now=WindowsLocalTime::NowMillis();
        todo::Command seed;seed.scope=snapshot.scope;std::optional<todo::TaskView> existing;
        if(!id.empty()){
            const auto found=std::find_if(snapshot.tasks.begin(),snapshot.tasks.end(),[&](const auto& t){return t.id==id&&!t.deletedAt;});
            if(found==snapshot.tasks.end())return;
            existing=*found;seed.id=found->id;seed.type=todo::CommandType::Update;
        } else {
            seed.patch.schedule=todo::DefaultSchedule(day,now,time);
            if(!seed.patch.schedule)return;
        }
        OpenIslandSheet(std::move(seed),std::move(existing),now,sourceWindow,TodoSheetWindow::Mode::Task,
            [this](const todo::Command& command){
                todo::CommandResult result;result.error=todo::Error::ReadOnly;
                if(exiting||!todos)return result;
                return todos->Dispatch(command);
            });
    }
    void OpenIslandSheet(todo::Command seed,std::optional<todo::TaskView> existing,todo::Millis now,
                         HWND sourceWindow,TodoSheetWindow::Mode mode,TodoSheetWindow::Save save,
                         std::optional<TodoSheetWindow::CountdownAppearance> countdownAppearance={}){
        HWND owner=sourceWindow;
        if(!owner&&mode==TodoSheetWindow::Mode::Task)owner=dynamicIsland.Handle();
        RECT anchor{};
        if(!IsWindow(owner)||!GetWindowRect(owner,&anchor))return;
        const unsigned dpi=GetDpiForWindow(owner);
        calendar::Preferences appearance;appearance.ActiveAppearance().material=calendar::Material::FrostedGlass;
        islandEditor.Open(instance,owner,anchor,dpi,appearance,todos->Time(),
            std::move(seed),now,std::move(existing),std::move(save),{},WindowsLocalTime::NowMillis,mode,countdownAppearance);
    }
    void OpenIslandCountdownEditor(HWND owner){
        if(exiting||!todos)return;
        if(islandEditor.IsOpen()){SetForegroundWindow(islandEditor.Handle());return;}
        const auto& time=todos->Time();const auto now=WindowsLocalTime::NowMillis();
        const auto current=dynamicIsland.CountdownSettings();
        const auto localNow=time.ToLocal(now);
        const auto date=current.date>0?calendar::AddDays({1970,1,1},current.date):
            (localNow?std::optional<calendar::Date>{localNow->date}:std::nullopt);
        if(!date)return;
        const auto schedule=todo::DefaultSchedule(*date,now,time);if(!schedule)return;
        todo::TaskView existing;existing.id="lume-countdown";existing.title=current.title;existing.schedule=*schedule;existing.day=*date;
        if(current.reminder){existing.reminder.kind=todo::ReminderKind::Relative;existing.reminder.leadMilliseconds=0;}
        todo::Command seed;seed.type=todo::CommandType::Update;seed.id=existing.id;
        std::optional<TodoSheetWindow::CountdownAppearance> appearance;
        const bool solid=current.style==IslandCountdownStyle::Violet;
        appearance.emplace();
        appearance->singleColor=solid;appearance->textColor=current.textColor;
        appearance->backgroundColor=solid?current.solidColor:current.backgroundColor;
        appearance->textAlpha=current.textAlpha;appearance->backgroundAlpha=solid?current.solidAlpha:current.backgroundAlpha;
        appearance->countUp=current.countUp;
        OpenIslandSheet(std::move(seed),std::move(existing),now,owner,TodoSheetWindow::Mode::Countdown,
            [this,date](const todo::Command& command){
                todo::CommandResult result;
                result.error=todo::Error::WriteFailed;
                if(exiting||command.type!=todo::CommandType::Update)return result;
                auto next=dynamicIsland.CountdownSettings();
                if(command.patch.title)next.title=*command.patch.title;
                auto target=*date;
                if(command.patch.schedule){
                    const auto local=todos->Time().ToLocal(command.patch.schedule->startAt);
                    if(!local){result.error=todo::Error::InvalidTime;return result;}
                    target=local->date;
                }
                next.date=calendar::DaysSinceUnixEpoch(target);
                if(next.date<=0){result.error=todo::Error::InvalidTime;return result;}
                if(command.patch.reminder)next.reminder=command.patch.reminder->kind!=todo::ReminderKind::None;
                if(const auto colors=islandEditor.CountdownColors()){
                    next.countUp=colors->countUp;
                    if(colors->singleColor){next.solidColor=colors->backgroundColor;next.solidAlpha=colors->backgroundAlpha;}
                    else{next.textColor=colors->textColor;next.backgroundColor=colors->backgroundColor;
                        next.textAlpha=colors->textAlpha;next.backgroundAlpha=colors->backgroundAlpha;}
                }
                if(dynamicIsland.SaveCountdownSettings(std::move(next))){
                    result.ok=result.committed=result.changed=true;result.error=todo::Error::None;
                }
                return result;
            },appearance);
    }
    // The countdown widget's title and date, in the editor the island's countdown uses.
    void OpenCountdownWidgetEditor(HWND owner,const countdown::Event& current,std::function<bool(std::string,int)> save){
        if(exiting||!todos)return;
        if(islandEditor.IsOpen()){SetForegroundWindow(islandEditor.Handle());return;}
        const auto& time=todos->Time();const auto now=WindowsLocalTime::NowMillis();
        const auto localNow=time.ToLocal(now);
        const auto date=current.date>0?calendar::AddDays({1970,1,1},current.date):
            (localNow?std::optional<calendar::Date>{localNow->date}:std::nullopt);
        if(!date)return;
        const auto schedule=todo::DefaultSchedule(*date,now,time);if(!schedule)return;
        todo::TaskView existing;existing.id="lume-countdown-widget";existing.title=current.title;existing.schedule=*schedule;existing.day=*date;
        todo::Command seed;seed.type=todo::CommandType::Update;seed.id=existing.id;
        OpenIslandSheet(std::move(seed),std::move(existing),now,owner,TodoSheetWindow::Mode::Countdown,
            [this,date,title=current.title,save=std::move(save)](const todo::Command& command){
                todo::CommandResult result;
                result.error=todo::Error::WriteFailed;
                if(exiting||command.type!=todo::CommandType::Update)return result;
                auto text=command.patch.title?*command.patch.title:title;
                // The widget keeps a short title: cut at a character boundary.
                if(text.size()>countdown::kTitleLimit){
                    std::size_t end=countdown::kTitleLimit;
                    while(end>0&&(static_cast<unsigned char>(text[end])&0xc0)==0x80)--end;
                    text.resize(end);
                }
                auto target=*date;
                if(command.patch.schedule){
                    const auto local=todos->Time().ToLocal(command.patch.schedule->startAt);
                    if(!local){result.error=todo::Error::InvalidTime;return result;}
                    target=local->date;
                }
                const int days=calendar::DaysSinceUnixEpoch(target);
                if(days<=0){result.error=todo::Error::InvalidTime;return result;}
                if(save(std::move(text),days)){result.ok=result.committed=result.changed=true;result.error=todo::Error::None;}
                return result;
            });
    }
    // Music from another player, for its minimized window in the Dock.
    std::optional<NowPlaying> NowPlayingCover() {
        const auto media=systemMedia.Snapshot();
        if(!media||media->app.empty()||media->artwork.empty())return std::nullopt;
        if(media->artwork!=dockCoverKey){dockCoverKey=media->artwork;dockCover=platform::windows::DecodeMediaArtwork(dockCoverKey);}
        if(!dockCover)return std::nullopt;
        return NowPlaying{media->app,dockCover};
    }
    std::optional<dynamic_island::Media> RequestExternalPlaying(
        const dynamic_island::Media& media, bool playing) {
        if(exiting||!media.available)return std::nullopt;
        auto updated=systemMedia.SetPlaying(media.session,media.id,playing);
        if(!updated)return std::nullopt;
        externalLyrics.Apply(*updated);
        FeedMusicWidgets(BuiltInMusicEnabled()?music.Snapshot():music::MusicSnapshot{});
        Wake();
        return updated;
    }
    DynamicIslandSessionOptions IslandOptions() {
        DynamicIslandSessionOptions value;
        value.preferencesPath=options.dynamicIslandPreferencesPath;
        value.remoteMessagesEnabled=false;
        value.notify=[this](const std::wstring& message){if(!exiting){Post(message);Wake();}};
        value.control=[this](dynamic_island::Action action,const dynamic_island::Media& media){
            if(!BuiltInMusicEnabled())return;
            const auto snapshot=music.Snapshot();
            if(exiting||!snapshot.current||snapshot.session!=media.session||snapshot.current->id!=media.id)return;
            ui::MusicPageCommand command;command.session=media.session;command.id=media.id;
            command.action=action==dynamic_island::Action::Previous?ui::MusicAction::Previous:
                action==dynamic_island::Action::Next?ui::MusicAction::Next:ui::MusicAction::Toggle;
            musicCommands.push_back(command);Wake();
        };
        if(!options.verification) {
            value.externalMedia=[this]{
                auto media=systemMedia.Snapshot();
                if(media)externalLyrics.Apply(*media);
                else externalLyrics.Clear();
                return media;
            };
            value.externalControl=[this](dynamic_island::Action action){systemMedia.Control(action);};
            value.externalRequestPlaying=[this](const dynamic_island::Media& media,bool playing){
                return RequestExternalPlaying(media,playing);
            };
        }
        value.openSettings=[this]{Open(ManagerPage::DynamicIsland);};
        value.openUpdateSettings=[this]{Open(ManagerPage::About);};
        value.openReminderSettings=[this]{
            if(exiting)return;
            islandSettingsSection="notifications";
            Open(ManagerPage::DynamicIsland);
        };
        value.openPomodoroSettings=[this]{Open(ManagerPage::Pomodoro);};
        value.openCountdownSettings=[this]{
            if(exiting)return;
            const auto island=dynamicIsland.Handle();
            OpenIslandCountdownEditor(IsWindow(island)?island:window.Handle());
        };
        value.editWidget=[this](dynamic_island::ExpandedWidget widget,HWND owner){
            if(widget==dynamic_island::ExpandedWidget::Countdown){OpenIslandCountdownEditor(owner);return;}
            islandSettingsSection=dynamic_island::ExpandedWidgetIds[static_cast<std::size_t>(widget)];
            Open(ManagerPage::DynamicIsland);
        };
        value.previewWallpaper=[] {
            wchar_t executable[32768]{};
            const auto length=GetModuleFileNameW(nullptr,executable,32768);
            if(!length||length>=32768)return std::wstring{};
            return (std::filesystem::path(executable).parent_path()/L"ui/assets/island-preview/forest.jpg").wstring();
        };
        // Same store as the calendar and today todo widgets: reads go to it on
        // demand and toggles dispatch through it, so every view stays in sync.
        value.todos.forDay=[this](calendar::Date day){return exiting?std::vector<platform::windows::IslandTodo>{}:islandTodos.ForDay(day);};
        value.todos.find=[this](const std::string& id)->std::optional<platform::windows::IslandTodo>{if(exiting)return std::nullopt;return islandTodos.Find(id);};
        value.todos.hasTodos=[this](calendar::Date day){return !exiting&&islandTodos.HasTodos(day);};
        value.todos.toggle=[this](const platform::windows::IslandTodo& row){if(!exiting)islandTodos.Toggle(row);};
        value.todos.openCalendar=[this]{if(!exiting)Open(ManagerPage::Calendar);};
        value.todos.openTask=[this](const std::string& id){if(!exiting&&!calendar->OpenTodo(id))Open(ManagerPage::Calendar);};
        value.todos.writable=[this]{return !exiting&&todos&&todos->Read().writable;};
        value.todos.edit=[this](const std::string& id,calendar::Date day){OpenIslandTodoEditor(id,day);};
        value.todos.remove=[this](const platform::windows::IslandTodo& row){if(!exiting)islandTodos.Remove(row);};
        // Weather page: a bounded projection of the weather component's current
        // reading. Reads are on demand, so the island adds no fetching of its own.
        value.weather=[this]{return exiting?dynamic_island::Weather{}:IslandWeather(weather->Reading());};
        value.weatherUpdatedAt=[this]{
            const auto reading=weather->Reading();
            if(exiting||!reading.snapshot)return std::uint64_t{0};
            const auto& data=*reading.snapshot;const auto observed=std::min(data.updatedAt,data.validAt);
            return observed>0?static_cast<std::uint64_t>(observed):std::uint64_t{0};
        };
        value.openWeatherSettings=[this]{if(!exiting)Open(ManagerPage::Weather);};
        value.openPerformanceSettings=[this]{if(!exiting)Open(ManagerPage::Performance);};
        value.weatherActive=[this](bool active){islandWeatherConsumer=active;SyncWeatherConsumers();};
        return value;
    }
    void CalendarWeatherChanged() {
        bool active=false;
        calendar.ForEach([&](CalendarSession& session){active=active||session.WeatherRequested();});
        calendarWeatherConsumer=active;SyncWeatherConsumers();if(active)RefreshCalendarWeather();
    }
    void SyncWeatherConsumers() {
        if(!exiting)weather->SetSharedConsumer(islandWeatherConsumer||calendarWeatherConsumer);
    }
    void RefreshCalendarWeather() {
        if(exiting||!calendarWeatherConsumer)return;
        const auto shared=IslandWeather(weather->Reading());
        platform::windows::CalendarWeather value;
        value.available=shared.available;value.failed=shared.failed;value.isDay=shared.isDay;
        value.hasRange=shared.hasRange;value.temperature=shared.temperature;
        value.low=shared.low;value.high=shared.high;value.code=shared.code;value.condition=shared.condition;
        calendar.ForEach([&](CalendarSession& session){session.SetWeather(value);});
    }
    State(HINSTANCE instance,DesktopApplicationOptions options):instance(instance),options(std::move(options)),
        diagnostics(diagnostics::FeatureEnabled ? this->options.diagnosticsPath : std::string{}),
        preferences(store.Load(this->options.clockPreferencesPath)),
        clock(this->options.clockPreferencesPath,ui::PageCommand::ClockInstanceFirst,ui::PageCommand::ClockEnable,
            [this](const std::wstring& message,bool attention){
                if(exiting)return;
                Post(message);if(attention)Open(ManagerPage::Clock);Wake();},
            [this,instance](std::string path,ClockSession::Notify notify){
                const auto open=[this,file=path]{if(!exiting){clock.Show(file);Open(ManagerPage::Clock);}};
                // The first time widget lives in the application's settings
                // file; an added one keeps a settings file of its own.
                if(path==this->options.clockPreferencesPath)
                    return std::make_unique<ClockSession>(instance,preferences.clock,[this](const settings::ClockSettings& value){
                        auto next=preferences;next.clock=value;
                        if(!store.Save(this->options.clockPreferencesPath,next))return false;
                        preferences=std::move(next);return true;
                    },std::move(notify),open);
                auto own=std::make_shared<settings::SettingsSnapshot>(store.Load(path));
                return std::make_unique<ClockSession>(instance,own->clock,[this,path,own](const settings::ClockSettings& value){
                    auto next=*own;next.clock=value;
                    if(!store.Save(path,next))return false;
                    *own=std::move(next);return true;
                },std::move(notify),open);},
            [](const ClockSession& session){return session.Snapshot().enabled;}),todos(std::make_shared<TodoSession>(this->options.calendarPreferencesPath)),
        calendar(this->options.calendarPreferencesPath,ui::PageCommand::CalendarInstanceFirst,ui::PageCommand::CalendarEnable,
            [this](const std::wstring& message,bool attention){Post(message);if(remindersStarted)reminders.UpdateAppearance(Appearance());if(attention)Open(ManagerPage::Calendar);Wake();},
            [this,instance](std::string path,CalendarSession::Notify notify){
                auto open=[this,file=path]{calendar.Show(file);Open(ManagerPage::Calendar);};
                auto session=std::make_unique<CalendarSession>(instance,std::move(path),std::move(notify),std::move(open),todos);
                // Any calendar on 样式四 keeps the shared weather reading alive.
                session->SetWeatherConsumer([this](bool){CalendarWeatherChanged();});
                return session;},
            [](const CalendarSession& session){return session.Snapshot().enabled;}),
        todayTodo(instance,this->options.todayTodoPreferencesPath,
            Notifier(),
            [this]{Open(ManagerPage::TodayTodo);},todos->Port(),nullptr,
            [this](const std::string& id,calendar::Date day,HWND owner){OpenIslandTodoEditor(id,day,owner);}),
        performance(this->options.performancePreferencesPath,ui::PageCommand::PerformanceInstanceFirst,ui::PageCommand::PerformanceEnable,
            Notifier(ManagerPage::Performance),
            [this,instance](std::string path,PerformanceSession::Notify notify){
                // 打开设置 on a widget shows that widget's settings.
                auto open=[this,file=path]{performance.Show(file);Open(ManagerPage::Performance);};
                return std::make_unique<PerformanceSession>(instance,std::move(path),std::move(notify),std::move(open));},
            [](const PerformanceSession& session){return session.Snapshot().enabled;}),
        pomodoro(this->options.pomodoroPreferencesPath,ui::PageCommand::PomodoroInstanceFirst,ui::PageCommand::PomodoroEnable,
            Notifier(ManagerPage::Pomodoro),
            [this,instance](std::string path,PomodoroSession::Notify notify){
                auto open=[this,file=path]{pomodoro.Show(file);Open(ManagerPage::Pomodoro);};
                auto session=std::make_unique<PomodoroSession>(instance,std::move(path),std::move(notify),std::move(open));
                session->SetCompletionHandler([this](pomodoro::Phase phase){
                    if(!exiting)dynamicIsland.RecordPomodoroReminder(phase);
                });
                return session;
            },
            [](const PomodoroSession& session){return session.Snapshot().enabled;}),
        countdown(this->options.countdownPreferencesPath,ui::PageCommand::CountdownInstanceFirst,ui::PageCommand::CountdownEnable,
            Notifier(ManagerPage::Countdown),
            [this,instance](std::string path,CountdownSession::Notify notify){
                auto open=[this,file=path]{countdown.Show(file);Open(ManagerPage::Countdown);};
                auto session=std::make_unique<CountdownSession>(instance,std::move(path),std::move(notify),std::move(open));
                session->SetEditor([this](HWND owner,const countdown::Event& current,std::function<bool(std::string,int)> save){
                    OpenCountdownWidgetEditor(owner,current,std::move(save));});
                return session;},
            [](const CountdownSession& session){return session.Snapshot().enabled;}),
        moments(this->options.momentsPreferencesPath,ui::PageCommand::MomentsInstanceFirst,ui::PageCommand::MomentsEnable,
            Notifier(ManagerPage::Moments),
            [this,instance](std::string path,MomentsSession::Notify notify){
                auto open=[this,file=path]{moments.Show(file);Open(ManagerPage::Moments);};
                return std::make_unique<MomentsSession>(instance,std::move(path),std::move(notify),std::move(open));},
            [](const MomentsSession& session){return session.Snapshot().enabled;}),
        spectrum(this->options.spectrumPreferencesPath,ui::PageCommand::SpectrumInstanceFirst,ui::PageCommand::SpectrumEnable,
            Notifier(ManagerPage::Spectrum),
            [this,instance](std::string path,SpectrumSession::Notify notify){
                // 打开设置 on a widget shows that widget's settings.
                auto open=[this,file=path]{spectrum.Show(file);Open(ManagerPage::Spectrum);};
                return std::make_unique<SpectrumSession>(instance,std::move(path),std::move(notify),std::move(open));},
            [](const SpectrumSession& session){return session.Snapshot().window.enabled;}),
        almanac(this->options.almanacPreferencesPath,ui::PageCommand::AlmanacInstanceFirst,ui::PageCommand::AlmanacEnable,
            Notifier(ManagerPage::Almanac),
            [this,instance](std::string path,AlmanacSession::Notify notify){
                // 打开设置 on a widget shows that widget's settings.
                auto open=[this,file=path]{almanac.Show(file);Open(ManagerPage::Almanac);};
                return std::make_unique<AlmanacSession>(instance,std::move(path),std::move(notify),std::move(open));},
            [](const AlmanacSession& session){return session.Snapshot().enabled;}),
        weather(this->options.weatherPreferencesPath,ui::PageCommand::WeatherInstanceFirst,ui::PageCommand::WeatherEnable,
            [this](const std::wstring& message,bool attention){Post(message);if(attention)Open(ManagerPage::Weather);dynamicIsland.RefreshWeather();RefreshCalendarWeather();Wake();},
            [this,instance](std::string path,WeatherSession::Notify notify){
                // 打开设置 on a widget shows that widget's settings.
                auto open=[this,file=path]{weather.Show(file);Open(ManagerPage::Weather);};
                return std::make_unique<WeatherSession>(instance,std::move(path),std::move(notify),std::move(open));},
            [](const WeatherSession& session){return session.Snapshot().window.enabled;}),
        organizer(instance,this->options.organizerPreferencesPath,
            Notifier(ManagerPage::Organizer),
            [this]{Open(ManagerPage::Organizer);},nullptr,{},{},!this->options.verification),
        radial(instance,[this]{auto value=this->options.radial;value.verification=this->options.verification;return value;}(),
            Notifier(ManagerPage::Radial),
            [this](bool shortcut){radialShortcutSettings=shortcut;Open(ManagerPage::Radial);}),
        dock(instance,[this]{auto value=this->options.dock;value.verification=this->options.verification;
                value.animationScope=AnimationScope(this->options);
                value.managerWindow=[this]{return window.Handle();};
                if(!value.nowPlaying)value.nowPlaying=[this]{return NowPlayingCover();};return value;}(),
            Notifier(ManagerPage::Dock),
            [this]{Open(ManagerPage::Home);},[this]{Open(ManagerPage::Dock);},[this]{return visible;}),
        systemMedia(),
        dynamicIsland(instance, IslandOptions()),
        desktopIcons(instance,this->options.desktopIconsPreferencesPath,
            Notifier(ManagerPage::Icons),
            nullptr,this->options.verification&&this->options.verificationDesktopIcons?
                this->options.verificationDesktopIcons:FindDesktopIconsTargets),
        taskbar(instance,TaskbarConfiguration(this->options),
            Notifier(ManagerPage::Taskbar),
            nullptr,this->options.verification?this->options.verificationTaskbar:TaskbarRuntime::PortFactory{}),
        minimize(instance,this->options.minimizePreferencesPath,
            Notifier(ManagerPage::MinimizeAnimation),
            nullptr,AnimationScope(this->options)),
        applicationSettings(instance,SettingsOptions(this->options),
            [this](const std::wstring& message){
                if(!applicationSettings.HasWork()) {
                    const auto settings=applicationSettings.Preferences();
                    window.SetInterfaceScale(settings.interfaceScale);
                    SetGamePreferences(settings);
                }
                Post(message);
                if(!exiting){dynamicIsland.SetEnglish(applicationSettings.Preferences().language=="en");lume::platform::windows::TodoSheetWindow::SetEnglish(applicationSettings.Preferences().language=="en");lume::platform::windows::ControlCenterWindow::SetEnglish(applicationSettings.Preferences().language=="en");Wake();}
            },
            [](const application_settings::Preferences::PerformanceSettings&) {
                // Wallpaper module disabled; keep applicationSettings clean.
                return true;
            }),
        wallpaper(instance,WallpaperOptions(this->options,applicationSettings.PerformanceSettings(),
            [this](std::string id,std::string source){if(!exiting)account.RecordWallpaperDownload(std::move(id),std::move(source));},
            [this](std::string id,std::string source,std::function<void(std::string)> completed){
                if(exiting){completed("WALLPAPER_CANCELLED");return;}
                account.AuthorizeWallpaperDownload(std::move(id),std::move(source),std::move(completed));}),
            Poster()),
        musicBackground(MusicBackgroundOptions(this->options,[this]{Wake();}),files),
        account(instance,AccountOptions(this->options),
            Poster()),
        music(PlaybackOptions()),
        musicAccounts(MusicAccountOptions(this->options,[this]{Wake();})),
        musicOnline(OnlineOptions()),
        musicLibrary(LibraryOptions()),
        appInstance(instance),
        musicDesktop(instance,DesktopMusicOptions(),
            [this](const ui::MusicPageCommand& command){MusicDesktopCommand(command);},[this]{Open(ManagerPage::MusicDesktop);}),
        notes(instance,NotesSessionOptions{this->options.notesPath,this->options.notesWidgetPath,this->options.verification,nullptr,
            Poster()}),
        musicPreferences(BuiltInMusicEnabled()?std::filesystem::u8path(this->options.musicPreferencesPath):std::filesystem::path{},files),
        musicFonts(MusicFontOptions(this->options,[this]{return SelectedFontFamilies();})),
        updateNotifications(instance,UpdateOptions(this->options,[this](bool manual){return RequestUpdate(manual);},
            [this](const update_notification::Notice& notice){return PresentUpdate(notice);},
            [this](const update_notification::Notice& notice){return !exiting&&dynamicIsland.ShowUpdateNotice(notice.version);},
            [this]{return !exiting&&applicationSettings.Preferences().updateReminders&&dynamicIsland.UpdateRemindersEnabled();}),
            [this](bool manual){return RequestUpdate(manual);},[this]{Wake();}),
        reminders(instance,files,todos->BaseDirectory().empty()?std::string{}:todos->BaseDirectory()+"/local/reminder-ledger.json",
            LocalReminderPorts{[this]{return todos->Read();},&todos->Time(),WindowsLocalTime::NowMillis,
                [this]{todos->RefreshTime();},[this](const std::string& id){return !exiting&&calendar->OpenTodo(id);},
                [this]{ReminderStatus();Wake();},
                this->options.verification ? this->options.verificationReminderAllowed : std::function<bool()>{},
                // With the dynamic island on, reminders appear in it instead of the popup.
                [this](const ReminderNotice& notice){return !exiting&&dynamicIsland.ShowNotice(notice.taskId,notice.title,notice.time);},
                [this](const ReminderNotice& notice){if(!exiting)dynamicIsland.RecordTodoReminder(notice.title,notice.time,notice.taskId);}}) {
        applicationSettings.SetUpdateObserver([this](bool manual,const application_settings::ManifestResult& result){
            if(exiting)return;
            updateNotifications.SetLanguage(applicationSettings.Preferences().language=="en");
            updateNotifications.OnCheckCompleted(manual,result);
        });
        todos->SetChanged([this]{
            if(exiting)return;
            islandTodos.Changed();
            calendar.ForEach([](CalendarSession& session){session.RefreshTodos();});todayTodo.Refresh();dynamicIsland.RefreshTodos();
            SyncCountdownFromTodos();
            if(remindersStarted)reminders.Refresh();
            if(ready&&visible)Post(todoBoard.State());
        });
        if(!this->options.verification && todos && !todos->BaseDirectory().empty()) {
            const auto todoBase = std::filesystem::u8path(todos->BaseDirectory());
            const auto dataDir = todoBase.parent_path();
            memosSync = std::make_unique<platform::windows::MemosTodoSync>(
                (dataDir / L"memos-sync.json").u8string(),
                (todoBase / L"local" / L"memos-sync-map.json").u8string());
            memosSync->EnsureConfigTemplate();
            todos->SetLocalMutationHandler([this](const todo::LocalTodoMutation& mutation){
                if(!exiting && memosSync) memosSync->OnLocalMutation(mutation);
            });
            quickSearch = std::make_unique<platform::windows::QuickSearchSession>(
                instance, (dataDir / L"quick-search.json").u8string());
            quickSearch->EnsureConfigTemplate();
        }
        window.ConfigureWallpaper(
            [](const ui::WallpaperPageCommand&){
                // Wallpaper & online account modules disabled in customized build.
            },
            std::wstring{},
            [](std::vector<std::wstring>){});
        if(BuiltInMusicEnabled())window.ConfigureMusicDrop([this](std::vector<std::wstring> paths){
            if(!this->options.musicLibrary.root.empty()) {
                if(!musicLibrary.Import(std::move(paths)))musicLibraryCoordinator.Failure("busy");
            }
            else if(this->options.verification)music.ImportLocalFiles(std::move(paths));
        });
        if(BuiltInMusicEnabled())window.ConfigureMusicFonts(musicFonts.AssetDirectory().wstring(),
            [this](std::wstring_view filename){return musicFonts.AssetSize(filename);});
        window.SetInterfaceScale(applicationSettings.Preferences().interfaceScale);
        window.ConfigureThreadWake(lume::window_ids::ShellWakeMessage,[this]{DrainPendingWork();});
        window.ConfigureApplicationCommands([this](std::wstring_view message){
            if(exiting)return;
            if(const auto report=ParseDiagnosticReportCommand(message)) {
                if(report->action=="open-logs")OpenLogFolder();
                else if(report->action=="open-help")
                    ShellExecuteW(window.Handle(),L"open",L"https://www.lumedesktop.com/bugs.html",nullptr,nullptr,SW_SHOWNORMAL);
                else if(report->action=="copy")StartDiagnosticJob(DiagnosticJob::Copy,report->note);
                else if(report->action=="self-check")StartDiagnosticJob(DiagnosticJob::Check,{});
                else StartDiagnosticJob(DiagnosticJob::Report,report->note);
                return;
            }
            if(const auto diagnosticsAction=diagnostics::ParseCommand(message)) {
                if(!diagnostics::FeatureEnabled)return;
                if(*diagnosticsAction==diagnostics::Action::Clear)diagnosticOperations.Clear();
                PostDiagnosticsState();
            } else if(const auto command=ui::ParseApplicationSettingsPageJson(message)) {
                if(command->action==ui::ApplicationSettingsAction::PreviewInterfaceScale) {
                    window.SetInterfaceScale(command->scalePercent);
                    return;
                }
                if(command->action==ui::ApplicationSettingsAction::CheckUpdate||
                   command->action==ui::ApplicationSettingsAction::DownloadUpdate||
                   command->action==ui::ApplicationSettingsAction::InstallUpdate) {
                    return;
                } else if(const auto reply=applicationSettings.HandlePage(*command,window.Handle()))Post(*reply);
            } else if(const auto rename=ui::ParseOrganizerRenamePageJson(message)) {
                if(const auto reply=organizer.RenameFromPage(*rename)){Post(*reply);Wake();}
            } else if(ui::ParseAccountPageJson(message)) {
                // Account module disabled in customized offline build.
            }
            else if(const auto notificationReply=dynamicIsland.HandleNotifications(message)){
                Post(*notificationReply);
            }
            else if(const auto toolsReply=dynamicIsland.HandleTools(message))Post(*toolsReply);
            else if(const auto glassReply=glassSettings.Handle(message))Post(*glassReply);
            else if(const auto boardReply=todoBoard.Handle(message))Post(*boardReply);
            else if(const auto replies=NotesReply(message)) {
                for(const auto& reply:*replies)Post(reply);
            }
            else if(const auto reply=musicDesktop.HandleMessage(std::wstring(message))) {
                if(!reply->empty())Post(*reply);
            }
            else if(HandleClockFontMessage(message)) {}
            else if(BuiltInMusicEnabled())HandleBuiltInMusicMessage(message);
        });
        const MaterialSelectionHandler selectMaterial=[this](ui::PageCommand command,HWND source){Dispatch(command,false,source);};
        const NativeMaterialSelectionHandler selectNativeMaterial=[this](NativeMaterialRequest request){DispatchNativeMaterial(std::move(request));};
        notes.SetMaterialSelectionHandler(selectNativeMaterial);
        musicDesktop.SetMaterialSelectionHandler(selectNativeMaterial);
        calendar.SetMaterialSelectionHandler(selectMaterial);
        calendar.SetOwner([this]{return window.Handle();});
        // Each widget has its own glass settings and corner radius; the page
        // edits those of the widget it shows.
        {
            namespace scope=lume::platform::windows::glass_scope;
            const auto reset=[this](uint32_t which){glassSettings.ResetScope(which);glassSettings.Flush();};
            const auto changed=[this]{if(!exiting)Post(glassSettings.State());};
            weather.SetGlassKind(scope::Weather,reset,changed);
            performance.SetGlassKind(scope::Performance,reset,changed);
            almanac.SetGlassKind(scope::Almanac,reset,changed);
            calendar.SetGlassKind(scope::Calendar,reset,changed);
            clock.SetGlassKind(scope::Clock,reset,changed);
            pomodoro.SetGlassKind(scope::Pomodoro,reset,changed);
            countdown.SetGlassKind(scope::Countdown,reset,changed);
            moments.SetGlassKind(scope::Moments,reset,changed);
            todayTodo.SetGlassHandlers([this](uint32_t from,uint32_t to){
                glassSettings.CopyScope(from,to);glassSettings.Flush();
            },changed);
            // An organizer window that gets a scope of its own starts with the
            // organizer's settings, so nothing changes until it is tuned.
            organizer.SetGlassHandlers([this](uint32_t which){glassSettings.CopyScope(scope::Organizer,which);glassSettings.Flush();},changed);
            glassSettings.SetResolver([this](uint32_t kind){
                return kind==scope::Weather?weather.SelectedGlassScope():kind==scope::Performance?performance.SelectedGlassScope():
                    kind==scope::Almanac?almanac.SelectedGlassScope():kind==scope::Calendar?calendar.SelectedGlassScope():
                    kind==scope::Clock?clock.SelectedGlassScope():kind==scope::Pomodoro?pomodoro.SelectedGlassScope():
                    kind==scope::Countdown?countdown.SelectedGlassScope():kind==scope::Moments?moments.SelectedGlassScope():
                    kind==scope::TodayTodo?todayTodo.SelectedGlassScope():kind==scope::Organizer?organizer.SelectedGlassScope():kind;
            });
        }
        clock.SetOwner([this]{return window.Handle();});
        performance.SetMaterialSelectionHandler(selectMaterial);
        pomodoro.SetMaterialSelectionHandler(selectMaterial);
        countdown.SetMaterialSelectionHandler(selectMaterial);
        countdown.SetOwner([this]{return window.Handle();});
        moments.SetMaterialSelectionHandler(selectMaterial);
        moments.SetOwner([this]{return window.Handle();});
        almanac.SetMaterialSelectionHandler(selectMaterial);
        weather.SetMaterialSelectionHandler(selectMaterial);
        todayTodo.SetMaterialSelectionHandler(selectMaterial);
        organizer.SetMaterialSelectionHandler(selectMaterial);
        dock.SetMaterialSelectionHandler(selectMaterial);
        dynamicIsland.SetMaterialSelectionHandler(selectMaterial);
        radial.SetMaterialSelectionHandler(selectMaterial);
        window.ConfigureVisibility([this](bool visible){
            dynamicIsland.SetToolsVisible(visible&&ready&&!exiting);
            if(!visible)materialPermission.Cancel();
            if(!visible)dynamicIsland.ReleasePreview();
            if(!visible) {
                radial.CancelCapture();
                if(BuiltInMusicEnabled())HideBuiltInMusic();
            }
            if(visible && ready && !exiting) {PostCurrentState();}
        });
        ConfigureServiceLifecycle();
    }
    MusicSessionOptions PlaybackOptions() {
        if(!BuiltInMusicEnabled())return {};
        auto value=MusicOptions(options,[this]{Wake();});
        value.analysisActive=[this]{ return dynamicIsland.AnalysisActive(); };
        if(!value.resolveSource && !value.resolveAudioSource)value.resolveAudioSource=[this](const auto& track,auto quality,const auto& cancelled){
            return musicOnline.ResolveAudioSource(track,quality,cancelled);
        };
        if(!value.readOnlineLyrics)value.readOnlineLyrics=[this](const auto& track,const auto& cancelled){
            return musicOnline.LoadLyrics(track,cancelled);
        };
        return value;
    }
    void HideBuiltInMusic() {
        musicAccounts.CancelActive();
        musicOnline.Cancel();
        musicLibrary.SetVisible(false);
        musicFonts.Cancel();
        musicBackground.CancelActive();
        musicBackground.SetVisible(false);
    }
    void HandleBuiltInMusicMessage(std::wstring_view message) {
        if(const auto providerCommand=ParseMusicProviderAccountCommand(message)) {
            Post(musicAccounts.HandlePage(*providerCommand));
            musicOnline.AccountsChanged();
        } else if(const auto onlineCommand=ParseMusicOnlineCommand(message)) {
            Post(musicOnline.HandlePage(*onlineCommand));
        } else if(const auto libraryCommand=ui::ParseMusicLibraryCommand(message)) {
            musicLibraryCoordinator.Command(*libraryCommand);
        } else if(const auto systemFontsReply=music::fonts::HandleMusicSystemFonts(message)) {
            Post(*systemFontsReply);
        } else if(const auto fontReply=musicFonts.HandleMessage(message,window.Handle())) {
            Post(*fontReply);
        } else if(const auto backgroundCommand=ui::ParseMusicBackgroundPageJson(message)) {
            Post(musicBackground.HandlePage(*backgroundCommand,window.Handle()));
        } else if(const auto preferencesCommand=ui::ParseMusicPreferencesPageJson(message)) {
            Post(musicPreferences.HandlePage(*preferencesCommand));
        } else if(const auto musicCommand=ui::ParseMusicPageJson(message)) {
            if(musicCommand->action==ui::MusicAction::Close ||
               (musicCommand->action==ui::MusicAction::Visibility&&!musicCommand->flag)) {
                HideBuiltInMusic();
            } else if(musicCommand->action==ui::MusicAction::Open ||
                      (musicCommand->action==ui::MusicAction::Visibility&&musicCommand->flag)) {
                musicBackground.SetVisible(true);
                musicLibrary.SetVisible(true);
                Post(musicBackground.State());
            }
            musicCommands.push_back(*musicCommand);
            Wake();
        }
    }
    std::optional<std::vector<std::wstring>> NotesReply(std::wstring_view message) {
        if(!options.notesVisible)return {};
        return notes.HandleMessage(std::wstring(message));
    }
    std::optional<std::wstring> RadialReply(ui::PageCommand command) {
        if(!options.radialVisible)return {};
        return radial.HandlePage(command);
    }
    MusicOnlineOptions OnlineOptions() {
        if(!BuiltInMusicEnabled())return {};
        auto value=options.musicOnline;
        value.verification=options.verification;
        if(!value.acquire)value.acquire=[this](auto provider){return musicAccounts.AcquireCredentials(provider);};
        if(!value.current)value.current=[this](const auto& lease){return musicAccounts.IsCurrent(lease);};
        value.wake=[this]{Wake();};
        value.play=[this](std::vector<music::Track> tracks,std::string id,std::string action){
            if(action=="play")music.PlayTracks(std::move(tracks),std::move(id));
            else music.EnqueueTracks(std::move(tracks),action=="insertNext");
            Wake();
        };
        return value;
    }
    MusicLibraryWorkerOptions LibraryOptions() {
        if(!BuiltInMusicEnabled())return {};
        auto value=options.musicLibrary;
        value.wake=[this]{Wake();};
        return value;
    }
    MusicDesktopSessionOptions DesktopMusicOptions() {
        auto value=options.musicDesktop;
        value.verification=options.verification;
        value.notify=[this](const auto& state){if(!exiting)Post(state);};
        value.wake=[this]{Wake();};
        value.create=[this]{CreateMusicDesktop();};
        return value;
    }
    // The session number of another program's music in a music widget; Lume's
    // own sessions count up from one.
    static constexpr std::uint64_t kExternalMusicSession=0xFFFFFFFFFFFFFF00ull;
    bool MusicWidgetOnDesktop()const{
        if(musicDesktop.Enabled())return true;
        for(const auto& extra:musicDesktopExtras)if(extra&&extra->Enabled())return true;
        return false;
    }
    // What another player is playing, as the music widget's snapshot; nothing
    // while Lume has a track of its own or no other player is active.
    std::optional<music::MusicSnapshot> ExternalMusic(const music::MusicSnapshot& own){
        if(own.current||options.verification||!MusicWidgetOnDesktop())return std::nullopt;
        const auto media=systemMedia.Snapshot();
        if(!media||!media->available||media->app.empty()||media->id.empty()||media->id.size()>128)return std::nullopt;
        music::Track track;
        track.id=media->id;track.title=Utf8(media->title);track.artist=Utf8(media->artist);track.artwork=media->artwork;
        track.duration=std::isfinite(media->duration)&&media->duration>0?media->duration:0;
        music::MusicSnapshot shown;
        shown.session=kExternalMusicSession;shown.current=track;shown.queue={track};
        shown.playing=media->playing;shown.status=media->playing?music::PlaybackStatus::Playing:music::PlaybackStatus::Paused;
        shown.position=media->positionKnown&&std::isfinite(media->position)?std::max(0.0,media->position):0;
        return shown;
    }
    void FeedMusicWidgets(const music::MusicSnapshot& own){
        const auto other=ExternalMusic(own);
        const auto& shown=other?*other:own;
        musicDesktop.Update(shown,other.has_value());
        for(auto& extra:musicDesktopExtras)if(extra&&extra->Enabled())extra->Update(shown,other.has_value());
    }
    // Once a second: another player's track, position and state are only
    // learnt by asking. Lume's own playback arrives through DrainPendingWork.
    inline static State* externalMusicOwner=nullptr;
    static void CALLBACK ExternalMusicTick(HWND,UINT,UINT_PTR,DWORD){
        auto* self=externalMusicOwner;
        if(!self||self->exiting||self->appliedGameIdle||!self->MusicWidgetOnDesktop())return;
        const auto own=self->BuiltInMusicEnabled()?self->music.Snapshot():music::MusicSnapshot{};
        if(!own.current)self->FeedMusicWidgets(own);
    }
    void MusicDesktopCommand(const ui::MusicPageCommand& command){
        if(command.session==kExternalMusicSession){
            if(exiting)return;
            // The widget shows another player: its buttons work that player.
            if(command.action==ui::MusicAction::Toggle){
                const auto media=systemMedia.Snapshot();
                if(!media||!media->available||media->id!=command.id)return;
                if(auto updated=RequestExternalPlaying(*media,!media->playing))
                    dynamicIsland.UpdateExternal(std::move(*updated));
            }
            else if(command.action==ui::MusicAction::Previous)systemMedia.Control(dynamic_island::Action::Previous);
            else if(command.action==ui::MusicAction::Next)systemMedia.Control(dynamic_island::Action::Next);
            return;
        }
        if(!BuiltInMusicEnabled())return;
        const auto current=music.Snapshot();
        if(exiting||command.session!=current.session||!current.current||command.id!=current.current->id)return;
        musicCommands.push_back(command);Wake();
    }
    // The music widgets added with 新建音乐. Each keeps its own preferences in
    // "<music widget path>.instance-<n>.json"; the page knows the first only.
    std::string MusicDesktopExtraPath(std::size_t index)const{
        return options.musicDesktop.path+".instance-"+std::to_string(index+1)+".json";
    }
    std::unique_ptr<MusicDesktopSession> MakeMusicDesktopExtra(std::size_t index){
        auto value=DesktopMusicOptions();
        value.path=MusicDesktopExtraPath(index);
        value.glassScope=lume::platform::windows::glass_scope::ForInstance(
            lume::platform::windows::glass_scope::Music,static_cast<std::uint32_t>(index+1));
        value.mediaControls=false;
        value.notify={};
        auto session=std::make_unique<MusicDesktopSession>(appInstance,std::move(value),
            [this](const ui::MusicPageCommand& command){MusicDesktopCommand(command);},[this]{Open(ManagerPage::MusicDesktop);});
        session->SetMaterialSelectionHandler([this](NativeMaterialRequest request){DispatchNativeMaterial(std::move(request));});
        return session;
    }
    void RestoreMusicDesktopExtras(){
        if(options.musicDesktop.path.empty())return;
        std::error_code error;
        for(std::size_t index=0;index<musicDesktopExtras.size();++index){
            if(musicDesktopExtras[index]){musicDesktopExtras[index]->Restore();continue;}
            if(!std::filesystem::exists(std::filesystem::u8path(MusicDesktopExtraPath(index)),error))continue;
            auto session=MakeMusicDesktopExtra(index);
            session->Restore();
            // A closed widget's file stays until its slot is reused.
            if(session->Enabled()){
                musicDesktopExtras[index]=std::move(session);
                FeedMusicWidgets(BuiltInMusicEnabled()?music.Snapshot():music::MusicSnapshot{});
            }
        }
    }
    void CreateMusicDesktop(){
        if(exiting||options.musicDesktop.path.empty())return;
        for(std::size_t index=0;index<musicDesktopExtras.size();++index){
            if(musicDesktopExtras[index]&&musicDesktopExtras[index]->Enabled())continue;
            // The free slot starts from the defaults: its file goes, with the
            // backup the store would otherwise recover from.
            musicDesktopExtras[index].reset();
            std::error_code error;
            const auto file=std::filesystem::u8path(MusicDesktopExtraPath(index));
            const auto name=file.filename().wstring();
            std::vector<std::filesystem::path> stale;
            for(std::filesystem::directory_iterator entry(file.parent_path(),error),end;!error&&entry!=end;entry.increment(error))
                if(entry->path().filename().wstring().rfind(name,0)==0)stale.push_back(entry->path());
            for(const auto& path:stale)std::filesystem::remove_all(path,error);
            auto session=MakeMusicDesktopExtra(index);
            session->Restore();
            session->HandleMessage(L"{\"version\":1,\"scope\":\"music-desktop\",\"action\":\"setEnabled\",\"value\":true}");
            if(session->Enabled()){
                musicDesktopExtras[index]=std::move(session);
                FeedMusicWidgets(BuiltInMusicEnabled()?music.Snapshot():music::MusicSnapshot{});
            }
            Wake();
            return;
        }
    }
    std::vector<std::string> SelectedFontFamilies() {
        std::vector<std::string> result;
        const auto current=nlohmann::json::parse(musicPreferences.State());
        result.push_back(current.at("preferences").at("fontFamily").get<std::string>());
        // Deletion must preserve both durable preference generations.
        for(const auto& suffix:{std::string{},std::string{".bak"}}) {
            const auto path=options.musicPreferencesPath+suffix;
            if(options.musicPreferencesPath.empty())continue;
            std::error_code statusError;
            const auto status=std::filesystem::symlink_status(std::filesystem::u8path(path),statusError);
            if(statusError==std::errc::no_such_file_or_directory)continue;
            if(statusError || status.type()!=std::filesystem::file_type::regular)
                throw std::runtime_error("font references unavailable");
            std::string bytes;
            if(!files.ReadBounded(path,music::kMusicPreferencesMaxBytes,bytes))throw std::runtime_error("font references unavailable");
            const auto record=music::detail::ParseMusicPreferencesJson(bytes);
            music::MusicPreferences value;
            if(!music::DecodeMusicPreferences(record.at("preferences"),value))throw std::runtime_error("font references invalid");
            result.push_back(value.fontFamily);
        }
        return result;
    }
    bool RequestUpdate(bool){
        return false;
    }
    bool PresentUpdate(const update_notification::Notice& notice){
        if(exiting)return false;
        // Never open/restore the manager for an asynchronous update result. A
        // user may have switched to a game since requesting a manual check.
        const auto manager=window.Handle();
        if(!notice.manual||!ready||!visible||!manager||IsIconic(manager)||
            GetAncestor(GetForegroundWindow(),GA_ROOT)!=manager)return true;
        using update_notification::NoticeKind;
        const char* kind=notice.kind==NoticeKind::Current?"current":
            notice.kind==NoticeKind::Available?"available":
            notice.kind==NoticeKind::Incompatible?"incompatible":
            notice.kind==NoticeKind::Disabled?"disabled":"error";
        const auto message=nlohmann::json{{"version",1},{"type","app-update-notice"},
            {"kind",kind},{"updateVersion",notice.kind==NoticeKind::Error?"":notice.version},
            {"error",notice.error},{"manual",notice.manual}}.dump(-1,' ',true);
        Post(std::wstring(message.begin(),message.end()));
        return !exiting;
    }
    // Every session callback that only forwards a state message to the page.
    std::function<void(const std::wstring&)> Poster(){return [this](const std::wstring& message){Post(message);Wake();};}
    // The same, and on attention brings the manager up on page.
    std::function<void(const std::wstring&,bool)> Notifier(std::optional<ManagerPage> page={}){
        return [this,page](const std::wstring& message,bool attention){Post(message);if(attention&&page)Open(*page);Wake();};
    }
    void ConfigureServiceLifecycle(){
        const auto start=[](auto& service){return [target=&service]{target->Restore();};};
        const auto stop=[](auto& service){return [target=&service]{
            if constexpr(std::is_same_v<decltype(target->Shutdown()),bool>)return target->Shutdown();
            else {target->Shutdown();return true;}
        };};
        // Registration is startup order. Priorities preserve the production
        // teardown order independently of how features are declared below.
        // Customized lightweight offline build: wallpaper, built-in taskbar
        // (using standalone TranslucentTB), account, and cloud updates disabled.
        lifecycle.Add({"clock",290,start(clock),stop(clock),[this]{return clock->Running();}});
        lifecycle.Add({"calendar",280,start(calendar),stop(calendar),[this]{return calendar->Running();}});
        lifecycle.Add({"performance",250,start(performance),stop(performance),[this]{return performance.Handle()!=nullptr;}});
        lifecycle.Add({"spectrum",260,start(spectrum),stop(spectrum),[this]{return spectrum.Handle()!=nullptr;}});
        lifecycle.Add({"pomodoro",262,start(pomodoro),stop(pomodoro),[this]{return pomodoro.Handle()!=nullptr;}});
        lifecycle.Add({"countdown",264,[this]{countdown.Restore();SyncCountdownFromTodos();},stop(countdown),[this]{return countdown.Handle()!=nullptr;}});
        lifecycle.Add({"moments",266,start(moments),stop(moments),[this]{return moments.Handle()!=nullptr;}});
        lifecycle.Add({"almanac",240,start(almanac),stop(almanac),[this]{return almanac.Handle()!=nullptr;}});
        lifecycle.Add({"today-todo",230,start(todayTodo),stop(todayTodo),[this]{return todayTodo.Handle()!=nullptr;}});
        lifecycle.Add({"weather",220,start(weather),stop(weather),[this]{return weather.Handle()!=nullptr;}});
        lifecycle.Add({"organizer",210,start(organizer),stop(organizer),[this]{return organizer.Handle()!=nullptr;}});
        lifecycle.Add({"desktop-icons",200,start(desktopIcons),stop(desktopIcons),[this]{return desktopIcons.Running()||desktopIcons.HasRecovery();}});
        lifecycle.Add({"minimize",300,[this]{if(options.minimizeVisible)minimize.Restore();},stop(minimize),[this]{return minimize.Running();}});
        lifecycle.Add({"radial",30,[this]{if(options.radialVisible)radial.Restore();},stop(radial),[this]{return radial.Running();}});
        lifecycle.Add({"dock",40,start(dock),stop(dock),[this]{return dock.Running()||dock.Snapshot().enabled;}});
        lifecycle.Add({"island",50,[this]{
            const bool english=applicationSettings.Preferences().language=="en";
            dynamicIsland.SetEnglish(english);TodoSheetWindow::SetEnglish(english);ControlCenterWindow::SetEnglish(english);dynamicIsland.Restore();
        },stop(dynamicIsland),[this]{return dynamicIsland.Running();}});
        lifecycle.Add({"music-desktop",70,[this]{if(!options.musicDesktop.path.empty()){musicDesktop.Restore();RestoreMusicDesktopExtras();}},
            [this]{for(auto& extra:musicDesktopExtras)if(extra)extra->Shutdown();musicDesktop.Shutdown();return true;},[this]{return musicDesktop.Running();}});
        lifecycle.Add({"notes",60,[this]{if(options.notesVisible)notes.Restore();},stop(notes),[this]{return notes.Active();}});
        lifecycle.Add({"application-settings",142,start(applicationSettings),stop(applicationSettings),[this]{return applicationSettings.HasWork();}});
        lifecycle.Add({"diagnostic-jobs",10,{},stop(diagnosticJobs),{}});
        lifecycle.Add({"material-permission",20,{},[this]{materialPermission.Cancel();return true;},{}});
        if(BuiltInMusicEnabled()) {
            lifecycle.Add({"music-background",170,start(musicBackground),stop(musicBackground),[this]{return musicBackground.HasWork();}});
            lifecycle.Add({"music-library",110,[this]{if(!options.musicLibrary.root.empty())musicLibrary.Restore();},stop(musicLibrary),[this]{return musicLibrary.HasWork();}});
            lifecycle.Add({"music-fonts",80,{},stop(musicFonts),{}});
            lifecycle.Add({"music-save-queue",90,{},[this]{musicLibraryCoordinator.SaveQueue(music.Snapshot());return true;},{}});
            lifecycle.Add({"music",100,{},stop(music),[this]{return music.HasWork();}});
            lifecycle.Add({"music-online",120,{},stop(musicOnline),[this]{return musicOnline.HasWork();}});
            lifecycle.Add({"music-accounts",130,{},stop(musicAccounts),[this]{return musicAccounts.HasWork();}});
        }
        lifecycle.Add({"update-notifications",140,{},[this]{updateNotifications.Shutdown();applicationSettings.SetUpdateObserver({});return true;},[this]{return updateNotifications.HasWork();}});
        lifecycle.Add({"settings-flush",144,{},[this]{applicationSettings.FlushPreferences();glassSettings.Flush();return true;},{}});
        lifecycle.Add({"settings-join",160,{},[this]{applicationSettings.JoinShutdown();return true;},{}});
        lifecycle.Add({"reminders",180,{},stop(reminders),[this]{return reminders.HasWork();}});
        lifecycle.Add({"memos-sync",175,
            [this]{if(memosSync)memosSync->Start([this]{Wake();});},
            [this]{if(memosSync)memosSync->Stop();return true;},
            {}});
        lifecycle.Add({"quick-search",35,
            [this]{if(quickSearch)quickSearch->Start();},
            [this]{if(quickSearch)quickSearch->Shutdown();return true;},
            [this]{return quickSearch&&quickSearch->Visible();}});
    }
    ~State(){todos->SetChanged({});todos->SetLocalMutationHandler({});lifecycle.Shutdown();}
    ReminderAppearance Appearance()const{
        const auto& p=calendar->Snapshot();ReminderAppearance out;
        const auto color=[](calendar::Rgba value){return RGB((value.rgb>>16)&255,(value.rgb>>8)&255,value.rgb&255);};
        out.foreground=color(p.TextColor());out.accent=color(p.HighlightColor());
        if(calendar.Handle())GetWindowRect(calendar.Handle(),&out.anchor);
        return out;
    }
    void ReminderStatus(){
        if(!ready||exiting)return;
        Post(reminders.Error()==LocalReminderError::None
            ?L"{\"version\":1,\"type\":\"reminder-status\",\"available\":true}"
            :L"{\"version\":1,\"type\":\"reminder-status\",\"available\":false}");
    }
    void Wake(){if(thread)PostThreadMessageW(thread,lume::window_ids::ShellWakeMessage,0,0);}
    void RecordDiagnosticMessage(std::string_view bytes) {diagnosticOperations.Record(bytes);}
    void Post(const std::wstring& message){
        TraceState(message);
        bool newEvent=false;
        bool mismatchChanged=false;
        if constexpr(diagnostics::FeatureEnabled) {
          const auto bytes=Utf8(message);
          if(!bytes.empty()) {
            const auto before=diagnostics.Snapshot();
            RecordDiagnosticMessage(bytes);
            const auto after=diagnostics.Snapshot();
            newEvent=LatestEventIdentity(before)!=LatestEventIdentity(after);
            mismatchChanged=before.value("mismatches",nlohmann::json::array())!=
                after.value("mismatches",nlohmann::json::array());
        } }
        window.Post(message);
        const auto observer=options.onMessage;
        if(options.verification&&observer)observer(message);
        if((newEvent||mismatchChanged)&&ready&&visible&&!exiting)PostDiagnosticsState();
        if(newEvent&&!visible&&!exiting)NotifyDiagnosticIssue();
    }
    // Each module state change that touches its health goes to the runtime
    // log, so a report shows when (and in which order) things went wrong.
    void TraceState(const std::wstring& message) {
        if(options.verification||message.size()>262144||message.find(L"-state\"")==std::wstring::npos)return;
        const auto value=nlohmann::json::parse(Utf8(message),nullptr,false);
        if(!value.is_object())return;
        const auto type=value.value("type",std::string{});
        if(type.size()<7||type.compare(type.size()-6,6,"-state")!=0||type.rfind("music",0)==0||type=="resource-snapshot")return;
        std::string signature;
        for(const auto* field:{"error","catalogError","weatherError","materialStatus","loadStatus","status","enabled","running","mode","pendingRecovery"}) {
            const auto item=value.find(field);
            if(item==value.end())continue;
            if(item->is_string())signature+=std::string(" ")+field+"="+item->get<std::string>();
            else if(item->is_boolean())signature+=std::string(" ")+field+"="+(item->get<bool>()?"true":"false");
        }
        auto& last=tracedStates[type];
        if(signature.empty()||last==signature)return;
        last=signature;
        lume::platform::windows::diag::Log("state",type+signature);
    }
    nlohmann::json ModuleStates() {
        auto modules=nlohmann::json::object();
        for(const auto& snapshot:{clock.State(),calendar.State(),performance.State(),spectrum.State(),pomodoro.State(),countdown.State(),moments.State(),
            almanac.State(),todayTodo.State(),weather.State(),organizer.State(),dock.State(),desktopIcons.State(),
            minimize.State(),applicationSettings.State()}) {
            const auto value=nlohmann::json::parse(Utf8(snapshot),nullptr,false);
            if(value.is_object())modules[value.value("type",std::string("unknown"))]=value;
        }
        return modules;
    }
    void PostReportState(const nlohmann::json& state) {
        auto message=state;message["version"]=1;message["type"]="diagnostic-report-state";
        const auto wide=Wide(message.dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
        if(!wide.empty())window.Post(wide);
    }
    // Module snapshots are captured on the UI thread before entering the job session.
    DiagnosticReportInput DiagnosticInput(const std::string& note) {
        DiagnosticReportInput input;
        input.dataDirectory=std::filesystem::u8path(options.applicationSettings.dataDirectory);
        input.logDirectory=lume::platform::windows::diag::Directory();
        wchar_t executable[MAX_PATH]{};
        if(GetModuleFileNameW(nullptr,executable,MAX_PATH))input.installDirectory=std::filesystem::path(executable).parent_path();
        input.version=lume::application_settings::CurrentVersion;
        input.note=note;
        input.modules=ModuleStates();
        return input;
    }
    void CreateReport(const std::string& note){StartDiagnosticJob(DiagnosticJob::Report,note);}
    void StartDiagnosticJob(DiagnosticJob kind,const std::string& note) {
        const bool page=kind!=DiagnosticJob::StartupCheck;
        if(diagnosticJobs.Running()){if(page)PostReportState({{"status","working"},{"action",JobAction(kind)}});return;}
        if(page)PostReportState({{"status","working"},{"action",JobAction(kind)}});
        if(diagnosticJobs.Start(kind,DiagnosticInput(note),thread)==DiagnosticJobSession::StartResult::ThreadFailed&&page)
            PostReportState({{"status","failed"},{"action",JobAction(kind)},{"error","DIAGNOSTIC_REPORT_THREAD"}});
    }
    static const char* JobAction(DiagnosticJob kind) {
        return kind==DiagnosticJob::Copy?"copy":kind==DiagnosticJob::Report?"create":"self-check";
    }
    static bool CopyText(const std::string& text) {
        const auto wide=Wide(text);
        if(wide.empty()||!OpenClipboard(nullptr))return false;
        bool copied=false;
        EmptyClipboard();
        if(const auto memory=GlobalAlloc(GMEM_MOVEABLE,(wide.size()+1)*sizeof(wchar_t))) {
            if(auto* target=static_cast<wchar_t*>(GlobalLock(memory))) {
                std::copy(wide.c_str(),wide.c_str()+wide.size()+1,target);GlobalUnlock(memory);
                copied=SetClipboardData(CF_UNICODETEXT,memory)!=nullptr;
            }
            if(!copied)GlobalFree(memory);
        }
        CloseClipboard();
        return copied;
    }
    void LogChecks(const std::vector<SelfCheck>& checks) {
        for(const auto& check:checks)
            lume::platform::windows::diag::Log("self-check",std::string(CheckStatusName(check.status))+" "+check.id+": "+check.detail);
    }
    // Startup: tell the user once about each new set of problems, not every boot.
    void NotifyChecks(const std::vector<SelfCheck>& checks) {
        const auto signature=SelfCheckSignature(checks);
        const auto folder=lume::platform::windows::diag::Directory();
        if(folder.empty())return;
        const auto file=folder/L"self-check-notified.txt";
        std::string previous;
        {std::ifstream in(file,std::ios::binary);previous.assign(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>());}
        if(signature==previous)return;
        {std::ofstream out(file,std::ios::binary|std::ios::trunc);out<<signature;}
        if(signature.empty()||!diagnosticTray||options.verification||exiting)return;
        std::string titles;
        for(const auto& check:checks)if(check.status==CheckStatus::Problem)titles+=(titles.empty()?"":"、")+check.title;
        diagnosticTray->ShowNotice(L"Lume 自检发现问题",Wide("“"+titles+"”可能无法正常工作。点击查看原因和解决办法。"));
    }
    void DrainReport() {
        const auto result=diagnosticJobs.Drain();
        if(!result)return;
        switch(result->kind) {
        case DiagnosticJob::Report:
            if(!result->report.ok){PostReportState({{"status","failed"},{"action","create"},{"error",result->report.error}});return;}
            PostReportState({{"status","done"},{"action","create"},{"file",result->report.path.filename().u8string()}});
            // Show the zip selected in Explorer: the user only has to send it.
            if(PIDLIST_ABSOLUTE item=ILCreateFromPathW(result->report.path.c_str())){SHOpenFolderAndSelectItems(item,0,nullptr,0);ILFree(item);}
            return;
        case DiagnosticJob::Copy:
            if(CopyText(result->text))PostReportState({{"status","done"},{"action","copy"}});
            else PostReportState({{"status","failed"},{"action","copy"},{"error","DIAGNOSTIC_COPY_FAILED"}});
            return;
        case DiagnosticJob::Check:
            LogChecks(result->checks);
            PostReportState({{"status","done"},{"action","self-check"},{"checks",SelfChecksJson(result->checks)}});
            return;
        case DiagnosticJob::StartupCheck:
            LogChecks(result->checks);
            NotifyChecks(result->checks);
            return;
        }
    }
    void OpenLogFolder() {
        const auto folder=lume::platform::windows::diag::Directory();
        if(!folder.empty())ShellExecuteW(nullptr,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
    }
    void NotifyDiagnosticIssue() {
        if(!diagnostics::FeatureEnabled)return;
        if(options.verification||!diagnosticTray)return;
        const auto now=GetTickCount64();
        if(lastDiagnosticNotice&&now-lastDiagnosticNotice<300000)return;
        if(diagnosticTray->ShowDiagnosticNotice(applicationSettings.Preferences().language=="en"))
            lastDiagnosticNotice=now;
    }
    void PostDiagnosticsState() {
        if(!diagnostics::FeatureEnabled)return;
        if(exiting) return;
        auto state=diagnostics.Snapshot();
        state["version"]=1;
        state["type"]="diagnostics-state";
        state["generatedAt"]=static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        const auto text=state.dump(-1,' ',true,nlohmann::json::error_handler_t::replace);
        const auto wide=Wide(text);
        if(wide.empty())return;
        window.Post(wide);
        const auto observer=options.onMessage;
        if(options.verification&&observer)observer(wide);
    }
    void ObserveNativeEffects() {
        if(!diagnostics::FeatureEnabled)return;
        if(exiting)return;
        const auto before=diagnostics.Snapshot();
        const auto dockMessage=Utf8(dock.State());
        const auto taskbarMessage=Utf8(taskbar.State());
        if(!dockMessage.empty())RecordDiagnosticMessage(dockMessage);
        if(!taskbarMessage.empty())RecordDiagnosticMessage(taskbarMessage);
        if(!dockMessage.empty()) {
            const auto dockState=nlohmann::json::parse(dockMessage,nullptr,false);
            const bool settled=dockState.is_object()&&dockState.value("enabled",false)&&
                dockState.value("loadStatus",std::string{})=="loaded"&&
                dockState.value("error",std::string{}).empty();
            if(settled&&!dockState.value("running",false)) {
                if(!dockNotRunningSince)dockNotRunningSince=GetTickCount64();
                if(GetTickCount64()-dockNotRunningSince>=10000) {
                    diagnostics.RecordMessage(diagnostics::Json{{"version",1},{"type","dock-state"},
                        {"module","dock"},{"action","observe"},{"status","degraded"},
                        {"error","dock-not-running"},{"expected","running"},{"actual","stopped"}});
                }
            } else dockNotRunningSince=0;
        }
        const auto after=diagnostics.Snapshot();
        const bool newEvent=LatestEventIdentity(before)!=LatestEventIdentity(after);
        const bool mismatchChanged=before.value("mismatches",nlohmann::json::array())!=
            after.value("mismatches",nlohmann::json::array());
        if(ready&&visible&&!exiting&&(newEvent||mismatchChanged))PostDiagnosticsState();
        if(newEvent&&!visible&&!exiting)NotifyDiagnosticIssue();
    }
    void Navigate(){
        if(!ready||!navigation)return;
        const auto page=*navigation;navigation.reset();
        if(page==ManagerPage::Home)return;
        if(page==ManagerPage::DynamicIsland){
            const auto section=std::exchange(islandSettingsSection,{});
            if(section.empty())Post(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"dynamicIsland\"}");
            else Post(std::wstring(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"dynamicIsland\",\"section\":\"")+Wide(section)+L"\"}");
            return;
        }
        if(page==ManagerPage::Radial){
            Post(radialShortcutSettings?L"{\"version\":1,\"type\":\"navigate\",\"page\":\"radial\",\"section\":\"shortcut\"}":
                L"{\"version\":1,\"type\":\"navigate\",\"page\":\"radial\"}");
            radialShortcutSettings=false;return;
        }
        if(page==ManagerPage::MusicDesktop) {
            Post(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"music\",\"section\":\"desktop\"}");return;
        }
        if(page==ManagerPage::ApplicationSettings||page==ManagerPage::Account||page==ManagerPage::About) {
            const auto section=page==ManagerPage::About?L"about":page==ManagerPage::Account?L"user":
                openDiagnosticsOnNext?(diagnostics::FeatureEnabled?L"diagnostics":L"support"):L"general";
            openDiagnosticsOnNext=false;
            Post(std::wstring(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"applicationSettings\",\"section\":\"")+
                section+L"\"}");return;
        }
        const wchar_t* name=page==ManagerPage::TodayTodo?L"todayTodo":page==ManagerPage::Calendar?L"calendar":page==ManagerPage::Performance?L"performance":page==ManagerPage::Pomodoro?L"pomodoro":page==ManagerPage::Countdown?L"countdown":page==ManagerPage::Moments?L"moments":page==ManagerPage::Spectrum?L"spectrum":page==ManagerPage::Almanac?L"almanac":page==ManagerPage::Weather?L"weather":page==ManagerPage::Organizer?L"organizer":page==ManagerPage::Icons?L"icons":page==ManagerPage::Taskbar?L"taskbar":page==ManagerPage::MinimizeAnimation?L"minimize":page==ManagerPage::Music?L"music":page==ManagerPage::Dock?L"dock":L"clock";
        Post(std::wstring(L"{\"version\":1,\"type\":\"navigate\",\"page\":\"")+name+L"\"}");
    }
    void SetGamePreferences(const application_settings::Preferences& prefs) {
        gamePolicy.Configure(true,prefs.gamePrograms);
        window_layer::Refresh();
    }
    bool ObserveGame(const window_layer::Context& state) {
        if(exiting)return false;
        const bool idle=gamePolicy.Observe(state,GetTickCount64());
        // Keep a manager visible on another screen usable. Only suspend a
        // covered manager, and wake it immediately on Alt+Tab.
        const HWND manager=window.Handle();
        RECT bounds{},front{};
        const bool covered=gamePolicy.InFront() && manager && IsWindowVisible(manager) &&
            GetWindowRect(manager,&bounds) && GetWindowRect(state.foreground,&front) && window_layer::Covers(front,bounds);
        if(desiredGameIdle!=idle || managerCovered!=covered) {
            desiredGameIdle=idle;managerCovered=covered;Wake();
        }
        return idle;
    }
    bool HandleClockFontMessage(std::wstring_view raw) {
        if(raw.size()>1024||raw.find(L"\"clock\"")==std::wstring_view::npos)return false;
        const auto json=nlohmann::json::parse(Utf8(raw),nullptr,false);
        if(!json.is_object()||json.value("version",0)!=1||json.value("scope",std::string{})!="clock")return false;
        const auto action=json.value("action",std::string{});
        if(action=="font") {
            if(!json.contains("value")||!json["value"].is_string())return true;
            const auto family=json["value"].get<std::string>();
            if(!clock::ValidFontFamily(family))return true;
            clock.Selected().SetFont(family);
            Post(clock.State());
            Wake();
            return true;
        }
        if(action=="open-fonts-folder") {
            const auto dir=ClockRenderer::CustomFontsDirectory();
            std::error_code ec;
            std::filesystem::create_directories(dir,ec);
            ShellExecuteW(window.Handle(),L"open",dir.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
            return true;
        }
        if(action=="refresh-fonts") {
            clock.ForEach([](ClockSession& session){session.ReloadCustomFonts();});
            Post(clock.State());
            return true;
        }
        return false;
    }
    void SyncCountdownFromTodos(){
        if(exiting||!todos||!memosSync||!memosSync->SyncCountdownEnabled()){
            countdown->SetExternalOverride(std::nullopt);
            return;
        }
        const auto snapshot=todos->Read();
        const auto local=todos->Time().ToLocal(WindowsLocalTime::NowMillis());
        if(!local)return;
        const auto next=todo::PickNextUrgentDdl(snapshot.tasks,local->date);
        if(!next){
            countdown->SetExternalOverride(std::nullopt);
            return;
        }
        countdown::Event ev;
        ev.preset=countdown::Preset::Custom;
        ev.title=next->title;
        if(ev.title.size()>countdown::kTitleLimit){
            std::size_t end=countdown::kTitleLimit;
            while(end>0&&(static_cast<unsigned char>(ev.title[end])&0xC0)==0x80)--end;
            ev.title.resize(end);
        }
        ev.date=calendar::DaysSinceUnixEpoch(next->ddl.date);
        ev.yearly=false;
        ev.countUp=false;
        countdown->SetExternalOverride(std::move(ev));
    }
    void DrainPendingWork(){
        if (!exiting && appliedGameIdle!=desiredGameIdle) {
            appliedGameIdle=desiredGameIdle;
            dock.SetGameIdle(appliedGameIdle);
        }
        if (!exiting) window.SetGameCovered(managerCovered);
        DrainMaterialCapturePermission();
        DrainReport();
        if(!exiting && memosSync && todos){
            memosSync->DrainOnUiThread(*todos);
            SyncCountdownFromTodos();
        }
        if(!BuiltInMusicEnabled()) {
            if(!appliedGameIdle)FeedMusicWidgets({});
            return;
        }
        while(!musicCommands.empty()) {
            const auto command=musicCommands.front();musicCommands.pop_front();
            if(const auto state=music.HandlePage(command))Post(*state);
        }
        if(const auto state=music.DrainNotification())Post(*state);
        if(const auto state=musicAccounts.DrainNotification()){
            Post(*state);musicOnline.AccountsChanged();
        }
        if(const auto state=musicOnline.DrainNotification())Post(*state);
        musicLibraryCoordinator.Process(musicLibrary.Drain());
        const auto snapshot=music.Snapshot();
        if(!appliedGameIdle) {
            FeedMusicWidgets(snapshot);
            dynamicIsland.Update(islandMediaAdapter.Project(snapshot,dynamicIsland.Snapshot().enabled));
        }
        musicLibraryCoordinator.SaveQueue(snapshot);
        for(const auto& state:musicBackground.Drain())Post(state);
    }
    void PostCurrentState(){
        if(!ready||exiting)return;
        Post(clock.State());
        Post(calendar.State());
        Post(performance.State());
        Post(spectrum.State());
        Post(pomodoro.State());
        Post(countdown.State());
        Post(moments.State());
        Post(almanac.State());
        Post(todayTodo.State());
        Post(weather.State());
        Post(organizer.State());
        if(options.radialVisible)Post(radial.State());
        Post(dock.State());
        Post(dynamicIsland.State());
        Post(dynamicIsland.NotificationsState());
        Post(glassSettings.State());
        Post(desktopIcons.State());
        if(options.minimizeVisible)Post(minimize.State());
        Post(applicationSettings.State());
        Post(musicDesktop.State());
        if(options.notesVisible)Post(notes.State());
        if(BuiltInMusicEnabled()) {
            Post(musicBackground.State());
            Post(music.State());
            Post(musicAccounts.State());
            if(!options.musicLibrary.root.empty())musicLibrary.Page();
            if(!options.musicPreferencesPath.empty())Post(musicPreferences.State());
        }
        ReminderStatus();
        PostDiagnosticsState();
    }
    void Open(ManagerPage page){
        if(exiting||(!options.radialVisible&&page==ManagerPage::Radial)||(!options.minimizeVisible&&page==ManagerPage::MinimizeAnimation))return;
        if(page==ManagerPage::Music&&!BuiltInMusicEnabled())return;
        navigation=page;
        if(visible){window.Present();Navigate();}
        else {opening=true;Wake();}
    }
    void CloseManager(){materialPermission.Cancel();radial.CancelCapture();calendar.ForEach([](CalendarSession& session){session.CancelEditor();});window.RequestClose();}
    void Exit(){
        if(exiting)return;
        exiting=true;materialPermission.Cancel();updateNotifications.Shutdown();applicationSettings.SetUpdateObserver({});reminders.Shutdown();calendar.ForEach([](CalendarSession& session){session.CancelEditor();});
        // WM_QUIT also unwinds a native editor, which reposts it to the page loop.
        if(window.Handle())window.RequestClose();else {awaitingQuit=true;PostQuitMessage(0);}
        Wake();
    }
    void Tray(TrayAction action){
        switch(action){case TrayAction::Exit:Exit();break;
        // The self-check notice (and the hidden legacy diagnostics notice).
        case TrayAction::OpenDiagnostics:openDiagnosticsOnNext=true;Open(ManagerPage::ApplicationSettings);break;
        case TrayAction::ExportDiagnostics:CreateReport({});break;
        case TrayAction::Open:Open(ManagerPage::Home);break;}
    }
    void Dispatch(ui::PageCommand command,bool permissionChecked=false,HWND source=nullptr){
        if(exiting)return;
        if(!permissionChecked&&materialPermission.Defer(command,source?source:window.Handle(),thread,options.verification,source))return;
        if(source&&(command==ui::PageCommand::TodayTodoLiquidGlass||command==ui::PageCommand::TodayTodoFrostedGlass||command==ui::PageCommand::TodayTodoAcrylic||command==ui::PageCommand::TodayTodoSolid||command==ui::PageCommand::TodayTodoMaterialNone)){
            if(const auto message=todayTodo.HandleMaterialSelection(command,source)){Post(*message);Wake();}
            return;
        }
        if(command==ui::PageCommand::Ready){
            ready=true;dynamicIsland.SetToolsVisible(visible&&!exiting);PostCurrentState();
            if(!exiting)Navigate();
            if(!exiting)updateNotifications.RetryPresentation();
            return;
        }
        if(command==ui::PageCommand::PerformanceResourceSnapshot) {
            Post(resources::EncodeResourceSnapshot(resources::SampleProcessTree(GetCurrentProcessId())));
            return;
        }
        diagnosticOperations.Begin(command,[this]{return nlohmann::json::parse(taskbar.State()).value("revision",0ULL);});
        // The time widgets: the selected one answers the page, its pickers open over the manager.
        if(const auto clockMessage=clock.HandlePage(command,source)){Post(*clockMessage);Wake();}
        else if(command==ui::PageCommand::PerformanceColor){performance.Selected().EditColor(window.Handle());Post(performance.State());Wake();}
        else if(command==ui::PageCommand::SpectrumColor){spectrum.Selected().EditColor(window.Handle());Post(spectrum.State());Wake();}
        else if(command==ui::PageCommand::PomodoroColor){pomodoro.Selected().EditColor(window.Handle());Post(pomodoro.State());Wake();}
        else if(const auto pomodoroMessage=pomodoro.HandlePage(command,source)){Post(*pomodoroMessage);Wake();}
        else if(const auto countdownMessage=countdown.HandlePage(command,source)){Post(*countdownMessage);Wake();}
        else if(const auto momentsMessage=moments.HandlePage(command,source)){Post(*momentsMessage);Wake();}
        else if(command==ui::PageCommand::TodayTodoColor){Post(todayTodo.EditColor(window.Handle()));Wake();}
        else if(const auto message=calendar.HandlePage(command,source)){Post(*message);reminders.UpdateAppearance(Appearance());Wake();}
        else if(const auto performanceMessage=performance.HandlePage(command,source)){Post(*performanceMessage);Wake();}
        else if(const auto spectrumMessage=spectrum.HandlePage(command,source)){Post(*spectrumMessage);Wake();}
        else if(const auto todayMessage=todayTodo.HandlePage(command)){Post(*todayMessage);Wake();}
        else if(const auto almanacMessage=almanac.HandlePage(command,source)){Post(*almanacMessage);Wake();}
        else if(const auto weatherMessage=weather.HandlePage(command,source)){Post(*weatherMessage);dynamicIsland.RefreshWeather();RefreshCalendarWeather();Wake();}
        else if(const auto organizerMessage=organizer.HandlePage(command)){Post(*organizerMessage);Wake();}
        else if(const auto radialMessage=RadialReply(command)){Post(*radialMessage);Wake();}
        else if(const auto dockMessage=dock.HandlePage(command)){Post(*dockMessage);Wake();}
        else if(const auto islandMessage=dynamicIsland.HandlePage(command)){
            Post(*islandMessage);
            if(command==ui::PageCommand::IslandEnable||command==ui::PageCommand::IslandDisable)updateNotifications.Wake();
            Wake();
        }
        else if(const auto iconsMessage=desktopIcons.HandlePage(command)){Post(*iconsMessage);Wake();}
        else if(ui::TaskbarPreferencesForPage(command,taskbar.Preferences())) {
            // Built-in taskbar disabled in favor of standalone TranslucentTB.
        }
        else if(const auto minimizePreferences=options.minimizeVisible?ui::MinimizePreferencesForPage(command,minimize.Preferences()):std::nullopt) {
            minimize.Apply(*minimizePreferences);Wake();
        }
    }
    int Run(){
        if(ran)return 1;
        ran=true;thread=GetCurrentThreadId();MSG queue{};PeekMessageW(&queue,nullptr,WM_USER,WM_USER,PM_NOREMOVE);
        externalMusicOwner=this;
        const UINT_PTR externalMusicTimer=options.verification?0:SetTimer(nullptr,0,1000,&ExternalMusicTick);
        struct StopExternalMusic{UINT_PTR timer;~StopExternalMusic(){if(timer)KillTimer(nullptr,timer);externalMusicOwner=nullptr;}} stopExternalMusic{externalMusicTimer};
        const auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(initialized))return 1;
        // Display permissions must be ready before any restored widget can show.
        lume::platform::windows::desktop_level::Watcher desktopLevel;
        if(!options.verification) {
            SetGamePreferences(applicationSettings.Preferences());
            window_layer::balancedPolicy=[this](const auto& context){return ObserveGame(context);};
            // Screen selection overlays can cover a full display. Keep visual
            // suppression disabled while resource balancing still runs.
            desktopLevel.Start(instance, false);
        }
        lume::platform::windows::window_layer::observer=[](HWND window, auto kind, bool hidden){
            DWORD pid=0;const auto& state=lume::platform::windows::window_layer::context;
            GetWindowThreadProcessId(state.foreground,&pid);
            lume::platform::windows::diag::Log("window-policy", "role="+std::to_string(static_cast<int>(kind))+
                (hidden?" suppressed":" restored")+" foregroundPid="+std::to_string(pid)+
                " protectedDisplays="+std::to_string(state.allDisplays?-1:static_cast<int>(state.fullscreen.size()))+
                " topmost="+std::to_string((GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0)+
                " visible="+std::to_string(IsWindowVisible(window)!=FALSE));
        };
        lifecycle.Restore();
        // Capture initial state only when the diagnostics feature is enabled.
        if constexpr(diagnostics::FeatureEnabled)for(const auto& snapshot:{clock.State(),calendar.State(),performance.State(),spectrum.State(),
            almanac.State(),todayTodo.State(),weather.State(),organizer.State(),dock.State(),desktopIcons.State(),
            taskbar.State(),minimize.State(),wallpaper.State(),applicationSettings.State()})
            RecordDiagnosticMessage(Utf8(snapshot));
        // Cloud update checks disabled in customized offline build.
        reminders.UpdateAppearance(Appearance());remindersStarted=true;reminders.Start();
        // Restack desktop widgets when Explorer replaces the desktop host after
        // they were shown (late desktop at boot, wallpaper WorkerW, Explorer restart).
        ApplicationTray tray;
        const bool trayAvailable=tray.Create(instance,[this](TrayAction action){Tray(action);},
            [this](const std::wstring& callback){if(!exiting){account.HandleCallback(callback);Open(ManagerPage::Account);}},
            diagnostics::FeatureEnabled?std::function<void()>([this]{ObserveNativeEffects();}):std::function<void()>{});
        diagnosticTray=trayAvailable?&tray:nullptr;
        // The tray window lives on this UI thread: it answers the hang probe.
        if(trayAvailable&&!options.verification)lume::platform::windows::diag::StartHangWatch(tray.Window());
        if(trayAvailable&&!options.verification)StartDiagnosticJob(DiagnosticJob::StartupCheck,{});
        if(!options.initialLoginCallback.empty()) {
            account.HandleCallback(options.initialLoginCallback);
            options.initialLoginCallback.clear();Open(ManagerPage::Account);
        }
        int result=0;
        bool showManager=!options.startHidden||opening;
        do {
            if(showManager) {
                opening=false;visible=true;ready=false;dock.Refresh();
                window.SetInterfaceScale(applicationSettings.Preferences().interfaceScale);
                result=window.Run(instance,[this](ui::PageCommand command){Dispatch(command);return std::wstring{};},options.verification,options.readyScript);
                if(BuiltInMusicEnabled()) {
                    ui::MusicPageCommand closeMusic;
                    closeMusic.action=ui::MusicAction::Close;
                    music.HandlePage(closeMusic);
                    HideBuiltInMusic();
                }
                visible=false;ready=false;dynamicIsland.SetToolsVisible(false);dynamicIsland.ReleasePreview();radial.CancelCapture();calendar.ForEach([](CalendarSession& session){session.CancelEditor();});dock.Refresh();
                ui::WallpaperPageCommand releasePreview;releasePreview.action=ui::WallpaperAction::EndPreview;
                wallpaper.HandlePage(releasePreview);
                account.HandleWallpaper({ui::WallpaperAction::EndStats});
            }
            // WebView Run consumes its own WM_QUIT and releases all COM ownership.
            // Retain this same native composition until its final widget closes.
            // Exit must let GetMessage consume the quit, including a native
            // editor's repost. PostQuitMessage is synthesized only after pending
            // messages, so a filtered PeekMessage is not a reliable drain.
            // Opening and drag summaries share the bounded diagnostic frame log.
            if(const auto directory=lume::platform::windows::diag::Directory();!directory.empty())
                lume::platform::windows::ui_stall::SetLogPath((directory/L"launchpad-frames.log").wstring());
            while((!exiting||awaitingQuit)&&!opening&&(options.startHidden||lifecycle.HasWork())&&trayAvailable){
                MSG message{};const int got=GetMessageW(&message,nullptr,0,0);
                if(got<=0){exiting=true;awaitingQuit=false;break;}
                if(message.message==lume::window_ids::ShellWakeMessage){DrainPendingWork();continue;}
                TranslateMessage(&message);lume::platform::windows::ui_stall::Run(message);
            }
            showManager=opening;
        }while(!exiting&&opening);
        window_layer::balancedPolicy={};
        todos->SetChanged({});
        todos->SetLocalMutationHandler({});
        if(!lifecycle.Shutdown())result=1;
        diagnosticTray=nullptr;thread=0;CoUninitialize();return result;
    }
    HINSTANCE instance;
    DesktopApplicationOptions options;
    // Before every session: their windows attach with these settings.
    GlassSettingsSession glassSettings{options.glassSettingsPath};
    LocalSettingsFileStore files;
    diagnostics::Collector diagnostics;
    DiagnosticOperations diagnosticOperations{diagnostics};
    settings::JsonSettingsCodec codec;
    settings::SettingsStore store{files,codec};
    settings::SettingsSnapshot preferences;
    WidgetInstances<ClockSession> clock;
    std::shared_ptr<TodoSession> todos;
    std::unique_ptr<platform::windows::MemosTodoSync> memosSync;
    std::unique_ptr<platform::windows::QuickSearchSession> quickSearch;
    WidgetInstances<CalendarSession> calendar;
    TodayTodoSession todayTodo;
    WidgetInstances<PerformanceSession> performance;
    WidgetInstances<PomodoroSession> pomodoro;
    WidgetInstances<CountdownSession> countdown;
    WidgetInstances<MomentsSession> moments;
    WidgetInstances<SpectrumSession> spectrum;
    WidgetInstances<AlmanacSession> almanac;
    WidgetInstances<WeatherSession> weather;
    OrganizerSession organizer;
    RadialSession radial;
    DockSession dock;
    platform::windows::SystemMediaSession systemMedia;
    ExternalLyrics externalLyrics;
    std::string dockCoverKey;
    std::shared_ptr<const platform::windows::WidgetBitmap> dockCover;
    DynamicIslandSession dynamicIsland;
    lume::platform::windows::MusicCoverResolver islandCovers{[this]{Wake();}};
    IslandMediaAdapter islandMediaAdapter{
        [this](const music::Track& track){return islandCovers.Resolve(track);},
        [this]{return music.CurrentLyrics();},LyricCuesOf};
    lume::platform::windows::TodoSheetWindow islandEditor;
    IslandTodoAdapter islandTodos{todos};
    // One protocol for every page that shows the shared to-do board.
    TodoBoard todoBoard{todos.get(),[this](const std::string& id,calendar::Date day){OpenIslandTodoEditor(id,day);}};
    DesktopIconsSession desktopIcons;
    TaskbarSession taskbar;
    MinimizeAnimationSession minimize;
    ApplicationSettingsSession applicationSettings;
    WallpaperSession wallpaper;
    MusicBackgroundSession musicBackground;
    AccountSession account;
    MusicSession music;
    MusicProviderAccountSession musicAccounts;
    MusicOnlineSession musicOnline;
    MusicLibraryWorker musicLibrary;
    HINSTANCE appInstance;
    MusicDesktopSession musicDesktop;
    std::array<std::unique_ptr<MusicDesktopSession>,15> musicDesktopExtras;
    NotesSession notes;
    MusicLibraryCoordinator musicLibraryCoordinator{
        !options.musicLibrary.root.empty(),
        {
            [this](bool visible){musicLibrary.SetVisible(visible);},
            [this](std::size_t offset,std::size_t limit){return musicLibrary.Page(offset,limit);},
            [this](std::string id){return musicLibrary.Remove(std::move(id));},
            [this](std::string id,MusicLibraryPlaybackAction action){return musicLibrary.Play(std::move(id),action);},
            [this](const music::MusicSnapshot& snapshot){return musicLibrary.SaveQueue(snapshot);}
        },
        {
            [this]{return music.Snapshot().session;},
            [this](const music::MusicSnapshot& snapshot){music.RestoreQueue(snapshot,true);},
            [this](std::vector<music::Track> tracks,std::string id){music.PlayTracks(std::move(tracks),std::move(id),true);},
            [this](std::vector<music::Track> tracks,bool insertNext){music.EnqueueTracks(std::move(tracks),insertNext,true);}
        },[this](const std::wstring& state){Post(state);}};
    MusicPreferencesSession musicPreferences;
    MusicFontAssetSession musicFonts;
    UpdateNotificationSession updateNotifications;
    std::deque<ui::MusicPageCommand> musicCommands;
    LocalReminderRuntime reminders;
    WebViewPageWindow window;
    std::optional<ManagerPage> navigation;
    ApplicationTray* diagnosticTray=nullptr;
    ULONGLONG lastDiagnosticNotice=0;
    bool openDiagnosticsOnNext=false;
    ULONGLONG dockNotRunningSince=0;
    bool radialShortcutSettings=false;
    std::string islandSettingsSection;
    DWORD thread=0;
    MaterialCapturePermissionSession materialPermission;
    BalancedGamePolicy gamePolicy;
    bool desiredGameIdle=false,appliedGameIdle=false,managerCovered=false;
    bool visible=false,ready=false,opening=false,exiting=false,ran=false,awaitingQuit=false,remindersStarted=false;
    bool islandWeatherConsumer=false,calendarWeatherConsumer=false;
    std::map<std::string,std::string> tracedStates;
    DiagnosticJobSession diagnosticJobs;
    DesktopServiceLifecycle lifecycle;
};
DesktopApplication::DesktopApplication(HINSTANCE instance,DesktopApplicationOptions options):state_(std::make_unique<State>(instance,std::move(options))){}
DesktopApplication::~DesktopApplication()=default;
int DesktopApplication::Run(){return state_->Run();}
void DesktopApplication::Dispatch(ui::PageCommand command){state_->Dispatch(command);}
void DesktopApplication::Open(ManagerPage page){state_->Open(page);}
void DesktopApplication::CloseManager(){state_->CloseManager();}
void DesktopApplication::Exit(){state_->Exit();}
void DesktopApplication::OnTray(TrayAction action){state_->Tray(action);}
bool DesktopApplication::ClockRunning()const{return state_->clock->Running();}
bool DesktopApplication::CalendarRunning()const{return state_->calendar->Running();}
HWND DesktopApplication::CalendarHandle()const{return state_->calendar.Handle();}
HWND DesktopApplication::ManagerHandle()const{return state_->window.Handle();}
bool DesktopApplication::ManagerReady()const{return state_->ready&&state_->window.Handle();}
}
int RunDesktopApplication(HINSTANCE instance){
    const auto launch=lume::platform::windows::CurrentShellLaunch();
    if(launch.kind==lume::platform::windows::ShellLaunchKind::Invalid)return 2;
    HANDLE singleton=CreateMutexW(nullptr,TRUE,L"Local\\LumeNativeShell1021");
    if(!singleton)return 1;
    if(GetLastError()==ERROR_ALREADY_EXISTS){
        HWND existing=FindWindowW(lume::window_ids::TrayClass,nullptr);
        if(launch.kind==lume::platform::windows::ShellLaunchKind::LoginCallback) {
            const auto deadline=GetTickCount64()+2000;
            while(!existing&&GetTickCount64()<deadline){Sleep(40);existing=FindWindowW(lume::window_ids::TrayClass,nullptr);}
            const bool forwarded=lume::platform::windows::ForwardLoginActivation(existing,launch.callback);
            CloseHandle(singleton);return forwarded?0:2;
        }
        if(existing&&launch.kind!=lume::platform::windows::ShellLaunchKind::TrayOnly)PostMessageW(existing,lume::window_ids::TrayOpenMessage,0,0);
        CloseHandle(singleton);return 0;
    }
    lume::shell::DesktopApplicationOptions options;
    // Before anything resolves a data path: honour a folder chosen in Settings.
    std::string dataMoveError;
    lume::platform::windows::ApplyPendingDataMove(dataMoveError);
    if(const auto dataRoot=lume::platform::windows::GetUserDataRootPath();!dataRoot.empty())
        lume::platform::windows::diag::Initialize(std::filesystem::u8path(dataRoot)/L"Diagnostics");
    lume::platform::windows::diag::InstallCrashHandler();
    if(!dataMoveError.empty())lume::platform::windows::diag::Log("app","data directory: "+dataMoveError);
    lume::platform::windows::diag::Log("app",std::string("Lume ")+lume::application_settings::CurrentVersion+" started"+
        (launch.kind==lume::platform::windows::ShellLaunchKind::TrayOnly?" at sign-in (tray only)":"")+", pid "+std::to_string(GetCurrentProcessId()));
    // The environment once per run, off the startup path.
    std::thread([]{
        try {
            const auto system=lume::shell::DescribeSystem();
            lume::platform::windows::diag::Log("app","environment "+nlohmann::json{{"windows",system["windows"]},{"gpus",system["hardware"]["gpus"]},
                {"displays",system["displays"]},{"appearance",system["appearance"]},{"shell",system["shell"]}}.dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
        } catch(...) {}
    }).detach();
    options.startHidden=launch.kind==lume::platform::windows::ShellLaunchKind::TrayOnly;
    // Temporary product visibility only; saved radial and notes files remain
    // untouched so both features can be restored for the next iteration.
    options.radialVisible=false;
    options.notesVisible=false;
    // The macOS minimize animation is likewise set aside for now: no entry, not
    // started, its preferences kept.
    options.minimizeVisible=false;
    options.initialLoginCallback=launch.callback;
    options.applicationSettings.preferencesPath=lume::platform::windows::GetApplicationSettingsPath();
    // The settings page only displays these; resolved here so the session stays
    // free of platform dependencies.
    options.applicationSettings.dataDirectory=lume::platform::windows::GetUserDataRootPath();
    options.applicationSettings.pendingDataDirectory=lume::platform::windows::PendingDataDirectory();
    options.applicationSettings.dataDirectoryError=dataMoveError;
    options.applicationSettings.setDataDirectory=lume::platform::windows::SetDataDirectoryChoice;
    options.applicationSettings.wallpaperDirectory=[](const std::string& preferred){
        return lume::platform::windows::GetWallpaperRootPath(preferred);
    };
    options.diagnosticsPath=lume::platform::windows::GetDiagnosticsPath();
    if(!options.applicationSettings.preferencesPath.empty())
        options.glassSettingsPath=(std::filesystem::u8path(options.applicationSettings.preferencesPath).parent_path()/L"glass-settings.json").u8string();
    if(!options.applicationSettings.preferencesPath.empty())
        options.updateNotification.statePath=(std::filesystem::u8path(options.applicationSettings.preferencesPath).parent_path()/L"update-notification.json").u8string();
    options.accountOptions.storageDirectory=lume::platform::windows::GetAccountRootPath();
    options.clockPreferencesPath=lume::platform::windows::GetUiPreferencesPath();
    options.calendarPreferencesPath=lume::platform::windows::GetCalendarPreferencesPath();
    options.performancePreferencesPath=lume::platform::windows::GetPerformancePreferencesPath();
    options.pomodoroPreferencesPath=lume::platform::windows::GetPomodoroPreferencesPath();
    options.countdownPreferencesPath=lume::platform::windows::GetCountdownPreferencesPath();
    options.momentsPreferencesPath=lume::platform::windows::GetMomentsPreferencesPath();
    options.spectrumPreferencesPath=lume::platform::windows::GetSpectrumPreferencesPath();
    options.almanacPreferencesPath=lume::platform::windows::GetAlmanacPreferencesPath();
    options.todayTodoPreferencesPath=lume::platform::windows::GetTodayTodoPreferencesPath();
    options.weatherPreferencesPath=lume::platform::windows::GetWeatherPreferencesPath();
    options.organizerPreferencesPath=lume::platform::windows::GetOrganizerPreferencesPath();
    options.radial.preferencesPath=lume::platform::windows::GetRadialPreferencesPath();
    options.dock.preferencesPath=lume::platform::windows::GetDockPreferencesPath();
    options.dynamicIslandPreferencesPath=lume::platform::windows::GetDynamicIslandPreferencesPath();
    options.desktopIconsPreferencesPath=lume::platform::windows::GetDesktopIconsPreferencesPath();
    options.taskbarPaths.stateFile=lume::platform::windows::GetTaskbarPreferencesPath();
    if(!options.taskbarPaths.stateFile.empty())
        options.taskbarPaths.cacheRoot=std::filesystem::u8path(options.taskbarPaths.stateFile).parent_path()/L"native-taskbar-runtime";
    std::wstring executable(32768,L'\0');
    const auto executableLength=GetModuleFileNameW(nullptr,executable.data(),static_cast<DWORD>(executable.size()));
    if(executableLength&&executableLength<executable.size()) {
        executable.resize(executableLength);
        options.taskbarPaths.payloadRoot=std::filesystem::path(executable).parent_path()/L"taskbar-runtime";
        options.wallpaperOptions.executable=(std::filesystem::path(executable).parent_path()/L"wallpaper-runtime"/L"mpv.exe").wstring();
    }
    options.taskbarPaths.allowSystemEffects=true;
    options.minimizePreferencesPath=lume::platform::windows::GetMinimizePreferencesPath();
    const auto dataRoot=lume::platform::windows::GetUserDataRootPath();
    if(!dataRoot.empty()) {
        const auto directory=std::filesystem::u8path(dataRoot);
        options.musicDesktop.path=(directory/L"music-widget.json").u8string();
        options.notesPath=(directory/L"notes.json").u8string();
        options.notesWidgetPath=(directory/L"notes-widget.json").u8string();
        try {
            std::thread([directory]{lume::platform::windows::RemoveRetiredFoliaCache(directory);}).detach();
        } catch(const std::system_error&) {
            // Retry on a subsequent launch if this worker could not start.
        }
    }
    // The wallpaper folder is resolved once, before any window exists: an
    // explicit choice from Settings wins, otherwise it follows the program.
    std::string wallpaperDirectory;
    if(!options.applicationSettings.preferencesPath.empty()){
        lume::platform::windows::LocalSettingsFileStore settingsFile;
        std::string bytes;
        if(settingsFile.Read(options.applicationSettings.preferencesPath,bytes)){
            const auto decoded=lume::application_settings::DecodePreferences(bytes);
            if(decoded.error.empty())wallpaperDirectory=decoded.preferences.wallpaperDirectory;
        }
    }
    options.wallpaperOptions.root=lume::platform::windows::GetWallpaperRootPath(wallpaperDirectory);
    int result=1;
    {lume::shell::DesktopApplication app(instance,std::move(options));result=app.Run();}
    lume::platform::windows::diag::Log("app","exited, code "+std::to_string(result));
    ReleaseMutex(singleton);CloseHandle(singleton);return result;
}
