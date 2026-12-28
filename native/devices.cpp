#include "charge_week.h"
#include "devices.h"
#include "config_snapshot.h"
#include "config_store.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <filesystem>
#include <glib.h>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <string>
#include <string_view>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace std;

namespace {
long long nowMs() {
    return chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now().time_since_epoch()).count();
}

void notifyFd(int fd) {
    while (eventfd_write(fd, 1) < 0 && errno == EINTR) {}
}

void consumeFd(int fd) {
    eventfd_t value;
    while (eventfd_read(fd, &value) < 0 && errno == EINTR) {}
}

string trim(string_view text) {
    while (!text.empty() && static_cast<unsigned char>(text.front()) <= ' ')
        text.remove_prefix(1);
    while (!text.empty() && static_cast<unsigned char>(text.back()) <= ' ')
        text.remove_suffix(1);
    return string(text);
}

string lower(string text) {
    for (auto &c : text)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return text;
}

bool containsI(string_view text, string_view needle) {
    return lower(string(text)).find(lower(string(needle))) != string::npos;
}

vector<string> lines(const string &text) {
    vector<string> out;
    size_t start = 0;
    while (true) {
        size_t end = text.find('\n', start);
        if (end == string::npos)
            end = text.size();
        string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        out.push_back(std::move(line));
        if (end == text.size())
            break;
        start = end + 1;
    }
    return out;
}

// Terse-field split with backslash unescaping, capped at maxFields like
// NetworkLogic.splitTerse so an SSID containing ':' stays intact.
vector<string> splitFields(string_view line, char delim, size_t maxFields = 64) {
    vector<string> fields;
    string current;
    for (size_t i = 0; i < line.size(); ++i) {
        char ch = line[i];
        if (ch == '\\' && i + 1 < line.size()) {
            current.push_back(line[++i]);
            continue;
        }
        if (ch == delim && fields.size() + 1 < maxFields) {
            fields.push_back(current);
            current.clear();
            continue;
        }
        current.push_back(ch);
    }
    fields.push_back(std::move(current));
    return fields;
}

double leadingDouble(string_view text) {
    string s = trim(text);
    char *end = nullptr;
    double value = strtod(s.c_str(), &end);
    return end == s.c_str() ? 0.0 : value;
}

long long leadingInt(string_view text) {
    string s = trim(text);
    char *end = nullptr;
    long long value = strtoll(s.c_str(), &end, 10);
    return end == s.c_str() ? -1 : value;
}

string cleanDetail(const string &raw, size_t limit = 64) {
    string out;
    for (const auto &line : lines(raw)) {
        auto text = trim(line);
        if (!text.empty()) {
            out = std::move(text);
            break;
        }
    }
    if (out.starts_with("Error: "))
        out.erase(0, 7);
    if (out.size() > limit) {
        size_t cut = limit;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xc0) == 0x80)
            --cut;
        out.resize(cut);
    }
    return out;
}

string readText(const fs::path &path) {
    ifstream stream(path, ios::binary);
    if (!stream)
        return {};
    string text((istreambuf_iterator<char>(stream)), istreambuf_iterator<char>());
    if (text.size() > 8192)
        text.resize(8192);
    return text;
}

long long readIntFile(const fs::path &path, long long fallback = -1) {
    string text = trim(readText(path));
    if (text.empty())
        return fallback;
    char *end = nullptr;
    long long value = strtoll(text.c_str(), &end, 10);
    return end == text.c_str() ? fallback : value;
}

int parseRssiValue(const string &value) {
    auto open = value.find('(');
    if (open != string::npos) {
        auto close = value.find(')', open);
        if (close != string::npos) {
            string inside = trim(value.substr(open + 1, close - open - 1));
            char *end = nullptr;
            long long v = strtoll(inside.c_str(), &end, 10);
            if (end != inside.c_str())
                return int(clamp<long long>(v, -120, 0));
        }
    }
    string text = trim(value);
    if (!text.empty() && (text[0] == '-' || isdigit(static_cast<unsigned char>(text[0])))) {
        char *end = nullptr;
        long long v = strtoll(text.c_str(), &end, 10);
        if (end != text.c_str() && v <= 0 && v >= -120)
            return int(v);
    }
    return -1000;
}

int clampChargeLimit(int value) {
    if (value <= 0)
        return 0;
    return clamp(value, 60, 100);
}

int parseHHMMMinutes(string_view raw) {
    string s = trim(raw);
    auto colon = s.find(':');
    if (colon == string::npos || colon == 0 || colon + 1 >= s.size())
        return -1;
    string hs = s.substr(0, colon);
    string ms = s.substr(colon + 1);
    if (hs.size() > 2 || ms.size() != 2)
        return -1;
    for (char c : hs)
        if (!isdigit(static_cast<unsigned char>(c)))
            return -1;
    for (char c : ms)
        if (!isdigit(static_cast<unsigned char>(c)))
            return -1;
    int h = stoi(hs);
    int m = stoi(ms);
    if (h < 0 || h >= 24 || m < 0 || m >= 60)
        return -1;
    return h * 60 + m;
}

string normalizeHHMM(string_view raw, string_view fallback) {
    int mins = parseHHMMMinutes(raw);
    if (mins < 0)
        mins = parseHHMMMinutes(fallback);
    if (mins < 0)
        return "22:00";
    char buf[8];
    snprintf(buf, sizeof(buf), "%02d:%02d", mins / 60, mins % 60);
    return buf;
}

void parseUpowerInfoFields(const string &out, DeviceState::Battery &b) {
    for (const auto &raw : lines(out)) {
        auto pos = raw.find(':');
        if (pos == string::npos || pos == 0)
            continue;
        string key = lower(trim(raw.substr(0, pos)));
        string val = trim(raw.substr(pos + 1));
        if (key == "vendor")
            b.vendor = val;
        else if (key == "model")
            b.model = val;
        else if (key == "technology")
            b.technology = val;
        else if (key == "energy")
            b.energy = leadingDouble(val);
        else if (key == "energy-full")
            b.energyFull = leadingDouble(val);
        else if (key == "energy-full-design")
            b.energyFullDesign = leadingDouble(val);
        else if (key == "capacity")
            b.healthPct = clamp(leadingDouble(val), 0.0, 100.0);
        else if (key == "voltage")
            b.voltage = leadingDouble(val);
        else if (key == "voltage-min-design")
            b.voltageMinDesign = leadingDouble(val);
        else if (key == "charge-cycles") {
            long long cyc = leadingInt(val);
            if (cyc >= 0)
                b.cycles = int(cyc);
        } else if (key == "charge-threshold-supported") {
            if (lower(val) == "yes")
                b.chargeThresholdSupported = true;
        }
    }
    if (b.healthPct <= 0.0 && b.energyFull > 0.0 && b.energyFullDesign > 0.0)
        b.healthPct = min(100.0, (b.energyFull / b.energyFullDesign) * 100.0);
}

