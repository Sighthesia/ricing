#pragma once
#include "device_state.h"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Pure 1900-2100 Chinese lunar calendar, statutory/traditional holiday helper,
// ICS parser, world clock presets, and standalone persisted calendar store
// (~/.config/afloat/{calendar-events,calendar-overrides,world-clocks,ticktick}.json,
// ~/.local/share/calendars/*.ics, and async TickTick ICS fetcher).
namespace lunar {
struct LunarDate {
    int year = 0, month = 0, day = 0;
    bool isLeap = false;
    bool isLastDayOfYear = false;
    std::string monthName;
    std::string dayName;
    std::string shortLabel;
    std::string fullLabel;
};

struct Holiday {
    std::string name;
    bool statutory = false;
};

struct MonthCell {
    int year = 0, month = 0, day = 0;
    std::string dateKey;
    bool inMonth = false;
    bool isToday = false;
    bool isWeekend = false;
    std::string lunarShort;
    std::string lunarFull;
    std::string holidayName;
    bool isStatutory = false;
};

struct WorldClockPreset {
    const char *tz;
    const char *zh;
    const char *en;
};

struct WorldClockView {
    std::string tz;
    std::string city;
    std::string timeText; // "HH:mm"
    std::string metaText; // "今天 · +1h · UTC+9"
    int dayDelta = 0;
};

constexpr std::array<WorldClockPreset, 12> kWorldClockPresets = {{
    {"Asia/Tokyo", "东京", "Tokyo"},
    {"Asia/Seoul", "首尔", "Seoul"},
    {"Asia/Singapore", "新加坡", "Singapore"},
    {"Asia/Hong_Kong", "香港", "Hong Kong"},
    {"Australia/Sydney", "悉尼", "Sydney"},
    {"Asia/Dubai", "迪拜", "Dubai"},
    {"Europe/Berlin", "柏林", "Berlin"},
    {"Europe/London", "伦敦", "London"},
    {"UTC", "UTC", "UTC"},
    {"America/New_York", "纽约", "New York"},
    {"America/Chicago", "芝加哥", "Chicago"},
    {"America/Los_Angeles", "洛杉矶", "Los Angeles"},
}};

std::string dateKeyFor(int year, int month, int day);
bool solarToLunar(int year, int month, int day, LunarDate &out);
bool holidayForDate(int year, int month, int day, Holiday &out, bool isZh = true);
std::vector<MonthCell> buildMonthGrid(int year, int month, std::string_view todayKey, bool isZh = true);
std::vector<CalendarState::Event> parseIcsEvents(std::string_view icsText, std::string_view idPrefix = "ics:");
WorldClockView formatWorldClockNow(std::string_view tz, bool isZh = true);
} // namespace lunar

class CalendarStore {
  public:
    CalendarStore();
    ~CalendarStore();
    CalendarStore(const CalendarStore &) = delete;
    CalendarStore &operator=(const CalendarStore &) = delete;

    // Poll fd for POLLIN when async TickTick refresh finishes.
    int fd = -1;
    uint64_t revision = 0;

    std::vector<CalendarState::Event> allEvents;
    std::vector<std::string> worldClockZones;
    std::vector<std::string> ticktickUrls;
    bool ticktickLoading = false;
    std::string ticktickLastError;
    int64_t ticktickUpdatedAt = 0; // Unix milliseconds
    int ticktickEventCount = 0;

    void drain();
    std::vector<CalendarState::Event> eventsForDate(std::string_view dateKey) const;
    int pendingCountForDate(std::string_view dateKey) const;
    bool hasEventsOnDate(std::string_view dateKey) const;

    void addEvent(std::string_view dateKey, std::string_view title, std::string_view timeStr);
    void toggleEventDone(std::string_view eventId);
    bool setEventSchedule(std::string_view eventId, std::string_view dateKey, std::string_view timeStr, std::string_view title);
    void deleteEvent(std::string_view eventId);

    void addWorldClock(std::string_view tz);
    void removeWorldClock(std::string_view tz);

    bool addTickTickUrl(std::string_view url);
    void removeTickTickUrl(std::string_view url);
    void refreshTickTick();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
