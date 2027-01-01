#include "niri.h"
#include "panel.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <glob.h>
#include <nlohmann/json.hpp>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

using namespace std::chrono_literals;
using Json = nlohmann::json;

namespace {
bool isLiveSocket(const std::string &p) {
    if (p.empty() || p[0] != '/' || p.size() >= sizeof(sockaddr_un::sun_path))
        return false;
    struct stat st{};
    return stat(p.c_str(), &st) == 0 && S_ISSOCK(st.st_mode);
}

std::string discoverNiriSocket() {
    const char *envSock = std::getenv("NIRI_SOCKET");
    const bool hasEnv = envSock && envSock[0] != '\0';
    if (hasEnv && isLiveSocket(envSock))
        return envSock;
    // Respect intentional `env -u NIRI_SOCKET` in isolated test runners.
    const char *isolated = std::getenv("AFLOAT_ISOLATED_NIRI");
    if (!hasEnv && isolated && std::strcmp(isolated, "1") == 0)
        return {};
    const char *runtime = std::getenv("XDG_RUNTIME_DIR");
    if (!runtime || runtime[0] != '/')
        return hasEnv ? std::string(envSock) : std::string{};
    const char *wl = std::getenv("WAYLAND_DISPLAY");
    std::string pattern = std::string(runtime) + "/niri.";
    if (wl && wl[0] != '\0')
        pattern += std::string(wl) + ".*.sock";
    else
        pattern += "*.sock";
    glob_t g{};
    std::string best;
    time_t bestMtime = 0;
    if (glob(pattern.c_str(), 0, nullptr, &g) == 0) {
        for (size_t i = 0; i < g.gl_pathc; ++i) {
            std::string cand = g.gl_pathv[i];
            if (cand.size() >= sizeof(sockaddr_un::sun_path))
                continue;
            struct stat st{};
            if (stat(cand.c_str(), &st) == 0 && S_ISSOCK(st.st_mode) && (best.empty() || st.st_mtime >= bestMtime)) {
                best = std::move(cand);
                bestMtime = st.st_mtime;
            }
        }
    }
    globfree(&g);
    if (!best.empty()) {
        if (hasEnv && best != envSock)
            trace("niri_socket_fallback", "stale=%s live=%s", envSock, best.c_str());
        return best;
    }
    return hasEnv ? std::string(envSock) : std::string{};
}
} // namespace

// Wire format: https://github.com/YaLTeR/niri/blob/v26.04/niri-ipc/src/lib.rs
// EventStream starts with full snapshots, then never reads another request.
// Keep action replies on a separate connection and never replay on reconnect.
Niri::Niri() : path(discoverNiriSocket()) {}

Niri::Channel::~Channel() { reset(); }

void Niri::Channel::reset() {
    if (fd >= 0)
        close(fd);
    fd = -1;
    in.clear();
    out.clear();
    deadline = Clock::time_point::max();
}

bool Niri::Channel::start(const std::string &path, std::string command) {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;
    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0 && errno != EINPROGRESS) {
        reset();
        return false;
    }
    out = std::move(command);
    out += '\n';
    deadline = Clock::now() + 2s;
    return true;
}

static bool transient() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }

bool Niri::Channel::pump(const std::vector<pollfd> &fds) {
    auto it = std::ranges::find(fds, fd, &pollfd::fd);
    if (it == fds.end() || !it->revents)
        return true;
    if (it->revents & (POLLERR | POLLNVAL))
        return false;
    if (it->revents & POLLOUT && !out.empty()) {
        auto sent = send(fd, out.data(), out.size(), MSG_NOSIGNAL);
        if (sent < 0)
            return transient();
        out.erase(0, sent);
    }
    // One bounded read per event loop turn; poll will wake again if needed.
    if (it->revents & (POLLIN | POLLHUP)) {
        char buf[32768];
        auto n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0)
            return transient();
        if (!n)
            return false;
        in.append(buf, n);
    }
    return true;
}

void Niri::disconnect() {
    stream.reset();
    request.reset();
    actionQueue.clear();
    refresh = fetching = false;
    retry = Clock::now() + 2s;
    focusSeq = 0;
    windowFocusSeq.clear();
    workspaceFocusSeq.clear();
    if (connected) {
        connected = false;
        overviewOpen = false;
        windows.clear();
        workspaces.clear();
        ++revision;
        trace("niri_disconnected", "retry_ms=2000");
    }
}

