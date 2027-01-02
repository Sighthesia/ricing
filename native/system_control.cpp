#include "system_control.h"
#include "shortcut_parser.h"
#include <algorithm>
#include <utility>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <nlohmann/json.hpp>
#include <regex>
#include <set>
#include <sstream>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>

using namespace std;
namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

constexpr int kDisplayRollbackSeconds = 10;

long long monoNowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

string trim(string_view sv) {
    size_t a = 0, b = sv.size();
    while (a < b && isspace(static_cast<unsigned char>(sv[a])))
        ++a;
    while (b > a && isspace(static_cast<unsigned char>(sv[b - 1])))
        --b;
    return string(sv.substr(a, b - a));
}

string toLower(string_view sv) {
    string out;
    out.reserve(sv.size());
    for (char c : sv)
        out.push_back(static_cast<char>(tolower(static_cast<unsigned char>(c))));
    return out;
}

vector<string> splitChar(string_view sv, char sep) {
    vector<string> parts;
    size_t start = 0;
    while (start <= sv.size()) {
        size_t pos = sv.find(sep, start);
        if (pos == string_view::npos) {
            string p = trim(sv.substr(start));
            if (!p.empty())
                parts.push_back(std::move(p));
            break;
        }
        string p = trim(sv.substr(start, pos - start));
        if (!p.empty())
            parts.push_back(std::move(p));
        start = pos + 1;
    }
    return parts;
}

fs::path xdgConfigHome() {
    if (const char *v = getenv("XDG_CONFIG_HOME"); v && *v)
        return fs::path(v);
    if (const char *h = getenv("HOME"); h && *h)
        return fs::path(h) / ".config";
    return fs::path("/tmp");
}

fs::path portalConfPath() {
    return xdgConfigHome() / "xdg-desktop-portal" / "niri-portals.conf";
}

fs::path portalBackupPath() {
    return xdgConfigHome() / "xdg-desktop-portal" / "niri-portals.conf.afloat-bak";
}

fs::path niriDir() {
    return xdgConfigHome() / "niri";
}

fs::path niriConfigPath() {
    return niriDir() / "config.kdl";
}

fs::path managedNiriKdlPath() {
    return niriDir() / "afloat-system.kdl";
}

string readTextFile(const fs::path &p) {
    ifstream in(p, ios::binary);
    if (!in)
        return {};
    ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool writeTextAtomic(const fs::path &p, const string &content, string &err) {
    error_code ec;
    fs::create_directories(p.parent_path(), ec);
    if (ec) {
        err = "无法创建目录: " + p.parent_path().string();
        return false;
    }
    fs::path tmp = p;
    tmp += ".afloat-tmp";
    {
        ofstream out(tmp, ios::binary | ios::trunc);
        if (!out) {
            err = "无法写入临时文件: " + tmp.string();
            return false;
        }
        out.write(content.data(), static_cast<streamsize>(content.size()));
        out.flush();
        if (!out) {
            err = "写入临时文件失败: " + tmp.string();
            return false;
        }
    }
    fs::rename(tmp, p, ec);
    if (ec) {
        fs::remove(tmp, ec);
        err = "原子替换失败: " + p.string();
        return false;
    }
    return true;
}

string resolveNiriSocket() {
    if (const char *env = getenv("NIRI_SOCKET"); env && *env && fs::exists(env))
        return env;
    const string runDir = "/run/user/" + to_string(getuid());
    error_code ec;
    fs::path newest;
    fs::file_time_type newestTime{};
    for (const auto &entry : fs::directory_iterator(runDir, ec)) {
        const string name = entry.path().filename().string();
        if (name.starts_with("niri.") && name.ends_with(".sock")) {
            auto t = entry.last_write_time(ec);
            if (!ec && (newest.empty() || t > newestTime)) {
                newest = entry.path();
                newestTime = t;
            }
        }
    }
    return newest.string();
}

struct CmdResult {
    int exitCode = -1;
    string out;
    string err;
};

CmdResult runSubprocess(const vector<string> &argv, bool withNiriSocket = false) {
    CmdResult res;
    if (argv.empty())
        return res;
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (pipe2(outPipe, O_CLOEXEC) != 0)
        return res;
    if (pipe2(errPipe, O_CLOEXEC) != 0) {
        close(outPipe[0]);
        close(outPipe[1]);
        return res;
    }
    const string sock = withNiriSocket ? resolveNiriSocket() : string{};
    pid_t pid = fork();
    if (pid < 0) {
        close(outPipe[0]);
        close(outPipe[1]);
        close(errPipe[0]);
        close(errPipe[1]);
        return res;
    }
    if (pid == 0) {
        dup2(outPipe[1], STDOUT_FILENO);
        dup2(errPipe[1], STDERR_FILENO);
        close(outPipe[0]);
        close(outPipe[1]);
        close(errPipe[0]);
        close(errPipe[1]);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            close(devnull);
        }
        if (withNiriSocket && !sock.empty())
            setenv("NIRI_SOCKET", sock.c_str(), 1);
        vector<char *> cargv;
        cargv.reserve(argv.size() + 1);
        for (const auto &a : argv)
            cargv.push_back(const_cast<char *>(a.c_str()));
        cargv.push_back(nullptr);
        execvp(cargv[0], cargv.data());
        _exit(127);
    }
    close(outPipe[1]);
    close(errPipe[1]);

    auto drainPipe = [](int fd, string &dst) {
        char buf[4096];
        for (;;) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n > 0)
                dst.append(buf, static_cast<size_t>(n));
            else if (n == 0 || (n < 0 && errno != EINTR))
                break;
        }
    };
    drainPipe(outPipe[0], res.out);
    drainPipe(errPipe[0], res.err);
    close(outPipe[0]);
    close(errPipe[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status))
        res.exitCode = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        res.exitCode = 128 + WTERMSIG(status);
    return res;
}

string normalizeTransformFromJson(string_view raw) {
    const string low = toLower(raw);
    if (low == "normal") return "normal";
    if (low == "90") return "90";
    if (low == "180") return "180";
    if (low == "270") return "270";
    if (low == "flipped") return "flipped";
    if (low == "flipped90" || low == "flipped-90") return "flipped-90";
    if (low == "flipped180" || low == "flipped-180") return "flipped-180";
    if (low == "flipped270" || low == "flipped-270") return "flipped-270";
    return "normal";
}