vector<DeviceState::BatteryHistoryPoint> parseUpowerHistory(const string &out) {
    vector<string> tokens;
    string cur;
    for (char c : out) {
        if (static_cast<unsigned char>(c) <= ' ') {
            if (!cur.empty()) {
                tokens.push_back(std::move(cur));
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty())
        tokens.push_back(std::move(cur));
    if (tokens.size() < 2)
        return {};
    size_t idx = tokens[0].starts_with("a(") ? 2 : 0;
    vector<DeviceState::BatteryHistoryPoint> pts;
    for (size_t i = idx; i + 2 < tokens.size(); i += 3) {
        char *e1 = nullptr, *e2 = nullptr, *e3 = nullptr;
        long long ts = strtoll(tokens[i].c_str(), &e1, 10);
        double val = strtod(tokens[i + 1].c_str(), &e2);
        long long st = strtoll(tokens[i + 2].c_str(), &e3, 10);
        if (e1 == tokens[i].c_str() || e2 == tokens[i + 1].c_str() || e3 == tokens[i + 2].c_str())
            continue;
        if (st == 0 || (val <= 0.0 && st != 2))
            continue;
        pts.push_back({int64_t(ts), clamp(val, 0.0, 100.0), int(st)});
    }
    ranges::sort(pts, {}, &DeviceState::BatteryHistoryPoint::ts);
    return pts;
}

void parseChargeThresholdProps(const string &out, DeviceState::Battery &b) {
    auto ls = lines(out);
    if (ls.size() < 5)
        return;
    auto boolAt = [&](size_t i) { return lower(trim(ls[i])).ends_with("true"); };
    auto uintAt = [&](size_t i) -> int {
        string s = trim(ls[i]);
        auto sp = s.find(' ');
        if (sp == string::npos)
            return 0;
        long long v = leadingInt(s.substr(sp + 1));
        return v > 0 ? int(v) : 0;
    };
    b.chargeThresholdSupported = boolAt(0);
    b.chargeThresholdSettingsSupported = uintAt(1);
    b.chargeThresholdEnabled = boolAt(2);
    b.chargeEndThreshold = uintAt(3);
    b.chargeStartThreshold = uintAt(4);
}

struct SavedPowerSettings {
    bool lidScreenOff = true;
    int chargeLimitPercent = 0;
    int chargeDays = 79;
    bool chargeScheduleEnabled = false;
    string chargeScheduleStart = "22:00";
    string chargeScheduleEnd = "05:30";
};

SavedPowerSettings readSavedPowerSettings() {
    SavedPowerSettings out;
    auto snap = ConfigSnapshot::read();
    if (snap.settings.data.contains("power") && snap.settings.data["power"].is_object()) {
        const auto &pw = snap.settings.data["power"];
        if (pw.contains("lidScreenOff") && pw["lidScreenOff"].is_boolean())
            out.lidScreenOff = pw["lidScreenOff"].get<bool>();
        if (pw.contains("chargeLimitPercent") && pw["chargeLimitPercent"].is_number())
            out.chargeLimitPercent = clampChargeLimit(int(llround(pw["chargeLimitPercent"].get<double>())));
        if (pw.contains("chargeScheduleEnabled") && pw["chargeScheduleEnabled"].is_boolean())
            out.chargeScheduleEnabled = pw["chargeScheduleEnabled"].get<bool>();
        if (pw.contains("chargeAllowDays") && pw["chargeAllowDays"].is_number_integer())
            out.chargeDays = clamp(pw["chargeAllowDays"].get<int>(), 1, 127);
        else if (out.chargeScheduleEnabled || pw.contains("chargeScheduleStart") || pw.contains("chargeScheduleEnd")) {
            out.chargeDays = -1;
            out.chargeScheduleEnd = "07:00";
        }
        if (pw.contains("chargeScheduleStart") && pw["chargeScheduleStart"].is_string())
            out.chargeScheduleStart = normalizeHHMM(pw["chargeScheduleStart"].get<string>(), "22:00");
        if (pw.contains("chargeScheduleEnd") && pw["chargeScheduleEnd"].is_string())
            out.chargeScheduleEnd = normalizeHHMM(pw["chargeScheduleEnd"].get<string>(), "07:00");
    }
    return out;
}

bool readAcpiLidClosed(bool &outAvailable, bool &outClosed) {
    error_code ec;
    for (fs::directory_iterator it("/proc/acpi/button/lid", ec), end; !ec && it != end; it.increment(ec)) {
        const auto stateFile = it->path() / "state";
        if (!fs::exists(stateFile, ec))
            continue;
        outAvailable = true;
        const string low = lower(readText(stateFile));
        if (low.find("closed") != string::npos) {
            outClosed = true;
            return true;
        }
        if (low.find("open") != string::npos) {
            outClosed = false;
            return true;
        }
        return false;
    }
    outAvailable = false;
    outClosed = false;
    return false;
}

bool isInternalConnector(string_view name) {
    string low = lower(string(name));
    return low.starts_with("edp") || low.starts_with("lvds") || low.starts_with("dsi");
}

string btDevicePath(const string &adapterPath, const string &mac) {
    string base = adapterPath.empty() ? "/org/bluez/hci0" : adapterPath;
    string suffix = "/dev_";
    for (char c : mac)
        suffix.push_back(c == ':' ? '_' : char(toupper(static_cast<unsigned char>(c))));
    return base + suffix;
}

int parseBatteryValue(const string &value) {
    auto open = value.find('(');
    if (open != string::npos) {
        auto close = value.find(')', open);
        if (close != string::npos) {
            long long v = leadingInt(value.substr(open + 1, close - open - 1));
            if (v >= 0)
                return clamp(int(v), 0, 100);
        }
    }
    string text = trim(value);
    if (text.starts_with("0x") || text.starts_with("0X")) {
        char *end = nullptr;
        long v = strtol(text.c_str(), &end, 16);
        if (end != text.c_str())
            return clamp(int(v), 0, 100);
    }
    long long v = leadingInt(text);
    return v < 0 ? -1 : clamp(int(v), 0, 100);
}

int parseDurationSeconds(const string &text) {
    string low = lower(text);
    if (low.find("unknown") != string::npos || low.find("n/a") != string::npos)
        return 0;
    double total = 0;
    size_t i = 0;
    while (i < low.size()) {
        while (i < low.size() && !isdigit(static_cast<unsigned char>(low[i])) && low[i] != '.')
            ++i;
        if (i >= low.size())
            break;
        char *end = nullptr;
        double value = strtod(low.c_str() + i, &end);
        if (end == low.c_str() + i) {
            ++i;
            continue;
        }
        i = size_t(end - low.c_str());
        while (i < low.size() && low[i] == ' ')
            ++i;
        size_t j = i;
        while (j < low.size() && isalpha(static_cast<unsigned char>(low[j])))
            ++j;
        string unit = low.substr(i, j - i);
        i = j;
        if (unit.starts_with("h"))
            total += value * 3600.0;
        else if (unit == "m" || unit.starts_with("min"))
            total += value * 60.0;
        else if (unit.starts_with("s"))
            total += value;
        else
            total += value;
    }
    if (total <= 0)
        return 0;
    if (total >= 1e9)
        return 1000000000;
    return int(total + 0.5);
}

struct Result {
    int code = -1;
    bool timedOut = false;
    string out;
    string err;
};

Result runCommand(const vector<string> &argv, int timeoutMs) {
    Result r;
    if (argv.empty() || argv[0].empty())
        return r;
    int outPipe[2] = {-1, -1}, errPipe[2] = {-1, -1};
    if (pipe2(outPipe, O_CLOEXEC) < 0)
        return r;
    if (pipe2(errPipe, O_CLOEXEC) < 0) {
        close(outPipe[0]);
        close(outPipe[1]);
        return r;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(outPipe[0]);
        close(outPipe[1]);
        close(errPipe[0]);
        close(errPipe[1]);
        return r;
    }
    if (pid == 0) {
        setpgid(0, 0);
        close(outPipe[0]);
        close(errPipe[0]);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > 2)
                close(devnull);
        }
        if (dup2(outPipe[1], STDOUT_FILENO) < 0 || dup2(errPipe[1], STDERR_FILENO) < 0)
            _exit(127);
        if (outPipe[1] > 2)
            close(outPipe[1]);
        if (errPipe[1] > 2)
            close(errPipe[1]);
        setenv("LC_ALL", "C", 1);
        setenv("LANG", "C", 1);
        sigset_t empty;
        sigemptyset(&empty);
        pthread_sigmask(SIG_SETMASK, &empty, nullptr);
        vector<char *> args;
        args.reserve(argv.size() + 1);
        for (const auto &arg : argv)
            args.push_back(const_cast<char *>(arg.c_str()));
        args.push_back(nullptr);
        execvp(args[0], args.data());
        dprintf(STDERR_FILENO, "%s: %s\n", args[0], strerror(errno));
        _exit(127);
    }
    close(outPipe[1]);
    close(errPipe[1]);
    fcntl(outPipe[0], F_SETFL, O_NONBLOCK);
    fcntl(errPipe[0], F_SETFL, O_NONBLOCK);
    bool outOpen = true, errOpen = true, exited = false;
    int status = 0;
    const long long deadline = nowMs() + timeoutMs;
    auto drain = [&](int fd, bool &open, string &dst) {
        char buf[4096];
        while (open) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n > 0) {
                if (dst.size() < 65536) {
                    size_t keep = min<size_t>(size_t(n), 65536 - dst.size());
                    dst.append(buf, keep);
                }
            } else if (n == 0) {
                open = false;
            } else if (errno == EINTR) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else {
                open = false;
            }
        }
    };
    while (!exited) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            exited = true;
            break;
        }
        if (w < 0 && errno != EINTR) {
            exited = true;
            status = -1;
            break;
        }
        if (nowMs() >= deadline) {
            r.timedOut = true;
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            exited = true;
            break;
        }
        pollfd fds[2];
        nfds_t count = 0;
        if (outOpen)
            fds[count++] = {outPipe[0], POLLIN, 0};
        if (errOpen)
            fds[count++] = {errPipe[0], POLLIN, 0};
        if (count == 0) {
            // Both pipes reached EOF before the child was reaped. Keep waiting
            // for its exit status instead of treating a fast command as a timeout.
            usleep(1000);
            continue;
        }
        long long remaining = deadline - nowMs();
        int wait = int(clamp<long long>(remaining, 1, 20));
        int polled = poll(fds, count, wait);
        if (polled > 0) {
            if (outOpen)
                drain(outPipe[0], outOpen, r.out);
            if (errOpen)
                drain(errPipe[0], errOpen, r.err);
        } else if (polled < 0 && errno != EINTR) {
            break;
        }
    }
    if (!exited) {
        kill(-pid, SIGKILL);
        kill(pid, SIGKILL);
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        exited = true;
        r.timedOut = true;
    }
    if (outOpen)
        drain(outPipe[0], outOpen, r.out);
    if (errOpen)
        drain(errPipe[0], errOpen, r.err);
    close(outPipe[0]);
    close(errPipe[0]);
    if (r.timedOut) {
        r.code = 124;
        return r;
    }
    if (WIFEXITED(status))
        r.code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        r.code = 128 + WTERMSIG(status);
    else
        r.code = -1;
    return r;
}

struct Child {
    pid_t pid = -1;
    int errFd = -1;
    string err;
    bool exited = false;
    int code = -1;
};

Child startChild(const vector<string> &argv, bool captureErr) {
    Child c;
    if (argv.empty() || argv[0].empty())
        return c;
    int errPipe[2] = {-1, -1};
    if (captureErr && pipe2(errPipe, O_CLOEXEC) < 0)
        return c;
    pid_t pid = fork();
    if (pid < 0) {
        if (captureErr) {
            close(errPipe[0]);
            close(errPipe[1]);
        }
        return c;
    }
    if (pid == 0) {
        if (captureErr)
            close(errPipe[0]);
        setpgid(0, 0);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            if (!captureErr)
                dup2(devnull, STDERR_FILENO);
            if (devnull > 2)
                close(devnull);
        }
        if (captureErr) {
            if (dup2(errPipe[1], STDERR_FILENO) < 0)
                _exit(127);
            if (errPipe[1] > 2)
                close(errPipe[1]);
        }
        setenv("LC_ALL", "C", 1);
        setenv("LANG", "C", 1);
        sigset_t empty;
        sigemptyset(&empty);
        pthread_sigmask(SIG_SETMASK, &empty, nullptr);
        vector<char *> args;
        args.reserve(argv.size() + 1);
        for (const auto &arg : argv)
            args.push_back(const_cast<char *>(arg.c_str()));
        args.push_back(nullptr);
        execvp(args[0], args.data());
        dprintf(STDERR_FILENO, "%s: %s\n", args[0], strerror(errno));
        _exit(127);
    }
    if (captureErr) {
        close(errPipe[1]);
        fcntl(errPipe[0], F_SETFL, O_NONBLOCK);
        c.errFd = errPipe[0];
    }
    c.pid = pid;
    return c;
}

void pollChild(Child &c) {
    auto readErr = [&] {
        if (c.errFd < 0)
            return;
        char buf[1024];
        while (true) {
            ssize_t n = read(c.errFd, buf, sizeof(buf));
            if (n > 0) {
                if (c.err.size() < 4096)
                    c.err.append(buf, min<size_t>(size_t(n), 4096 - c.err.size()));
            } else if (n == 0) {
                close(c.errFd);
                c.errFd = -1;
                break;
            } else if (errno == EINTR) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else {
                close(c.errFd);
                c.errFd = -1;
                break;
            }
        }
    };
    readErr();
    if (c.pid > 0) {
        int status = 0;
        pid_t w = waitpid(c.pid, &status, WNOHANG);
        if (w == c.pid) {
            c.pid = -1;
            c.exited = true;
            c.code = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
            readErr();
            if (c.errFd >= 0) {
                close(c.errFd);
                c.errFd = -1;
            }
        } else if (w < 0 && errno == ECHILD) {
            c.pid = -1;
            c.exited = true;
        }
    }
}

void stopChild(Child &c) {
    if (c.errFd >= 0) {
        close(c.errFd);
        c.errFd = -1;
    }
    if (c.pid > 0) {
        pid_t pid = c.pid;
        kill(-pid, SIGTERM);
        kill(pid, SIGTERM);
        int status = 0;
        bool reaped = false;
        for (int i = 0; i < 12; ++i) {
            pid_t w = waitpid(pid, &status, WNOHANG);
            if (w == pid || (w < 0 && errno == ECHILD)) {
                reaped = true;
                break;
            }
            usleep(10000);
        }
        if (!reaped) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        }
    }
    c = Child{};
}

bool hasAcpiLid() {
    error_code ec;
    for (fs::directory_iterator it("/proc/acpi/button/lid", ec), end; !ec && it != end; it.increment(ec)) {
        if (fs::exists(it->path() / "state", ec))
            return true;
    }
    return false;
}

bool readSysfsBrightness(DeviceState::Brightness &b) {
    error_code ec;
    for (fs::directory_iterator it("/sys/class/backlight", ec), end; !ec && it != end; it.increment(ec)) {
        const auto &path = it->path();
        long long max = readIntFile(path / "max_brightness", 0);
        long long current = readIntFile(path / "brightness", -1);
        if (max > 0 && current >= 0) {
            b.known = true;
            b.available = true;
            b.percent = clamp(int(llround(100.0 * double(current) / double(max))), 0, 100);
            b.device = path.filename().string();
            return true;
        }
    }
    return false;
}

bool parseUpower(const string &out, DeviceState::Battery &b) {
    vector<string> blocks;
    string current;
    bool daemonOnBattery = false;
    bool hasDaemonOnBattery = false;
    for (const auto &raw : lines(out)) {
        if (raw.starts_with("Device:")) {
            if (!current.empty())
                blocks.push_back(current);
            current = raw + "\n";
        } else {
            string t = trim(raw);
            if (t.starts_with("on-battery:")) {
                hasDaemonOnBattery = true;
                daemonOnBattery = lower(trim(t.substr(11))) == "yes";
            }
            if (!current.empty())
                current += raw + "\n";
        }
    }
    if (!current.empty())
        blocks.push_back(current);

    // Two passes: line-power devices can appear after battery_BAT0 in `upower -d`.
    bool acOnline = false;
    for (const auto &block : blocks) {
        bool isMains = false, online = false;
        for (const auto &raw : lines(block)) {
            string text = trim(raw);
            if (text == "line-power" || text == "mains") {
                isMains = true;
                continue;
            }
            auto pos = text.find(':');
            if (pos == string::npos)
                continue;
            if (trim(text.substr(0, pos)) == "online")
                online = lower(trim(text.substr(pos + 1))) == "yes";
        }
        if (isMains && online)
            acOnline = true;
    }

    bool found = false;
    for (const auto &block : blocks) {
        bool isBattery = false;
        bool present = true;
        map<string, string> fields;
        for (const auto &raw : lines(block)) {
            string text = trim(raw);
            if (text == "battery") {
                isBattery = true;
                continue;
            }
            auto pos = text.find(':');
            if (pos == string::npos)
                continue;
            string key = trim(text.substr(0, pos));
            string value = trim(text.substr(pos + 1));
            if (key == "present")
                present = lower(value) == "yes";
            fields[std::move(key)] = std::move(value);
        }
        if (!isBattery || !present || found)
            continue;
        auto pctIt = fields.find("percentage");
        if (pctIt == fields.end())
            continue;
        int pct = clamp(int(leadingInt(pctIt->second)), 0, 100);
        if (leadingInt(pctIt->second) < 0)
            continue;
        string state = lower(fields["state"]);
        double rate = fabs(leadingDouble(fields["energy-rate"]));
        bool charging = state == "charging" || state == "pending-charge";
        bool full = state == "fully-charged" || (pct >= 100 && !charging && state != "discharging" && state != "empty");
        bool onAc = hasDaemonOnBattery ? !daemonOnBattery
                                       : (acOnline || charging || full || state == "pending-charge" ||
                                          state == "pending-discharge");
        b.known = true;
        b.available = true;
        b.ready = true;
        b.onAcPower = onAc;
        b.percent = pct;
        b.charging = charging;
        b.full = full;
        b.pluggedIn = onAc && !charging;
        b.low = !charging && !b.pluggedIn && pct <= 20 && pct > 10;
        b.critical = !charging && !b.pluggedIn && pct <= 10;
        b.rateW = rate;
        if (charging) {
            auto it = fields.find("time to full");
            b.timeSec = it == fields.end() ? 0 : parseDurationSeconds(it->second);
        } else {
            auto it = fields.find("time to empty");
            b.timeSec = it == fields.end() ? 0 : parseDurationSeconds(it->second);
        }
        found = true;
    }
    return found;
}

bool readSysfsBattery(DeviceState::Battery &b) {
    error_code ec;
    bool acOnline = false;
    for (fs::directory_iterator it("/sys/class/power_supply", ec), end; !ec && it != end; it.increment(ec)) {
        const auto &path = it->path();
        string type = lower(trim(readText(path / "type")));
        if (type == "mains" || type == "usb" || type == "usb-c") {
            if (readIntFile(path / "online", 0) == 1)
                acOnline = true;
            continue;
        }
        if (type != "battery")
            continue;
        if (readIntFile(path / "present", 1) == 0)
            continue;
        long long capacity = readIntFile(path / "capacity", -1);
        if (capacity < 0) {
            long long full = readIntFile(path / "energy_full", readIntFile(path / "charge_full", 0));
            long long nowValue = readIntFile(path / "energy_now", readIntFile(path / "charge_now", 0));
            if (full > 0)
                capacity = llround(100.0 * double(nowValue) / double(full));
        }
        if (capacity < 0)
            continue;
        string status = lower(trim(readText(path / "status")));
        long long energyNow = readIntFile(path / "energy_now", readIntFile(path / "charge_now", 0));
        long long energyFull = readIntFile(path / "energy_full", readIntFile(path / "charge_full", energyNow));
        double rateW = 0;
        long long power = readIntFile(path / "power_now", LLONG_MIN);
        if (power != LLONG_MIN) {
            rateW = fabs(double(power)) / 1e6;
        } else {
            long long currentNow = readIntFile(path / "current_now", 0);
            long long voltageNow = readIntFile(path / "voltage_now", 0);
            if (currentNow && voltageNow)
                rateW = fabs(double(currentNow) * double(voltageNow)) / 1e12;
        }
        bool charging = status == "charging";
        bool full = status == "full" || (capacity >= 100 && acOnline);
        bool onAc = acOnline || charging || full || status == "not charging";
        b.known = true;
        b.available = true;
        b.ready = true;
        b.onAcPower = onAc;
        b.percent = clamp(int(capacity), 0, 100);
        b.charging = charging;
        b.full = full;
        b.pluggedIn = onAc && !charging;
        b.low = !charging && !b.pluggedIn && b.percent <= 20 && b.percent > 10;
        b.critical = !charging && !b.pluggedIn && b.percent <= 10;
        b.rateW = rateW;
        if (rateW > 0.05 && energyFull > 0) {
            // energy_* are µWh; seconds = Wh / W * 3600.
            double delta = charging ? double(energyFull - energyNow) : double(energyNow);
            b.timeSec = max(0, int((delta / 1e6) / rateW * 3600.0 + 0.5));
        }
        return true;
    }
    return false;
}
} // namespace

struct Devices::Backend {
    enum class Action {
        Refresh,
        Brightness,
        Lid,
        BatteryRefreshDetails,
        BatteryHistorySpan,
        ChargeThresholdSet,
        ChargeLimitSet,
        ToggleFullOnce,
        PowerProfileSet,
        PowerKeepOnRebootSet,
        SyncPowerSettings,
        OutputsChanged,
        WifiToggle,
        WifiScan,
        WifiConnect,
        WifiDisconnect,
        WifiForget,
        WifiClearError,
        ConnectionToggle,
        ProfileUpdate,
        ProfileDelete,
        BtToggle,
        BtScan,
        BtDevice,
        BtPair,
        BtDiscoverable,
        BtTrusted,
        BtBlocked,
        BtAlias,
        BtForget,
    };
    struct Command {
        uint64_t generation;
        Action action;
        string arg;
        string extra;
        int value;
        vector<string> more;
    };
    struct Snapshot {
        uint64_t generation;
        DeviceState state;
    };

    int ready = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    int wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    mutex mailbox;
    vector<Command> commands;
    optional<Snapshot> latest;
    uint64_t displayed = 0;
    jthread worker;
    int brightnessStep = 5;

    DeviceState state;
    DeviceState published;
    bool hasPublished = false;

    string brightReadErr, brightActionErr;
    string batteryReadErr, lidActionErr;
    string netReadErr, netActionErr;
    string btReadErr, btActionErr;

    long long nextPoll = 0;
    long long nextLidPoll = 0;
    long long batteryDetailsDue = 0;
    long long profilesDue = 0;
    long long wifiScanUntil = 0, btScanUntil = 0;
    long long btDevicesDue = 0;
    string activeWifiDevice;
    string wifiActionErr, wifiActionErrSsid;
    Child scanChild;
    Child lidChild;
    bool lidDesiredEnabled = true;
    bool lidKnown = false;
    bool lidClosed = false;
    bool lidDarkened = false;
    bool lidStaleCleared = false;
    long long lidRestartAt = 0;
    bool scheduleAppliedThreshold = false;

    explicit Backend(int step) : brightnessStep(clamp(step, 1, 25)) {
        applySavedPowerSettings(readSavedPowerSettings());
    }

    void applySavedPowerSettings(const SavedPowerSettings &saved) {
        lidDesiredEnabled = saved.lidScreenOff;
        state.battery.chargeLimitPercent = saved.chargeLimitPercent;
        state.battery.chargeDays = saved.chargeDays;
        state.battery.chargeScheduleEnabled = saved.chargeScheduleEnabled;
        state.battery.chargeScheduleStart = saved.chargeScheduleStart;
        state.battery.chargeScheduleEnd = saved.chargeScheduleEnd;
    }
    ~Backend() {
        if (worker.joinable()) {
            worker.request_stop();
            notifyFd(wake);
            worker.join();
        }
        stopChild(scanChild);
        stopChild(lidChild);
        if (wake >= 0)
            close(wake);
        if (ready >= 0)
            close(ready);
    }

    void send(Action action, string arg = {}, int value = 0, string extra = {}, vector<string> more = {}) {
        if (!displayed && action != Action::SyncPowerSettings && action != Action::OutputsChanged)
            return;
        {
            lock_guard lock(mailbox);
            if (action == Action::Brightness)
                erase_if(commands, [](const Command &c) { return c.action == Action::Brightness; });
            commands.push_back({1, action, std::move(arg), std::move(extra), value, std::move(more)});
        }
        notifyFd(wake);
    }

    void syncReasons() {
        state.brightness.reason = !brightReadErr.empty() ? brightReadErr : brightActionErr;
        state.battery.reason = batteryReadErr;
        state.battery.lidReason = lidActionErr;
        state.network.reason = !netReadErr.empty() ? netReadErr : netActionErr;
        state.network.wifiError = wifiActionErr;
        state.network.wifiErrorSsid = wifiActionErrSsid;
        state.bluetooth.reason = !btReadErr.empty() ? btReadErr : btActionErr;
    }

    void publishSnapshot() {
        syncReasons();
        if (hasPublished && state == published)
            return;
        published = state;
        hasPublished = true;
        optional<Snapshot> pending{Snapshot{1, state}};
        {
            lock_guard lock(mailbox);
            latest.swap(pending);
        }
        notifyFd(ready);
    }

    void pollBrightness() {
        auto &b = state.brightness;
        b.step = brightnessStep;
        b.known = true;
        bool ok = false;
        Result res = runCommand({"brightnessctl", "-m"}, 1500);
        if (res.code == 0 && !res.timedOut) {
            for (const auto &raw : lines(res.out)) {
                auto parts = splitFields(raw, ',');
                if (parts.size() < 5)
                    continue;
                string device = trim(parts[0]);
                long long current = leadingInt(parts[2]);
                long long max = leadingInt(parts[4]);
                if (max > 0 && current >= 0) {
                    b.known = true;
                    b.available = true;
                    b.percent = clamp(int(llround(100.0 * double(current) / double(max))), 0, 100);
                    b.device = std::move(device);
                    ok = true;
                    break;
                }
            }
        }
        if (!ok && readSysfsBrightness(b))
            ok = true;
        if (ok) {
            brightReadErr.clear();
            return;
        }
        b.known = true;
        b.available = false;
        b.percent = -1;
        b.device.clear();
        if (res.timedOut)
            brightReadErr = "读取亮度超时";
        else if (res.code == 127)
            brightReadErr = "brightnessctl 不可用";
        else {
            string detail = cleanDetail(res.err.empty() ? res.out : res.err);
            if (detail.empty() || containsI(detail, "no devices found") || containsI(detail, "no device"))
                brightReadErr = "未检测到背光设备";
            else
                brightReadErr = detail;
        }
    }

    void actionBrightness(int pct) {
        pct = clamp(pct, 1, 100);
        Result res = runCommand({"brightnessctl", "set", to_string(pct) + "%"}, 2500);
        if (res.code == 0 && !res.timedOut) {
            brightActionErr.clear();
            pollBrightness();
        } else if (res.timedOut) {
            brightActionErr = "设置亮度超时";
        } else if (res.code == 127) {
            brightActionErr = "brightnessctl 不可用";
        } else {
            string detail = cleanDetail(res.err.empty() ? res.out : res.err);
            brightActionErr = detail.empty() ? "无法设置亮度" : detail;
        }
        publishSnapshot();
    }

    void clearStaleLidInhibitors() {
        if (lidStaleCleared)
            return;
        lidStaleCleared = true;
        const char *iso = getenv("AFLOAT_ISOLATED_NIRI");
        if (iso && strcmp(iso, "1") == 0)
            return;
        runCommand({"pkill", "-f", "^(/usr)?/bin/systemd-inhibit .*--why=Afloat: standalone lid switch"}, 1000);
    }

    bool hasExternalMonitor() {
        Result res = runCommand({"niri", "msg", "-j", "outputs"}, 1500);
        if (res.code != 0 || res.timedOut)
            return true;
        auto doc = nlohmann::json::parse(res.out, nullptr, false);
        if (!doc.is_object() || doc.empty())
            return true;
        for (const auto &[name, _] : doc.items()) {
            if (!isInternalConnector(name))
                return true;
        }
        return false;
    }

    void darkenScreens() {
        if (lidDarkened)
            return;
        Result res = runCommand({"niri", "msg", "action", "power-off-monitors"}, 2000);
        if (res.code == 0 && !res.timedOut)
            lidDarkened = true;
        else
            fprintf(stderr, "devices: power-off-monitors failed code=%d\n", res.code);
    }

    void restoreScreens() {
        if (!lidDarkened)
            return;
        lidDarkened = false;
        Result res = runCommand({"niri", "msg", "action", "power-on-monitors"}, 2000);
        if (res.code != 0 || res.timedOut)
            fprintf(stderr, "devices: power-on-monitors failed code=%d\n", res.code);
    }

    void applyLidScreenPolicy() {
        if (!lidDesiredEnabled || !state.battery.lidAvailable || !lidKnown) {
            restoreScreens();
            return;
        }
        if (!lidClosed) {
            restoreScreens();
            return;
        }
        if (hasExternalMonitor()) {
            restoreScreens();
            return;
        }
        darkenScreens();
    }

    void syncLidInhibitor() {
        if (lidChild.pid > 0 || lidChild.exited) {
            pollChild(lidChild);
            if (lidChild.exited && lidChild.pid < 0) {
                if (lidChild.code != 0 || !lidChild.err.empty()) {
                    string detail = cleanDetail(lidChild.err);
                    if (lidChild.code == 127)
                        lidActionErr = "systemd-inhibit 不可用";
                    else if (containsI(detail, "bus") || containsI(detail, "logind") || containsI(detail, "connect"))
                        lidActionErr = "logind 服务不可用";
                    else if (containsI(detail, "not authorized") || containsI(detail, "permission"))
                        lidActionErr = "无权限保持合盖抑制";
                    else
                        lidActionErr = detail.empty() ? "合盖抑制不可用" : detail;
                }
                lidChild = Child{};
                if (lidDesiredEnabled)
                    lidRestartAt = nowMs() + 2000;
            }
        }
        bool avail = false, closed = false;
        bool readOk = readAcpiLidClosed(avail, closed);
        state.battery.lidAvailable = avail;
        if (!avail) {
            if (lidChild.pid > 0)
                stopChild(lidChild);
            lidKnown = false;
            lidClosed = false;
            restoreScreens();
            state.battery.lidEnabled = false;
            return;
        }
        if (lidDesiredEnabled) {
            if (lidChild.pid <= 0 && nowMs() >= lidRestartAt) {
                clearStaleLidInhibitors();
                lidActionErr.clear();
                lidChild = startChild({"systemd-inhibit", "--what=handle-lid-switch", "--mode=block",
                                       "--why=Afloat: standalone lid switch", "sleep", "infinity"}, true);
                if (lidChild.pid <= 0) {
                    lidActionErr = "合盖抑制不可用";
                    lidRestartAt = nowMs() + 5000;
                }
            }
        } else if (lidChild.pid > 0) {
            stopChild(lidChild);
            lidActionErr.clear();
        }
        state.battery.lidEnabled = lidDesiredEnabled && lidChild.pid > 0 && !lidChild.exited;
        if (readOk && (!lidKnown || closed != lidClosed)) {
            lidKnown = true;
            lidClosed = closed;
            applyLidScreenPolicy();
        }
    }

    void refreshLidState() { syncLidInhibitor(); }

    void actionLidToggle() {
        if (!hasAcpiLid()) {
            lidActionErr = "未检测到合盖开关";
            publishSnapshot();
            return;
        }
        lidDesiredEnabled = !lidDesiredEnabled;
        lidRestartAt = 0;
        const bool next = lidDesiredEnabled;
        ConfigStore::update("settings", [next](nlohmann::ordered_json &doc) {
            if (!doc.contains("power") || !doc["power"].is_object())
                doc["power"] = nlohmann::ordered_json::object();
            doc["power"]["lidScreenOff"] = next;
        });
        syncLidInhibitor();
        applyLidScreenPolicy();
        publishSnapshot();
    }

    void pollPowerProfile() {
        Result res = runCommand({"busctl", "--system", "get-property", "net.hadess.PowerProfiles",
                                 "/net/hadess/PowerProfiles", "net.hadess.PowerProfiles", "ActiveProfile"},
                                1500);
        if (res.code == 0 && !res.timedOut) {
            auto q1 = res.out.find('"');
            auto q2 = q1 != string::npos ? res.out.find('"', q1 + 1) : string::npos;
            if (q1 != string::npos && q2 != string::npos && q2 > q1 + 1) {
                state.battery.powerProfileAvailable = true;
                state.battery.powerProfile = res.out.substr(q1 + 1, q2 - q1 - 1);
                return;
            }
        }
        state.battery.powerProfileAvailable = false;
        state.battery.powerProfile.clear();
    }

    void pollPowerGovernor() {
        // apu-ac-cap governor mode file (user-writable; the system watcher
        // applies the matching PPD profile and tunables).
        std::ifstream f(fs::path(g_get_user_state_dir()) / "apu-ac-cap/mode");
        std::string m;
        if (f)
            std::getline(f, m);
        m = trim(m);
        if (m != "performance" && m != "power-saver" && m != "auto")
            m = "auto";
        state.battery.powerGovernorMode = m;
        std::ifstream rf(fs::path(g_get_user_config_dir()) / "apu-ac-cap/reboot-reset");
        std::string r;
        if (rf)
            std::getline(rf, r);
        state.battery.powerKeepOnReboot = trim(r) == "off";
    }

    void actionPowerKeepOnRebootSet(bool keep) {
        // reboot-reset file: "off" keeps the governor mode across reboots,
        // "on"/missing resets to auto (see apu-ac-cap-watcher.py).
        std::error_code ec;
        std::filesystem::create_directories(fs::path(g_get_user_config_dir()) / "apu-ac-cap", ec);
        std::ofstream f(fs::path(g_get_user_config_dir()) / "apu-ac-cap/reboot-reset", std::ios::trunc);
        if (!f)
            return;
        f << (keep ? "off" : "on");
        f.close();
        pollPowerGovernor();
        publishSnapshot();
    }

    void actionPowerProfileSet(const string &profile) {
        // Set the apu-ac-cap governor mode. Truncate write only: a rename would
        // break the watcher's FileMonitor on the mode file. Never write PPD
        // directly here - the watcher owns profile application.
        if (profile != "auto" && profile != "performance" && profile != "power-saver")
            return;
        std::error_code ec;
        std::filesystem::create_directories(fs::path(g_get_user_state_dir()) / "apu-ac-cap", ec);
        std::ofstream f(fs::path(g_get_user_state_dir()) / "apu-ac-cap/mode", std::ios::trunc);
        if (!f)
            return;
        f << profile;
        f.close();
        pollPowerGovernor();
        publishSnapshot();
    }

    void ensureUpowerPath() {
        if (!state.battery.upowerPath.empty())
            return;
        Result res = runCommand({"upower", "-e"}, 2000);
        if (res.code == 0 && !res.timedOut) {
            for (const auto &raw : lines(res.out)) {
                string p = trim(raw);
                if (p.find("/battery_") != string::npos) {
                    state.battery.upowerPath = p;
                    return;
                }
            }
        }
    }

    void applyChargeLimitManagement() {
        auto &b = state.battery;
        int startMin = parseHHMMMinutes(b.chargeScheduleStart);
        int endMin = parseHHMMMinutes(b.chargeScheduleEnd);
        bool scheduleValid = b.chargeScheduleEnabled && startMin >= 0 && endMin >= 0 && startMin != endMin;
        time_t now = time(nullptr);
        tm local{};
        if (!localtime_r(&now, &local))
            return;
        const bool weekly = b.chargeDays >= 0;
        const bool inWindow = scheduleValid && charge::contains(weekly ? b.chargeDays : 127,
            (local.tm_wday + 6) % 7, local.tm_hour * 60 + local.tm_min, startMin, endMin);
        b.chargeScheduleInWindow = inWindow;
        if (!b.chargeThresholdSupported || !b.ready || b.upowerPath.empty())
            return;
        if (!b.onAcPower || !scheduleValid)
            b.fullOnce = false;
        if (weekly && b.chargeScheduleEnabled) {
            // Firmware owns the actual threshold. Never infer a percentage from its on/off flag.
            const bool protect = !(inWindow || b.fullOnce);
            scheduleAppliedThreshold = false;
            if (b.chargeThresholdEnabled != protect)
                actionChargeThresholdSet(protect);
            else
                b.chargeWriteFailed = false;
            return;
        }
        if (scheduleValid) {
            if (inWindow) {
                if (b.chargeLimitPercent > 0) {
                    if (!b.chargeThresholdEnabled && b.percent >= b.chargeLimitPercent) {
                        scheduleAppliedThreshold = true;
                        actionChargeThresholdSet(true);
                    } else if (b.chargeThresholdEnabled && b.percent <= b.chargeLimitPercent - 5) {
                        scheduleAppliedThreshold = false;
                        actionChargeThresholdSet(false);
                    }
                } else if (!b.chargeThresholdEnabled) {
                    scheduleAppliedThreshold = true;
                    actionChargeThresholdSet(true);
                }
            } else {
                if (b.chargeThresholdEnabled) {
                    scheduleAppliedThreshold = false;
                    actionChargeThresholdSet(false);
                }
            }
            return;
        }
        if (scheduleAppliedThreshold && b.chargeLimitPercent <= 0) {
            scheduleAppliedThreshold = false;
            if (b.chargeThresholdEnabled)
                actionChargeThresholdSet(false);
            return;
        }
        if (b.chargeLimitPercent <= 0)
            return;
        if (!b.chargeThresholdEnabled && b.percent >= b.chargeLimitPercent) {
            actionChargeThresholdSet(true);
        } else if (b.chargeThresholdEnabled && b.percent <= b.chargeLimitPercent - 5) {
            actionChargeThresholdSet(false);
        }
    }

    void pollChargeThreshold() {
        ensureUpowerPath();
        if (state.battery.upowerPath.empty())
            return;
        Result res = runCommand(
            {"busctl", "--system", "get-property", "org.freedesktop.UPower", state.battery.upowerPath,
             "org.freedesktop.UPower.Device", "ChargeThresholdSupported", "ChargeThresholdSettingsSupported",
             "ChargeThresholdEnabled", "ChargeEndThreshold", "ChargeStartThreshold"},
            2000);
        if (res.code == 0 && !res.timedOut)
            parseChargeThresholdProps(res.out, state.battery);
    }

    void pollBatteryHistory() {
        ensureUpowerPath();
        if (state.battery.upowerPath.empty())
            return;
        state.battery.historyLoading = true;
        publishSnapshot();
        int span = max(3600, state.battery.historySpanSec);
        string resArg = span >= 172800 ? "80" : "60";
        Result res = runCommand({"busctl", "--system", "call", "org.freedesktop.UPower", state.battery.upowerPath,
                                 "org.freedesktop.UPower.Device", "GetHistory", "suu", "charge", to_string(span),
                                 resArg},
                                3000);
        state.battery.historyLoading = false;
        if (res.code == 0 && !res.timedOut)
            state.battery.history = parseUpowerHistory(res.out);
    }

    void pollBatteryDetails(bool fetchHistory) {
        if (!state.battery.available)
            return;
        ensureUpowerPath();
        if (!state.battery.upowerPath.empty()) {
            Result infoRes = runCommand({"upower", "-i", state.battery.upowerPath}, 2500);
            if (infoRes.code == 0 && !infoRes.timedOut)
                parseUpowerInfoFields(infoRes.out, state.battery);
            pollChargeThreshold();
            if (fetchHistory)
                pollBatteryHistory();
        }
        batteryDetailsDue = nowMs() + 30000;
    }

    void actionChargeThresholdSet(bool enabled) {
        ensureUpowerPath();
        if (!state.battery.chargeThresholdSupported || state.battery.upowerPath.empty())
            return;
        runCommand({"busctl", "--system", "call", "org.freedesktop.UPower", state.battery.upowerPath,
                    "org.freedesktop.UPower.Device", "EnableChargeThreshold", "b", enabled ? "true" : "false"},
                   2500);
        pollChargeThreshold();
        state.battery.chargeWriteFailed = state.battery.chargeThresholdEnabled != enabled;
        publishSnapshot();
    }

