#pragma once

#include "core/calendar/calendar_date.h"
#include "core/todo/todo_types.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::todo {

struct DdlInfo {
    calendar::Date date{};
    std::optional<int> hour;
    std::optional<int> minute;

    int DaysLeft(calendar::Date today) const noexcept {
        if (!calendar::IsValidDate(date) || !calendar::IsValidDate(today)) return 0;
        return calendar::DaysSinceUnixEpoch(date) - calendar::DaysSinceUnixEpoch(today);
    }

    int SortMinutes() const noexcept {
        if (hour && minute) return *hour * 60 + *minute;
        return 24 * 60;
    }

    bool HasExplicitTime() const noexcept { return hour.has_value() && minute.has_value(); }

    std::string FormatIso() const {
        char buf[32]{};
        if (hour && minute) {
            std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d", date.year, date.month, date.day, *hour, *minute);
        } else {
            std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", date.year, date.month, date.day);
        }
        return std::string(buf);
    }
};

struct DdlBadge {
    std::wstring text;
    std::uint32_t fg = 0xffffff;
    std::uint32_t bg = 0xffffff;
    float bgAlpha = 0.16f;
    bool urgent = false;
};

struct NextDdlTarget {
    std::string title;
    DdlInfo ddl;
    int daysLeft = 0;
};

namespace ddl_detail {

inline bool IsAsciiDigit(char ch) noexcept { return ch >= '0' && ch <= '9'; }

inline std::string AsciiLower(std::string_view input) {
    std::string out(input.size(), '\0');
    for (std::size_t i = 0; i < input.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(input[i])));
    }
    return out;
}

inline std::optional<std::pair<int, int>> ParseTimeInLine(std::string_view line, std::size_t startPos = 0) {
    for (std::size_t i = startPos; i + 4 <= line.size(); ++i) {
        if (!IsAsciiDigit(line[i])) continue;
        if (i > 0 && (IsAsciiDigit(line[i - 1]) || line[i - 1] == ':')) continue;
        std::size_t p = i;
        int h = 0;
        int hDigits = 0;
        while (p < line.size() && IsAsciiDigit(line[p]) && hDigits < 2) {
            h = h * 10 + (line[p] - '0');
            ++p;
            ++hDigits;
        }
        if (hDigits == 0 || p >= line.size() || line[p] != ':') continue;
        ++p;
        if (p + 2 > line.size() || !IsAsciiDigit(line[p]) || !IsAsciiDigit(line[p + 1])) continue;
        const int m = (line[p] - '0') * 10 + (line[p + 1] - '0');
        if (p + 2 < line.size() && IsAsciiDigit(line[p + 2])) continue;
        if (h >= 0 && h <= 23 && m >= 0 && m <= 59) return std::make_pair(h, m);
    }
    return std::nullopt;
}

inline calendar::Date ResolveMonthDayYear(int month, int day, calendar::Date today) {
    calendar::Date candidate{today.year, month, day};
    if (!calendar::IsValidDate(candidate)) return {};
    const int delta = calendar::DaysSinceUnixEpoch(candidate) - calendar::DaysSinceUnixEpoch(today);
    if (delta < -180) {
        calendar::Date nextYear{today.year + 1, month, day};
        if (calendar::IsValidDate(nextYear)) return nextYear;
    }
    return candidate;
}