bool sameDisplay(const NiriOutputInfo &expected, const NiriOutputInfo &actual) {
    return expected.name == actual.name && expected.make == actual.make && expected.model == actual.model &&
           expected.modes == actual.modes;
}

// Niri may acknowledge a request without applying it. A mode index only has
// meaning against the same mode list; an automatic mode accepts any selection.
bool outputsMatch(const vector<NiriOutputInfo> &expected, const SystemSnapshot &live) {
    if (ranges::none_of(live.outputs, &NiriOutputInfo::enabled))
        return false;
    for (const auto &out : expected) {
        auto it = ranges::find(live.outputs, out.name, &NiriOutputInfo::name);
        if (it == live.outputs.end() || !sameDisplay(out, *it) || it->enabled != out.enabled)
            return false;
        if (!out.enabled)
            continue;
        if ((out.currentMode >= 0 && (out.currentMode >= int(out.modes.size()) || it->currentMode != out.currentMode)) ||
            it->transform != out.transform || it->logicalX != out.logicalX || it->logicalY != out.logicalY ||
            !isfinite(it->scale) || !isfinite(out.scale) || abs(it->scale - out.scale) > .01 ||
            it->vrrSupported != out.vrrSupported || it->vrrEnabled != out.vrrEnabled)
            return false;
    }
    return true;
}

string formatDoubleCompact(double v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.2f", v);
    string s(buf);
    while (s.size() > 1 && s.find('.') != string::npos && s.back() == '0')
        s.pop_back();
    if (!s.empty() && s.back() == '.')
        s.pop_back();
    return s;
}

// Strip single-line `//` comments outside quotes for lightweight KDL value scanning.
string stripKdlLineComment(string_view line) {
    bool inStr = false;
    bool esc = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (inStr) {
            if (esc)
                esc = false;
            else if (c == '\\')
                esc = true;
            else if (c == '"')
                inStr = false;
        } else {
            if (c == '"')
                inStr = true;
            else if (c == '/' && i + 1 < line.size() && line[i + 1] == '/')
                return string(line.substr(0, i));
        }
    }
    return string(line);
}

void parseInputKdlText(const string &text, NiriInputState &st) {
    // Track brace nesting path: input -> keyboard / touchpad / mouse
    vector<string> stack;
    istringstream iss(text);
    string rawLine;
    while (getline(iss, rawLine)) {
        string line = trim(stripKdlLineComment(rawLine));
        if (line.empty() || line.starts_with("/-"))
            continue;
        // Handle simple closing brace
        if (line == "}") {
            if (!stack.empty())
                stack.pop_back();
            continue;
        }
        bool opens = line.find('{') != string::npos;
        bool closes = line.find('}') != string::npos;
        if (opens && !closes) {
            string head = trim(line.substr(0, line.find('{')));
            stack.push_back(head);
            continue;
        }
        // Single-line block or leaf statement
        string ctx = stack.empty() ? string{} : stack.back();
        if (ctx == "keyboard") {
            int iv = 0;
            if (sscanf(line.c_str(), "repeat-delay %d", &iv) == 1)
                st.repeatDelay = clamp(iv, 100, 1000);
            else if (sscanf(line.c_str(), "repeat-rate %d", &iv) == 1)
                st.repeatRate = clamp(iv, 10, 100);
            else if (line == "numlock")
                st.numlock = true;
        } else if (ctx == "touchpad") {
            double dv = 0.0;
            if (line == "tap")
                st.touchpadTap = true;
            else if (line == "natural-scroll")
                st.touchpadNaturalScroll = true;
            else if (line == "dwt")
                st.touchpadDwt = true;
            else if (line == "disabled-on-external-mouse")
                st.touchpadDisabledOnExternalMouse = true;
            else if (sscanf(line.c_str(), "accel-speed %lf", &dv) == 1)
                st.touchpadAccelSpeed = clamp(dv, -1.0, 1.0);
            else if (line.find("accel-profile") == 0) {
                if (line.find("flat") != string::npos)
                    st.touchpadAccelProfile = "flat";
                else if (line.find("adaptive") != string::npos)
                    st.touchpadAccelProfile = "adaptive";
            }
        } else if (ctx == "mouse") {
            double dv = 0.0;
            if (line == "natural-scroll")
                st.mouseNaturalScroll = true;
            else if (sscanf(line.c_str(), "accel-speed %lf", &dv) == 1)
                st.mouseAccelSpeed = clamp(dv, -1.0, 1.0);
            else if (line.find("accel-profile") == 0) {
                if (line.find("flat") != string::npos)
                    st.mouseAccelProfile = "flat";
                else if (line.find("adaptive") != string::npos)
                    st.mouseAccelProfile = "adaptive";
            }
        } else if (ctx == "input") {
            if (line.starts_with("focus-follows-mouse"))
                st.focusFollowsMouse = true;
        } else if (ctx == "cursor") {
            int iv = 0;
            if (sscanf(line.c_str(), "xcursor-size %d", &iv) == 1)
                st.cursorSize = clamp(iv, 16, 64);
            else if (line.starts_with("xcursor-theme")) {
                size_t q1 = line.find('"');
                size_t q2 = (q1 != string::npos) ? line.find('"', q1 + 1) : string::npos;
                if (q1 != string::npos && q2 != string::npos && q2 > q1 + 1)
                    st.cursorTheme = line.substr(q1 + 1, q2 - q1 - 1);
            }
        }
        if (closes && !opens && !stack.empty())
            stack.pop_back();
    }
}

