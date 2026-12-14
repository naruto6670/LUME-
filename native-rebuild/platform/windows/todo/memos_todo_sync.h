#pragma once

#include "core/todo/todo_sync_provider.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lume::shell {
class TodoSession;
}

namespace lume::platform::windows {

struct MemosSyncConfig {
    bool enabled = false;
    std::string baseUrl = "http://localhost:5230";
    std::string accessToken;
    std::vector<std::string> tags = {"DDL"};
    bool includeAllCheckboxes = false;
    bool bidirectional = true;
    bool pushNewLocalTasks = true;
    // "today": put all synced tasks on today so TodayTodo/Island show them at once.
    // "parsed": use YYYY-MM-DD / MM-DD parsed from text when present, else today.
    std::string dateMode = "today";
    bool highlightDdlUrgency = true;
    bool syncCountdownWithNextDdl = true;
    int pollIntervalSeconds = 30;
    std::string defaultVisibility = "PRIVATE";
};

// Bidirectional Memos (v26.x /api/memos REST) synchronization engine.
// Runs all network I/O on a private background worker using WinHTTP and
// marshals repository updates back onto the UI thread via DrainOnUiThread().
class MemosTodoSync final : public todo::ITodoSyncProvider {
  public:
    MemosTodoSync(std::string configPath, std::string mapPath);
    ~MemosTodoSync() override;

    MemosTodoSync(const MemosTodoSync &) = delete;
    MemosTodoSync &operator=(const MemosTodoSync &) = delete;

    std::string Name() const override { return "memos"; }
    void Start(std::function<void()> wakeUi) override;
    void Stop() override;
    void OnLocalMutation(const todo::LocalTodoMutation &mutation) override;

    // Must be called on the UI thread when wakeUi fires.
    void DrainOnUiThread(shell::TodoSession &session);

    // Ensures Data/memos-sync.json exists with a ready-to-fill template.
    void EnsureConfigTemplate() const;

    // Whether the desktop Countdown widget should auto-track the next urgent DDL.
    bool SyncCountdownEnabled() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows
