#include "sources.h"
#include "apps.h"
#include "render/core/image_decoder.h"
#include "render/core/image_resize.h"
#include "resources.h"
#include "shortcut_parser.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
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

constexpr std::size_t kMaxPreviewBytes = 16u * 1024u * 1024u;
constexpr std::size_t kMaxPreviewTextBytes = 1024u * 1024u;
constexpr std::size_t kMaxPreviewPixels = 16u * 1024u * 1024u;

enum class Operation { Load, Copy, Paste, CopyText, Remove, Shortcut };

struct Request {
    Operation operation;
    Sources::Mode mode;
    uint64_t generation;
    std::string value;
    std::vector<std::string> arguments{};
};

struct Result {
    Request request;
    std::vector<Sources::Row> rows;
    std::string error;
};

struct PreviewRequest {
    uint64_t listGeneration;
    uint64_t previewGeneration;
    std::string id;
};

struct PreviewResult {
    uint64_t listGeneration = 0;
    uint64_t previewGeneration = 0;
    Sources::Preview preview;
};

// Only list and preview requests are invalidated by a mode switch; preview
// requests are additionally invalidated by newer preview sequences. Explicit
// copy and deletion actions still finish if the launcher closes immediately.
struct Lifetime {
    std::stop_token stop;
    const std::atomic<uint64_t> &generation;
    const std::atomic<uint64_t> &previewGeneration;
    bool cancelOnListChange = false;
    uint64_t listGeneration = 0;
    bool cancelOnPreviewChange = false;
    uint64_t previewSeq = 0;

    bool cancelled() const {
        if (stop.stop_requested())
            return true;
        if (cancelOnListChange && generation.load(std::memory_order_acquire) != listGeneration)
            return true;
        if (cancelOnPreviewChange && previewGeneration.load(std::memory_order_acquire) != previewSeq)
            return true;
        return false;
    }
};

bool isNumericId(std::string_view id) {
    return !id.empty() && id.find_first_not_of("0123456789") == std::string_view::npos;
}

