#include "calendar_store.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <set>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace std;
using Json = nlohmann::json;

namespace {
constexpr array<uint32_t, 201> kLunarInfo = {
    0x04bd8, 0x04ae0, 0x0a570, 0x054d5, 0x0d260, 0x0d950, 0x16554, 0x056a0, 0x09ad0, 0x055d2,
    0x04ae0, 0x0a5b6, 0x0a4d0, 0x0d250, 0x1d255, 0x0b540, 0x0d6a0, 0x0ada2, 0x095b0, 0x14977,
    0x04970, 0x0a4b0, 0x0b4b5, 0x06a50, 0x06d40, 0x1ab54, 0x02b60, 0x09570, 0x052f2, 0x04970,
    0x06566, 0x0d4a0, 0x0ea50, 0x06e95, 0x05ad0, 0x02b60, 0x186e3, 0x092e0, 0x1c8d7, 0x0c950,
    0x0d4a0, 0x1d8a6, 0x0b550, 0x056a0, 0x1a5b4, 0x025d0, 0x092d0, 0x0d2b2, 0x0a950, 0x0b557,
    0x06ca0, 0x0b550, 0x15355, 0x04da0, 0x0a5b0, 0x14573, 0x052b0, 0x0a9a8, 0x0e950, 0x06aa0,
    0x0aea6, 0x0ab50, 0x04b60, 0x0aae4, 0x0a570, 0x05260, 0x0f263, 0x0d950, 0x05b57, 0x056a0,
    0x096d0, 0x04dd5, 0x04ad0, 0x0a4d0, 0x0d4d4, 0x0d250, 0x0d558, 0x0b540, 0x0b6a0, 0x195a6,
    0x095b0, 0x049b0, 0x0a974, 0x0a4b0, 0x0b27a, 0x06a50, 0x06d40, 0x0af46, 0x0ab60, 0x09570,
    0x04af5, 0x04970, 0x064b0, 0x074a3, 0x0ea50, 0x06b58, 0x055c0, 0x0ab60, 0x096d5, 0x092e0,
    0x0c960, 0x0d954, 0x0d4a0, 0x0da50, 0x07552, 0x056a0, 0x0abb7, 0x025d0, 0x092d0, 0x0cab5,
    0x0a950, 0x0b4a0, 0x0baa4, 0x0ad50, 0x055d9, 0x04ba0, 0x0a5b0, 0x15176, 0x052b0, 0x0a930,
    0x07954, 0x06aa0, 0x0ad50, 0x05b52, 0x04b60, 0x0a6e6, 0x0a4e0, 0x0d260, 0x0ea65, 0x0d530,
    0x05aa0, 0x076a3, 0x096d0, 0x04afb, 0x04ad0, 0x0a4d0, 0x1d0b6, 0x0d250, 0x0d520, 0x0dd45,
    0x0b5a0, 0x056d0, 0x055b2, 0x049b0, 0x0a577, 0x0a4b0, 0x0aa50, 0x1b255, 0x06d20, 0x0ada0,
    0x14b63, 0x09370, 0x049f8, 0x04970, 0x064b0, 0x168a6, 0x0ea50, 0x06b20, 0x1a6c4, 0x0aae0,
    0x0a2e0, 0x0d2e3, 0x0c960, 0x0d557, 0x0d4a0, 0x0da50, 0x05d55, 0x056a0, 0x0a6d0, 0x055d4,
    0x052d0, 0x0a9b8, 0x0a950, 0x0b4a0, 0x0b6a6, 0x0ad50, 0x055a0, 0x0aba4, 0x0a5b0, 0x052b0,
    0x0b273, 0x06930, 0x07337, 0x06aa0, 0x0ad50, 0x14b55, 0x04b60, 0x0a570, 0x054e4, 0x0d160,
    0x0e968, 0x0d520, 0x0daa0, 0x16aa6, 0x056d0, 0x04ae0, 0x0a9d4, 0x0a2d0, 0x0d150, 0x0f252,
    0x0d520,
};

constexpr const char *kLunarMonths[12] = {"正", "二", "三", "四", "五", "六", "七", "八", "九", "十", "冬", "腊"};
constexpr const char *kLunarDays[30] = {
    "初一", "初二", "初三", "初四", "初五", "初六", "初七", "初八", "初九", "初十",
    "十一", "十二", "十三", "十四", "十五", "十六", "十七", "十八", "十九", "二十",
    "廿一", "廿二", "廿三", "廿四", "廿五", "廿六", "廿七", "廿八", "廿九", "三十",
};

int leapMonth(int y) { return int(kLunarInfo[size_t(y - 1900)] & 0xfu); }
int leapDays(int y) { return leapMonth(y) ? ((kLunarInfo[size_t(y - 1900)] & 0x10000u) ? 30 : 29) : 0; }
int monthDays(int y, int m) { return (kLunarInfo[size_t(y - 1900)] & (0x10000u >> m)) ? 30 : 29; }
int lunarYearDays(int y) {
    int sum = 348;
    const uint32_t info = kLunarInfo[size_t(y - 1900)];
    for (uint32_t mask = 0x8000u; mask > 0x8u; mask >>= 1)
        sum += (info & mask) ? 1 : 0;
    return sum + leapDays(y);
}

int qingmingDay(int year) {
    if (year >= 2000 && year <= 2099) {
        int y = year % 100;
        return int(floor(y * 0.2422 + 4.81)) - int(floor(double(y - 1) / 4.0));
    }
    return 5;
}

// Civil days since 1970-01-01 (Howard Hinnant algorithm).
int64_t daysFromCivil(int y, int m, int d) {
    y -= (m <= 2) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = unsigned(y - era * 400);
    const unsigned doy = (153u * unsigned(m + (m > 2 ? -3 : 9)) + 2u) / 5u + unsigned(d) - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return int64_t(era) * 146097 + int64_t(doe) - 719468;
}

void civilFromDays(int64_t z, int &y, int &m, int &d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = unsigned(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    y = int(int64_t(yoe) + era * 400);
    const unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const unsigned mp = (5u * doy + 2u) / 153u;
    d = int(doy - (153u * mp + 2u) / 5u + 1u);
    m = int(mp + (mp < 10 ? 3u : -9u));
    y += (m <= 2) ? 1 : 0;
}

// 0=Mon..6=Sun
int isoWeekday(int y, int m, int d) {
    int64_t days = daysFromCivil(y, m, d);
    // 1970-01-01 was Thursday (3 in Mon=0..Sun=6).
    int w = int((days + 3) % 7);
    return w < 0 ? w + 7 : w;
}

string trimStr(string_view s) {
    while (!s.empty() && static_cast<unsigned char>(s.front()) <= ' ')
        s.remove_prefix(1);
    while (!s.empty() && static_cast<unsigned char>(s.back()) <= ' ')
        s.remove_suffix(1);
    return string(s);
}

string upperStr(string_view s) {
    string out(s);
    for (auto &c : out)
        if (c >= 'a' && c <= 'z')
            c = char(c - 'a' + 'A');
    return out;
}

string icsUnescape(string_view text) {
    string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            char nxt = text[++i];
            if (nxt == 'n' || nxt == 'N')
                out.push_back(' ');
            else if (nxt == ',' || nxt == ';' || nxt == '\\')
                out.push_back(nxt);
            else {
                out.push_back('\\');
                out.push_back(nxt);
            }
        } else {
            out.push_back(text[i]);
        }
    }
    return trimStr(out);
}