    void actionChargeLimitSet(int percent) {
        int next = clampChargeLimit(percent);
        state.battery.chargeLimitPercent = next;
        ConfigStore::update("settings", [next](nlohmann::ordered_json &doc) {
            if (!doc.contains("power") || !doc["power"].is_object())
                doc["power"] = nlohmann::ordered_json::object();
            doc["power"]["chargeLimitPercent"] = next;
        });
        applyChargeLimitManagement();
        publishSnapshot();
    }

    void actionSyncPowerSettings() {
        const bool wasWeekly = state.battery.chargeDays > 0 && state.battery.chargeScheduleEnabled;
        applySavedPowerSettings(readSavedPowerSettings());
        if (wasWeekly && !state.battery.chargeScheduleEnabled && !state.battery.chargeThresholdEnabled)
            actionChargeThresholdSet(true);
        syncLidInhibitor();
        applyLidScreenPolicy();
        applyChargeLimitManagement();
        publishSnapshot();
    }

    void pollBattery() {
        DeviceState::Battery fresh = state.battery;
        fresh.known = false;
        fresh.available = false;
        fresh.ready = false;
        fresh.onAcPower = true;
        fresh.charging = false;
        fresh.full = false;
        fresh.pluggedIn = false;
        fresh.low = false;
        fresh.critical = false;
        fresh.percent = -1;
        fresh.rateW = 0.0;
        fresh.timeSec = 0;
        bool parsed = false;
        Result res = runCommand({"upower", "-d"}, 3000);
        if (res.code == 0 && !res.timedOut && parseUpower(res.out, fresh))
            parsed = true;
        if (!parsed && readSysfsBattery(fresh))
            parsed = true;
        if (parsed) {
            state.battery = fresh;
            batteryReadErr.clear();
            long long now = nowMs();
            if (batteryDetailsDue == 0 || now >= batteryDetailsDue)
                pollBatteryDetails(state.battery.history.empty());
            applyChargeLimitManagement();
        } else {
            DeviceState::Battery next;
            next.known = true;
            next.onAcPower = true;
            next.lidAvailable = state.battery.lidAvailable;
            next.lidEnabled = state.battery.lidEnabled;
            next.lidReason = state.battery.lidReason;
            next.powerProfileAvailable = state.battery.powerProfileAvailable;
            next.powerProfile = state.battery.powerProfile;
            next.powerGovernorMode = state.battery.powerGovernorMode;
            next.chargeLimitPercent = state.battery.chargeLimitPercent;
            next.chargeDays = state.battery.chargeDays;
            next.chargeScheduleEnabled = state.battery.chargeScheduleEnabled;
            next.chargeScheduleStart = state.battery.chargeScheduleStart;
            next.chargeScheduleEnd = state.battery.chargeScheduleEnd;
            next.chargeScheduleInWindow = state.battery.chargeScheduleInWindow;
            state.battery = next;
            if (res.timedOut)
                batteryReadErr = "读取电源状态超时";
            else if (res.code == 127)
                batteryReadErr = "UPower 不可用且未检测到电池";
            else {
                string detail = cleanDetail(res.err.empty() ? res.out : res.err);
                if (detail.empty())
                    batteryReadErr = "未检测到电池";
                else if (containsI(detail, "failed to connect") || containsI(detail, "no such file") ||
                         containsI(detail, "daemon") || containsI(detail, "dbus"))
                    batteryReadErr = "电源服务不可用且未检测到电池";
                else
                    batteryReadErr = detail;
            }
        }
        pollPowerProfile();
        pollPowerGovernor();
        refreshLidState();
    }

    string mapNetworkError(const Result &res, string_view fallback) {
        if (res.timedOut)
            return res.code == 124 ? "操作超时" : "操作超时";
        string detail = cleanDetail(res.err.empty() ? res.out : res.err);
        string low = lower(detail);
        if (res.code == 127 || low.find("networkmanager is not running") != string::npos ||
            low.find("not running") != string::npos)
            return "NetworkManager 服务不可用";
        if (low.find("not authorized") != string::npos || low.find("not permitted") != string::npos ||
            low.find("insufficient") != string::npos || low.find("permission") != string::npos ||
            low.find("polkit") != string::npos)
            return "无权限管理网络";
        if (low.find("secrets were required") != string::npos || low.find("password") != string::npos)
            return "需要密码或凭据";
        if (low.find("no network with ssid") != string::npos || low.find("not found") != string::npos)
            return "找不到该网络";
        if (!detail.empty())
            return detail;
        return string(fallback);
    }

    void pollNetwork(long long now) {
        auto &n = state.network;
        n.known = true;
        n.scanning = now < wifiScanUntil;
        Result statusRes =
            runCommand({"nmcli", "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "device", "status"}, 2500);
        if (statusRes.timedOut || statusRes.code != 0) {
            string detail = cleanDetail(statusRes.err.empty() ? statusRes.out : statusRes.err);
            if (statusRes.timedOut)
                netReadErr = "读取网络状态超时";
            else if (statusRes.code == 127 || containsI(detail, "not running") ||
                     containsI(detail, "connect") || containsI(detail, "unavailable"))
                netReadErr = "NetworkManager 服务不可用";
            else if (containsI(detail, "not authorized") || containsI(detail, "permission") ||
                     containsI(detail, "insufficient"))
                netReadErr = "无权限读取网络状态";
            else
                netReadErr = detail.empty() ? "网络服务不可用" : detail;
            n.wifiAvailable = false;
            n.ethernetAvailable = false;
            n.wifiEnabled = false;
            n.wifiConnected = false;
            n.ethernetConnected = false;
            n.connecting = false;
            n.connectingTo.clear();
            n.signal = 0;
            n.activeSsid.clear();
            n.ethernetName.clear();
            n.ip.clear();
            n.networks.clear();
            activeWifiDevice.clear();
            return;
        }
        netReadErr.clear();

        bool wifiAvailable = false, ethAvailable = false, wifiConnected = false, ethConnected = false;
        bool connecting = false;
        string wifiDev, wifiState, wifiConn, ethDev, ethState, ethConn, connectingTo;
        struct EthDev {
            string dev, state, conn;
            bool connected = false;
        };
        vector<EthDev> ethDevs;
        for (const auto &raw : lines(statusRes.out)) {
            if (raw.empty())
                continue;
            auto fields = splitFields(raw, ':', 4);
            if (fields.size() < 4)
                continue;
            string dev = trim(fields[0]);
            string type = lower(trim(fields[1]));
            string st = lower(trim(fields[2]));
            string conn = trim(fields[3]);
            bool isWifi = type == "wifi" || type == "802-11-wireless";
            bool isEth = type == "ethernet" || type == "802-3-ethernet";
            if (isWifi) {
                wifiAvailable = true;
                if (st == "connected") {
                    wifiConnected = true;
                    wifiDev = dev;
                    wifiState = st;
                    wifiConn = conn;
                } else if (wifiState.empty()) {
                    wifiDev = dev;
                    wifiState = st;
                    wifiConn = conn;
                }
                if (st.find("connecting") != string::npos) {
                    connecting = true;
                    connectingTo = conn.empty() ? dev : conn;
                }
            } else if (isEth) {
                ethAvailable = true;
                ethDevs.push_back({dev, st, conn, st == "connected"});
                if (st == "connected") {
                    ethConnected = true;
                    ethDev = dev;
                    ethState = st;
                    ethConn = conn;
                } else if (ethState.empty()) {
                    ethDev = dev;
                    ethState = st;
                    ethConn = conn;
                }
                if (st.find("connecting") != string::npos) {
                    connecting = true;
                    connectingTo = conn.empty() ? dev : conn;
                }
            }
        }
        n.wifiAvailable = wifiAvailable;
        n.ethernetAvailable = ethAvailable;
        n.wifiConnected = wifiConnected;
        n.ethernetConnected = ethConnected;
        n.ethernetName = ethConnected ? (ethConn.empty() ? ethDev : ethConn) : "";
        n.connecting = connecting;
        n.connectingTo = connecting ? connectingTo : "";
        activeWifiDevice = wifiConnected ? wifiDev : "";

        bool wifiEnabled = n.wifiEnabled;
        Result radioRes = runCommand({"nmcli", "radio", "wifi"}, 2000);
        if (radioRes.code == 0 && !radioRes.timedOut) {
            string stateText = lower(trim(radioRes.out));
            if (stateText == "enabled")
                wifiEnabled = true;
            else if (stateText == "disabled")
                wifiEnabled = false;
        }
        n.wifiEnabled = wifiEnabled;

        // Fetch saved connections (for Wi-Fi saved flag, Wired ports, VPN & Saved Profiles)
        vector<string> savedWifiNames;
        if (profilesDue == 0 || now >= profilesDue || n.savedProfiles.empty()) {
            Result profRes = runCommand(
                {"nmcli", "-t", "-f", "UUID,NAME,TYPE,DEVICE,AUTOCONNECT", "connection", "show"}, 2500);
            if (profRes.code == 0 && !profRes.timedOut) {
                vector<DeviceState::SavedProfile> saved;
                for (const auto &raw : lines(profRes.out)) {
                    auto fields = splitFields(raw, ':', 5);
                    if (fields.size() < 5)
                        continue;
                    string uuid = trim(fields[0]);
                    string name = trim(fields[1]);
                    string type = lower(trim(fields[2]));
                    string dev = trim(fields[3]);
                    if (dev == "--")
                        dev.clear();
                    bool autoconnect = lower(trim(fields[4])) == "yes";
                    if (uuid.empty() || type == "loopback" || type == "bridge" || type == "tun")
                        continue;
                    string kind = type;
                    if (type.find("wireless") != string::npos || type == "wifi" || type.find("802-11") != string::npos) {
                        kind = "wifi";
                        savedWifiNames.push_back(name);
                    } else if (type.find("ethernet") != string::npos || type.find("802-3") != string::npos) {
                        kind = "ethernet";
                    } else if (type == "wireguard") {
                        kind = "wireguard";
                    } else if (type == "vpn") {
                        kind = "vpn";
                    } else {
                        continue;
                    }
                    DeviceState::SavedProfile sp;
                    sp.uuid = uuid;
                    sp.name = name;
                    sp.kind = kind;
                    sp.device = dev;
                    sp.active = !dev.empty();
                    sp.autoconnect = autoconnect;
                    sp.isVpn = (kind == "vpn" || kind == "wireguard");
                    sp.ip4Method = "auto";
                    // Read ipv4 detail for manageable profiles (cap at 24 to stay fast)
                    if (saved.size() < 24) {
                        Result det = runCommand({"nmcli", "-t", "-f",
                                                 "ipv4.method,ipv4.addresses,ipv4.gateway,ipv4.dns,connection.interface-name",
                                                 "connection", "show", "uuid", uuid},
                                                1200);
                        if (det.code == 0 && !det.timedOut) {
                            for (const auto &dl : lines(det.out)) {
                                auto p = dl.find(':');
                                if (p == string::npos)
                                    continue;
                                string k = trim(dl.substr(0, p));
                                string v = trim(dl.substr(p + 1));
                                if (v == "--")
                                    v.clear();
                                if (k == "ipv4.method" && !v.empty())
                                    sp.ip4Method = v;
                                else if (k == "ipv4.addresses")
                                    sp.addresses = v;
                                else if (k == "ipv4.gateway")
                                    sp.gateway = v;
                                else if (k == "ipv4.dns")
                                    sp.dns = v;
                                else if (k == "connection.interface-name" && sp.device.empty() && !v.empty())
                                    sp.device = v;
                            }
                        }
                    }
                    saved.push_back(std::move(sp));
                }
                ranges::stable_sort(saved, [](const auto &a, const auto &b) {
                    if (a.active != b.active)
                        return a.active;
                    return a.name < b.name;
                });
                n.savedProfiles = std::move(saved);
                profilesDue = now + 15000;
            }
        } else {
            for (const auto &sp : n.savedProfiles)
                if (sp.kind == "wifi")
                    savedWifiNames.push_back(sp.name);
        }

        // Build wiredPorts with carrier + matching profiles
        vector<DeviceState::WiredPort> ports;
        for (const auto &ed : ethDevs) {
            DeviceState::WiredPort port;
            port.device = ed.dev;
            port.state = ed.state;
            port.connected = ed.connected;
            port.managed = ed.state != "unmanaged";
            port.activeConnection = ed.conn == "--" ? "" : ed.conn;
            long long carrier = readIntFile(fs::path("/sys/class/net") / ed.dev / "carrier", -1);
            port.carrier = (carrier == 1) || ed.connected;
            for (const auto &sp : n.savedProfiles) {
                if (sp.kind != "ethernet")
                    continue;
                if (!sp.device.empty() && sp.device != ed.dev)
                    continue;
                DeviceState::WiredProfile wp;
                wp.uuid = sp.uuid;
                wp.name = sp.name;
                wp.device = sp.device;
                wp.ip4Method = sp.ip4Method;
                wp.addresses = sp.addresses;
                wp.gateway = sp.gateway;
                wp.dns = sp.dns;
                wp.active = sp.active && (sp.name == port.activeConnection || sp.device == ed.dev);
                wp.autoconnect = sp.autoconnect;
                port.profiles.push_back(std::move(wp));
            }
            ports.push_back(std::move(port));
        }
        n.wiredPorts = std::move(ports);

        vector<DeviceState::WifiEntry> entries;
        if (wifiAvailable && wifiEnabled) {
            Result listRes = runCommand(
                {"nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY,RATE", "device", "wifi", "list", "--rescan", "no"},
                3000);
            if (listRes.code == 0 && !listRes.timedOut) {
                for (const auto &raw : lines(listRes.out)) {
                    if (raw.empty())
                        continue;
                    auto fields = splitFields(raw, ':', 5);
                    if (fields.size() < 4)
                        continue;
                    string inUse = trim(fields[0]);
                    string ssid = trim(fields[1]);
                    if (ssid.empty())
                        continue;
                    int signal = clamp(int(leadingInt(trim(fields[2]))), 0, 100);
                    string security = trim(fields[3]);
                    string rate = fields.size() >= 5 ? trim(fields[4]) : string{};
                    if (rate == "--")
                        rate.clear();
                    bool secured = !security.empty() && security != "--";
                    bool connected = inUse == "*";
                    auto it = find_if(entries.begin(), entries.end(),
                                      [&](const DeviceState::WifiEntry &e) { return e.ssid == ssid; });
                    if (it == entries.end()) {
                        entries.push_back({ssid, signal, connected, secured, false, rate, security});
                    } else {
                        if (connected) {
                            it->connected = true;
                            it->signal = signal;
                            if (!rate.empty())
                                it->rate = rate;
                        } else if (!it->connected && signal > it->signal) {
                            it->signal = signal;
                            if (!rate.empty())
                                it->rate = rate;
                        }
                        it->secured |= secured;
                    }
                }
            }
            string activeSsid;
            int activeSignal = 0;
            for (auto &entry : entries) {
                if (entry.connected) {
                    if (activeSsid.empty()) {
                        activeSsid = entry.ssid;
                        activeSignal = entry.signal;
                    }
                }
            }
            if (activeSsid.empty() && wifiConnected && !wifiConn.empty()) {
                activeSsid = wifiConn;
                for (auto &entry : entries) {
                    if (entry.ssid == activeSsid) {
                        entry.connected = true;
                        activeSignal = entry.signal;
                        break;
                    }
                }
            }
            n.activeSsid = activeSsid;
            n.signal = wifiConnected ? activeSignal : 0;

            for (auto &entry : entries) {
                for (const auto &name : savedWifiNames) {
                    if (name == entry.ssid || name.starts_with(entry.ssid + " ") ||
                        (entry.connected && name == wifiConn))
                        entry.saved = true;
                }
            }
            stable_sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) {
                if (a.connected != b.connected)
                    return a.connected;
                return a.signal > b.signal;
            });
            if (entries.size() > 16)
                entries.resize(16);
            n.networks = std::move(entries);
        } else {
            n.networks.clear();
            n.activeSsid.clear();
            n.signal = 0;
        }

        // Read IP4.ADDRESS, IP4.GATEWAY, IP4.DNS for active link (precedence: wired w/ gateway > wired > wifi)
        auto readDevIp = [&](const string &dev, string &outIp, string &outGw, vector<string> &outDns) {
            if (dev.empty())
                return;
            Result ipRes =
                runCommand({"nmcli", "-t", "-f", "IP4.ADDRESS,IP4.GATEWAY,IP4.DNS", "device", "show", dev}, 1800);
            if (ipRes.code != 0 || ipRes.timedOut)
                return;
            for (const auto &raw : lines(ipRes.out)) {
                auto pos = raw.find(':');
                if (pos == string::npos)
                    continue;
                string k = trim(raw.substr(0, pos));
                string v = trim(raw.substr(pos + 1));
                if (v.empty() || v == "--")
                    continue;
                if (k.starts_with("IP4.ADDRESS") && outIp.empty()) {
                    auto slash = v.find('/');
                    outIp = slash == string::npos ? v : v.substr(0, slash);
                } else if (k.starts_with("IP4.GATEWAY") && outGw.empty()) {
                    outGw = v;
                } else if (k.starts_with("IP4.DNS")) {
                    if (ranges::find(outDns, v) == outDns.end())
                        outDns.push_back(v);
                }
            }
        };
        string ethIp, ethGw, wifiIp, wifiGw;
        vector<string> ethDns, wifiDns;
        if (ethConnected)
            readDevIp(ethDev, ethIp, ethGw, ethDns);
        if (wifiConnected)
            readDevIp(wifiDev, wifiIp, wifiGw, wifiDns);
        for (auto &port : n.wiredPorts) {
            if (port.device == ethDev && ethConnected) {
                port.ip = ethIp;
                port.gateway = ethGw;
                port.dns = ethDns;
            }
        }
        if (ethConnected && (!ethGw.empty() || !wifiConnected)) {
            n.activeDevice = ethDev;
            n.ip = ethIp;
            n.gateway = ethGw;
            n.dns = ethDns;
        } else if (wifiConnected) {
            n.activeDevice = wifiDev;
            n.ip = wifiIp;
            n.gateway = wifiGw;
            n.dns = wifiDns;
        } else {
            n.activeDevice.clear();
            n.ip.clear();
            n.gateway.clear();
            n.dns.clear();
        }
    }