void Niri::tick() {
    if (stream.fd < 0 && Clock::now() >= retry) {
        if (!isLiveSocket(path))
            path = discoverNiriSocket();
    }
    if (path.empty())
        return;
    auto now = Clock::now();
    if (stream.fd < 0) {
        if (now >= retry && !stream.start(path, R"("EventStream")")) {
            std::string fresh = discoverNiriSocket();
            if (!fresh.empty() && fresh != path) {
                path = std::move(fresh);
                if (stream.start(path, R"("EventStream")"))
                    return;
            }
            disconnect();
        }
        return;
    }
    if (now >= stream.deadline) {
        disconnect();
        return;
    }
    if (now >= request.deadline)
        request.reset();
    if (request.fd < 0 && (refresh || !actionQueue.empty())) {
        fetching = actionQueue.empty();
        requestedEpoch = windowEpoch;
        std::string cmd;
        if (fetching) {
            cmd = R"("Windows")";
            refresh = false;
        } else {
            cmd = std::move(actionQueue.front());
            actionQueue.pop_front();
        }
        request.start(path, std::move(cmd));
    }
}

int Niri::timeoutMs() const {
    if (path.empty())
        return -1;
    if (request.fd < 0 && (refresh || !actionQueue.empty()))
        return 0;
    auto deadline = stream.fd < 0 ? retry : std::min(stream.deadline, request.deadline);
    if (deadline == Clock::time_point::max())
        return -1;
    auto now = Clock::now();
    return deadline <= now ? 0 : int(std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count());
}

void Niri::addPoll(std::vector<pollfd> &fds) {
    for (auto *ch : {&stream, &request})
        if (ch->fd >= 0)
            fds.push_back({ch->fd, short(ch->out.empty() ? POLLIN : POLLOUT), 0});
}

void Niri::dispatch(const std::vector<pollfd> &fds) {
    if (stream.fd >= 0 && (!stream.pump(fds) || !receive(stream)))
        disconnect();
    if (request.fd >= 0 && (!request.pump(fds) || !receive(request)))
        request.reset();
}

void Niri::focusWorkspace(uint64_t id) {
    if (connected)
        actionQueue.push_back(Json{{"Action", {{"FocusWorkspace", {{"reference", {{"Id", id}}}}}}}}.dump());
}

void Niri::focusWindow(uint64_t id) {
    if (connected)
        actionQueue.push_back(Json{{"Action", {{"FocusWindow", {{"id", id}}}}}}.dump());
}

void Niri::closeWindow(uint64_t id) {
    if (connected)
        actionQueue.push_back(Json{{"Action", {{"CloseWindow", {{"id", id}}}}}}.dump());
}

void Niri::closeOverview() {
    if (connected)
        actionQueue.push_back(Json{{"Action", {{"CloseOverview", Json::object()}}}}.dump());
}

uint64_t Niri::windowRecency(uint64_t id) const {
    auto it = windowFocusSeq.find(id);
    return it == windowFocusSeq.end() ? 0 : it->second;
}

uint64_t Niri::workspaceRecency(uint64_t id) const {
    auto it = workspaceFocusSeq.find(id);
    return it == workspaceFocusSeq.end() ? 0 : it->second;
}