bool parseIcsDateTime(string_view value, string &outDate, string &outTime) {
    string s = trimStr(value);
    if (s.size() < 8)
        return false;
    auto dig = [&](size_t pos, size_t len, int &val) -> bool {
        if (pos + len > s.size())
            return false;
        int v = 0;
        for (size_t i = 0; i < len; ++i) {
            char c = s[pos + i];
            if (c < '0' || c > '9')
                return false;
            v = v * 10 + (c - '0');
        }
        val = v;
        return true;
    };
    int y = 0, mo = 0, dy = 0;
    if (!dig(0, 4, y) || !dig(4, 2, mo) || !dig(6, 2, dy))
        return false;
    bool hasTime = false;
    int h = 0, mi = 0, sec = 0;
    if (s.size() >= 13 && (s[8] == 'T' || s[8] == 't')) {
        if (dig(9, 2, h) && dig(11, 2, mi)) {
            hasTime = true;
            if (s.size() >= 15)
                dig(13, 2, sec);
        }
    }
    auto fmtTime = [](int hh, int mm, int ss) {
        char buf[48];
        if (ss > 0)
            snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hh, mm, ss);
        else
            snprintf(buf, sizeof(buf), "%02d:%02d", hh, mm);
        return string(buf);
    };
    const bool isUtc = !s.empty() && (s.back() == 'Z' || s.back() == 'z');
    if (isUtc) {
        g_autoptr(GDateTime) utc = g_date_time_new_utc(y, mo, dy, hasTime ? h : 0, hasTime ? mi : 0, hasTime ? sec : 0);
        if (utc) {
            g_autoptr(GDateTime) loc = g_date_time_to_local(utc);
            if (loc) {
                outDate = lunar::dateKeyFor(g_date_time_get_year(loc), g_date_time_get_month(loc),
                                            g_date_time_get_day_of_month(loc));
                outTime = hasTime ? fmtTime(g_date_time_get_hour(loc), g_date_time_get_minute(loc),
                                            g_date_time_get_second(loc))
                                  : "";
                return true;
            }
        }
    }
    outDate = lunar::dateKeyFor(y, mo, dy);
    outTime = hasTime ? fmtTime(h, mi, sec) : "";
    return true;
}