inline std::optional<DdlInfo> ParseIsoDateAndTime(std::string_view text) {
    for (std::size_t i = 0; i + 8 <= text.size(); ++i) {
        if (i > 0 && IsAsciiDigit(text[i - 1])) continue;
        if (!IsAsciiDigit(text[i])) continue;
        if (i + 4 >= text.size()) break;
        if (!IsAsciiDigit(text[i + 1]) || !IsAsciiDigit(text[i + 2]) || !IsAsciiDigit(text[i + 3])) continue;
        const char sep1 = text[i + 4];
        if (sep1 != '-' && sep1 != '/' && sep1 != '.') continue;
        const int y = (text[i] - '0') * 1000 + (text[i + 1] - '0') * 100 + (text[i + 2] - '0') * 10 + (text[i + 3] - '0');
        if (y < 2020 || y > 2100) continue;

        std::size_t p = i + 5;
        int m = 0, mDigits = 0;
        while (p < text.size() && IsAsciiDigit(text[p]) && mDigits < 2) {
            m = m * 10 + (text[p] - '0');
            ++p;
            ++mDigits;
        }
        if (mDigits == 0 || p >= text.size() || text[p] != sep1) continue;
        ++p;
        int d = 0, dDigits = 0;
        while (p < text.size() && IsAsciiDigit(text[p]) && dDigits < 2) {
            d = d * 10 + (text[p] - '0');
            ++p;
            ++dDigits;
        }
        if (dDigits == 0) continue;
        if (p < text.size() && IsAsciiDigit(text[p])) continue;
        const calendar::Date candidate{y, m, d};
        if (!calendar::IsValidDate(candidate)) continue;

        DdlInfo info;
        info.date = candidate;
        // Look for HH:MM on the same line after the date.
        const auto lineEnd = text.find('\n', p);
        const auto tail = lineEnd == std::string_view::npos ? text.substr(p) : text.substr(p, lineEnd - p);
        if (const auto hm = ParseTimeInLine(tail)) {
            info.hour = hm->first;
            info.minute = hm->second;
        }
        return info;
    }
    return std::nullopt;
}

inline std::optional<DdlInfo> ParseChineseDateAndTime(std::string_view text, calendar::Date today) {
    // UTF-8 bytes for 年, 月, 日
    static constexpr std::string_view kYear = "\xE5\xB9\xB4";
    static constexpr std::string_view kMonth = "\xE6\x9C\x88";
    static constexpr std::string_view kDay = "\xE6\x97\xA5";
    static constexpr std::string_view kHao = "\xE5\x8F\xB7";

    std::size_t pos = 0;
    while ((pos = text.find(kMonth, pos)) != std::string_view::npos) {
        // Parse month digits immediately before "月"
        std::size_t mEnd = pos;
        std::size_t mStart = mEnd;
        while (mStart > 0 && IsAsciiDigit(text[mStart - 1]) && mEnd - mStart < 2) --mStart;
        if (mStart == mEnd) {
            pos += kMonth.size();
            continue;
        }
        int month = 0;
        for (std::size_t k = mStart; k < mEnd; ++k) month = month * 10 + (text[k] - '0');

        // Optional YYYY年 right before month
        std::optional<int> explicitYear;
        if (mStart >= kYear.size() && text.substr(mStart - kYear.size(), kYear.size()) == kYear) {
            const std::size_t yEnd = mStart - kYear.size();
            if (yEnd >= 4 && IsAsciiDigit(text[yEnd - 4]) && IsAsciiDigit(text[yEnd - 3]) &&
                IsAsciiDigit(text[yEnd - 2]) && IsAsciiDigit(text[yEnd - 1])) {
                const int y = (text[yEnd - 4] - '0') * 1000 + (text[yEnd - 3] - '0') * 100 +
                              (text[yEnd - 2] - '0') * 10 + (text[yEnd - 1] - '0');
                if (y >= 2020 && y <= 2100) explicitYear = y;
            }
        }

        // Parse day digits right after "月"
        std::size_t p = pos + kMonth.size();
        int day = 0, dDigits = 0;
        while (p < text.size() && IsAsciiDigit(text[p]) && dDigits < 2) {
            day = day * 10 + (text[p] - '0');
            ++p;
            ++dDigits;
        }
        if (dDigits > 0) {
            if (p + kDay.size() <= text.size() && text.substr(p, kDay.size()) == kDay) {
                p += kDay.size();
            } else if (p + kHao.size() <= text.size() && text.substr(p, kHao.size()) == kHao) {
                p += kHao.size();
            }
            const calendar::Date candidate =
                explicitYear ? calendar::Date{*explicitYear, month, day} : ResolveMonthDayYear(month, day, today);
            if (calendar::IsValidDate(candidate)) {
                DdlInfo info;
                info.date = candidate;
                const auto lineEnd = text.find('\n', p);
                const auto tail = lineEnd == std::string_view::npos ? text.substr(p) : text.substr(p, lineEnd - p);
                if (const auto hm = ParseTimeInLine(tail)) {
                    info.hour = hm->first;
                    info.minute = hm->second;
                }
                return info;
            }
        }
        pos += kMonth.size();
    }
    return std::nullopt;
}

inline std::optional<DdlInfo> ParseShortMonthDayAndTime(std::string_view text, calendar::Date today) {
    for (std::size_t i = 0; i + 3 <= text.size(); ++i) {
        if (!IsAsciiDigit(text[i])) continue;
        if (i > 0 && (IsAsciiDigit(text[i - 1]) || text[i - 1] == '-' || text[i - 1] == '/' || text[i - 1] == '.'))
            continue;
        std::size_t p = i;
        int m = 0, mDigits = 0;
        while (p < text.size() && IsAsciiDigit(text[p]) && mDigits < 2) {
            m = m * 10 + (text[p] - '0');
            ++p;
            ++mDigits;
        }
        if (mDigits == 0 || p >= text.size() || (text[p] != '-' && text[p] != '/')) continue;
        const char sep = text[p++];
        int d = 0, dDigits = 0;
        while (p < text.size() && IsAsciiDigit(text[p]) && dDigits < 2) {
            d = d * 10 + (text[p] - '0');
            ++p;
            ++dDigits;
        }
        if (dDigits == 0) continue;
        if (p < text.size() && (IsAsciiDigit(text[p]) || text[p] == sep)) continue;
        if (m < 1 || m > 12 || d < 1 || d > 31) continue;
        const calendar::Date candidate = ResolveMonthDayYear(m, d, today);
        if (!calendar::IsValidDate(candidate)) continue;
        DdlInfo info;
        info.date = candidate;
        const auto lineEnd = text.find('\n', p);
        const auto tail = lineEnd == std::string_view::npos ? text.substr(p) : text.substr(p, lineEnd - p);
        if (const auto hm = ParseTimeInLine(tail)) {
            info.hour = hm->first;
            info.minute = hm->second;
        }
        return info;
    }
    return std::nullopt;
}

inline bool LineLooksLikeDeadline(std::string_view line) {
    // 截止 / ⏰ / 时间 / ddl / due
    if (line.find("\xE6\x88\xAA\xE6\xAD\xA2") != std::string_view::npos) return true;  // 截止
    if (line.find("\xE2\x8F\xB0") != std::string_view::npos) return true;              // ⏰
    if (line.find("\xE6\x97\xB6\xE9\x97\xB4") != std::string_view::npos) return true;  // 时间
    const auto lower = AsciiLower(line);
    if (lower.find("ddl") != std::string::npos && lower.find("#ddl") == std::string::npos) return true;
    if (lower.find("due:") != std::string::npos || lower.find("due ") != std::string::npos) return true;
    return false;
}

inline std::optional<DdlInfo> ParseAnyDateInText(std::string_view text, calendar::Date today) {
    if (auto iso = ParseIsoDateAndTime(text)) return iso;
    if (auto cn = ParseChineseDateAndTime(text, today)) return cn;
    if (auto md = ParseShortMonthDayAndTime(text, today)) return md;
    return std::nullopt;
}

inline std::optional<calendar::Date> ParseDueTagDate(std::string_view content) {
    const auto lower = AsciiLower(content);
    std::size_t pos = 0;
    while ((pos = lower.find("#due/", pos)) != std::string::npos) {
        if (pos > 0 && static_cast<unsigned char>(lower[pos - 1]) > 0x20) {
            pos += 5;
            continue;
        }
        if (const auto iso = ParseIsoDateAndTime(content.substr(pos + 5, std::min<std::size_t>(16, content.size() - pos - 5)))) {
            return iso->date;
        }
        pos += 5;
    }
    return std::nullopt;
}

}  // namespace ddl_detail

// Parses a DDL date (and optional HH:MM) from raw Memos content.
// Priority:
//   1. #due/YYYY-MM-DD tag (augmented with HH:MM from deadline line if present)
//   2. Explicit deadline line (containing 截止 / ⏰ / 时间 / DDL: / due:)
//   3. General date anywhere in the content (YYYY-MM-DD, YYYY年M月D日, M月D日, MM-DD)
inline std::optional<DdlInfo> ParseDdlFromMemo(std::string_view content, calendar::Date today) {
    // Extract line-by-line hints from explicit deadline lines first.
    std::optional<DdlInfo> deadlineLineInfo;
    std::optional<std::pair<int, int>> deadlineLineTime;
    {
        std::size_t pos = 0;
        while (pos <= content.size()) {
            const auto nl = content.find('\n', pos);
            const auto line = nl == std::string_view::npos ? content.substr(pos) : content.substr(pos, nl - pos);
            if (ddl_detail::LineLooksLikeDeadline(line)) {
                if (!deadlineLineInfo) deadlineLineInfo = ddl_detail::ParseAnyDateInText(line, today);
                if (!deadlineLineTime) deadlineLineTime = ddl_detail::ParseTimeInLine(line);
            }
            if (nl == std::string_view::npos) break;
            pos = nl + 1;
        }
    }

    if (const auto tagDate = ddl_detail::ParseDueTagDate(content)) {
        DdlInfo info;
        info.date = *tagDate;
        if (deadlineLineInfo && deadlineLineInfo->HasExplicitTime()) {
            info.hour = deadlineLineInfo->hour;
            info.minute = deadlineLineInfo->minute;
        } else if (deadlineLineTime) {
            info.hour = deadlineLineTime->first;
            info.minute = deadlineLineTime->second;
        }
        return info;
    }

    if (deadlineLineInfo) return deadlineLineInfo;
    return ddl_detail::ParseAnyDateInText(content, today);
}