void parseLayoutKdlText(const string &text, NiriLayoutState &st) {
    vector<string> stack;
    istringstream iss(text);
    string rawLine;
    while (getline(iss, rawLine)) {
        string line = trim(stripKdlLineComment(rawLine));
        if (line.empty() || line.starts_with("/-"))
            continue;
        if (line == "}") {
            if (!stack.empty())
                stack.pop_back();
            continue;
        }
        bool opens = line.find('{') != string::npos;
        bool closes = line.find('}') != string::npos;
        if (opens && !closes) {
            string head = trim(line.substr(0, line.find('{')));
            stack.push_back(head);
            continue;
        }
        string ctx = stack.empty() ? string{} : stack.back();
        int iv = 0;
        if (ctx == "layout") {
            if (sscanf(line.c_str(), "gaps %d", &iv) == 1)
                st.gaps = clamp(iv, 0, 64);
            else if (line.starts_with("center-focused-column")) {
                if (line.find("always") != string::npos)
                    st.centerFocusedColumn = "always";
                else if (line.find("on-overflow") != string::npos)
                    st.centerFocusedColumn = "on-overflow";
                else if (line.find("never") != string::npos)
                    st.centerFocusedColumn = "never";
            }
        } else if (ctx == "focus-ring") {
            if (line == "off")
                st.focusRingEnabled = false;
            else if (line == "on")
                st.focusRingEnabled = true;
            else if (sscanf(line.c_str(), "width %d", &iv) == 1)
                st.focusRingWidth = clamp(iv, 1, 16);
        } else if (ctx == "border") {
            if (line == "off")
                st.borderEnabled = false;
            else if (line == "on")
                st.borderEnabled = true;
            else if (sscanf(line.c_str(), "width %d", &iv) == 1)
                st.borderWidth = clamp(iv, 1, 16);
        }
        if (closes && !opens && !stack.empty())
            stack.pop_back();
    }
}

vector<string> scanCursorThemes() {
    set<string> themes;
    vector<fs::path> dirs = {"/usr/share/icons", "/usr/local/share/icons"};
    if (const char *h = getenv("HOME"); h && *h) {
        dirs.push_back(fs::path(h) / ".local/share/icons");
        dirs.push_back(fs::path(h) / ".icons");
    }
    error_code ec;
    for (const auto &d : dirs) {
        if (!fs::is_directory(d, ec))
            continue;
        for (const auto &entry : fs::directory_iterator(d, ec)) {
            if (!entry.is_directory(ec))
                continue;
            if (fs::is_directory(entry.path() / "cursors", ec))
                themes.insert(entry.path().filename().string());
        }
    }
    return vector<string>(themes.begin(), themes.end());
}

vector<fs::path> collectNiriIncludeFiles(const fs::path &rootConfig) {
    vector<fs::path> files;
    set<fs::path> seen;
    auto visit = [&](auto &&self, const fs::path &p) -> void {
        error_code ec;
        fs::path canon = fs::weakly_canonical(p, ec);
        if (ec || seen.count(canon) || !fs::is_regular_file(canon, ec))
            return;
        seen.insert(canon);
        files.push_back(canon);
        string text = readTextFile(canon);
        istringstream iss(text);
        string line;
        while (getline(iss, line)) {
            string clean = trim(stripKdlLineComment(line));
            if (!clean.starts_with("include "))
                continue;
            size_t q1 = clean.find('"');
            size_t q2 = (q1 != string::npos) ? clean.find('"', q1 + 1) : string::npos;
            if (q1 != string::npos && q2 != string::npos && q2 > q1 + 1) {
                string rel = clean.substr(q1 + 1, q2 - q1 - 1);
                fs::path child = fs::path(rel).is_absolute() ? fs::path(rel) : (canon.parent_path() / rel);
                self(self, child);
            }
        }
    };
    visit(visit, rootConfig);
    return files;
}

} // namespace

string NiriOutputMode::label() const {
    char buf[64];
    const double hz = double(refreshMHz) / 1000.0;
    snprintf(buf, sizeof(buf), "%dx%d @ %.2f Hz%s", width, height, hz, preferred ? " (首选)" : "");
    return buf;
}

string NiriOutputMode::kdlSpec() const {
    char buf[64];
    const double hz = double(refreshMHz) / 1000.0;
    snprintf(buf, sizeof(buf), "%dx%d@%.3f", width, height, hz);
    return buf;
}

SystemControlService::SystemControlService() {
    eventFd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    worker_ = thread([this] { workerLoop(); });
}