    void actionWifiToggle() {
        bool target = !state.network.wifiEnabled;
        Result res = runCommand({"nmcli", "radio", "wifi", target ? "on" : "off"}, 5000);
        if (res.code == 0 && !res.timedOut) {
            netActionErr.clear();
            if (!target) {
                wifiScanUntil = 0;
                state.network.scanning = false;
            }
            pollNetwork(nowMs());
        } else {
            netActionErr = mapNetworkError(res, target ? "无法开启 Wi-Fi" : "无法关闭 Wi-Fi");
        }
        publishSnapshot();
    }

    void actionWifiScan() {
        if (!state.network.wifiAvailable) {
            netActionErr = "未检测到无线网卡";
            publishSnapshot();
            return;
        }
        if (!state.network.wifiEnabled) {
            netActionErr = "Wi-Fi 未开启";
            publishSnapshot();
            return;
        }
        netActionErr.clear();
        state.network.scanning = true;
        wifiScanUntil = 0;
        publishSnapshot();
        Result res = runCommand({"nmcli", "device", "wifi", "rescan"}, 6000);
        if (res.code == 0 && !res.timedOut) {
            netActionErr.clear();
            wifiScanUntil = nowMs() + 4000;
            state.network.scanning = true;
        } else {
            wifiScanUntil = 0;
            state.network.scanning = false;
            netActionErr = mapNetworkError(res, "扫描失败");
        }
        publishSnapshot();
    }

    void actionWifiConnect(const string &ssid, const string &password = {}, bool hidden = false) {
        if (ssid.empty()) {
            netActionErr = "未指定无线网络";
            publishSnapshot();
            return;
        }
        netActionErr.clear();
        wifiActionErr.clear();
        wifiActionErrSsid.clear();
        state.network.connecting = true;
        state.network.connectingTo = ssid;
        publishSnapshot();
        vector<string> args = {"nmcli", "device", "wifi", "connect", ssid};
        if (!password.empty()) {
            args.push_back("password");
            args.push_back(password);
        }
        if (hidden) {
            args.push_back("hidden");
            args.push_back("yes");
        }
        Result res = runCommand(args, 25000);
        state.network.connecting = false;
        state.network.connectingTo.clear();
        profilesDue = 0;
        if (res.code == 0 && !res.timedOut) {
            netActionErr.clear();
            wifiActionErr.clear();
            wifiActionErrSsid.clear();
            pollNetwork(nowMs());
        } else {
            string err = mapNetworkError(res, "连接失败");
            netActionErr = err;
            wifiActionErr = err;
            wifiActionErrSsid = ssid;
            pollNetwork(nowMs());
            state.network.connecting = false;
            state.network.connectingTo.clear();
        }
        publishSnapshot();
    }

    void actionWifiForget(const string &ssid) {
        if (ssid.empty())
            return;
        vector<string> uuids;
        for (const auto &sp : state.network.savedProfiles)
            if (sp.kind == "wifi" && (sp.name == ssid || sp.name.starts_with(ssid + " ")))
                uuids.push_back(sp.uuid);
        if (!uuids.empty()) {
            for (const auto &u : uuids)
                runCommand({"nmcli", "connection", "delete", "uuid", u}, 5000);
        } else {
            runCommand({"nmcli", "connection", "delete", "id", ssid}, 5000);
        }
        if (wifiActionErrSsid == ssid) {
            wifiActionErr.clear();
            wifiActionErrSsid.clear();
        }
        profilesDue = 0;
        pollNetwork(nowMs());
        publishSnapshot();
    }

    void actionConnectionToggle(const string &uuid, bool activate) {
        if (uuid.empty())
            return;
        netActionErr.clear();
        Result res = runCommand({"nmcli", "connection", activate ? "up" : "down", "uuid", uuid}, 12000);
        if (res.code != 0 || res.timedOut)
            netActionErr = mapNetworkError(res, activate ? "激活配置失败" : "断开配置失败");
        profilesDue = 0;
        pollNetwork(nowMs());
        publishSnapshot();
    }

    void actionProfileUpdate(const string &uuid, bool autoconnect, const vector<string> &fields) {
        if (uuid.empty() || fields.size() < 4)
            return;
        const string &method = fields[0];
        const string &addrs = fields[1];
        const string &gw = fields[2];
        const string &dns = fields[3];
        vector<string> args = {"nmcli", "connection", "modify", "uuid", uuid,
                               "connection.autoconnect", autoconnect ? "yes" : "no",
                               "ipv4.method", method == "manual" ? "manual" : "auto"};
        if (method == "manual") {
            args.push_back("ipv4.addresses");
            args.push_back(addrs);
            args.push_back("ipv4.gateway");
            args.push_back(gw);
            args.push_back("ipv4.dns");
            args.push_back(dns);
        } else {
            args.push_back("ipv4.addresses");
            args.push_back("");
            args.push_back("ipv4.gateway");
            args.push_back("");
            args.push_back("ipv4.dns");
            args.push_back(dns);
        }
        Result res = runCommand(args, 8000);
        if (res.code != 0 || res.timedOut)
            netActionErr = mapNetworkError(res, "保存网络配置失败");
        else
            netActionErr.clear();
        profilesDue = 0;
        pollNetwork(nowMs());
        publishSnapshot();
    }