// Parses DDL metadata stored in TaskView::notes (e.g. "DDL: 2026-12-14 08:30" or
// "⏰ 时间/截止：2026-12-14 08:30").
inline std::optional<DdlInfo> ParseDdlFromNotes(std::string_view notes, calendar::Date today) {
    if (notes.empty()) return std::nullopt;
    std::size_t pos = 0;
    while (pos <= notes.size()) {
        const auto nl = notes.find('\n', pos);
        const auto line = nl == std::string_view::npos ? notes.substr(pos) : notes.substr(pos, nl - pos);
        if (ddl_detail::LineLooksLikeDeadline(line)) {
            if (const auto parsed = ddl_detail::ParseAnyDateInText(line, today)) return parsed;
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    return std::nullopt;
}

inline Color UrgencyColor(const DdlInfo &ddl, calendar::Date today, bool completed) noexcept {
    if (completed) return Color::None;
    const int days = ddl.DaysLeft(today);
    if (days <= 0) return Color::Red;
    if (days <= 2) return Color::Orange;
    if (days <= 5) return Color::Yellow;
    return Color::Blue;
}

inline std::wstring FormatTimeShort(int hour, int minute) {
    wchar_t buf[16]{};
    std::swprintf(buf, 16, L"%02d:%02d", hour, minute);
    return buf;
}

inline std::optional<DdlBadge> BuildDdlBadge(const DdlInfo &ddl, calendar::Date today, bool completed) {
    if (completed) return std::nullopt;
    const int days = ddl.DaysLeft(today);
    DdlBadge badge;
    if (days < 0) {
        badge.text = L"逾期" + std::to_wstring(-days) + L"天";
        badge.fg = 0xff938a;
        badge.bg = 0xff453a;
        badge.bgAlpha = 0.28f;
        badge.urgent = true;
    } else if (days == 0) {
        badge.text = ddl.HasExplicitTime() ? (L"今天 " + FormatTimeShort(*ddl.hour, *ddl.minute)) : L"今天";
        badge.fg = 0xff938a;
        badge.bg = 0xff453a;
        badge.bgAlpha = 0.28f;
        badge.urgent = true;
    } else if (days == 1) {
        const bool showTime = ddl.HasExplicitTime() && !(*ddl.hour == 23 && *ddl.minute == 59);
        badge.text = showTime ? (L"明天 " + FormatTimeShort(*ddl.hour, *ddl.minute)) : L"明天";
        badge.fg = 0xffbf73;
        badge.bg = 0xff9f0a;
        badge.bgAlpha = 0.24f;
        badge.urgent = true;
    } else if (days == 2) {
        badge.text = L"后天";
        badge.fg = 0xffbf73;
        badge.bg = 0xff9f0a;
        badge.bgAlpha = 0.22f;
        badge.urgent = true;
    } else if (days <= 5) {
        badge.text = L"剩" + std::to_wstring(days) + L"天";
        badge.fg = 0xffe280;
        badge.bg = 0xffd60a;
        badge.bgAlpha = 0.18f;
    } else {
        badge.text = L"剩" + std::to_wstring(days) + L"天";
        badge.fg = 0x99d0ff;
        badge.bg = 0x65b4ff;
        badge.bgAlpha = 0.16f;
    }
    return badge;
}

inline bool CompareTasksByDdlUrgency(const TaskView &a, const TaskView &b, calendar::Date today) {
    if (a.completed != b.completed) return !a.completed;
    if (a.completed) return false;
    const auto da = ParseDdlFromNotes(a.notes, today);
    const auto db = ParseDdlFromNotes(b.notes, today);
    if (da.has_value() != db.has_value()) return da.has_value();
    if (!da) return false;
    if (da->date != db->date) return da->date < db->date;
    return da->SortMinutes() < db->SortMinutes();
}

// Selects the single most urgent incomplete DDL for driving the Countdown widget.
// Prefers the earliest upcoming/today DDL (daysLeft >= 0); if every incomplete DDL
// is already overdue, selects the most recently overdue one.
inline std::optional<NextDdlTarget> PickNextUrgentDdl(const std::vector<TaskView> &tasks, calendar::Date today) {
    std::optional<NextDdlTarget> bestUpcoming;
    std::optional<NextDdlTarget> bestOverdue;
    for (const auto &task : tasks) {
        if (task.deletedAt || task.projected || task.completed || task.title.empty()) continue;
        const auto ddl = ParseDdlFromNotes(task.notes, today);
        if (!ddl) continue;
        const int daysLeft = ddl->DaysLeft(today);
        if (daysLeft >= 0) {
            if (!bestUpcoming || ddl->date < bestUpcoming->ddl.date ||
                (ddl->date == bestUpcoming->ddl.date && ddl->SortMinutes() < bestUpcoming->ddl.SortMinutes())) {
                bestUpcoming = NextDdlTarget{task.title, *ddl, daysLeft};
            }
        } else {
            if (!bestOverdue || ddl->date > bestOverdue->ddl.date ||
                (ddl->date == bestOverdue->ddl.date && ddl->SortMinutes() > bestOverdue->ddl.SortMinutes())) {
                bestOverdue = NextDdlTarget{task.title, *ddl, daysLeft};
            }
        }
    }
    return bestUpcoming ? bestUpcoming : bestOverdue;
}

}  // namespace lume::todo