SystemControlService::~SystemControlService() {
    {
        lock_guard lock(mutex_);
        stopping_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    if (worker_.joinable())
        worker_.join();
    if (rollback_.active)
        restoreOutputs(rollback_.previous);
    if (eventFd_ >= 0) {
        close(eventFd_);
        eventFd_ = -1;
    }
}

void SystemControlService::notifyMain() {
    if (eventFd_ < 0)
        return;
    uint64_t one = 1;
    ssize_t ignored = write(eventFd_, &one, sizeof(one));
    (void)ignored;
}

bool SystemControlService::drain() {
    if (eventFd_ >= 0) {
        uint64_t count = 0;
        while (read(eventFd_, &count, sizeof(count)) > 0) {
        }
    }
    lock_guard lock(mutex_);
    if (!hasPendingSnapshot_)
        return false;
    published_ = std::move(pendingSnapshot_);
    hasPendingSnapshot_ = false;
    return true;
}

long long SystemControlService::due() const {
    lock_guard lock(mutex_);
    if (!rollback_.active || rollback_.deadline == chrono::steady_clock::time_point{})
        return 0;
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (now >= rollback_.deadline)
        return monoNowMs();
    // Wake every 500ms so countdown text stays smooth
    const long long remMs = duration_cast<milliseconds>(rollback_.deadline - now).count();
    return monoNowMs() + min<long long>(500, max<long long>(50, remMs));
}

bool SystemControlService::tick() {
    bool expired = false;
    int nextSec = 0;
    {
        lock_guard lock(mutex_);
        if (!rollback_.active || rollback_.deadline == chrono::steady_clock::time_point{})
            return false;
        using namespace std::chrono;
        const auto now = steady_clock::now();
        if (now >= rollback_.deadline) {
            // Keep the rollback armed for shutdown, but stop polling while the
            // worker finishes its current operation and drains this one request.
            rollback_.deadline = {};
            expired = true;
        } else {
            const auto rem = duration_cast<milliseconds>(rollback_.deadline - now).count();
            nextSec = int((rem + 999) / 1000);
        }
    }
    if (expired) {
        revertDisplayChange();
        return true;
    }
    if (published_.pendingDisplayConfirm && published_.pendingSecondsLeft != nextSec) {
        published_.pendingSecondsLeft = nextSec;
        return true;
    }
    return false;
}

void SystemControlService::enqueue(function<void()> task) {
    {
        lock_guard lock(mutex_);
        if (stopping_)
            return;
        queue_.push_back(std::move(task));
    }
    cv_.notify_one();
}

void SystemControlService::workerLoop() {
    for (;;) {
        function<void()> task;
        {
            unique_lock lock(mutex_);
            cv_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
            if (stopping_)
                return;
            task = std::move(queue_.front());
            queue_.pop_front();
        }
        if (task)
            task();
    }
}

void SystemControlService::publish(SystemSnapshot next) {
    {
        lock_guard lock(mutex_);
        next.revision = nextRevision_++;
        next.loaded = true;
        if (rollback_.active) {
            using namespace std::chrono;
            const auto rem = duration_cast<milliseconds>(rollback_.deadline - steady_clock::now()).count();
            next.pendingDisplayConfirm = true;
            next.pendingOutputName = rollback_.outputName;
            next.pendingSummary = rollback_.summary;
            next.pendingSecondsLeft = rem <= 0 ? 0 : int((rem + 999) / 1000);
        } else {
            next.pendingDisplayConfirm = false;
            next.pendingOutputName.clear();
            next.pendingSummary.clear();
            next.pendingSecondsLeft = 0;
        }
        lastKnownInput_ = next.input;
        lastKnownLayout_ = next.layout;
        pendingSnapshot_ = std::move(next);
        hasPendingSnapshot_ = true;
    }
    notifyMain();
}

void SystemControlService::refresh() {
    enqueue([this] { publish(collectAll()); });
}

SystemSnapshot SystemControlService::collectAll(const string &status, bool isError) {
    SystemSnapshot snap;
    snap.lastStatus = status;
    snap.lastError = isError;
    loadPortals(snap);
    loadServices(snap);
    loadOutputs(snap);
    loadNiriSettings(snap);
    loadShortcutsAndValidate(snap);
    return snap;
}

void SystemControlService::loadPortals(SystemSnapshot &snap) {
    snap.portalConfigPath = portalConfPath().string();
    error_code ec;
    snap.portalBackupExists = fs::is_regular_file(portalBackupPath(), ec);

    // 1. Scan installed *.portal descriptors
    map<string, PortalBackend> byId;
    vector<fs::path> portalDirs = {"/usr/share/xdg-desktop-portal/portals",
                                   "/usr/local/share/xdg-desktop-portal/portals"};
    for (const auto &dir : portalDirs) {
        if (!fs::is_directory(dir, ec))
            continue;
        for (const auto &entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec) || entry.path().extension() != ".portal")
                continue;
            PortalBackend b;
            b.id = entry.path().stem().string();
            istringstream iss(readTextFile(entry.path()));
            string line;
            while (getline(iss, line)) {
                string t = trim(line);
                if (t.starts_with("DBusName="))
                    b.dbusName = trim(t.substr(9));
                else if (t.starts_with("Interfaces="))
                    b.interfaces = splitChar(t.substr(11), ';');
            }
            if (!b.id.empty())
                byId[b.id] = std::move(b);
        }
    }
    for (auto &[_, b] : byId)
        snap.portalBackends.push_back(b);

    // 2. Parse ~/.config/xdg-desktop-portal/niri-portals.conf
    map<string, string> configured;
    {
        istringstream iss(readTextFile(portalConfPath()));
        string line;
        bool inPreferred = false;
        while (getline(iss, line)) {
            string t = trim(line);
            if (t.empty() || t[0] == '#' || t[0] == ';')
                continue;
            if (t.front() == '[' && t.back() == ']') {
                inPreferred = (t == "[preferred]");
                continue;
            }
            if (!inPreferred)
                continue;
            size_t eq = t.find('=');
            if (eq != string::npos)
                configured[trim(t.substr(0, eq))] = trim(t.substr(eq + 1));
        }
    }

    // 3. Build key interface routes
    static const array<pair<const char *, const char *>, 8> kKnownRoutes = {{
        {"default", "默认后端"},
        {"org.freedesktop.impl.portal.FileChooser", "文件选择器"},
        {"org.freedesktop.impl.portal.Settings", "外观与深浅色"},
        {"org.freedesktop.impl.portal.ScreenCast", "录屏与投屏"},
        {"org.freedesktop.impl.portal.Screenshot", "截图与取色"},
        {"org.freedesktop.impl.portal.Notification", "桌面通知"},
        {"org.freedesktop.impl.portal.Secret", "密钥环"},
        {"org.freedesktop.impl.portal.RemoteDesktop", "远程桌面"},
    }};

    for (const auto &[iface, label] : kKnownRoutes) {
        PortalRoute r;
        r.interfaceKey = iface;
        r.label = label;
        if (auto it = configured.find(iface); it != configured.end())
            r.currentChain = it->second;

        if (string_view(iface) == "default") {
            for (const string chain : {"kde;gnome", "gnome;kde", "gnome;gtk", "kde;gtk"}) {
                const auto ids = splitChar(chain, ';');
                if (all_of(ids.begin(), ids.end(), [&](const auto &id) { return byId.contains(id); }))
                    r.candidates.push_back(chain);
            }
            for (const string id : {"gnome", "kde", "gtk"})
                if (byId.contains(id))
                    r.candidates.push_back(id);
        } else {
            for (const auto &b : snap.portalBackends) {
                if (find(b.interfaces.begin(), b.interfaces.end(), iface) != b.interfaces.end())
                    r.candidates.push_back(b.id);
            }
        }
        // Keep custom chains intact. Clearing default and clearing a per-interface override
        // are both represented by removing the corresponding key.
        if (!r.currentChain.empty() &&
            find(r.candidates.begin(), r.candidates.end(), r.currentChain) == r.candidates.end())
            r.candidates.insert(r.candidates.begin(), r.currentChain);
        r.candidates.push_back("");
        snap.portalRoutes.push_back(std::move(r));
    }
}