namespace {
std::string text(const Json &row, const char *key) {
    auto p = row.find(key);
    return p != row.end() && p->is_string() ? p->get<std::string>() : "";
}

uint64_t activeWindow(const Json &row) {
    auto it = row.find("active_window_id");
    return it == row.end() || it->is_null() ? 0 : it->get<uint64_t>();
}

std::pair<unsigned, unsigned> position(const Json &layout) {
    auto it = layout.find("pos_in_scrolling_layout");
    if (it == layout.end() || !it->is_array() || it->size() != 2)
        return {~0u, ~0u};
    return {it->at(0).get<unsigned>(), it->at(1).get<unsigned>()};
}

std::pair<double, double> pairDoubles(const Json &layout, const char *key, bool *presentOut = nullptr) {
    auto it = layout.find(key);
    if (it == layout.end() || !it->is_array() || it->size() != 2 || !it->at(0).is_number() ||
        !it->at(1).is_number()) {
        if (presentOut)
            *presentOut = false;
        return {0, 0};
    }
    if (presentOut)
        *presentOut = true;
    return {it->at(0).get<double>(), it->at(1).get<double>()};
}

Niri::Window window(const Json &row) {
    const auto &ws = row.at("workspace_id");
    const auto &layout = row.at("layout");
    const auto [tileWidth, tileHeight] = pairDoubles(layout, "tile_size");
    const auto [winWidth, winHeight] = pairDoubles(layout, "window_size");
    bool hasViewPos = false;
    const auto [viewX, viewY] = pairDoubles(layout, "tile_pos_in_workspace_view", &hasViewPos);
    const auto [offX, offY] = pairDoubles(layout, "window_offset_in_tile");
    const bool floating = row.contains("is_floating") && row.at("is_floating").is_boolean()
                              ? row.at("is_floating").get<bool>()
                              : false;
    return {row.at("id").get<uint64_t>(), ws.is_null() ? 0 : ws.get<uint64_t>(), text(row, "title"),
            text(row, "app_id"), row.at("is_focused").get<bool>(), floating, position(layout), tileWidth, tileHeight,
            winWidth, winHeight, hasViewPos, viewX, viewY, offX, offY};
}

void replaceWindows(Niri &state, const Json &rows, uint64_t &focusSeq,
                    std::unordered_map<uint64_t, uint64_t> &windowFocusSeq) {
    std::vector<Niri::Window> next;
    for (const auto &row : rows.get_ref<const Json::array_t &>())
        next.push_back(window(row));
    for (auto it = windowFocusSeq.begin(); it != windowFocusSeq.end();) {
        if (std::ranges::find(next, it->first, &Niri::Window::id) == next.end())
            it = windowFocusSeq.erase(it);
        else
            ++it;
    }
    for (const auto &win : next) {
        if (win.focused && (!windowFocusSeq.contains(win.id) || windowFocusSeq[win.id] < focusSeq))
            windowFocusSeq[win.id] = ++focusSeq;
    }
    if (next != state.windows) {
        state.windows = std::move(next);
        ++state.revision;
    }
}
} // namespace