bool writeAll(int fd, std::string_view data) {
    while (!data.empty()) {
        const auto written = ::write(fd, data.data(), data.size());
        if (written < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (written == 0)
            return false;
        data.remove_prefix(static_cast<std::size_t>(written));
    }
    return true;
}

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

int64_t nowEpochMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

uint64_t parseNumericId(std::string_view id) {
    uint64_t value = 0;
    for (char c : id) {
        if (c < '0' || c > '9')
            return 0;
        value = value * 10 + static_cast<uint64_t>(c - '0');
    }
    return value;
}

std::string sha256Hex(std::string_view data) {
    g_autofree gchar *sum = g_compute_checksum_for_data(
        G_CHECKSUM_SHA256, reinterpret_cast<const guchar *>(data.data()), data.size());
    return sum ? std::string(sum) : std::string{};
}

std::filesystem::path clipboardMetaPath() {
    if (const char *dir = g_getenv("AFLOAT_STATE_DIR"); dir && *dir)
        return std::filesystem::path(dir) / "clipboard-meta.json";
    return std::filesystem::path(g_get_user_state_dir()) / "afloat/native/clipboard-meta.json";
}

struct ClipMetaItem {
    int64_t order = 0;
    int64_t seenMs = 0;
    int64_t pastedMs = 0;
    std::string hash;
};

struct PendingSelect {
    std::string oldId;
    std::string hash;
    int64_t order = 0;
    int64_t seenMs = 0;
    int64_t pastedMs = 0;
    uint64_t maxIdAtAction = 0;
    int64_t createdMs = 0;
};

struct ClipboardMeta {
    bool loaded = false;
    bool initialized = false;
    uint64_t maxSeenId = 0;
    int64_t nextOrder = 1;
    std::string activeId;
    std::unordered_map<std::string, ClipMetaItem> items;
    std::optional<PendingSelect> pending;

    void load() {
        if (loaded)
            return;
        loaded = true;
        const auto path = clipboardMetaPath();
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return;
        const auto doc = nlohmann::json::parse(in, nullptr, false);
        if (!doc.is_object())
            return;
        initialized = doc.value("initialized", true);
        maxSeenId = doc.value("maxSeenId", uint64_t{0});
        nextOrder = doc.value("nextOrder", int64_t{1});
        activeId = doc.value("activeId", std::string{});
        if (auto it = doc.find("items"); it != doc.end() && it->is_object()) {
            for (const auto &[id, obj] : it->items()) {
                if (!obj.is_object())
                    continue;
                ClipMetaItem item;
                item.order = obj.value("order", int64_t{0});
                item.seenMs = obj.value("seenMs", int64_t{0});
                item.pastedMs = obj.value("pastedMs", int64_t{0});
                item.hash = obj.value("hash", std::string{});
                items.emplace(id, std::move(item));
            }
        }
        if (auto it = doc.find("pending"); it != doc.end() && it->is_object()) {
            PendingSelect p;
            p.oldId = it->value("oldId", std::string{});
            p.hash = it->value("hash", std::string{});
            p.order = it->value("order", int64_t{0});
            p.seenMs = it->value("seenMs", int64_t{0});
            p.pastedMs = it->value("pastedMs", int64_t{0});
            p.maxIdAtAction = it->value("maxIdAtAction", uint64_t{0});
            p.createdMs = it->value("createdMs", int64_t{0});
            if (!p.oldId.empty() && !p.hash.empty())
                pending = std::move(p);
        }
    }

    void save() const {
        const auto path = clipboardMetaPath();
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        nlohmann::ordered_json doc;
        doc["initialized"] = initialized;
        doc["maxSeenId"] = maxSeenId;
        doc["nextOrder"] = nextOrder;
        doc["activeId"] = activeId;
        nlohmann::ordered_json itemsJson = nlohmann::ordered_json::object();
        for (const auto &[id, item] : items) {
            nlohmann::ordered_json obj;
            obj["order"] = item.order;
            if (item.seenMs > 0)
                obj["seenMs"] = item.seenMs;
            if (item.pastedMs > 0)
                obj["pastedMs"] = item.pastedMs;
            if (!item.hash.empty())
                obj["hash"] = item.hash;
            itemsJson[id] = std::move(obj);
        }
        doc["items"] = std::move(itemsJson);
        if (pending) {
            nlohmann::ordered_json p;
            p["oldId"] = pending->oldId;
            p["hash"] = pending->hash;
            p["order"] = pending->order;
            p["seenMs"] = pending->seenMs;
            p["pastedMs"] = pending->pastedMs;
            p["maxIdAtAction"] = pending->maxIdAtAction;
            p["createdMs"] = pending->createdMs;
            doc["pending"] = std::move(p);
        }
        const auto text = doc.dump();
        const auto tmp = path.string() + ".tmp";
        int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd < 0)
            return;
        const bool ok = writeAll(fd, text);
        ::close(fd);
        if (ok)
            std::filesystem::rename(tmp, path, ec);
        else
            std::filesystem::remove(tmp, ec);
    }

    void recordSelect(const std::string &id, int64_t nowMs) {
        load();
        activeId = id;
        auto it = items.find(id);
        if (it == items.end()) {
            ClipMetaItem fresh;
            fresh.order = nextOrder++;
            fresh.pastedMs = nowMs;
            it = items.emplace(id, std::move(fresh)).first;
        } else {
            it->second.pastedMs = nowMs;
        }
        if (!it->second.hash.empty()) {
            pending = PendingSelect{id, it->second.hash, it->second.order, it->second.seenMs,
                                    it->second.pastedMs, maxSeenId, nowMs};
        }
        save();
    }

    void remove(const std::string &id) {
        load();
        bool dirty = items.erase(id) > 0;
        if (activeId == id) {
            activeId.clear();
            dirty = true;
        }
        if (pending && pending->oldId == id) {
            pending.reset();
            dirty = true;
        }
        if (dirty)
            save();
    }
};