void SystemControlService::loadServices(SystemSnapshot &snap) {
    static const array<pair<const char *, const char *>, 5> kUnits = {{
        {"xdg-desktop-portal.service", "Portal 主服务"},
        {"xdg-desktop-portal-gnome.service", "GNOME Portal"},
        {"plasma-xdg-desktop-portal-kde.service", "KDE Portal"},
        {"xdg-desktop-portal-gtk.service", "GTK Portal"},
        {"plasma-polkit-agent.service", "Polkit 认证代理"},
    }};

    for (const auto &[unit, label] : kUnits) {
        SystemServiceUnit u;
        u.unit = unit;
        u.label = label;
        auto res = runSubprocess({"systemctl", "--user", "show", unit, "--property=LoadState,ActiveState,SubState,UnitFileState"});
        if (res.exitCode == 0) {
            istringstream iss(res.out);
            string line;
            string loadState;
            while (getline(iss, line)) {
                size_t eq = line.find('=');
                if (eq == string::npos)
                    continue;
                string k = line.substr(0, eq);
                string v = trim(line.substr(eq + 1));
                if (k == "LoadState")
                    loadState = v;
                else if (k == "ActiveState")
                    u.activeState = v;
                else if (k == "SubState")
                    u.subState = v;
                else if (k == "UnitFileState")
                    u.unitFileState = v;
            }
            u.present = (loadState != "not-found" && !loadState.empty());
            u.masked = (loadState == "masked" || u.unitFileState == "masked");
        }
        if (u.present || u.masked)
            snap.services.push_back(std::move(u));
    }
}

void SystemControlService::loadOutputs(SystemSnapshot &snap) {
    auto res = runSubprocess({"niri", "msg", "--json", "outputs"}, true);
    if (res.exitCode != 0 || res.out.empty())
        return;
    try {
        auto j = json::parse(res.out);
        if (!j.is_object())
            return;
        for (auto &[key, val] : j.items()) {
            if (!val.is_object())
                continue;
            NiriOutputInfo info;
            info.name = val.value("name", key);
            info.make = val.value("make", "");
            info.model = val.value("model", "");
            info.vrrSupported = val.value("vrr_supported", false);
            info.vrrEnabled = val.value("vrr_enabled", false);
            if (val.contains("current_mode") && val["current_mode"].is_number_integer())
                info.currentMode = val["current_mode"].get<int>();
            if (val.contains("modes") && val["modes"].is_array()) {
                for (const auto &m : val["modes"]) {
                    NiriOutputMode mode;
                    mode.width = m.value("width", 0);
                    mode.height = m.value("height", 0);
                    mode.refreshMHz = m.value("refresh_rate", 0);
                    mode.preferred = m.value("is_preferred", false);
                    info.modes.push_back(mode);
                }
            }
            if (val.contains("logical") && val["logical"].is_object()) {
                const auto &l = val["logical"];
                info.enabled = true;
                info.logicalX = l.value("x", 0);
                info.logicalY = l.value("y", 0);
                info.logicalW = l.value("width", 0);
                info.logicalH = l.value("height", 0);
                info.scale = l.value("scale", 1.0);
                info.transform = normalizeTransformFromJson(l.value("transform", "Normal"));
            } else {
                info.enabled = false;
            }
            snap.outputs.push_back(std::move(info));
        }
    } catch (...) {
    }
}

void SystemControlService::loadNiriSettings(SystemSnapshot &snap) {
    // Parse base files first, then managed override file last
    const fs::path dir = niriDir();
    parseInputKdlText(readTextFile(dir / "input.kdl"), snap.input);
    parseInputKdlText(readTextFile(dir / "cursor.kdl"), snap.input);
    parseLayoutKdlText(readTextFile(dir / "layout.kdl"), snap.layout);

    const string managedText = readTextFile(managedNiriKdlPath());
    if (!managedText.empty()) {
        // When afloat-system.kdl exists, its touchpad/keyboard/mouse flags represent
        // the user's explicit state; reset boolean flags before parsing if section exists
        if (managedText.find("touchpad {") != string::npos) {
            snap.input.touchpadTap = false;
            snap.input.touchpadNaturalScroll = false;
            snap.input.touchpadDwt = false;
            snap.input.touchpadDisabledOnExternalMouse = false;
        }
        if (managedText.find("mouse {") != string::npos)
            snap.input.mouseNaturalScroll = false;
        if (managedText.find("keyboard {") != string::npos)
            snap.input.numlock = false;
        if (managedText.find("input {") != string::npos)
            snap.input.focusFollowsMouse = false;
        parseInputKdlText(managedText, snap.input);
        parseLayoutKdlText(managedText, snap.layout);
    }
    snap.input.availableCursorThemes = scanCursorThemes();
    if (!snap.input.cursorTheme.empty() &&
        find(snap.input.availableCursorThemes.begin(), snap.input.availableCursorThemes.end(), snap.input.cursorTheme) ==
            snap.input.availableCursorThemes.end()) {
        snap.input.availableCursorThemes.insert(snap.input.availableCursorThemes.begin(), snap.input.cursorTheme);
    }

    const string rootCfg = readTextFile(niriConfigPath());
    snap.managedKdlIncluded = (rootCfg.find("afloat-system.kdl") != string::npos);
}

void SystemControlService::loadShortcutsAndValidate(SystemSnapshot &snap) {
    // 1. Parse all binds blocks across included Niri config files
    auto files = collectNiriIncludeFiles(niriConfigPath());
    unordered_map<string, int> seqCount;
    vector<NiriShortcutRow> rows;
    size_t fileIdx = 0;
    const auto neverCancel = [] { return false; };
    for (const auto &f : files) {
        string text = readTextFile(f);
        if (text.find("binds") == string::npos)
            continue;
        vector<shortcut::ShortcutEntry> entries;
        shortcut::KdlBindsParser(text).append(fileIdx++, entries, neverCancel);
        const string srcName = f.filename().string();
        for (auto &e : entries) {
            string title = !e.overlayTitle.empty() ? e.overlayTitle : shortcut::prettyActionLabel(e.detail);
            string keyNorm = toLower(e.sequence);
            ++seqCount[keyNorm];
            rows.push_back({std::move(e.sequence), std::move(title), std::move(e.detail), std::move(e.category),
                            srcName, false});
        }
    }
    int conflicts = 0;
    for (auto &r : rows) {
        if (seqCount[toLower(r.sequence)] > 1) {
            r.conflict = true;
            ++conflicts;
        }
    }
    snap.shortcuts = std::move(rows);
    snap.shortcutConflictCount = conflicts;

    // 2. Run `niri validate`
    auto val = runSubprocess({"niri", "validate"});
    snap.niriConfigValid = (val.exitCode == 0);
    if (val.exitCode == 0) {
        snap.niriValidateOutput = "配置校验通过";
    } else {
        string combined = trim(val.err.empty() ? val.out : val.err);
        if (combined.size() > 360)
            combined = combined.substr(0, 360) + "…";
        snap.niriValidateOutput = combined.empty() ? "niri validate 返回错误" : combined;
    }
}