    void actionProfileDelete(const string &uuid) {
        if (uuid.empty())
            return;
        Result res = runCommand({"nmcli", "connection", "delete", "uuid", uuid}, 6000);
        if (res.code != 0 || res.timedOut)
            netActionErr = mapNetworkError(res, "删除网络配置失败");
        else
            netActionErr.clear();
        profilesDue = 0;
        pollNetwork(nowMs());
        publishSnapshot();
    }

    void actionWifiDisconnect(const string &ssid) {
        vector<string> args;
        if (!activeWifiDevice.empty())
            args = {"nmcli", "device", "disconnect", activeWifiDevice};
        else if (!ssid.empty())
            args = {"nmcli", "connection", "down", "id", ssid};
        else {
            netActionErr = "未连接无线网络";
            publishSnapshot();
            return;
        }
        netActionErr.clear();
        state.network.connecting = false;
        state.network.connectingTo.clear();
        publishSnapshot();
        Result res = runCommand(args, 8000);
        if (res.code == 0 && !res.timedOut) {
            netActionErr.clear();
            pollNetwork(nowMs());
        } else {
            netActionErr = mapNetworkError(res, "断开连接失败");
            pollNetwork(nowMs());
            state.network.connecting = false;
            state.network.connectingTo.clear();
        }
        publishSnapshot();
    }

    string mapBluetoothError(int code, const string &raw, string_view fallback) {
        string detail = cleanDetail(raw);
        string low = lower(detail);
        if (code == 127 || low.find("failed to connect to bus") != string::npos ||
            low.find("not provided") != string::npos || low.find("service") != string::npos ||
            low.find("dbus") != string::npos)
            return "蓝牙服务不可用";
        if (low.find("notauthorized") != string::npos || low.find("not authorized") != string::npos ||
            low.find("access denied") != string::npos || low.find("permission") != string::npos ||
            low.find("not permitted") != string::npos)
            return "无权限管理蓝牙";
        if (low.find("not ready") != string::npos || low.find("notready") != string::npos)
            return "蓝牙适配器未就绪";
        if (low.find("no default controller") != string::npos || low.find("no controller") != string::npos)
            return "未检测到蓝牙适配器";
        if (low.find("already connected") != string::npos)
            return "设备已连接";
        if (low.find("not available") != string::npos)
            return "设备不可用";
        if (!detail.empty())
            return detail;
        return string(fallback);
    }

    void refreshBluetoothDevices(long long now) {
        auto &bt = state.bluetooth;
        Result devRes = runCommand({"bluetoothctl", "devices"}, 2500);
        if (devRes.code != 0 || devRes.timedOut)
            return;
        vector<DeviceState::BtDevice> out;
        for (const auto &raw : lines(devRes.out)) {
            string text = trim(raw);
            if (!text.starts_with("Device "))
                continue;
            string rest = text.substr(7);
            auto space = rest.find(' ');
            string address = space == string::npos ? trim(rest) : trim(rest.substr(0, space));
            string name = space == string::npos ? string{} : trim(rest.substr(space + 1));
            if (address.empty())
                continue;
            DeviceState::BtDevice device;
            device.address = address;
            device.name = name;
            Result info = runCommand({"bluetoothctl", "info", address}, 1500);
            if (info.code == 0 && !info.timedOut) {
                for (const auto &item : lines(info.out)) {
                    string entry = trim(item);
                    auto pos = entry.find(':');
                    if (pos == string::npos)
                        continue;
                    string key = trim(entry.substr(0, pos));
                    string value = trim(entry.substr(pos + 1));
                    if (key == "Name") {
                        if (!value.empty())
                            device.name = value;
                    } else if (key == "Alias") {
                        if (!value.empty())
                            device.alias = value;
                    } else if (key == "Paired") {
                        device.paired = lower(value) == "yes";
                    } else if (key == "Trusted") {
                        device.trusted = lower(value) == "yes";
                    } else if (key == "Blocked") {
                        device.blocked = lower(value) == "yes";
                    } else if (key == "Connected") {
                        device.connected = lower(value) == "yes";
                    } else if (key == "Battery Percentage") {
                        device.battery = parseBatteryValue(value);
                    } else if (key == "RSSI") {
                        device.rssi = parseRssiValue(value);
                    }
                }
            }
            if (!device.alias.empty() && device.alias != device.address)
                device.name = device.alias;
            out.push_back(std::move(device));
            if (out.size() >= 24)
                break;
        }
        stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) {
            if (a.connected != b.connected)
                return a.connected;
            if (a.paired != b.paired)
                return a.paired;
            if (a.rssi != b.rssi)
                return a.rssi > b.rssi;
            if (a.name != b.name)
                return a.name < b.name;
            return a.address < b.address;
        });
        if (out.size() > 16)
            out.resize(16);
        bt.devices = std::move(out);
        btDevicesDue = now + 5000;
    }

    void pollBluetooth(long long now) {
        auto &bt = state.bluetooth;
        bt.known = true;
        bt.blocked = false;
        Result rfRes = runCommand({"rfkill", "list", "bluetooth"}, 1200);
        if (rfRes.code == 0 && !rfRes.timedOut) {
            string low = lower(rfRes.out);
            bt.blocked = low.find("soft blocked: yes") != string::npos ||
                         low.find("hard blocked: yes") != string::npos;
        }
        Result res = runCommand({"bluetoothctl", "show"}, 2500);
        if (res.timedOut || res.code != 0 || res.out.find("Controller") == string::npos) {
            string detail = cleanDetail(res.err.empty() ? res.out : res.err);
            if (res.timedOut)
                btReadErr = "读取蓝牙状态超时";
            else if (res.code == 127)
                btReadErr = "bluetoothctl 不可用";
            else if (containsI(detail, "no default controller") || containsI(detail, "no controller"))
                btReadErr = "未检测到蓝牙适配器";
            else if (containsI(detail, "failed to connect to bus") || containsI(detail, "not provided") ||
                     containsI(detail, "service") || containsI(detail, "dbus"))
                btReadErr = "蓝牙服务不可用";
            else
                btReadErr = detail.empty() ? "未检测到蓝牙适配器" : detail;
            bt.available = false;
            bt.enabled = false;
            bt.discoverable = false;
            bt.scanning = false;
            bt.devices.clear();
            btScanUntil = 0;
            stopChild(scanChild);
            return;
        }
        btReadErr.clear();
        bt.available = true;
        bt.adapterPath = "/org/bluez/hci0";
        bool powered = false, discovering = false, discoverable = false;
        for (const auto &raw : lines(res.out)) {
            string text = trim(raw);
            auto pos = text.find(':');
            if (pos == string::npos)
                continue;
            string key = lower(trim(text.substr(0, pos)));
            string value = lower(trim(text.substr(pos + 1)));
            if (key == "powered")
                powered = value == "yes";
            if (key == "discovering")
                discovering = value == "yes";
            if (key == "discoverable")
                discoverable = value == "yes";
        }
        bt.enabled = powered;
        bt.discoverable = powered && discoverable;
        if (!powered) {
            btScanUntil = 0;
            state.bluetooth.scanning = false;
            stopChild(scanChild);
            bt.devices.clear();
            return;
        }
        bt.scanning = (now < btScanUntil) || discovering;
        if (btDevicesDue == 0 || now >= btDevicesDue)
            refreshBluetoothDevices(now);
    }

    void actionBtToggle() {
        if (!state.bluetooth.available) {
            btActionErr = "未检测到蓝牙适配器";
            publishSnapshot();
            return;
        }
        bool target = !state.bluetooth.enabled;
        Result res = runCommand({"bluetoothctl", "power", target ? "on" : "off"}, 5000);
        if (res.code == 0 && !res.timedOut) {
            btActionErr.clear();
            if (!target) {
                btScanUntil = 0;
                stopChild(scanChild);
            }
            btDevicesDue = 0;
            pollBluetooth(nowMs());
        } else {
            if (res.timedOut)
                btActionErr = "操作超时";
            else
                btActionErr = mapBluetoothError(res.code, res.err.empty() ? res.out : res.err,
                                                target ? "无法开启蓝牙" : "无法关闭蓝牙");
            pollBluetooth(nowMs());
        }
        publishSnapshot();
    }

    void actionBtScan() {
        if (!state.bluetooth.available) {
            btActionErr = "未检测到蓝牙适配器";
            publishSnapshot();
            return;
        }
        if (!state.bluetooth.enabled) {
            btActionErr = "请先开启蓝牙";
            publishSnapshot();
            return;
        }
        stopChild(scanChild);
        btActionErr.clear();
        btScanUntil = nowMs() + 8000;
        state.bluetooth.scanning = true;
        publishSnapshot();
        scanChild = startChild({"bluetoothctl", "--timeout", "8", "scan", "on"}, true);
        if (scanChild.pid <= 0) {
            btScanUntil = 0;
            state.bluetooth.scanning = false;
            btActionErr = "无法启动蓝牙扫描";
            publishSnapshot();
        }
    }

    void actionBtDevice(const string &address) {
        if (address.empty())
            return;
        auto it = find_if(state.bluetooth.devices.begin(), state.bluetooth.devices.end(),
                          [&](const auto &d) { return d.address == address; });
        if (it == state.bluetooth.devices.end()) {
            btActionErr = "未找到蓝牙设备";
            publishSnapshot();
            return;
        }
        bool disconnect = it->connected;
        btActionErr.clear();
        for (auto &d : state.bluetooth.devices)
            if (d.address == address)
                d.busy = true;
        publishSnapshot();
        Result res = runCommand({"bluetoothctl", disconnect ? "disconnect" : "connect", address}, 12000);
        for (auto &d : state.bluetooth.devices)
            if (d.address == address)
                d.busy = false;
        if (res.code == 0 && !res.timedOut) {
            btActionErr.clear();
        } else if (res.timedOut) {
            btActionErr = "操作超时";
        } else {
            btActionErr = mapBluetoothError(res.code, res.err.empty() ? res.out : res.err,
                                            disconnect ? "断开蓝牙设备失败" : "连接蓝牙设备失败");
        }
        btDevicesDue = 0;
        pollBluetooth(nowMs());
        publishSnapshot();
    }

    void collectChildren(long long now) {
        if (scanChild.pid > 0 || scanChild.exited) {
            pollChild(scanChild);
            if (scanChild.exited && scanChild.pid < 0) {
                if (scanChild.code != 0 && now < btScanUntil) {
                    btScanUntil = 0;
                    state.bluetooth.scanning = false;
                    btActionErr = mapBluetoothError(scanChild.code, scanChild.err, "蓝牙扫描失败");
                    btDevicesDue = 0;
                }
                scanChild = Child{};
            }
        }
    }

    void expireScans(long long now) {
        if (wifiScanUntil && now >= wifiScanUntil) {
            wifiScanUntil = 0;
            state.network.scanning = false;
            nextPoll = now;
        }
        if (btScanUntil && now >= btScanUntil) {
            btScanUntil = 0;
            state.bluetooth.scanning = false;
            stopChild(scanChild);
            btDevicesDue = 0;
            nextPoll = now;
        }
    }

    void pollAll(long long now) {
        pollBrightness();
        pollBattery();
        pollNetwork(now);
        pollBluetooth(now);
    }

    void actionBtPair(const string &address) {
        if (address.empty())
            return;
        btActionErr.clear();
        for (auto &d : state.bluetooth.devices)
            if (d.address == address)
                d.busy = true;
        publishSnapshot();
        Result res = runCommand({"bluetoothctl", "pair", address}, 15000);
        if (res.code == 0 && !res.timedOut)
            runCommand({"bluetoothctl", "connect", address}, 10000);
        for (auto &d : state.bluetooth.devices)
            if (d.address == address)
                d.busy = false;
        if (res.code != 0 || res.timedOut)
            btActionErr = res.timedOut ? "配对超时"
                                       : mapBluetoothError(res.code, res.err.empty() ? res.out : res.err, "配对失败");
        btDevicesDue = 0;
        pollBluetooth(nowMs());
        publishSnapshot();
    }

    void actionBtDiscoverable(bool enabled) {
        if (!state.bluetooth.available)
            return;
        Result res = runCommand({"bluetoothctl", "discoverable", enabled ? "on" : "off"}, 4000);
        if (res.code != 0 || res.timedOut)
            btActionErr = mapBluetoothError(res.code, res.err.empty() ? res.out : res.err, "切换可被发现失败");
        else
            btActionErr.clear();
        pollBluetooth(nowMs());
        publishSnapshot();
    }

    void actionBtTrusted(const string &address, bool trusted) {
        if (address.empty())
            return;
        Result res = runCommand({"bluetoothctl", trusted ? "trust" : "untrust", address}, 5000);
        if (res.code != 0 || res.timedOut)
            btActionErr = mapBluetoothError(res.code, res.err.empty() ? res.out : res.err, "更新信任状态失败");
        else
            btActionErr.clear();
        btDevicesDue = 0;
        pollBluetooth(nowMs());
        publishSnapshot();
    }

    void actionBtBlocked(const string &address, bool blocked) {
        if (address.empty())
            return;
        Result res = runCommand({"bluetoothctl", blocked ? "block" : "unblock", address}, 5000);
        if (res.code != 0 || res.timedOut)
            btActionErr = mapBluetoothError(res.code, res.err.empty() ? res.out : res.err, "更新屏蔽状态失败");
        else
            btActionErr.clear();
        btDevicesDue = 0;
        pollBluetooth(nowMs());
        publishSnapshot();
    }

    void actionBtAlias(const string &address, const string &alias) {
        if (address.empty())
            return;
        string path = btDevicePath(state.bluetooth.adapterPath, address);
        Result res = runCommand({"busctl", "--system", "set-property", "org.bluez", path, "org.bluez.Device1", "Alias",
                                 "s", alias},
                                4000);
        if (res.code != 0 || res.timedOut)
            btActionErr = mapBluetoothError(res.code, res.err.empty() ? res.out : res.err, "修改设备别名失败");
        else
            btActionErr.clear();
        btDevicesDue = 0;
        pollBluetooth(nowMs());
        publishSnapshot();
    }

    void actionBtForget(const string &address) {
        if (address.empty())
            return;
        Result res = runCommand({"bluetoothctl", "remove", address}, 6000);
        if (res.code != 0 || res.timedOut)
            btActionErr = mapBluetoothError(res.code, res.err.empty() ? res.out : res.err, "移除设备失败");
        else
            btActionErr.clear();
        btDevicesDue = 0;
        pollBluetooth(nowMs());
        publishSnapshot();
    }

    void handle(const Command &command) {
        switch (command.action) {
        case Action::Refresh:
            nextPoll = 0;
            break;
        case Action::Brightness:
            actionBrightness(command.value);
            break;
        case Action::Lid:
            actionLidToggle();
            break;
        case Action::BatteryRefreshDetails:
            pollBatteryDetails(true);
            publishSnapshot();
            break;
        case Action::BatteryHistorySpan:
            state.battery.historySpanSec = max(3600, command.value);
            pollBatteryHistory();
            publishSnapshot();
            break;
        case Action::ChargeThresholdSet:
            actionChargeThresholdSet(command.value != 0);
            break;
        case Action::ChargeLimitSet:
            actionChargeLimitSet(command.value);
            break;
        case Action::ToggleFullOnce:
            state.battery.fullOnce = !state.battery.fullOnce;
            applyChargeLimitManagement();
            publishSnapshot();
            break;
        case Action::PowerProfileSet:
            actionPowerProfileSet(command.arg);
            break;
        case Action::PowerKeepOnRebootSet:
            actionPowerKeepOnRebootSet(command.value != 0);
            break;
        case Action::SyncPowerSettings:
            actionSyncPowerSettings();
            break;
        case Action::OutputsChanged:
            if (lidDesiredEnabled && lidClosed) {
                applyLidScreenPolicy();
                publishSnapshot();
            }
            break;
        case Action::WifiToggle:
            actionWifiToggle();
            break;
        case Action::WifiScan:
            actionWifiScan();
            break;
        case Action::WifiConnect:
            actionWifiConnect(command.arg, command.extra, command.value != 0);
            break;
        case Action::WifiDisconnect:
            actionWifiDisconnect(command.arg);
            break;
        case Action::WifiForget:
            actionWifiForget(command.arg);
            break;
        case Action::WifiClearError:
            wifiActionErr.clear();
            wifiActionErrSsid.clear();
            publishSnapshot();
            break;
        case Action::ConnectionToggle:
            actionConnectionToggle(command.arg, command.value != 0);
            break;
        case Action::ProfileUpdate:
            actionProfileUpdate(command.arg, command.value != 0, command.more);
            break;
        case Action::ProfileDelete:
            actionProfileDelete(command.arg);
            break;
        case Action::BtToggle:
            actionBtToggle();
            break;
        case Action::BtScan:
            actionBtScan();
            break;
        case Action::BtDevice:
            actionBtDevice(command.arg);
            break;
        case Action::BtPair:
            actionBtPair(command.arg);
            break;
        case Action::BtDiscoverable:
            actionBtDiscoverable(command.value != 0);
            break;
        case Action::BtTrusted:
            actionBtTrusted(command.arg, command.value != 0);
            break;
        case Action::BtBlocked:
            actionBtBlocked(command.arg, command.value != 0);
            break;
        case Action::BtAlias:
            actionBtAlias(command.arg, command.extra);
            break;
        case Action::BtForget:
            actionBtForget(command.arg);
            break;
        }
    }

    void run(stop_token stop) {
        nextPoll = 0;
        nextLidPoll = 0;
        while (!stop.stop_requested()) {
            long long now = nowMs();
            collectChildren(now);
            vector<Command> pending;
            {
                lock_guard lock(mailbox);
                pending.swap(commands);
            }
            for (const auto &command : pending) {
                if (stop.stop_requested())
                    break;
                handle(command);
                collectChildren(nowMs());
            }
            now = nowMs();
            expireScans(now);
            if (now >= nextPoll) {
                pollAll(now);
                nextPoll = now + 2500;
                nextLidPoll = now + 500;
            } else if (now >= nextLidPoll) {
                syncLidInhibitor();
                nextLidPoll = now + 500;
            }
            publishSnapshot();
            long long waitUntil = nextPoll;
            if (state.battery.lidAvailable && nextLidPoll < waitUntil)
                waitUntil = nextLidPoll;
            if (wifiScanUntil > 0 && wifiScanUntil < waitUntil)
                waitUntil = wifiScanUntil;
            if (btScanUntil > 0 && btScanUntil < waitUntil)
                waitUntil = btScanUntil;
            if (btDevicesDue > 0 && btDevicesDue < waitUntil)
                waitUntil = btDevicesDue;
            long long remain = max<long long>(1, waitUntil - nowMs());
            long long cap = scanChild.pid > 0 ? 300 : (state.battery.lidAvailable ? 500 : 2000);
            pollfd p{wake, POLLIN, 0};
            int polled = poll(&p, 1, int(min<long long>(remain, cap)));
            if (polled > 0 && (p.revents & POLLIN))
                consumeFd(wake);
        }
        stopChild(scanChild);
        stopChild(lidChild);
    }
};