void writeFileAtomic(const fs::path &path, const string &data, mode_t mode = 0644) {
    error_code ec;
    fs::create_directories(path.parent_path(), ec);
    fs::path tmp = path;
    tmp += ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0)
        return;
    fchmod(fd, mode);
    size_t written = 0;
    while (written < data.size()) {
        ssize_t n = write(fd, data.data() + written, data.size() - written);
        if (n > 0)
            written += size_t(n);
        else if (n < 0 && errno == EINTR)
            continue;
        else
            break;
    }
    close(fd);
    if (written == data.size())
        fs::rename(tmp, path, ec);
    else
        fs::remove(tmp, ec);
}

string readWholeFile(const fs::path &path, size_t maxBytes = 4 * 1024 * 1024) {
    ifstream in(path, ios::binary);
    if (!in)
        return {};
    string out((istreambuf_iterator<char>(in)), istreambuf_iterator<char>());
    if (out.size() > maxBytes)
        out.resize(maxBytes);
    return out;
}

pair<int, string> fetchUrlCurl(const string &url, int timeoutSec = 15) {
    int outPipe[2] = {-1, -1};
    if (pipe2(outPipe, O_CLOEXEC) < 0)
        return {-1, "pipe failed"};
    pid_t pid = fork();
    if (pid < 0) {
        close(outPipe[0]);
        close(outPipe[1]);
        return {-1, "fork failed"};
    }
    if (pid == 0) {
        close(outPipe[0]);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2)
                close(devnull);
        }
        dup2(outPipe[1], STDOUT_FILENO);
        if (outPipe[1] > 2)
            close(outPipe[1]);
        string timeoutStr = to_string(timeoutSec);
        execlp("curl", "curl", "-fsSL", "--max-time", timeoutStr.c_str(), url.c_str(), nullptr);
        _exit(127);
    }
    close(outPipe[1]);
    string body;
    char buf[4096];
    while (true) {
        ssize_t n = read(outPipe[0], buf, sizeof(buf));
        if (n > 0) {
            if (body.size() < 4 * 1024 * 1024)
                body.append(buf, size_t(n));
        } else if (n == 0)
            break;
        else if (errno != EINTR)
            break;
    }
    close(outPipe[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return {code, std::move(body)};
}

void notifyFd(int fd) {
    while (eventfd_write(fd, 1) < 0 && errno == EINTR) {}
}
void consumeFd(int fd) {
    eventfd_t v;
    while (eventfd_read(fd, &v) < 0 && errno == EINTR) {}
}
} // namespace

