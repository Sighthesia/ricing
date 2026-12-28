#pragma once
namespace charge {
// Monday is bit zero. After midnight the previous start day owns the window.
constexpr bool contains(int days, int mondayBasedDay, int minute, int start, int end) {
    if (start < 0 || end < 0 || start == end || start >= 1440 || end >= 1440)
        return false;
    if (start > end && minute < end)
        mondayBasedDay = (mondayBasedDay + 6) % 7;
    return (days & (1 << mondayBasedDay)) &&
           (start < end ? minute >= start && minute < end : minute >= start || minute < end);
}
}
