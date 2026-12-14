#pragma once

#include "core/todo/todo_types.h"
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace lume::todo {

// Platform-independent representation of a single task managed by an external
// todo backend (e.g. Memos, Notion, CalDAV, or any future custom provider).
struct RemoteTodoItem {
    std::string remoteId;      // Stable provider-specific key (e.g. "memos/123#cb:0")
    std::string sourceMemo;    // Parent document/memo identifier (e.g. "memos/123")
    std::string title;
    std::string notes;
    bool completed = false;
    std::optional<calendar::Date> day;
    std::optional<Color> color;
    std::string remoteUpdatedAt;
};

// Emitted on the UI thread when the user mutates a task locally in Lume.
// Never emitted for changes applied by the sync engine itself.
struct LocalTodoMutation {
    CommandType type = CommandType::Update;
    std::string taskId;
    std::optional<TaskView> before;
    std::optional<TaskView> after;
};

// Extensible synchronization provider contract.
// Future backends can implement this interface and attach to TodoSession
// without touching UI widgets (TodayTodo, DynamicIsland, Calendar).
class ITodoSyncProvider {
  public:
    virtual ~ITodoSyncProvider() = default;
    virtual std::string Name() const = 0;
    virtual void Start(std::function<void()> wakeUi) = 0;
    virtual void Stop() = 0;
    virtual void OnLocalMutation(const LocalTodoMutation &mutation) = 0;
};

}  // namespace lume::todo