namespace lunar {
string dateKeyFor(int year, int month, int day) {
    char buf[48];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d", year, month, day);
    return buf;
}

bool solarToLunar(int year, int month, int day, LunarDate &out) {
    if (year < 1900 || year > 2100)
        return false;
    static const int64_t baseDay = daysFromCivil(1900, 1, 31);
    int64_t offset = daysFromCivil(year, month, day) - baseDay;
    if (offset < 0)
        return false;

    int lunarYear = 1900;
    int temp = 0;
    for (lunarYear = 1900; lunarYear <= 2100 && offset > 0; ++lunarYear) {
        temp = lunarYearDays(lunarYear);
        if (offset < temp)
            break;
        offset -= temp;
    }
    const int leap = leapMonth(lunarYear);
    bool isLeap = false;
    int lunarMonth = 1;
    for (lunarMonth = 1; lunarMonth <= 12 && offset > 0; ++lunarMonth) {
        if (leap > 0 && lunarMonth == leap + 1 && !isLeap) {
            --lunarMonth;
            isLeap = true;
            temp = leapDays(lunarYear);
        } else {
            temp = monthDays(lunarYear, lunarMonth);
        }
        if (isLeap && lunarMonth == leap + 1)
            isLeap = false;
        if (offset < temp)
            break;
        offset -= temp;
    }
    if (offset == 0 && leap > 0 && lunarMonth == leap + 1) {
        if (isLeap)
            isLeap = false;
        else {
            isLeap = true;
            --lunarMonth;
        }
    }
    if (offset < 0) {
        offset += temp;
        --lunarMonth;
    }
    const int lunarDay = int(offset) + 1;
    const int monthLen = isLeap ? leapDays(lunarYear) : monthDays(lunarYear, lunarMonth);
    const string mName = string(isLeap ? "闰" : "") + kLunarMonths[clamp(lunarMonth - 1, 0, 11)] + "月";
    const string dName = kLunarDays[clamp(lunarDay - 1, 0, 29)];
    out.year = lunarYear;
    out.month = lunarMonth;
    out.day = lunarDay;
    out.isLeap = isLeap;
    out.isLastDayOfYear = !isLeap && lunarMonth == 12 && lunarDay == monthLen;
    out.monthName = mName;
    out.dayName = dName;
    out.shortLabel = (lunarDay == 1) ? mName : dName;
    out.fullLabel = mName + dName;
    return true;
}

bool holidayForDate(int year, int month, int day, Holiday &out, bool isZh) {
    LunarDate ld;
    if (solarToLunar(year, month, day, ld)) {
        if (ld.isLastDayOfYear) {
            out = {isZh ? "除夕" : "Lunar Eve", true};
            return true;
        }
        if (!ld.isLeap) {
            if (ld.month == 1 && ld.day == 1) {
                out = {isZh ? "春节" : "Spring Fest", true};
                return true;
            }
            if (ld.month == 1 && ld.day == 15) {
                out = {isZh ? "元宵" : "Lantern", false};
                return true;
            }
            if (ld.month == 5 && ld.day == 5) {
                out = {isZh ? "端午" : "Dragon Boat", true};
                return true;
            }
            if (ld.month == 7 && ld.day == 7) {
                out = {isZh ? "七夕" : "Qixi", false};
                return true;
            }
            if (ld.month == 8 && ld.day == 15) {
                out = {isZh ? "中秋" : "Mid-Autumn", true};
                return true;
            }
            if (ld.month == 9 && ld.day == 9) {
                out = {isZh ? "重阳" : "Double 9th", false};
                return true;
            }
            if (ld.month == 12 && ld.day == 8) {
                out = {isZh ? "腊八" : "Laba", false};
                return true;
            }
        }
    }
    if (month == 4 && day == qingmingDay(year)) {
        out = {isZh ? "清明" : "Qingming", true};
        return true;
    }
    if (month == 1 && day == 1) {
        out = {isZh ? "元旦" : "New Year", true};
        return true;
    }
    if (month == 5 && day == 1) {
        out = {isZh ? "劳动节" : "Labor Day", true};
        return true;
    }
    if (month == 10 && day == 1) {
        out = {isZh ? "国庆节" : "National Day", true};
        return true;
    }
    if (month == 2 && day == 14) {
        out = {isZh ? "情人节" : "Valentine's", false};
        return true;
    }
    if (month == 6 && day == 1) {
        out = {isZh ? "儿童节" : "Children's", false};
        return true;
    }
    if (month == 12 && day == 25) {
        out = {isZh ? "圣诞节" : "Christmas", false};
        return true;
    }
    return false;
}

vector<MonthCell> buildMonthGrid(int year, int month, string_view todayKey, bool isZh) {
    const int firstDow = isoWeekday(year, month, 1); // 0=Mon..6=Sun
    const int64_t startDay = daysFromCivil(year, month, 1) - firstDow;
    vector<MonthCell> cells;
    cells.reserve(42);
    for (int i = 0; i < 42; ++i) {
        int y = 0, m = 0, d = 0;
        civilFromDays(startDay + i, y, m, d);
        MonthCell cell;
        cell.year = y;
        cell.month = m;
        cell.day = d;
        cell.dateKey = dateKeyFor(y, m, d);
        cell.inMonth = (y == year && m == month);
        cell.isToday = cell.dateKey == todayKey;
        const int wd = isoWeekday(y, m, d);
        cell.isWeekend = (wd == 5 || wd == 6);
        LunarDate ld;
        if (solarToLunar(y, m, d, ld)) {
            cell.lunarShort = std::move(ld.shortLabel);
            cell.lunarFull = std::move(ld.fullLabel);
        }
        Holiday hol;
        if (holidayForDate(y, m, d, hol, isZh)) {
            cell.holidayName = std::move(hol.name);
            cell.isStatutory = hol.statutory;
        }
        cells.push_back(std::move(cell));
    }
    return cells;
}

vector<CalendarState::Event> parseIcsEvents(string_view icsText, string_view idPrefix) {
    // Unfold RFC5545 folded lines (\r\n[ \t] or \n[ \t]).
    string unfolded;
    unfolded.reserve(icsText.size());
    for (size_t i = 0; i < icsText.size(); ++i) {
        if (icsText[i] == '\r') {
            if (i + 1 < icsText.size() && icsText[i + 1] == '\n')
                ++i;
            if (i + 1 < icsText.size() && (icsText[i + 1] == ' ' || icsText[i + 1] == '\t')) {
                ++i;
                continue;
            }
            unfolded.push_back('\n');
        } else if (icsText[i] == '\n') {
            if (i + 1 < icsText.size() && (icsText[i + 1] == ' ' || icsText[i + 1] == '\t')) {
                ++i;
                continue;
            }
            unfolded.push_back('\n');
        } else {
            unfolded.push_back(icsText[i]);
        }
    }

    vector<CalendarState::Event> out;
    set<string> seen;
    string kind;
    string summary, dtstart, due, uid, recurrenceId, status;
    auto flush = [&] {
        if (kind.empty())
            return;
        if (status != "CANCELLED" && !summary.empty()) {
            string dateKey, timeStr;
            const string &rawDate = !dtstart.empty() ? dtstart : due;
            if (parseIcsDateTime(rawDate, dateKey, timeStr)) {
                string base = !uid.empty() ? uid : (dateKey + ":" + summary);
                string id = string(idPrefix) + base + (!recurrenceId.empty() ? ("@" + recurrenceId) : "");
                if (!seen.contains(id)) {
                    seen.insert(id);
                    CalendarState::Event ev;
                    ev.id = std::move(id);
                    ev.date = std::move(dateKey);
                    ev.time = std::move(timeStr);
                    ev.title = summary;
                    ev.done = (kind == "VTODO" && status == "COMPLETED");
                    ev.readOnly = true;
                    out.push_back(std::move(ev));
                }
            }
        }
        kind.clear();
        summary.clear();
        dtstart.clear();
        due.clear();
        uid.clear();
        recurrenceId.clear();
        status.clear();
    };

    size_t pos = 0;
    while (pos < unfolded.size()) {
        size_t end = unfolded.find('\n', pos);
        if (end == string::npos)
            end = unfolded.size();
        string line = trimStr(string_view(unfolded).substr(pos, end - pos));
        pos = end + 1;
        if (line == "BEGIN:VEVENT") {
            flush();
            kind = "VEVENT";
            continue;
        }
        if (line == "BEGIN:VTODO") {
            flush();
            kind = "VTODO";
            continue;
        }
        if (line == "END:VEVENT" || line == "END:VTODO") {
            flush();
            continue;
        }
        if (kind.empty())
            continue;
        auto colon = line.find(':');
        if (colon == string::npos || colon == 0)
            continue;
        string prop = line.substr(0, colon);
        if (auto semi = prop.find(';'); semi != string::npos)
            prop.resize(semi);
        prop = upperStr(prop);
        string val = trimStr(string_view(line).substr(colon + 1));
        if (prop == "SUMMARY")
            summary = icsUnescape(val);
        else if (prop == "DTSTART")
            dtstart = val;
        else if (prop == "DUE")
            due = val;
        else if (prop == "UID")
            uid = val;
        else if (prop == "RECURRENCE-ID")
            recurrenceId = val;
        else if (prop == "STATUS")
            status = upperStr(val);
    }
    return out;
}

WorldClockView formatWorldClockNow(string_view tz, bool isZh) {
    WorldClockView view;
    view.tz = string(tz);
    for (const auto &p : kWorldClockPresets) {
        if (tz == p.tz) {
            view.city = isZh ? p.zh : p.en;
            break;
        }
    }
    if (view.city.empty()) {
        string city(tz);
        if (auto slash = city.rfind('/'); slash != string::npos)
            city = city.substr(slash + 1);
        ranges::replace(city, '_', ' ');
        view.city = std::move(city);
    }
    view.timeText = "--:--";

    g_autoptr(GDateTime) localNow = g_date_time_new_now_local();
    GTimeZone *gtz = g_time_zone_new_identifier(view.tz.c_str());
    if (!gtz)
        gtz = g_time_zone_new_utc();
    g_autoptr(GDateTime) targetNow = g_date_time_new_now(gtz);
    g_time_zone_unref(gtz);
    if (!localNow || !targetNow)
        return view;

    g_autofree char *hm = g_date_time_format(targetNow, "%H:%M");
    if (hm)
        view.timeText = hm;

    const int64_t localOffMin = g_date_time_get_utc_offset(localNow) / (60LL * G_USEC_PER_SEC);
    const int64_t targetOffMin = g_date_time_get_utc_offset(targetNow) / (60LL * G_USEC_PER_SEC);
    const int64_t diffMin = targetOffMin - localOffMin;

    const int64_t localDay = daysFromCivil(g_date_time_get_year(localNow), g_date_time_get_month(localNow),
                                           g_date_time_get_day_of_month(localNow));
    const int64_t targetDay = daysFromCivil(g_date_time_get_year(targetNow), g_date_time_get_month(targetNow),
                                            g_date_time_get_day_of_month(targetNow));
    view.dayDelta = int(targetDay - localDay);

    const char *dayWord = view.dayDelta < 0   ? (isZh ? "昨天" : "Yesterday")
                          : view.dayDelta > 0 ? (isZh ? "明天" : "Tomorrow")
                                              : (isZh ? "今天" : "Today");

    auto fmtHours = [](int64_t mins, bool withSign) -> string {
        char buf[24];
        if (mins % 60 == 0)
            snprintf(buf, sizeof(buf), withSign ? "%+lld" : "%lld", (long long)(mins / 60));
        else
            snprintf(buf, sizeof(buf), withSign ? "%+.1f" : "%.1f", double(mins) / 60.0);
        return buf;
    };

    view.metaText = string(dayWord) + " · " + fmtHours(diffMin, true) + "h · UTC" + fmtHours(targetOffMin, true);
    return view;
}
} // namespace lunar