void clipboard(const Lifetime &lifetime, Result &result, ClipboardMeta &meta) {
    const char *argv[] = {"cliphist", "list", nullptr};
    g_autoptr(GBytes) bytes = nullptr;
    if (!command(lifetime, argv, &bytes)) {
        result.error = "剪贴板历史不可用";
        return;
    }
    meta.load();
    struct RawEntry {
        Sources::Row row;
        uint64_t numId = 0;
        std::string hash;
        int64_t order = 0;
    };
    std::vector<RawEntry> entries;
    std::unordered_set<std::string> presentIds;
    uint64_t highestId = meta.maxSeenId;

    auto lines = view(bytes);
    while (!lines.empty() && !lifetime.cancelled()) {
        const auto end = lines.find('\n');
        const auto line = lines.substr(0, end);
        lines.remove_prefix(end == lines.npos ? lines.size() : end + 1);
        const auto tab = line.find('\t');
        if (tab == line.npos || tab == 0 || line.substr(0, tab).find_first_not_of("0123456789") != line.npos)
            continue;
        auto idView = line.substr(0, tab);
        auto preview = line.substr(tab + 1);
        if (preview.ends_with('\r'))
            preview.remove_suffix(1);
        g_autofree char *valid = preview.empty() ? g_strdup("(empty)")
                                               : g_utf8_make_valid(preview.data(), preview.size());
        const char *kind = preview.starts_with("[[ binary data") ? "二进制数据" : "文本";
        std::string id(idView);
        const uint64_t numId = parseNumericId(idView);
        highestId = std::max(highestId, numId);
        presentIds.insert(id);
        RawEntry entry;
        entry.row = {id, valid, kind, fold(std::string(valid) + " " + kind), {}};
        entry.numId = numId;
        entry.hash = sha256Hex(preview);
        entries.push_back(std::move(entry));
    }
    if (lifetime.cancelled())
        return;

    const int64_t nowMs = nowEpochMs();
    bool dirty = false;

    if (!meta.initialized) {
        meta.initialized = true;
        int64_t order = static_cast<int64_t>(entries.size());
        for (auto &entry : entries) {
            ClipMetaItem item;
            item.order = order--;
            item.hash = entry.hash;
            entry.order = item.order;
            meta.items.emplace(entry.row.id, std::move(item));
        }
        meta.nextOrder = static_cast<int64_t>(entries.size()) + 1;
        meta.maxSeenId = highestId;
        if (!entries.empty())
            meta.activeId = entries.front().row.id;
        dirty = true;
    } else {
        // Expire stale pending selection if nothing replaced it within 5 minutes.
        if (meta.pending && nowMs - meta.pending->createdMs > 5LL * 60LL * 1000LL) {
            meta.pending.reset();
            dirty = true;
        }
        // Assign order/timestamps to newly seen entries from oldest to newest.
        std::string newestExternalId;
        uint64_t newestExternalNumId = 0;
        for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
            auto found = meta.items.find(it->row.id);
            if (found != meta.items.end()) {
                it->order = found->second.order;
                if (found->second.hash.empty() && !it->hash.empty()) {
                    found->second.hash = it->hash;
                    dirty = true;
                }
                it->row.timestampMs = std::max(found->second.pastedMs, found->second.seenMs);
                continue;
            }
            ClipMetaItem item;
            if (meta.pending && it->numId > meta.pending->maxIdAtAction && it->hash == meta.pending->hash) {
                // This new cliphist ID is the deduplicated replacement caused by our own wl-copy.
                // Inherit its original order and seenMs so the row does not jump.
                item.order = meta.pending->order;
                item.seenMs = meta.pending->seenMs;
                item.pastedMs = meta.pending->pastedMs > 0 ? meta.pending->pastedMs : nowMs;
                item.hash = it->hash;
                meta.activeId = it->row.id;
                meta.pending.reset();
            } else {
                item.order = meta.nextOrder++;
                if (it->numId > meta.maxSeenId)
                    item.seenMs = nowMs;
                item.hash = it->hash;
                if (it->numId > meta.maxSeenId && it->numId >= newestExternalNumId) {
                    newestExternalNumId = it->numId;
                    newestExternalId = it->row.id;
                }
            }
            it->order = item.order;
            it->row.timestampMs = std::max(item.pastedMs, item.seenMs);
            meta.items.emplace(it->row.id, std::move(item));
            dirty = true;
        }
        if (!newestExternalId.empty()) {
            meta.activeId = newestExternalId;
            dirty = true;
        }
        if (highestId > meta.maxSeenId) {
            meta.maxSeenId = highestId;
            dirty = true;
        }
        for (auto it = meta.items.begin(); it != meta.items.end();) {
            if (!presentIds.contains(it->first)) {
                it = meta.items.erase(it);
                dirty = true;
            } else {
                ++it;
            }
        }
        if (!meta.activeId.empty() && !presentIds.contains(meta.activeId) && !meta.pending && !entries.empty()) {
            meta.activeId = entries.front().row.id;
            dirty = true;
        }
    }

    if (dirty)
        meta.save();

    std::ranges::sort(entries, [](const RawEntry &a, const RawEntry &b) {
        return std::tie(a.order, a.numId) > std::tie(b.order, b.numId);
    });

    result.rows.reserve(entries.size());
    for (auto &entry : entries) {
        entry.row.isCurrent = !meta.activeId.empty() && entry.row.id == meta.activeId;
        result.rows.push_back(std::move(entry.row));
    }
}