bool Niri::receive(Channel &ch) try {
    auto &in = ch.in;
    size_t start = 0, end;
    while ((end = in.find('\n', start)) != std::string::npos) {
        const auto msg = Json::parse(in.begin() + start, in.begin() + end);
        start = end + 1;
        if (&ch == &request) {
            // Activation can arrive without a focus event. Never overwrite
            // newer stream data with a snapshot from the second socket.
            if (fetching && requestedEpoch == windowEpoch && msg.contains("Ok"))
                replaceWindows(*this, msg.at("Ok").at("Windows"), focusSeq, windowFocusSeq);
            return false;
        }
        if (!connected) {
            if (msg.at("Ok") != "Handled")
                return false;
            connected = true;
            stream.deadline = Clock::time_point::max();
            trace("niri_connected", "");
        } else if (msg.contains("WorkspacesChanged")) {
            std::vector<Workspace> next;
            for (const auto &ws :
                 msg.at("WorkspacesChanged").at("workspaces").get_ref<const Json::array_t &>())
                next.push_back({ws.at("id").get<uint64_t>(), ws.at("idx").get<int>(), text(ws, "name"),
                                text(ws, "output"), ws.at("is_active").get<bool>(),
                                ws.at("is_focused").get<bool>(), activeWindow(ws)});
            std::ranges::stable_sort(next, {}, &Workspace::index);
            for (auto it = workspaceFocusSeq.begin(); it != workspaceFocusSeq.end();) {
                if (std::ranges::find(next, it->first, &Workspace::id) == next.end())
                    it = workspaceFocusSeq.erase(it);
                else
                    ++it;
            }
            for (const auto &ws : next) {
                if (ws.activeWindow && !windowFocusSeq.contains(ws.activeWindow))
                    windowFocusSeq[ws.activeWindow] = ++focusSeq;
                if (ws.active && !workspaceFocusSeq.contains(ws.id))
                    workspaceFocusSeq[ws.id] = ++focusSeq;
                if (ws.focused && (!workspaceFocusSeq.contains(ws.id) || workspaceFocusSeq[ws.id] < focusSeq))
                    workspaceFocusSeq[ws.id] = ++focusSeq;
            }
            if (workspaces == next)
                continue;
            workspaces = std::move(next);
        } else if (msg.contains("WorkspaceActiveWindowChanged")) {
            const auto &event = msg.at("WorkspaceActiveWindowChanged");
            auto it = std::ranges::find(workspaces, event.at("workspace_id").get<uint64_t>(), &Workspace::id);
            if (it == workspaces.end())
                continue;
            it->activeWindow = activeWindow(event);
            if (it->activeWindow && (it->active || !windowFocusSeq.contains(it->activeWindow)))
                windowFocusSeq[it->activeWindow] = ++focusSeq;
        } else if (msg.contains("WindowLayoutsChanged")) {
            bool moved = false;
            for (auto &change : msg.at("WindowLayoutsChanged").at("changes")) {
                auto it = std::ranges::find(windows, change.at(0).get<uint64_t>(), &Window::id);
                if (it == windows.end())
                    continue;
                const auto &layout = change.at(1);
                auto pos = position(layout);
                const auto [w, h] = pairDoubles(layout, "tile_size");
                const auto [ww, wh] = pairDoubles(layout, "window_size");
                bool hasView = false;
                const auto [vx, vy] = pairDoubles(layout, "tile_pos_in_workspace_view", &hasView);
                const auto [ox, oy] = pairDoubles(layout, "window_offset_in_tile");
                if (it->position != pos || it->tileWidth != w || it->tileHeight != h || it->windowWidth != ww ||
                    it->windowHeight != wh || it->hasViewPos != hasView || it->viewX != vx || it->viewY != vy ||
                    it->offsetInTileX != ox || it->offsetInTileY != oy) {
                    moved = true;
                    it->position = pos;
                    it->tileWidth = w;
                    it->tileHeight = h;
                    it->windowWidth = ww;
                    it->windowHeight = wh;
                    it->hasViewPos = hasView;
                    it->viewX = vx;
                    it->viewY = vy;
                    it->offsetInTileX = ox;
                    it->offsetInTileY = oy;
                }
            }
            if (!moved)
                continue;
            ++windowEpoch;
        } else if (msg.contains("WorkspaceActivated")) {
            const auto &event = msg.at("WorkspaceActivated");
            auto id = event.at("id").get<uint64_t>();
            auto active = std::ranges::find(workspaces, id, &Workspace::id);
            if (active == workspaces.end())
                continue;
            bool focused = event.at("focused").get<bool>();
            for (auto &ws : workspaces) {
                if (ws.output == active->output)
                    ws.active = ws.id == id;
                if (focused)
                    ws.focused = ws.id == id;
            }
            workspaceFocusSeq[id] = ++focusSeq;
            if (active->activeWindow && !windowFocusSeq.contains(active->activeWindow))
                windowFocusSeq[active->activeWindow] = ++focusSeq;
            ++windowEpoch;
            refresh = true;
        } else if (msg.contains("WindowsChanged")) {
            replaceWindows(*this, msg.at("WindowsChanged").at("windows"), focusSeq, windowFocusSeq);
            ++windowEpoch;
            refresh = false;
            continue;
        } else if (msg.contains("WindowOpenedOrChanged")) {
            auto next = window(msg.at("WindowOpenedOrChanged").at("window"));
            ++windowEpoch;
            auto it = std::ranges::find(windows, next.id, &Window::id);
            if (next.focused)
                windowFocusSeq[next.id] = ++focusSeq;
            if (it != windows.end() && *it == next)
                continue;
            if (next.focused)
                for (auto &win : windows)
                    win.focused = false;
            if (it == windows.end())
                windows.push_back(std::move(next));
            else
                *it = std::move(next);
        } else if (msg.contains("WindowClosed")) {
            auto id = msg.at("WindowClosed").at("id").get<uint64_t>();
            ++windowEpoch;
            windowFocusSeq.erase(id);
            std::erase_if(windows, [id](const auto &w) { return w.id == id; });
        } else if (msg.contains("WindowFocusChanged")) {
            const auto &id = msg.at("WindowFocusChanged").at("id");
            ++windowEpoch;
            if (!id.is_null())
                windowFocusSeq[id.get<uint64_t>()] = ++focusSeq;
            for (auto &win : windows)
                win.focused = id == win.id;
        } else if (msg.contains("OverviewOpenedOrClosed")) {
            const bool nextOpen = msg.at("OverviewOpenedOrClosed").at("is_open").get<bool>();
            if (overviewOpen == nextOpen)
                continue;
            overviewOpen = nextOpen;
        } else {
            continue;
        }
        ++revision;
    }
    in.erase(0, start);
    return in.size() <= 8 * 1024 * 1024;
} catch (const Json::exception &) {
    return false;
}