struct CalendarStore::Impl {
    CalendarStore &owner;
    fs::path configDir, cacheDir;
    fs::path eventsPath, overridesPath, clocksPath, ticktickPath, ticktickCachePath;

    vector<CalendarState::Event> localEvents, icsEvents, ticktickEvents;
    struct Override {
        optional<bool> done;
        optional<string> dateKey;
        optional<string> time;
    };
    map<string, Override> overrides;

    // Async TickTick worker
    int readyFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    int wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    mutex mtx;
    vector<string> pendingUrls;
    bool fetchRequested = false;
    struct FetchResult {
        vector<CalendarState::Event> events;
        string error;
        int64_t updatedAt = 0;
    };
    optional<FetchResult> fetchResult;
    jthread worker;

    explicit Impl(CalendarStore &o) : owner(o) {
        const char *home = g_get_home_dir();
        const char *cache = g_get_user_cache_dir();
        configDir = fs::path(home ? home : ".") / ".config/afloat";
        cacheDir = fs::path(cache ? cache : "/tmp") / "afloat";
        eventsPath = configDir / "calendar-events.json";
        overridesPath = configDir / "calendar-overrides.json";
        clocksPath = configDir / "world-clocks.json";
        ticktickPath = configDir / "ticktick.json";
        ticktickCachePath = cacheDir / "ticktick-cache.json";

        loadAll();
        rebuildMerged();

        if (readyFd >= 0 && wakeFd >= 0) {
            owner.fd = readyFd;
            worker = jthread([this](stop_token stop) { runWorker(stop); });
            if (!owner.ticktickUrls.empty())
                triggerFetch();
        }
    }