bool pasteShortcut(const Lifetime &lifetime) {
    // Allow Niri to release layer-shell keyboard exclusivity and restore focus.
    std::this_thread::sleep_for(120ms);
    if (lifetime.stop.stop_requested())
        return false;
    const char *argv[] = {"wtype", "-M", "ctrl", "-k", "v", "-m", "ctrl", nullptr};
    return command(lifetime, argv);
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

bool copyPlainText(const Lifetime &lifetime, const std::string &text) {
    g_autoptr(GBytes) input = g_bytes_new_static(text.data(), text.size());
    const char *argv[] = {"wl-copy", "--type", "text/plain;charset=utf-8", nullptr};
    return command(lifetime, argv, nullptr, input);
}

enum class CaptureStatus { Ok, TooLarge, Cancelled, Failed };

struct BoundedCapture {
    GSubprocess *process;
    GCancellable *cancellable;
    const Lifetime &lifetime;
    Clock::time_point deadline;
    bool cancelled = false;
    bool timedOut = false;
    bool chunkReady = false;
    gssize chunkBytes = 0;
    bool waitDone = false;
    bool waitSuccess = false;
};

// Reads stdout incrementally with a hard byte cap so oversized clipboard items
// are aborted immediately without buffering unbounded data or writing to disk.
CaptureStatus captureBounded(const Lifetime &lifetime, const char *const *argv, std::string_view stdinData,
                             std::size_t maxBytes, std::vector<std::uint8_t> &out) {
    out.clear();
    if (lifetime.cancelled())
        return CaptureStatus::Cancelled;

    g_autofd int inputFd = -1;
    if (!stdinData.empty()) {
        inputFd = memfd_create("afloat-clip-id", MFD_CLOEXEC);
        if (inputFd < 0 || !writeAll(inputFd, stdinData) || lseek(inputFd, 0, SEEK_SET) < 0)
            return CaptureStatus::Failed;
    }

    const auto flags = GSubprocessFlags(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(flags);
    if (inputFd >= 0)
        g_subprocess_launcher_take_stdin_fd(launcher, std::exchange(inputFd, -1));
    if (lifetime.cancelled())
        return CaptureStatus::Cancelled;

    g_autoptr(GSubprocess) process = g_subprocess_launcher_spawnv(launcher, argv, nullptr);
    if (!process)
        return CaptureStatus::Failed;

    GInputStream *stdoutPipe = g_subprocess_get_stdout_pipe(process);
    if (!stdoutPipe) {
        g_subprocess_force_exit(process);
        return CaptureStatus::Failed;
    }

    g_autoptr(GCancellable) cancellable = g_cancellable_new();
    BoundedCapture capture{process, cancellable, lifetime, Clock::now() + 5s};
    g_autoptr(GSource) timeout = g_timeout_source_new(25);
    g_source_set_callback(timeout, [](void *data) -> gboolean {
        auto &state = *static_cast<BoundedCapture *>(data);
        if (state.lifetime.cancelled()) {
            state.cancelled = true;
            g_cancellable_cancel(state.cancellable);
            g_subprocess_force_exit(state.process);
            return G_SOURCE_REMOVE;
        }
        if (Clock::now() >= state.deadline) {
            state.timedOut = true;
            g_cancellable_cancel(state.cancellable);
            g_subprocess_force_exit(state.process);
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }, &capture, nullptr);
    auto *context = g_main_context_get_thread_default();
    g_source_attach(timeout, context);

    std::array<std::uint8_t, 65536> chunk{};
    bool readEof = false;
    bool readError = false;
    bool tooLarge = false;
    while (!lifetime.cancelled() && !capture.cancelled && !capture.timedOut) {
        capture.chunkReady = false;
        capture.chunkBytes = 0;
        g_input_stream_read_async(stdoutPipe, chunk.data(), chunk.size(), G_PRIORITY_DEFAULT, cancellable,
            [](GObject *source, GAsyncResult *result, void *data) {
                auto &state = *static_cast<BoundedCapture *>(data);
                state.chunkBytes = g_input_stream_read_finish(G_INPUT_STREAM(source), result, nullptr);
                state.chunkReady = true;
            }, &capture);
        while (!capture.chunkReady)
            g_main_context_iteration(context, true);

        if (lifetime.cancelled() || capture.cancelled)
            break;
        if (capture.chunkBytes < 0) {
            readError = true;
            break;
        }
        if (capture.chunkBytes == 0) {
            readEof = true;
            break;
        }
        const auto count = static_cast<std::size_t>(capture.chunkBytes);
        if (count > maxBytes || out.size() > maxBytes - count) {
            tooLarge = true;
            break;
        }
        if (out.size() + count > out.capacity())
            out.reserve(std::min(maxBytes, std::max(out.size() + count, out.capacity() * 2)));
        out.insert(out.end(), chunk.data(), chunk.data() + count);
    }

    if (readEof && !lifetime.cancelled() && !capture.cancelled && !capture.timedOut) {
        g_subprocess_wait_async(process, cancellable,
            [](GObject *source, GAsyncResult *result, void *data) {
                auto &state = *static_cast<BoundedCapture *>(data);
                state.waitSuccess = g_subprocess_wait_finish(G_SUBPROCESS(source), result, nullptr);
                state.waitDone = true;
            }, &capture);
        while (!capture.waitDone)
            g_main_context_iteration(context, true);
    } else {
        g_cancellable_cancel(cancellable);
        g_subprocess_force_exit(process);
    }

    g_source_destroy(timeout);
    g_input_stream_close(stdoutPipe, nullptr, nullptr);

    if (lifetime.cancelled() || capture.cancelled) {
        g_subprocess_force_exit(process);
        out.clear();
        return CaptureStatus::Cancelled;
    }
    if (tooLarge) {
        g_subprocess_force_exit(process);
        out.clear();
        return CaptureStatus::TooLarge;
    }
    if (capture.timedOut || readError || !readEof || !capture.waitSuccess || !g_subprocess_get_successful(process)) {
        g_subprocess_force_exit(process);
        out.clear();
        return CaptureStatus::Failed;
    }
    return CaptureStatus::Ok;
}

bool isPlainText(const std::vector<std::uint8_t> &raw) {
    if (raw.empty())
        return false;
    for (const std::uint8_t byte : raw) {
        if (byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\r')
            return false;
        if (byte == 0x7f)
            return false;
    }
    return g_utf8_validate(reinterpret_cast<const char *>(raw.data()), static_cast<gssize>(raw.size()), nullptr) !=
           FALSE;
}

// Use the same platform MIME detector as whole-item copy. Reject generic
// binary data before the decoder can guess a headerless format.
bool looksLikeRasterImage(const std::vector<std::uint8_t> &raw) {
    g_autofree char *type = g_content_type_guess(nullptr, raw.data(), std::min<size_t>(raw.size(), 8192), nullptr);
    g_autofree char *mime = g_content_type_get_mime_type(type);
    return mime && g_str_has_prefix(mime, "image/");
}

PreviewResult previewClip(const Lifetime &lifetime, const PreviewRequest &request) {
    PreviewResult result{request.listGeneration, request.previewGeneration, {}};
    result.preview.id = request.id;
    result.preview.loading = false;

    if (!isNumericId(request.id)) {
        result.preview.error = "无效的剪贴板条目";
        return result;
    }

    // cliphist decode expects the tab delimiter of a list row. With a bare
    // newline it parses the newline as part of the numeric id.
    const auto input = request.id + "\t\n";
    const char *argv[] = {"cliphist", "decode", nullptr};
    std::vector<std::uint8_t> raw;
    switch (captureBounded(lifetime, argv, input, kMaxPreviewBytes, raw)) {
    case CaptureStatus::Cancelled:
        return result;
    case CaptureStatus::TooLarge:
        result.preview.error = "预览内容过大";
        return result;
    case CaptureStatus::Failed:
        result.preview.error = "无法读取剪贴板预览";
        return result;
    case CaptureStatus::Ok:
        break;
    }

    if (lifetime.cancelled())
        return result;

    if (raw.empty()) {
        result.preview.error = "预览内容为空";
        return result;
    }

    if (isPlainText(raw)) {
        if (raw.size() > kMaxPreviewTextBytes) {
            result.preview.error = "文本内容过大，无法预览";
            return result;
        }
        result.preview.text.assign(reinterpret_cast<const char *>(raw.data()), raw.size());
        return result;
    }

    if (!looksLikeRasterImage(raw)) {
        result.preview.error = "不支持预览该二进制数据";
        return result;
    }

    if (lifetime.cancelled())
        return result;

    auto decoded = decodeRasterImage(raw.data(), raw.size(), kMaxPreviewPixels);
    if (lifetime.cancelled())
        return result;
    if (!decoded) {
        result.preview.error =
            decoded.error().contains("exceed limit") ? "图像尺寸超出预览限制" : "无法解码图像预览";
        return result;
    }

    const int width = decoded->width;
    const int height = decoded->height;
    const std::uint64_t pixels =
        (width > 0 && height > 0) ? static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) : 0;
    if (pixels == 0 || pixels > kMaxPreviewPixels ||
        decoded->pixels.size() != static_cast<std::size_t>(pixels) * 4) {
        result.preview.error = "无法解码图像预览";
        return result;
    }

    // Bound GPU transfers; derive the rail thumbnail from the same decode.
    auto &preview = result.preview;
    const auto extent = fitImageWithin(width, height, 2048, 2048);
    preview.rasterWidth = extent.width;
    preview.rasterHeight = extent.height;
    preview.rgba = extent.width == width && extent.height == height
                       ? std::move(decoded->pixels)
                       : resizeToRgba(decoded->pixels.data(), width, height, ResizeSourceLayout::Rgba,
                                      extent.width, extent.height);
    if (preview.rgba.empty() || lifetime.cancelled()) {
        preview.error = "无法缩放图像";
        return result;
    }
    const auto thumb = fitImageWithin(extent.width, extent.height, 72, 104);
    preview.thumbWidth = thumb.width;
    preview.thumbHeight = thumb.height;
    preview.thumbnail = resizeToRgba(preview.rgba.data(), extent.width, extent.height,
                                     ResizeSourceLayout::Rgba, thumb.width, thumb.height);
    result.preview.width = width;
    result.preview.height = height;
    return result;
}

std::string safeUtf8(std::string_view text) {
    if (text.empty())
        return {};
    if (g_utf8_validate(text.data(), static_cast<gssize>(text.size()), nullptr))
        return std::string(text);
    g_autofree char *valid = g_utf8_make_valid(text.data(), static_cast<gssize>(text.size()));
    return valid ? std::string(valid) : std::string{};
}

std::string collateKey(const std::string &text) {
    g_autofree char *key = g_utf8_collate_key(text.c_str(), -1);
    return key ? std::string(key) : text;
}

void shortcuts(const Lifetime &lifetime, Result &result) {
    const auto &helper = resources::shortcutsHelper();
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

    const auto cancelled = [&lifetime] { return lifetime.cancelled(); };
    std::vector<shortcut::ShortcutEntry> entries;
    std::size_t fileIndex = 0;
    for (const auto &entry : dump["files"]) {
        if (lifetime.cancelled())
            return;
        if (entry.is_object() && entry.contains("text") && entry["text"].is_string()) {
            const auto &rawText = entry["text"].get_ref<const std::string &>();
            std::string sanitized;
            std::string_view source = rawText;
            if (!rawText.empty() && !g_utf8_validate(rawText.data(), static_cast<gssize>(rawText.size()), nullptr)) {
                sanitized = safeUtf8(rawText);
                source = sanitized;
            }
            shortcut::KdlBindsParser(source).append(fileIndex, entries, cancelled);
        }
        ++fileIndex;
    }

    if (lifetime.cancelled())
        return;

    struct RankedRow {
        Sources::Row row;
        std::string exactKey;
    };

    std::vector<RankedRow> ranked;
    ranked.reserve(entries.size());

    for (auto &entry : entries) {
        if (lifetime.cancelled())
            return;

        auto sequence = safeUtf8(entry.sequence);
        if (sequence.empty())
            continue;
        auto detail = safeUtf8(entry.detail);
        auto overlayTitle = safeUtf8(entry.overlayTitle);
        auto category = safeUtf8(entry.category);

        // Mirrors NiriShortcutParser.js:399 & NiriShortcutService.qml:66.
        auto title = !overlayTitle.empty() ? std::move(overlayTitle) : shortcut::prettyActionLabel(detail);
        if (title.empty())
            title = "未命名快捷键";

        // Mirrors LauncherAdapters.js:1098-1099; keep pure combo in row.sequence.
        auto subtitle = detail.empty() ? sequence : sequence + " · " + detail;

        Sources::Row row;
        row.id = std::move(entry.id);
        row.search = fold(normalizedText(title + " " + sequence + " " + detail + " " + category));
        row.title = std::move(title);
        row.subtitle = std::move(subtitle);
        row.sequence = std::move(sequence);
        row.category = std::move(category);
        row.arguments = std::move(entry.arguments);

        // LauncherLogic uses the displayed title, not its search key.
        auto exactKey = collateKey(row.title);
        ranked.push_back({std::move(row), std::move(exactKey)});
    }

    if (lifetime.cancelled())
        return;

    std::ranges::sort(ranked, [](const RankedRow &a, const RankedRow &b) {
        return std::tie(a.exactKey, a.row.id) < std::tie(b.exactKey, b.row.id);
    });

    result.rows.reserve(ranked.size());
    for (auto &item : ranked)
        result.rows.push_back(std::move(item.row));
}
} // namespace

struct Sources::Worker {
    explicit Worker(int wakeup) : wakeup(wakeup), thread([this](std::stop_token stop) { run(stop); }) {}

    void load(Mode mode) {
        {
            std::scoped_lock lock(mutex);
            const auto current = ++generation;
            ++previewGeneration;
            pendingPreview.reset();
            previewResult.reset();
            std::erase_if(operations, [](const Request &request) {
                return request.operation == Operation::Load;
            });
            if (mode != Apps)
                operations.push_back({Operation::Load, mode, current, {}});
        }
        ready.notify_one();
    }

    void action(Operation operation, Mode mode, std::string value, std::vector<std::string> args = {}) {
        {
            std::scoped_lock lock(mutex);
            operations.push_back({operation, mode, generation.load(std::memory_order_acquire), std::move(value),
                                  std::move(args)});
        }
        ready.notify_one();
    }

    void requestPreview(std::string id) {
        {
            std::scoped_lock lock(mutex);
            const auto seq = ++previewGeneration;
            previewResult.reset();
            pendingPreview = PreviewRequest{generation.load(std::memory_order_acquire), seq, std::move(id)};
        }
        ready.notify_one();
    }

    void cancelPreview() {
        std::scoped_lock lock(mutex);
        ++previewGeneration;
        pendingPreview.reset();
        previewResult.reset();
    }

    struct Batch {
        std::deque<Result> results;
        std::optional<PreviewResult> preview;
    };

    Batch take() {
        std::scoped_lock lock(mutex);
        return {std::exchange(results, {}), std::exchange(previewResult, std::nullopt)};
    }

    std::atomic<uint64_t> generation{0};
    std::atomic<uint64_t> previewGeneration{0};

  private:
    void run(std::stop_token stop) {
        g_autoptr(GMainContext) context = g_main_context_new();
        g_main_context_push_thread_default(context);
        while (!stop.stop_requested()) {
            std::optional<Request> operation;
            std::optional<PreviewRequest> previewRequest;
            {
                std::unique_lock lock(mutex);
                if (!ready.wait(lock, stop, [this] { return !operations.empty() || pendingPreview.has_value(); }))
                    break;
                if (!operations.empty()) {
                    operation = std::move(operations.front());
                    operations.pop_front();
                } else {
                    previewRequest = std::exchange(pendingPreview, std::nullopt);
                }
            }

            if (operation) {
                Result result{std::move(*operation), {}, {}};
                const auto &request = result.request;
                const Lifetime lifetime{
                    stop, generation, previewGeneration, request.operation == Operation::Load, request.generation,
                    false, 0};
                if (lifetime.cancelled())
                    continue;
                switch (request.operation) {
                case Operation::Load:
                    if (request.mode == Clipboard)
                        clipboard(lifetime, result, clipMeta);
                    else
                        shortcuts(lifetime, result);
                    break;
                case Operation::Copy: {
                    if (request.mode == Clipboard)
                        clipMeta.recordSelect(request.value, nowEpochMs());
                    const bool copied = request.mode == Clipboard ? copyClip(lifetime, request.value)
                                                                  : copyPlainText(lifetime, request.value);
                    if (!copied)
                        result.error = "复制失败";
                    break;
                }
                case Operation::Paste: {
                    if (request.mode == Clipboard)
                        clipMeta.recordSelect(request.value, nowEpochMs());
                    const bool copied = request.mode == Clipboard ? copyClip(lifetime, request.value)
                                                                  : copyPlainText(lifetime, request.value);
                    if (!copied) {
                        result.error = "复制失败";
                        break;
                    }
                    if (!pasteShortcut(lifetime))
                        result.error = "自动粘贴失败，内容已复制";
                    break;
                }
                case Operation::CopyText:
                    copyPlainText(lifetime, request.value);
                    continue;
                case Operation::Shortcut: {
                    const auto &args = request.arguments;
                    if (args.empty() || args.front().empty() || args.front().starts_with('-')) {
                        result.error = "无效的快捷键动作";
                        break;
                    }
                    std::vector<const char *> argv{"niri", "msg", "action", args.front().c_str()};
                    if (args.front() == "spawn" || args.front() == "spawn-sh")
                        argv.push_back("--");
                    for (size_t i = 1; i < args.size(); ++i)
                        argv.push_back(args[i].c_str());
                    argv.push_back(nullptr);
                    if (!command(lifetime, argv.data()))
                        result.error = "快捷键动作失败";
                    break;
                }
                case Operation::Remove:
                    if (!removeClip(lifetime, request.value))
                        result.error = "无法删除剪贴板记录";
                    else
                        clipMeta.remove(request.value);
                    break;
                }

                if (lifetime.cancelled())
                    continue;
                {
                    std::scoped_lock publish(mutex);
                    results.push_back(std::move(result));
                }
                while (eventfd_write(wakeup, 1) < 0 && errno == EINTR) {}
                continue;
            }

            if (previewRequest) {
                const Lifetime lifetime{stop,
                                        generation,
                                        previewGeneration,
                                        true,
                                        previewRequest->listGeneration,
                                        true,
                                        previewRequest->previewGeneration};
                if (lifetime.cancelled())
                    continue;
                auto result = previewClip(lifetime, *previewRequest);
                if (lifetime.cancelled())
                    continue;
                bool published = false;
                {
                    std::scoped_lock publish(mutex);
                    if (result.listGeneration == generation.load(std::memory_order_acquire) &&
                        result.previewGeneration == previewGeneration.load(std::memory_order_acquire)) {
                        previewResult = std::move(result);
                        published = true;
                    }
                }
                if (published)
                    while (eventfd_write(wakeup, 1) < 0 && errno == EINTR) {}
            }
        }
        g_main_context_pop_thread_default(context);
    }

    int wakeup;
    std::mutex mutex;
    std::condition_variable_any ready;
    std::deque<Request> operations;
    std::optional<PreviewRequest> pendingPreview;
    std::deque<Result> results;
    std::optional<PreviewResult> previewResult;
    ClipboardMeta clipMeta;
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
    shortcutStatus = ShortcutStatus::Idle;
    loading = next != Apps;
    rows.clear();
    error.clear();
    preview = {};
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

    auto batch = worker->take();
    for (auto &result : batch.results) {
        if (result.request.generation != worker->generation.load(std::memory_order_acquire))
            continue;

        if (result.request.mode == Shortcuts && result.request.operation != Operation::Load) {
            shortcutStatus = result.error.empty() ? ShortcutStatus::Done : ShortcutStatus::Failed;
            continue;
        }
        if (result.request.operation == Operation::Load) {
            rows = std::move(result.rows);
            loading = false;
        } else if (result.request.operation == Operation::Remove && result.error.empty()) {
            std::erase_if(rows, [&](const Row &row) { return row.id == result.request.value; });
            if (preview.id == result.request.value) {
                worker->cancelPreview();
                preview = {};
            }
        }
        error = std::move(result.error);
        ++revision;
    }

    if (batch.preview &&
        batch.preview->listGeneration == worker->generation.load(std::memory_order_acquire) &&
        batch.preview->previewGeneration == worker->previewGeneration.load(std::memory_order_acquire) &&
        mode == Clipboard &&
        preview.id == batch.preview->preview.id) {
        preview = std::move(batch.preview->preview);
    }
}

void Sources::activate(std::string id, bool copyOnly, bool paste) {
    if (mode == Apps)
        return;
    const auto selected = std::ranges::find(rows, id, &Row::id);
    if (selected == rows.end())
        return;
    if (mode == Clipboard) {
        const int64_t nowMs = nowEpochMs();
        for (auto &row : rows)
            row.isCurrent = (row.id == id);
        selected->timestampMs = nowMs;
        ++revision;
        worker->action(paste ? Operation::Paste : Operation::Copy, mode, std::move(id));
        return;
    }
    if (shortcutStatus == ShortcutStatus::Running)
        return;
    shortcutStatus = ShortcutStatus::Running;
    if (copyOnly)
        worker->action(Operation::Copy, mode, selected->sequence);
    else
        worker->action(Operation::Shortcut, mode, {}, selected->arguments);
}

void Sources::remove(std::string id) {
    if (mode != Clipboard || std::ranges::find(rows, id, &Row::id) == rows.end())
        return;
    if (preview.id == id) {
        worker->cancelPreview();
        preview = {};
    }
    worker->action(Operation::Remove, mode, std::move(id));
}

void Sources::requestPreview(std::string id) {
    if (id.empty() || mode != Clipboard || !isNumericId(id) ||
        std::ranges::find(rows, id, &Row::id) == rows.end()) {
        worker->cancelPreview();
        preview = {};
        return;
    }
    if (preview.id == id && (preview.loading || preview.error.empty()))
        return;
    preview = {};
    preview.id = id;
    preview.loading = true;
    worker->requestPreview(std::move(id));
}

void Sources::copyText(std::string text) {
    if (text.empty())
        return;
    worker->action(Operation::CopyText, mode, std::move(text));
}
