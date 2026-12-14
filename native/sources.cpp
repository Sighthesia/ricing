#include "sources.h"
#include "apps.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

#include <fcntl.h>
#include <glib/gstdio.h>
#include <nlohmann/json.hpp>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

enum class Operation { Load, Copy, Remove };

struct Request {
    Operation operation;
    Sources::Mode mode;
    uint64_t generation;
    std::string value;
};

struct Result {
    Request request;
    std::vector<Sources::Row> rows;
    std::string error;
};

// Only list requests are invalidated by a mode switch. An explicit copy or
// deletion must still finish if the launcher closes immediately afterward.
struct Lifetime {
    std::stop_token stop;
    const std::atomic<uint64_t> &generation;
    const Request &request;

    bool cancelled() const {
        return stop.stop_requested() ||
               (request.operation == Operation::Load && generation.load() != request.generation);
    }
};

struct Communication {
    GSubprocess *process;
    GCancellable *cancellable;
    const Lifetime &lifetime;
    Clock::time_point deadline;
    bool finished = false;
    bool success = false;
    GBytes *output = nullptr;
};

// Runs only on the worker's private GLib context. Tool stderr is discarded:
// both cliphist and the config helper can mention sensitive file/content data.
bool command(const Lifetime &lifetime, const char *const *argv, GBytes **output = nullptr,
             GBytes *input = nullptr, int inputFd = -1, int outputFd = -1) {
    auto flags = unsigned(G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    if (input)
        flags |= G_SUBPROCESS_FLAGS_STDIN_PIPE;
    if (output)
        flags |= G_SUBPROCESS_FLAGS_STDOUT_PIPE;
    else if (outputFd < 0)
        flags |= G_SUBPROCESS_FLAGS_STDOUT_SILENCE;

    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(GSubprocessFlags(flags));
    if (inputFd >= 0)
        g_subprocess_launcher_take_stdin_fd(launcher, inputFd);
    if (outputFd >= 0)
        g_subprocess_launcher_take_stdout_fd(launcher, outputFd);
    if (lifetime.cancelled())
        return false;

    g_autoptr(GSubprocess) process = g_subprocess_launcher_spawnv(launcher, argv, nullptr);
    if (!process)
        return false;

    g_autoptr(GCancellable) cancellable = g_cancellable_new();
    Communication exchange{process, cancellable, lifetime, Clock::now() + 5s};
    g_autoptr(GSource) timeout = g_timeout_source_new(25);
    g_source_set_callback(timeout, [](void *data) -> gboolean {
        auto &exchange = *static_cast<Communication *>(data);
        if (!exchange.lifetime.cancelled() && Clock::now() < exchange.deadline)
            return G_SOURCE_CONTINUE;
        g_cancellable_cancel(exchange.cancellable);
        g_subprocess_force_exit(exchange.process);
        return G_SOURCE_REMOVE;
    }, &exchange, nullptr);
    auto *context = g_main_context_get_thread_default();
    g_source_attach(timeout, context);
    g_subprocess_communicate_async(process, input, cancellable,
        [](GObject *source, GAsyncResult *result, void *data) {
            auto &exchange = *static_cast<Communication *>(data);
            exchange.success = g_subprocess_communicate_finish(
                G_SUBPROCESS(source), result, &exchange.output, nullptr, nullptr);
            exchange.finished = true;
        }, &exchange);

    while (!exchange.finished)
        g_main_context_iteration(context, true);
    g_source_destroy(timeout);

    g_autoptr(GBytes) bytes = exchange.output;
    if (!exchange.success) {
        g_subprocess_force_exit(process);
        return false;
    }
    if (!g_subprocess_get_successful(process))
        return false;
    if (output)
        *output = g_steal_pointer(&bytes);
    return true;
}

std::string_view view(GBytes *bytes) {
    gsize size = 0;
    const auto *data = static_cast<const char *>(g_bytes_get_data(bytes, &size));
    return size ? std::string_view(data, size) : std::string_view{};
}

void clipboard(const Lifetime &lifetime, Result &result) {
    const char *argv[] = {"cliphist", "list", nullptr};
    g_autoptr(GBytes) bytes = nullptr;
    if (!command(lifetime, argv, &bytes)) {
        result.error = "剪贴板历史不可用";
        return;
    }
    auto lines = view(bytes);
    while (!lines.empty() && !lifetime.cancelled()) {
        const auto end = lines.find('\n');
        const auto line = lines.substr(0, end);
        lines.remove_prefix(end == lines.npos ? lines.size() : end + 1);
        const auto tab = line.find('\t');
        if (tab == line.npos || tab == 0 || line.substr(0, tab).find_first_not_of("0123456789") != line.npos)
            continue;
        auto preview = line.substr(tab + 1);
        if (preview.ends_with('\r'))
            preview.remove_suffix(1);
        g_autofree char *valid = preview.empty() ? g_strdup("(empty)")
                                               : g_utf8_make_valid(preview.data(), preview.size());
        const char *kind = preview.starts_with("[[ binary data") ? "二进制数据" : "文本";
        result.rows.push_back({std::string(line.substr(0, tab)), valid, kind,
                               fold(std::string(valid) + " " + kind), {}});
    }
}

bool removeClip(const Lifetime &lifetime, const std::string &id) {
    const auto line = id + "\n";
    g_autoptr(GBytes) input = g_bytes_new_static(line.data(), line.size());
    const char *argv[] = {"cliphist", "delete", nullptr};
    return command(lifetime, argv, nullptr, input);
}

bool copyClip(const Lifetime &lifetime, const std::string &id) {
    // Do not hand clipboard ownership to wl-copy until decoding succeeds.
    // Keep the complete binary item in an anonymous file, not the shell heap
    // or a named file, and let wl-copy read it directly.
    g_autofd int clip = memfd_create("afloat-clip", MFD_CLOEXEC);
    if (clip < 0)
        return false;
    int writer = fcntl(clip, F_DUPFD_CLOEXEC, 3);
    if (writer < 0)
        return false;
    const char *decode[] = {"cliphist", "decode", id.c_str(), nullptr};
    if (!command(lifetime, decode, nullptr, nullptr, -1, writer))
        return false;

    unsigned char head[8192];
    auto size = pread(clip, head, sizeof(head), 0);
    if (size < 0 || lseek(clip, 0, SEEK_SET) < 0)
        return false;
    g_autofree char *type = g_content_type_guess(nullptr, head, size, nullptr);
    g_autofree char *mime = g_content_type_get_mime_type(type);
    const char *copy[] = {"wl-copy", "--type", mime ? mime : "application/octet-stream", nullptr};
    return command(lifetime, copy, nullptr, nullptr, std::exchange(clip, -1));
}

bool copyShortcut(const Lifetime &lifetime, const std::string &sequence) {
    g_autoptr(GBytes) input = g_bytes_new_static(sequence.data(), sequence.size());
    const char *argv[] = {"wl-copy", "--type", "text/plain;charset=utf-8", nullptr};
    return command(lifetime, argv, nullptr, input);
}

enum class Kind { End, Word, String, Open, Close, Divider, Equals, Disabled };
struct Token {
    Kind kind;
    std::string_view raw;
    std::string_view text;
};

// Walk the same binds blocks as services/nirishortcuts/NiriShortcutParser.js;
// the launcher only needs node names, overlay titles, and the first action.
class KdlBinds {
  public:
    explicit KdlBinds(std::string_view source) : remaining(source), token(next()) {}

    void append(std::vector<Sources::Row> &rows, const Lifetime &lifetime) {
        while (token.kind != Kind::End && !lifetime.cancelled()) {
            const bool enabled = !take(Kind::Disabled);
            const auto name = pop();
            if (name.kind != Kind::Word && name.kind != Kind::String)
                continue;
            header();
            if (!take(Kind::Open))
                continue;
            if (enabled && name.text == "binds")
                block(rows, lifetime);
            else
                skipBody();
        }
    }

  private:
    std::string_view remaining;
    Token token;

    Token scan(Kind kind, size_t length, size_t trim = 0) {
        const auto raw = remaining.substr(0, length);
        remaining.remove_prefix(length);
        return {kind, raw, raw.substr(trim, length - 2 * trim)};
    }

    Token next() {
        while (!remaining.empty()) {
            const char ch = remaining.front();
            if (ch == ' ' || ch == '\t' || ch == '\r') {
                remaining.remove_prefix(1);
            } else if (remaining.starts_with("//")) {
                auto end = remaining.find('\n');
                remaining.remove_prefix(std::min(end, remaining.size()));
            } else if (remaining.starts_with("/*")) {
                remaining.remove_prefix(2);
                int depth = 1;
                while (depth && !remaining.empty()) {
                    if (remaining.starts_with("/*")) {
                        ++depth;
                        remaining.remove_prefix(2);
                    } else if (remaining.starts_with("*/")) {
                        --depth;
                        remaining.remove_prefix(2);
                    } else {
                        remaining.remove_prefix(1);
                    }
                }
            } else if (ch == '\\') {
                // KDL line continuation in a property or action header.
                auto end = remaining.find('\n');
                remaining.remove_prefix(end == remaining.npos ? remaining.size() : end + 1);
            } else {
                break;
            }
        }

        if (remaining.empty())
            return {Kind::End, {}, {}};
        switch (remaining.front()) {
        case '{': return scan(Kind::Open, 1);
        case '}': return scan(Kind::Close, 1);
        case ';':
        case '\n': return scan(Kind::Divider, 1);
        case '=': return scan(Kind::Equals, 1);
        default: break;
        }
        if (remaining.starts_with("/-"))
            return scan(Kind::Disabled, 2);

        if (remaining.front() == '"') {
            for (size_t i = 1; i < remaining.size(); ++i) {
                if (remaining[i] == '"')
                    return scan(Kind::String, i + 1, 1);
                if (remaining[i] == '\\')
                    ++i;
            }
            return scan(Kind::String, remaining.size());
        }
        const size_t rawPrefix = remaining.starts_with('r');
        auto quote = rawPrefix;
        while (quote < remaining.size() && remaining[quote] == '#')
            ++quote;
        if (quote && quote < remaining.size() && remaining[quote] == '"') {
            const auto delimiters = remaining.substr(rawPrefix, quote - rawPrefix);
            for (auto end = remaining.find('"', quote + 1); end != remaining.npos;
                 end = remaining.find('"', end + 1)) {
                if (remaining.substr(end + 1).starts_with(delimiters)) {
                    auto raw = scan(Kind::String, end + 1 + delimiters.size());
                    raw.text = raw.raw.substr(quote + 1, end - quote - 1);
                    return raw;
                }
            }
            return scan(Kind::String, remaining.size());
        }

        size_t end = 1;
        while (end < remaining.size() && std::string_view(" \t\r\n{};=\"\\").find(remaining[end]) == remaining.npos &&
               !remaining.substr(end).starts_with("//") && !remaining.substr(end).starts_with("/*"))
            ++end;
        return scan(Kind::Word, end);
    }

    Token pop() { return std::exchange(token, next()); }

    bool take(Kind kind) {
        if (token.kind != kind)
            return false;
        pop();
        return true;
    }

    bool headerToken() const {
        return token.kind != Kind::End && token.kind != Kind::Divider &&
               token.kind != Kind::Open && token.kind != Kind::Close;
    }

    void header(std::string *title = nullptr) {
        while (headerToken()) {
            const bool enabled = !take(Kind::Disabled);
            if (!headerToken())
                return;
            const auto name = pop().text;
            if (take(Kind::Equals) && headerToken()) {
                const auto value = pop();
                if (title && enabled && name == "hotkey-overlay-title" && value.kind == Kind::String) {
                    const auto decoded = nlohmann::json::parse(value.raw, nullptr, false);
                    *title = decoded.is_string() ? decoded.get<std::string>() : std::string(value.text);
                }
            }
        }
    }

    void skipBody() {
        unsigned depth = 1;
        while (depth && token.kind != Kind::End) {
            if (token.kind == Kind::Open)
                ++depth;
            else if (token.kind == Kind::Close)
                --depth;
            pop();
        }
    }

    std::string action() {
        while (take(Kind::Divider)) {}
        while (take(Kind::Disabled)) {
            header();
            if (take(Kind::Open))
                skipBody();
            while (take(Kind::Divider)) {}
        }
        if (!headerToken())
            return {};
        std::string summary(pop().text);
        std::ranges::replace(summary, '-', ' ');
        std::ranges::replace(summary, '_', ' ');
        while (headerToken()) {
            summary += ' ';
            summary += pop().raw;
        }
        return summary;
    }

    void block(std::vector<Sources::Row> &rows, const Lifetime &lifetime) {
        while (token.kind != Kind::End && token.kind != Kind::Close && !lifetime.cancelled()) {
            if (take(Kind::Divider))
                continue;
            const bool enabled = !take(Kind::Disabled);
            if (token.kind != Kind::Word && token.kind != Kind::String) {
                pop();
                continue;
            }
            std::string key(pop().text), title;
            header(&title);
            if (!take(Kind::Open))
                continue;
            const auto summary = enabled ? action() : std::string{};
            skipBody();
            if (summary.empty())
                continue;
            if (title.empty())
                title = summary;
            rows.push_back({std::to_string(rows.size()), title, key,
                            fold(title + " " + key + " " + summary), {}});
        }
        take(Kind::Close);
    }
};

void shortcuts(const Lifetime &lifetime, Result &result) {
#ifdef AFLOAT_ICONS
    const auto icons = g_getenv("AFLOAT_LAB_ICONS");
    auto repo = std::filesystem::path(icons ? icons : AFLOAT_ICONS).parent_path().parent_path().parent_path();
#else
    auto repo = std::filesystem::path(".");
#endif
    const auto helper = (repo / "scripts/niri_config_dump.py").string();
    const char *argv[] = {"python3", helper.c_str(), nullptr};
    g_autoptr(GBytes) bytes = nullptr;
    if (!command(lifetime, argv, &bytes)) {
        result.error = "无法读取 Niri 快捷键";
        return;
    }
    const auto text = view(bytes);
    const auto dump = nlohmann::json::parse(text, nullptr, false);
    if (!dump.is_object() || !dump.contains("files") || !dump["files"].is_array()) {
        result.error = "无法读取 Niri 快捷键";
        return;
    }

    for (const auto &entry : dump["files"]) {
        if (lifetime.cancelled())
            return;
        if (entry.is_object() && entry.contains("text") && entry["text"].is_string())
            KdlBinds(entry["text"].get_ref<const std::string &>()).append(result.rows, lifetime);
    }
}
} // namespace

struct Sources::Worker {
    explicit Worker(int wakeup) : wakeup(wakeup), thread([this](std::stop_token stop) { run(stop); }) {}

    void load(Mode mode) {
        {
            std::scoped_lock lock(mutex);
            const auto current = ++generation;
            std::erase_if(requests, [](const Request &request) {
                return request.operation == Operation::Load;
            });
            if (mode != Apps)
                requests.push_back({Operation::Load, mode, current, {}});
        }
        ready.notify_one();
    }

    void action(Operation operation, Mode mode, std::string value) {
        {
            std::scoped_lock lock(mutex);
            requests.push_back({operation, mode, generation.load(), std::move(value)});
        }
        ready.notify_one();
    }

    std::deque<Result> take() {
        std::scoped_lock lock(mutex);
        return std::exchange(results, {});
    }

    std::atomic<uint64_t> generation{0};

  private:
    void run(std::stop_token stop) {
        g_autoptr(GMainContext) context = g_main_context_new();
        g_main_context_push_thread_default(context);
        while (!stop.stop_requested()) {
            std::unique_lock lock(mutex);
            if (!ready.wait(lock, stop, [this] { return !requests.empty(); }))
                break;
            Result result{std::move(requests.front()), {}, {}};
            requests.pop_front();
            lock.unlock();

            const auto &request = result.request;
            const Lifetime lifetime{stop, generation, request};
            if (lifetime.cancelled())
                continue;
            switch (request.operation) {
            case Operation::Load:
                if (request.mode == Clipboard)
                    clipboard(lifetime, result);
                else
                    shortcuts(lifetime, result);
                break;
            case Operation::Copy: {
                const bool copied = request.mode == Clipboard ? copyClip(lifetime, request.value)
                                                               : copyShortcut(lifetime, request.value);
                if (!copied)
                    result.error = "复制失败";
                break;
            }
            case Operation::Remove:
                if (!removeClip(lifetime, request.value))
                    result.error = "无法删除剪贴板记录";
                break;
            }

            if (lifetime.cancelled())
                continue;
            {
                std::scoped_lock publish(mutex);
                results.push_back(std::move(result));
            }
            while (eventfd_write(wakeup, 1) < 0 && errno == EINTR) {}
        }
        g_main_context_pop_thread_default(context);
    }