void SystemControlService::applyPortalRoutes(map<string, string> changes) {
    if (changes.empty())
        return;
    enqueue([this, changes = std::move(changes)] {
        const fs::path conf = portalConfPath();
        const fs::path bak = portalBackupPath();
        const string existing = readTextFile(conf);

        // Keep the first occurrence at its old location, drop shadowing
        // duplicates, and clear every occurrence when removing an override.
        vector<string> lines;
        set<string> seen;
        optional<size_t> insertPos;
        bool inPreferred = false;
        istringstream iss(existing);
        string line;
        while (getline(iss, line)) {
            const string t = trim(line);
            if (!t.empty() && t.front() == '[' && t.back() == ']') {
                inPreferred = t == "[preferred]";
            } else if (inPreferred && !t.empty() && t.front() != '#' && t.front() != ';') {
                const size_t eq = t.find('=');
                if (eq != string::npos) {
                    auto it = changes.find(trim(t.substr(0, eq)));
                    if (it != changes.end()) {
                        if (it->second.empty() || !seen.insert(it->first).second)
                            continue;
                        line = it->first + "=" + it->second;
                    }
                }
            }
            lines.push_back(line);
            if (inPreferred)
                insertPos = lines.size();
        }
        for (const auto &[key, chain] : changes) {
            if (chain.empty() || seen.contains(key))
                continue;
            if (!insertPos) {
                lines.push_back("[preferred]");
                insertPos = lines.size();
            }
            lines.insert(lines.begin() + static_cast<ptrdiff_t>(*insertPos), key + "=" + chain);
            ++*insertPos;
        }

        ostringstream out;
        for (const auto &l : lines)
            out << l << '\n';

        string err;
        if (existing == out.str())
            return publish(collectAll());
        if (!existing.empty() && !writeTextAtomic(bak, existing, err))
            return publish(collectAll("无法备份 Portal 配置：" + err, true));
        if (!writeTextAtomic(conf, out.str(), err)) {
            publish(collectAll(err, true));
            return;
        }
        const bool failed = runSubprocess({"systemctl", "--user", "restart", "xdg-desktop-portal.service"}).exitCode != 0;
        publish(collectAll(failed ? "配置已写入，但 Portal 自动重启失败，请手动重试" : "", failed));
    });
}

void SystemControlService::restartService(string unit) {
    enqueue([this, unit = std::move(unit)] {
        auto r = runSubprocess({"systemctl", "--user", "restart", unit});
        if (r.exitCode == 0)
            publish(collectAll("已重启 " + unit, false));
        else
            publish(collectAll("重启失败: " + unit, true));
    });
}

void SystemControlService::unmaskService(string unit) {
    enqueue([this, unit = std::move(unit)] {
        auto r = runSubprocess({"systemctl", "--user", "unmask", unit});
        if (r.exitCode == 0)
            publish(collectAll("已解除屏蔽 " + unit, false));
        else
            publish(collectAll("解除屏蔽失败: " + unit, true));
    });
}

void SystemControlService::restorePortalBackup() {
    enqueue([this] {
        const string bak = readTextFile(portalBackupPath());
        if (bak.empty()) {
            publish(collectAll("未找到 Portal 备份文件", true));
            return;
        }
        string err;
        if (!writeTextAtomic(portalConfPath(), bak, err)) {
            publish(collectAll(err, true));
            return;
        }
        const auto result = runSubprocess({"systemctl", "--user", "restart", "xdg-desktop-portal.service"});
        const bool failed = result.exitCode != 0;
        publish(collectAll(failed ? "备份已恢复，但 Portal 自动重启失败，请手动重试" : "", failed));
    });
}

bool SystemControlService::applyOutputLive(const NiriOutputInfo &out, string &errorOut) {
    if (!out.enabled) {
        auto r = runSubprocess({"niri", "msg", "output", out.name, "off"}, true);
        if (r.exitCode != 0) {
            errorOut = "关闭显示器失败";
            return false;
        }
        return true;
    }
    auto onRes = runSubprocess({"niri", "msg", "output", out.name, "on"}, true);
    if (onRes.exitCode != 0) {
        errorOut = "启用显示器失败";
        return false;
    }
    if (out.currentMode >= 0 && out.currentMode < int(out.modes.size())) {
        auto mr = runSubprocess({"niri", "msg", "output", out.name, "mode", out.modes[size_t(out.currentMode)].kdlSpec()}, true);
        if (mr.exitCode != 0) {
            errorOut = "切换分辨率/刷新率失败";
            return false;
        }
    }
    {
        auto sr = runSubprocess({"niri", "msg", "output", out.name, "scale", formatDoubleCompact(out.scale)}, true);
        if (sr.exitCode != 0) {
            errorOut = "设置缩放失败";
            return false;
        }
    }
    {
        auto tr = runSubprocess({"niri", "msg", "output", out.name, "transform", out.transform}, true);
        if (tr.exitCode != 0) {
            errorOut = "设置旋转/翻转失败";
            return false;
        }
    }
    {
        auto pr = runSubprocess({"niri", "msg", "output", out.name, "position", "set", "--",
                                 to_string(out.logicalX), to_string(out.logicalY)},
                                true);
        if (pr.exitCode != 0) {
            errorOut = "设置显示器位置失败";
            return false;
        }
    }
    if (out.vrrSupported) {
        auto vr = runSubprocess({"niri", "msg", "output", out.name, "vrr", out.vrrEnabled ? "on" : "off"}, true);
        if (vr.exitCode != 0) {
            errorOut = "设置可变刷新率失败";
            return false;
        }
    }
    return true;
}