    ~Impl() {
        if (worker.joinable()) {
            worker.request_stop();
            notifyFd(wakeFd);
            worker.join();
        }
        if (wakeFd >= 0)
            close(wakeFd);
        if (readyFd >= 0)
            close(readyFd);
    }

    void loadAll() {
        // 1. Local events
        if (auto raw = readWholeFile(eventsPath); !raw.empty()) {
            auto j = Json::parse(raw, nullptr, false);
            if (j.is_array()) {
                for (const auto &it : j) {
                    if (!it.is_object())
                        continue;
                    CalendarState::Event e;
                    e.id = it.value("id", string{});
                    e.date = it.value("dateKey", it.value("date", string{}));
                    e.time = it.value("time", string{});
                    e.title = it.value("title", string{});
                    e.done = it.value("done", false);
                    e.readOnly = false;
                    if (!e.id.empty() && !e.date.empty() && !e.title.empty())
                        localEvents.push_back(std::move(e));
                }
            }
        }
        // 2. Overrides for read-only imported events
        if (auto raw = readWholeFile(overridesPath); !raw.empty()) {
            auto j = Json::parse(raw, nullptr, false);
            if (j.is_object()) {
                for (auto &[k, v] : j.items()) {
                    if (!v.is_object())
                        continue;
                    Override ov;
                    if (v.contains("done") && v["done"].is_boolean())
                        ov.done = v["done"].get<bool>();
                    if (v.contains("dateKey") && v["dateKey"].is_string())
                        ov.dateKey = v["dateKey"].get<string>();
                    if (v.contains("time") && v["time"].is_string())
                        ov.time = v["time"].get<string>();
                    overrides[k] = std::move(ov);
                }
            }
        }
        // 3. World clock zones
        bool loadedClocks = false;
        if (auto raw = readWholeFile(clocksPath); !raw.empty()) {
            auto j = Json::parse(raw, nullptr, false);
            if (j.is_array()) {
                loadedClocks = true;
                for (const auto &it : j)
                    if (it.is_string() && !it.get_ref<const string &>().empty())
                        owner.worldClockZones.push_back(it.get<string>());
            }
        }
        if (!loadedClocks)
            owner.worldClockZones = {"Asia/Tokyo", "Europe/London", "America/New_York"};

        // 4. Local ~/.local/share/calendars/*.ics
        error_code ec;
        fs::path calDir = fs::path(g_get_user_data_dir()) / "calendars";
        if (fs::is_directory(calDir, ec)) {
            for (fs::recursive_directory_iterator it(calDir, ec), end; !ec && it != end; it.increment(ec)) {
                if (it->is_regular_file(ec) && it->path().extension() == ".ics") {
                    auto evs = lunar::parseIcsEvents(readWholeFile(it->path()), "ics:");
                    icsEvents.insert(icsEvents.end(), make_move_iterator(evs.begin()), make_move_iterator(evs.end()));
                }
            }
        }

        // 5. TickTick subscription URLs
        if (auto raw = readWholeFile(ticktickPath); !raw.empty()) {
            auto j = Json::parse(raw, nullptr, false);
            if (j.is_array()) {
                for (const auto &it : j)
                    if (it.is_string() && !it.get_ref<const string &>().empty())
                        owner.ticktickUrls.push_back(it.get<string>());
            } else if (j.is_object() && j.contains("urls") && j["urls"].is_array()) {
                for (const auto &it : j["urls"])
                    if (it.is_string() && !it.get_ref<const string &>().empty())
                        owner.ticktickUrls.push_back(it.get<string>());
            }
        }

        // 6. TickTick cached events
        if (auto raw = readWholeFile(ticktickCachePath); !raw.empty()) {
            auto j = Json::parse(raw, nullptr, false);
            if (j.is_object()) {
                owner.ticktickUpdatedAt = j.value("updatedAt", int64_t{0});
                if (j.contains("events") && j["events"].is_array()) {
                    for (const auto &it : j["events"]) {
                        if (!it.is_object())
                            continue;
                        CalendarState::Event e;
                        e.id = it.value("id", string{});
                        e.date = it.value("dateKey", it.value("date", string{}));
                        e.time = it.value("time", string{});
                        e.title = it.value("title", string{});
                        e.done = it.value("done", false);
                        e.readOnly = true;
                        if (!e.id.empty() && !e.date.empty() && !e.title.empty())
                            ticktickEvents.push_back(std::move(e));
                    }
                }
            }
        }
    }