    int wakeup;
    std::mutex mutex;
    std::condition_variable_any ready;
    std::deque<Request> requests;
    std::deque<Result> results;
    std::jthread thread;
};

Sources::Sources() : fd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
    if (fd < 0)
        throw std::runtime_error("launcher sources eventfd");
    try {
        worker = std::make_unique<Worker>(fd);
    } catch (...) {
        close(fd);
        throw;
    }
}

Sources::~Sources() {
    worker.reset();
    close(fd);
}

void Sources::load(Mode next) {
    worker->load(next);
    mode = next;
    loading = next != Apps;
    rows.clear();
    error.clear();
    ++revision;
}

void Sources::drain() {
    eventfd_t count;
    int status;
    do {
        status = eventfd_read(fd, &count);
    } while (status < 0 && errno == EINTR);
    if (status < 0)
        return;

    for (auto &result : worker->take()) {
        if (result.request.generation != worker->generation.load())
            continue;

        if (result.request.operation == Operation::Load) {
            rows = std::move(result.rows);
            loading = false;
        } else if (result.request.operation == Operation::Remove && result.error.empty()) {
            std::erase_if(rows, [&](const Row &row) { return row.id == result.request.value; });
        }
        error = std::move(result.error);
        ++revision;
    }
}

void Sources::activate(std::string id) {
    if (mode == Apps)
        return;
    const auto selected = std::ranges::find(rows, id, &Row::id);
    if (selected != rows.end())
        worker->action(Operation::Copy, mode, mode == Clipboard ? std::move(id) : selected->subtitle);
}

void Sources::remove(std::string id) {
    if (mode == Clipboard && std::ranges::find(rows, id, &Row::id) != rows.end())
        worker->action(Operation::Remove, mode, std::move(id));
}