bool SystemControlService::restoreOutputs(const vector<NiriOutputInfo> &previous) {
    // Bring the old outputs back before switching off any newly enabled ones.
    string err;
    bool ok = true;
    SystemSnapshot before;
    loadOutputs(before);
    auto restore = [&](const NiriOutputInfo &out, const SystemSnapshot &current) {
        auto it = ranges::find(current.outputs, out.name, &NiriOutputInfo::name);
        // A hot-plug can reuse the same connector for a different monitor.
        return it != current.outputs.end() && sameDisplay(out, *it) && applyOutputLive(out, err);
    };
    for (const auto &out : previous)
        if (out.enabled && !restore(out, before))
            ok = false;
    // An accepted output command does not guarantee that the requested output
    // still exists. Never turn off the fallback if no other output came back.
    SystemSnapshot live;
    loadOutputs(live);
    const bool hasFallback = ranges::any_of(live.outputs, [&](const auto &o) {
        auto it = ranges::find(previous, o.name, &NiriOutputInfo::name);
        return o.enabled && (it == previous.end() || it->enabled);
    });
    if (!hasFallback)
        return false;
    if (ok) {
        for (const auto &out : previous)
            if (!out.enabled && !restore(out, live))
                ok = false;
    }
    SystemSnapshot restored;
    loadOutputs(restored);
    return ok && outputsMatch(previous, restored);
}

void SystemControlService::applyDisplayChanges(vector<NiriOutputInfo> targets) {
    if (targets.empty())
        return;
    enqueue([this, targets = std::move(targets)]() mutable {
        {
            lock_guard lock(mutex_);
            if (rollback_.active)
                return;
        }
        SystemSnapshot cur;
        loadOutputs(cur);
        PendingRollback draft;
        int enabled = int(ranges::count(cur.outputs, true, &NiriOutputInfo::enabled));
        stable_partition(targets.begin(), targets.end(), [](const auto &o) { return o.enabled; });
        for (const auto &out : targets) {
            auto it = ranges::find(cur.outputs, out.name, &NiriOutputInfo::name);
            if (it == cur.outputs.end() || !sameDisplay(out, *it))
                return publish(collectAll("显示器已变更，请重新设置：" + out.name, true));
            enabled += int(out.enabled) - int(it->enabled);
            draft.previous.push_back(*it);
            if (!draft.summary.empty())
                draft.summary += "、";
            draft.summary += out.name;
        }
        if (enabled <= 0)
            return publish(collectAll("请至少保留一台启用的显示器", true));
        for (const auto &out : targets) {
            string err;
            if (!out.enabled) {
                SystemSnapshot live;
                loadOutputs(live);
                if (ranges::none_of(live.outputs, [&](const auto &o) { return o.name != out.name && o.enabled; }))
                    err = "未检测到其他活动显示器，已取消关闭";
            }
            if (!err.empty() || !applyOutputLive(out, err)) {
                if (!restoreOutputs(draft.previous))
                    err += "，未能完全恢复原配置";
                return publish(collectAll(err, true));
            }
        }
        SystemSnapshot live;
        loadOutputs(live);
        if (!outputsMatch(targets, live)) {
            const bool ok = restoreOutputs(draft.previous);
            return publish(collectAll(ok ? "显示设置未完全生效，已恢复原配置" : "显示器变更失败，未能完全恢复原配置", true));
        }
        draft.active = true;
        draft.outputName = targets.front().name;
        draft.targets = std::move(targets);
        draft.deadline = chrono::steady_clock::now() + chrono::seconds(kDisplayRollbackSeconds);
        {
            lock_guard lock(mutex_);
            rollback_ = std::move(draft);
        }
        publish(collectAll());
    });
}

void SystemControlService::confirmDisplayChange() {
    enqueue([this] {
        PendingRollback draft;
        {
            lock_guard lock(mutex_);
            if (!rollback_.active)
                return;
            draft = exchange(rollback_, {});
        }
        if (chrono::steady_clock::now() >= draft.deadline) {
            const bool ok = restoreOutputs(draft.previous);
            return publish(collectAll(ok ? "" : "未能完全恢复显示配置", !ok));
        }
        SystemSnapshot live;
        loadOutputs(live);
        if (!outputsMatch(draft.targets, live)) {
            const bool ok = restoreOutputs(draft.previous);
            return publish(collectAll(ok ? "显示器状态已变更，已恢复原配置" : "显示器变更失败，未能完全恢复原配置", true));
        }
        auto persisted = persistedOutputs_;
        for (const auto &target : draft.targets) {
            auto it = ranges::find(persisted, target.name, &NiriOutputInfo::name);
            if (it != persisted.end())
                *it = target;
            else
                persisted.push_back(target);
        }
        string err;
        if (!writeManagedNiriKdl(lastKnownInput_, lastKnownLayout_, persisted, err)) {
            if (!restoreOutputs(draft.previous))
                err += "，未能完全恢复原配置";
            return publish(collectAll("写入显示配置失败：" + err, true));
        }
        persistedOutputs_ = std::move(persisted);
        publish(collectAll());
    });
}

void SystemControlService::revertDisplayChange() {
    enqueue([this] {
        PendingRollback draft;
        {
            lock_guard lock(mutex_);
            if (!rollback_.active)
                return;
            draft = exchange(rollback_, {});
        }
        const bool ok = restoreOutputs(draft.previous);
        publish(collectAll(ok ? "" : "未能完全恢复显示配置", !ok));
    });
}