    void saveEvents() const {
        Json arr = Json::array();
        for (const auto &e : localEvents) {
            arr.push_back({{"id", e.id}, {"dateKey", e.date}, {"time", e.time},
                           {"title", e.title}, {"done", e.done}, {"readOnly", false}});
        }
        writeFileAtomic(eventsPath, arr.dump(2));
    }

    void saveOverrides() const {
        Json obj = Json::object();
        for (const auto &[k, v] : overrides) {
            Json entry = Json::object();
            if (v.done.has_value())
                entry["done"] = *v.done;
            if (v.dateKey.has_value())
                entry["dateKey"] = *v.dateKey;
            if (v.time.has_value())
                entry["time"] = *v.time;
            if (!entry.empty())
                obj[k] = std::move(entry);
        }
        writeFileAtomic(overridesPath, obj.dump(2));
    }

    void saveClocks() const {
        Json arr = Json::array();
        for (const auto &z : owner.worldClockZones)
            arr.push_back(z);
        writeFileAtomic(clocksPath, arr.dump(2));
    }

    void saveTickTickUrls() const {
        Json arr = Json::array();
        for (const auto &u : owner.ticktickUrls)
            arr.push_back(u);
        writeFileAtomic(ticktickPath, arr.dump(2), 0600);
    }

    void saveTickTickCache(const vector<CalendarState::Event> &evs, int64_t updatedAt) const {
        Json arr = Json::array();
        for (const auto &e : evs)
            arr.push_back({{"id", e.id}, {"dateKey", e.date}, {"time", e.time}, {"title", e.title}, {"done", e.done}});
        Json obj = {{"updatedAt", updatedAt}, {"events", std::move(arr)}};
        writeFileAtomic(ticktickCachePath, obj.dump(2), 0600);
    }

    void rebuildMerged() {
        owner.allEvents.clear();
        owner.allEvents.reserve(localEvents.size() + icsEvents.size() + ticktickEvents.size());
        for (const auto &e : localEvents)
            owner.allEvents.push_back(e);
        auto appendImported = [&](const vector<CalendarState::Event> &src) {
            for (auto e : src) {
                if (auto it = overrides.find(e.id); it != overrides.end()) {
                    if (it->second.done.has_value())
                        e.done = *it->second.done;
                    if (it->second.dateKey.has_value() && !it->second.dateKey->empty())
                        e.date = *it->second.dateKey;
                    if (it->second.time.has_value())
                        e.time = *it->second.time;
                }
                owner.allEvents.push_back(std::move(e));
            }
        };
        appendImported(icsEvents);
        appendImported(ticktickEvents);
        owner.ticktickEventCount = int(ticktickEvents.size());
        ++owner.revision;
    }

    void triggerFetch() {
        if (owner.ticktickUrls.empty()) {
            ticktickEvents.clear();
            owner.ticktickLoading = false;
            owner.ticktickLastError.clear();
            owner.ticktickUpdatedAt = 0;
            rebuildMerged();
            return;
        }
        owner.ticktickLoading = true;
        owner.ticktickLastError.clear();
        ++owner.revision;
        {
            lock_guard lock(mtx);
            pendingUrls = owner.ticktickUrls;
            fetchRequested = true;
        }
        notifyFd(wakeFd);
    }

    void runWorker(stop_token stop) {
        while (!stop.stop_requested()) {
            vector<string> urls;
            {
                lock_guard lock(mtx);
                if (fetchRequested) {
                    urls = pendingUrls;
                    fetchRequested = false;
                }
            }
            if (!urls.empty()) {
                FetchResult res;
                set<string> seen;
                int okCount = 0;
                for (const auto &u : urls) {
                    if (stop.stop_requested())
                        break;
                    auto [code, body] = fetchUrlCurl(u, 15);
                    if (code == 0 && !body.empty()) {
                        ++okCount;
                        auto parsed = lunar::parseIcsEvents(body, "ticktick:");
                        for (auto &ev : parsed) {
                            if (seen.insert(ev.id).second)
                                res.events.push_back(std::move(ev));
                        }
                    } else if (res.error.empty()) {
                        res.error = (code == 127) ? "curl 不可用" : ("拉取失败 (" + to_string(code) + ")");
                    }
                }
                if (okCount > 0) {
                    res.updatedAt = g_get_real_time() / 1000;
                    res.error.clear();
                    saveTickTickCache(res.events, res.updatedAt);
                }
                {
                    lock_guard lock(mtx);
                    fetchResult = std::move(res);
                }
                notifyFd(readyFd);
            }
            pollfd p{wakeFd, POLLIN, 0};
            if (poll(&p, 1, 5000) > 0 && (p.revents & POLLIN))
                consumeFd(wakeFd);
        }
    }
};