Devices::Devices(int brightnessStep) : backend(make_unique<Backend>(brightnessStep)) {
    if (backend->ready < 0 || backend->wake < 0)
        return;
    try {
        backend->worker = jthread([b = backend.get()](stop_token stop) { b->run(stop); });
        fd = backend->ready;
    } catch (const system_error &error) {
        fprintf(stderr, "event=devices_unavailable error=%s\n", error.what());
    }
}

Devices::~Devices() = default;

void Devices::drain() {
    if (fd < 0)
        return;
    consumeFd(fd);
    optional<Backend::Snapshot> next;
    {
        lock_guard lock(backend->mailbox);
        next.swap(backend->latest);
    }
    if (!next)
        return;
    if (backend->displayed == next->generation && state == next->state)
        return;
    backend->displayed = next->generation;
    state = std::move(next->state);
    ++revision;
}

void Devices::setBrightness(int percent) { backend->send(Backend::Action::Brightness, {}, percent); }
void Devices::toggleLid() { backend->send(Backend::Action::Lid); }
void Devices::refreshBatteryDetails() { backend->send(Backend::Action::BatteryRefreshDetails); }
void Devices::setBatteryHistorySpan(int seconds) { backend->send(Backend::Action::BatteryHistorySpan, {}, seconds); }
void Devices::setChargeThresholdEnabled(bool enabled) {
    backend->send(Backend::Action::ChargeThresholdSet, {}, enabled ? 1 : 0);
}
void Devices::setChargeLimitPercent(int percent) { backend->send(Backend::Action::ChargeLimitSet, {}, percent); }
void Devices::toggleFullOnce() { backend->send(Backend::Action::ToggleFullOnce); }
void Devices::setPowerProfile(string profile) { backend->send(Backend::Action::PowerProfileSet, std::move(profile)); }
void Devices::setPowerKeepOnReboot(bool keep) {
    backend->send(Backend::Action::PowerKeepOnRebootSet, {}, keep ? 1 : 0);
}
void Devices::syncPowerSettings() { backend->send(Backend::Action::SyncPowerSettings); }
void Devices::notifyOutputsChanged() { backend->send(Backend::Action::OutputsChanged); }

void Devices::toggleWifi() { backend->send(Backend::Action::WifiToggle); }
void Devices::scanWifi() { backend->send(Backend::Action::WifiScan); }
void Devices::connectWifi(string ssid, string password, bool hidden) {
    backend->send(Backend::Action::WifiConnect, std::move(ssid), hidden ? 1 : 0, std::move(password));
}
void Devices::disconnectWifi(string ssid) { backend->send(Backend::Action::WifiDisconnect, std::move(ssid)); }
void Devices::forgetWifi(string ssid) { backend->send(Backend::Action::WifiForget, std::move(ssid)); }
void Devices::clearWifiError() { backend->send(Backend::Action::WifiClearError); }
void Devices::toggleConnection(string uuid, bool activate) {
    backend->send(Backend::Action::ConnectionToggle, std::move(uuid), activate ? 1 : 0);
}
void Devices::updateProfile(string uuid, bool autoconnect, string ip4Method, string addresses, string gateway,
                            string dns) {
    backend->send(Backend::Action::ProfileUpdate, std::move(uuid), autoconnect ? 1 : 0, {},
                  {std::move(ip4Method), std::move(addresses), std::move(gateway), std::move(dns)});
}
void Devices::deleteProfile(string uuid) { backend->send(Backend::Action::ProfileDelete, std::move(uuid)); }

void Devices::toggleBluetooth() { backend->send(Backend::Action::BtToggle); }
void Devices::scanBluetooth() { backend->send(Backend::Action::BtScan); }
void Devices::toggleBluetoothDevice(string address) { backend->send(Backend::Action::BtDevice, std::move(address)); }
void Devices::pairBluetoothDevice(string address) { backend->send(Backend::Action::BtPair, std::move(address)); }
void Devices::setBluetoothDiscoverable(bool enabled) {
    backend->send(Backend::Action::BtDiscoverable, {}, enabled ? 1 : 0);
}
void Devices::setBluetoothTrusted(string address, bool trusted) {
    backend->send(Backend::Action::BtTrusted, std::move(address), trusted ? 1 : 0);
}
void Devices::setBluetoothBlocked(string address, bool blocked) {
    backend->send(Backend::Action::BtBlocked, std::move(address), blocked ? 1 : 0);
}
void Devices::setBluetoothAlias(string address, string alias) {
    backend->send(Backend::Action::BtAlias, std::move(address), 0, std::move(alias));
}
void Devices::forgetBluetoothDevice(string address) { backend->send(Backend::Action::BtForget, std::move(address)); }