bool SystemControlService::writeManagedNiriKdl(const NiriInputState &in, const NiriLayoutState &lay,
                                               const vector<NiriOutputInfo> &persistedOutputs, string &errorOut) {
    const fs::path kdlPath = managedNiriKdlPath();
    const fs::path rootPath = niriConfigPath();
    const string prevKdl = readTextFile(kdlPath);
    const string prevRoot = readTextFile(rootPath);
    const bool hadKdl = fs::exists(kdlPath);

    ostringstream ss;
    ss << "// Managed by Afloat Native System Control Center.\n";
    ss << "// Validated with `niri validate` before commit.\n\n";
    ss << "input {\n";
    ss << "    keyboard {\n";
    ss << "        repeat-delay " << in.repeatDelay << "\n";
    ss << "        repeat-rate " << in.repeatRate << "\n";
    if (in.numlock)
        ss << "        numlock\n";
    ss << "    }\n";
    ss << "    touchpad {\n";
    if (in.touchpadTap)
        ss << "        tap\n";
    if (in.touchpadNaturalScroll)
        ss << "        natural-scroll\n";
    if (in.touchpadDwt)
        ss << "        dwt\n";
    if (in.touchpadDisabledOnExternalMouse)
        ss << "        disabled-on-external-mouse\n";
    ss << "        accel-speed " << formatDoubleCompact(in.touchpadAccelSpeed) << "\n";
    ss << "        accel-profile \"" << (in.touchpadAccelProfile == "flat" ? "flat" : "adaptive") << "\"\n";
    ss << "    }\n";
    ss << "    mouse {\n";
    if (in.mouseNaturalScroll)
        ss << "        natural-scroll\n";
    ss << "        accel-speed " << formatDoubleCompact(in.mouseAccelSpeed) << "\n";
    ss << "        accel-profile \"" << (in.mouseAccelProfile == "flat" ? "flat" : "adaptive") << "\"\n";
    ss << "    }\n";
    if (in.focusFollowsMouse)
        ss << "    focus-follows-mouse max-scroll-amount=\"0%\"\n";
    ss << "}\n\n";

    ss << "layout {\n";
    ss << "    gaps " << lay.gaps << "\n";
    ss << "    center-focused-column \"" << lay.centerFocusedColumn << "\"\n";
    ss << "    focus-ring {\n";
    ss << "        " << (lay.focusRingEnabled ? "on" : "off") << "\n";
    ss << "        width " << lay.focusRingWidth << "\n";
    ss << "    }\n";
    ss << "    border {\n";
    ss << "        " << (lay.borderEnabled ? "on" : "off") << "\n";
    ss << "        width " << lay.borderWidth << "\n";
    ss << "    }\n";
    ss << "}\n\n";

    ss << "cursor {\n";
    if (!in.cursorTheme.empty())
        ss << "    xcursor-theme \"" << in.cursorTheme << "\"\n";
    ss << "    xcursor-size " << in.cursorSize << "\n";
    ss << "}\n";

    // The in-memory list starts empty after a restart. Retain our generated
    // output blocks verbatim unless this write supplies a replacement, even
    // for currently disconnected displays.
    istringstream old(prevKdl);
    string line;
    constexpr string_view prefix = "output \"", suffix = "\" {";
    while (getline(old, line)) {
        if (!line.starts_with(prefix) || !line.ends_with(suffix))
            continue;
        const string name = line.substr(prefix.size(), line.size() - prefix.size() - suffix.size());
        const bool keep = ranges::find(persistedOutputs, name, &NiriOutputInfo::name) == persistedOutputs.end();
        if (keep)
            ss << '\n' << line << '\n';
        while (getline(old, line)) {
            if (keep)
                ss << line << '\n';
            if (line == "}")
                break;
        }
    }

    for (const auto &o : persistedOutputs) {
        ss << "\noutput \"" << o.name << "\" {\n";
        if (!o.enabled) {
            ss << "    off\n";
        } else {
            if (o.currentMode >= 0 && o.currentMode < int(o.modes.size()))
                ss << "    mode \"" << o.modes[size_t(o.currentMode)].kdlSpec() << "\"\n";
            ss << "    scale " << formatDoubleCompact(o.scale) << "\n";
            ss << "    transform \"" << o.transform << "\"\n";
            ss << "    position x=" << o.logicalX << " y=" << o.logicalY << "\n";
            if (o.vrrSupported && o.vrrEnabled)
                ss << "    variable-refresh-rate\n";
        }
        ss << "}\n";
    }

    if (!writeTextAtomic(kdlPath, ss.str(), errorOut))
        return false;

    bool touchedRoot = false;
    if (!prevRoot.empty() && prevRoot.find("afloat-system.kdl") == string::npos) {
        string nextRoot = prevRoot;
        if (!nextRoot.empty() && nextRoot.back() != '\n')
            nextRoot.push_back('\n');
        nextRoot += "include \"./afloat-system.kdl\"\n";
        string rootErr;
        if (!writeTextAtomic(rootPath, nextRoot, rootErr)) {
            errorOut = rootErr;
            return false;
        }
        touchedRoot = true;
    }

    auto val = runSubprocess({"niri", "validate"});
    if (val.exitCode != 0) {
        // Roll back immediately so we never leave an invalid Niri config
        string ignore;
        if (hadKdl)
            writeTextAtomic(kdlPath, prevKdl, ignore);
        else {
            error_code ec;
            fs::remove(kdlPath, ec);
        }
        if (touchedRoot)
            writeTextAtomic(rootPath, prevRoot, ignore);
        errorOut = "niri validate 未通过，已自动回滚";
        return false;
    }
    return true;
}

void SystemControlService::updateInput(const NiriInputState &next) {
    enqueue([this, next] {
        NiriLayoutState lay;
        vector<NiriOutputInfo> persisted;
        {
            lock_guard lock(mutex_);
            lay = lastKnownLayout_;
            persisted = persistedOutputs_;
        }
        string err;
        if (!writeManagedNiriKdl(next, lay, persisted, err)) {
            publish(collectAll(err, true));
            return;
        }
        publish(collectAll("已保存输入与光标设置（Niri 自动重载）", false));
    });
}

void SystemControlService::updateLayout(const NiriLayoutState &next) {
    enqueue([this, next] {
        NiriInputState in;
        vector<NiriOutputInfo> persisted;
        {
            lock_guard lock(mutex_);
            in = lastKnownInput_;
            persisted = persistedOutputs_;
        }
        string err;
        if (!writeManagedNiriKdl(in, next, persisted, err)) {
            publish(collectAll(err, true));
            return;
        }
        publish(collectAll("已保存 Niri 布局设置（Niri 自动重载）", false));
    });
}

void SystemControlService::reloadNiriConfig() {
    enqueue([this] {
        auto r = runSubprocess({"niri", "msg", "action", "load-config-file"}, true);
        if (r.exitCode == 0)
            publish(collectAll("已通知 Niri 重新加载配置", false));
        else
            publish(collectAll("重载 Niri 配置失败", true));
    });
}