CalendarStore::CalendarStore() : impl(make_unique<Impl>(*this)) {}
CalendarStore::~CalendarStore() = default;

void CalendarStore::drain() {
    if (fd < 0)
        return;
    consumeFd(fd);
    optional<Impl::FetchResult> res;
    {
        lock_guard lock(impl->mtx);
        res.swap(impl->fetchResult);
    }
    if (!res)
        return;
    ticktickLoading = false;
    ticktickLastError = res->error;
    if (res->updatedAt > 0) {
        ticktickUpdatedAt = res->updatedAt;
        impl->ticktickEvents = std::move(res->events);
    }
    impl->rebuildMerged();
}

vector<CalendarState::Event> CalendarStore::eventsForDate(string_view dateKey) const {
    vector<CalendarState::Event> out;
    for (const auto &e : allEvents)
        if (e.date == dateKey)
            out.push_back(e);
    ranges::sort(out, [](const auto &a, const auto &b) {
        string_view ta = a.time.empty() ? "99:99" : string_view(a.time);
        string_view tb = b.time.empty() ? "99:99" : string_view(b.time);
        if (ta != tb)
            return ta < tb;
        return a.title < b.title;
    });
    return out;
}

int CalendarStore::pendingCountForDate(string_view dateKey) const {
    int n = 0;
    for (const auto &e : allEvents)
        if (e.date == dateKey && !e.done)
            ++n;
    return n;
}

bool CalendarStore::hasEventsOnDate(string_view dateKey) const {
    return ranges::any_of(allEvents, [&](const auto &e) { return e.date == dateKey; });
}

void CalendarStore::addEvent(string_view dateKey, string_view title, string_view timeStr) {
    string cleanTitle = trimStr(title);
    string cleanDate = trimStr(dateKey);
    if (cleanTitle.empty() || cleanDate.empty())
        return;
    CalendarState::Event ev;
    ev.id = "ev-" + to_string(g_get_real_time() / 1000) + "-" + to_string(rand() % 10000);
    ev.date = std::move(cleanDate);
    ev.time = trimStr(timeStr);
    ev.title = std::move(cleanTitle);
    ev.done = false;
    ev.readOnly = false;
    impl->localEvents.push_back(std::move(ev));
    impl->saveEvents();
    impl->rebuildMerged();
}

void CalendarStore::toggleEventDone(string_view eventId) {
    for (auto &e : impl->localEvents) {
        if (e.id == eventId) {
            e.done = !e.done;
            impl->saveEvents();
            impl->rebuildMerged();
            return;
        }
    }
    // Imported read-only event: persist override.
    for (const auto &e : allEvents) {
        if (e.id == eventId) {
            impl->overrides[e.id].done = !e.done;
            impl->saveOverrides();
            impl->rebuildMerged();
            return;
        }
    }
}

bool CalendarStore::setEventSchedule(string_view eventId, string_view dateKey, string_view timeStr, std::string_view title) {
    string cleanDate = trimStr(dateKey);
    string cleanTime = trimStr(timeStr);
    if (cleanDate.size() != 10)
        return false;
    for (auto &e : impl->localEvents) {
        if (e.id == eventId) {
            e.date = cleanDate;
            e.time = cleanTime;
            e.title = trimStr(title);
            impl->saveEvents();
            impl->rebuildMerged();
            return true;
        }
    }
    for (const auto &e : allEvents) {
        if (e.id == eventId) {
            auto &ov = impl->overrides[e.id];
            ov.dateKey = cleanDate;
            ov.time = cleanTime;
            impl->saveOverrides();
            impl->rebuildMerged();
            return true;
        }
    }
    return false;
}

void CalendarStore::deleteEvent(string_view eventId) {
    auto n = erase_if(impl->localEvents, [&](const auto &e) { return e.id == eventId; });
    if (n > 0) {
        impl->saveEvents();
        impl->rebuildMerged();
    }
}

void CalendarStore::addWorldClock(string_view tz) {
    string clean = trimStr(tz);
    if (clean.empty() || ranges::find(worldClockZones, clean) != worldClockZones.end())
        return;
    worldClockZones.push_back(std::move(clean));
    impl->saveClocks();
    ++revision;
}

void CalendarStore::removeWorldClock(string_view tz) {
    if (erase(worldClockZones, string(tz)) > 0) {
        impl->saveClocks();
        ++revision;
    }
}

bool CalendarStore::addTickTickUrl(string_view url) {
    string clean = trimStr(url);
    if (!clean.starts_with("http://") && !clean.starts_with("https://"))
        return false;
    if (ranges::find(ticktickUrls, clean) != ticktickUrls.end())
        return false;
    ticktickUrls.push_back(std::move(clean));
    impl->saveTickTickUrls();
    impl->triggerFetch();
    return true;
}

void CalendarStore::removeTickTickUrl(string_view url) {
    if (erase(ticktickUrls, string(url)) > 0) {
        impl->saveTickTickUrls();
        impl->triggerFetch();
    }
}

void CalendarStore::refreshTickTick() { impl->triggerFetch(); }
