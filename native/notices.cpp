#include "notices.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <gio/gio.h>
#include <list>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>

namespace {
constexpr auto name = "org.freedesktop.Notifications";
constexpr auto path = "/org/freedesktop/Notifications";
constexpr auto busName = "org.freedesktop.DBus";
constexpr auto busPath = "/org/freedesktop/DBus";
constexpr auto protocol = R"(<node><interface name="org.freedesktop.Notifications">
<method name="Notify">
  <arg name="app_name" type="s" direction="in"/>
  <arg name="replaces_id" type="u" direction="in"/>
  <arg name="app_icon" type="s" direction="in"/>
  <arg name="summary" type="s" direction="in"/>
  <arg name="body" type="s" direction="in"/>
  <arg name="actions" type="as" direction="in"/>
  <arg name="hints" type="a{sv}" direction="in"/>
  <arg name="expire_timeout" type="i" direction="in"/>
  <arg name="id" type="u" direction="out"/>
</method>
<method name="CloseNotification"><arg name="id" type="u" direction="in"/></method>
<method name="GetCapabilities"><arg name="capabilities" type="as" direction="out"/></method>
<method name="GetServerInformation">
  <arg name="name" type="s" direction="out"/>
  <arg name="vendor" type="s" direction="out"/>
  <arg name="version" type="s" direction="out"/>
  <arg name="spec_version" type="s" direction="out"/>
</method>
<signal name="NotificationClosed"><arg name="id" type="u"/><arg name="reason" type="u"/></signal>
<signal name="ActionInvoked"><arg name="id" type="u"/><arg name="action_key" type="s"/></signal>
</interface></node>)";

constexpr int historyLimit = 120;
constexpr int imageDimensionLimit = 512;
constexpr gsize imageBytesLimit = 2 * 1024 * 1024;
constexpr std::size_t retainedImageBytesLimit = 8 * 1024 * 1024;
constexpr gint64 noDeadline = -1;

struct Unref {
    void operator()(GVariant *value) const { g_variant_unref(value); }
};
using Value = std::unique_ptr<GVariant, Unref>;

std::string copyText(std::string_view text, std::size_t limit) {
    if (text.size() <= limit)
        return std::string(text);
    while ((static_cast<unsigned char>(text[limit]) & 0xc0) == 0x80)
        --limit;
    return std::string(text.substr(0, limit));
}

const char *hintText(GVariant *hints, const char *key) {
    const char *text;
    return g_variant_lookup(hints, key, "&s", &text) ? text : "";
}

std::shared_ptr<const Notices::Image> decodeImage(GVariant *hints, const char *key) {
    Value image(g_variant_lookup_value(hints, key, G_VARIANT_TYPE("(iiibiiay)")));
    if (!image)
        return {};

    gint width, height, stride, bits, channels;
    gboolean alpha;
    GVariant *bytes;
    g_variant_get(image.get(), "(iiibii@ay)", &width, &height, &stride, &alpha, &bits, &channels, &bytes);
    Value pixels(bytes);
    if (width < 1 || width > imageDimensionLimit || height < 1 || height > imageDimensionLimit || bits != 8 ||
        channels != (alpha ? 4 : 3) || stride < width * channels)
        return {};

    // GdkPixbuf's last row need not include the trailing stride padding.
    const auto lastPixel = guint64(stride) * (height - 1) + width * channels;
    gsize length;
    auto data = static_cast<const std::uint8_t *>(g_variant_get_fixed_array(bytes, &length, 1));
    if (length < lastPixel || length > imageBytesLimit)
        return {};

    auto result = std::make_shared<Notices::Image>();
    result->width = width;
    result->height = height;
    result->rgba.resize(width * height * 4);
    for (int y = 0; y < height; ++y) {
        auto row = data + gsize(stride) * y;
        auto out = result->rgba.data() + y * width * 4;
        if (alpha) {
            std::memcpy(out, row, width * 4);
            continue;
        }
        for (int x = 0; x < width; ++x) {
            std::memcpy(out + x * 4, row + x * 3, 3);
            out[x * 4 + 3] = 255;
        }
    }
    return result;
}

void readIcon(Notices::Entry &entry, const char *appIcon, GVariant *hints) {
    // Priority for a host that displays only one image: notification spec §5.1.
    entry.image = decodeImage(hints, "image-data");
    if (!entry.image)
        entry.image = decodeImage(hints, "image_data");
    const char *icon = hintText(hints, "image-path");
    if (!*icon)
        icon = hintText(hints, "image_path");
    if (!*icon)
        icon = appIcon;
    entry.icon = copyText(icon, 4096);
    if (!entry.image && entry.icon.empty())
        entry.image = decodeImage(hints, "icon_data");
}

struct Record {
    Notices::Entry entry;
    std::string sender; // Empty after the D-Bus notification is closed.
    gint64 deadline = noDeadline;
    gint64 pausedFor = 0;
    int timeout = 0;
    bool resident = false;
};

struct Snapshot {
    std::vector<Notices::Entry> history;
    bool connected = false, dnd = false;
    std::uint64_t revision = 0;
};

enum class Operation {
    Dnd,
    Suppress,
    Dismiss,
    Remove,
    Invoke,
    ToggleSticky,
    MarkRead,
    MarkReadOne,
    Clear,
    Hover,
    Config,
    PostLocal
};
enum class CloseReason : guint32 { Expired = 1, Dismissed = 2, Client = 3, Undisplayed = 4 };
struct Command {
    Operation operation;
    std::uint32_t id = 0;
    bool enabled = false;
    std::string action = {};
    Notices::Config config = {};
    Notices::LocalRequest local = {};
};
} // namespace

struct Notices::Worker {
    int fd;
    Config config;
    GMainContext *context = g_main_context_new();
    GCancellable *cancel = g_cancellable_new();
    GDBusConnection *bus = nullptr;
    std::mutex mutex;
    std::vector<Command> commands;
    std::shared_ptr<const Snapshot> latest;
    std::list<Record> records;
    std::uint32_t lastId = 0, hovered = 0;
    std::uint64_t revision = 0;
    bool connected = false, suppressed = false, dirty = false;
    std::jthread thread;

    Worker(int fd, Config config) : fd(fd), config(config), thread([this] { run(); }) {}
    ~Worker() {
        g_cancellable_cancel(cancel);
        g_main_context_wakeup(context);
        thread.join();
        g_object_unref(cancel);
        g_main_context_unref(context);
    }

    void send(Command command) {
        {
            std::lock_guard lock(mutex);
            commands.push_back(std::move(command));
        }
        g_main_context_wakeup(context);
    }

    auto find(std::uint32_t id) {
        return std::ranges::find(records, id, [](const Record &record) { return record.entry.id; });
    }

    std::uint32_t nextId() {
        do {
            ++lastId;
        } while (lastId == 0 || find(lastId) != records.end());
        return lastId;
    }

    void signal(const std::string &sender, const char *event, GVariant *arguments) {
        g_dbus_connection_emit_signal(bus, sender.c_str(), path, name, event, arguments, nullptr);
    }

    void close(Record &record, CloseReason reason) {
        if (record.sender.empty())
            return;
        auto sender = std::exchange(record.sender, {});
        if (hovered == record.entry.id)
            hovered = 0;
        record.entry.popup = false;
        record.entry.actions.clear();
        record.deadline = noDeadline;
        record.pausedFor = 0;
        if (connected && sender != "__local__")
            signal(sender, "NotificationClosed", g_variant_new("(uu)", record.entry.id, guint32(reason)));
        dirty = true;
    }

    void makeRoomForPopup() {
        auto showing = [](const Record &record) { return record.entry.popup; };
        if (std::ranges::count_if(records, showing) < config.maxVisible)
            return;
        // Prefer retiring the oldest expirable popup before a persistent one.
        auto victim = std::find_if(records.rbegin(), records.rend(),
                                   [&](const Record &record) { return showing(record) && record.timeout > 0; });
        if (victim == records.rend())
            victim = std::find_if(records.rbegin(), records.rend(), showing);
        if (victim != records.rend())
            close(*victim, CloseReason::Undisplayed);
    }

    void boundHistory() {
        if (records.size() > historyLimit) {
            close(records.back(), CloseReason::Undisplayed);
            records.pop_back();
        }
        std::size_t retainedBytes = 0;
        for (auto &record : records) {
            auto &image = record.entry.image;
            if (!image)
                continue;
            if (retainedBytes + image->rgba.size() > retainedImageBytesLimit)
                image.reset();
            else
                retainedBytes += image->rgba.size();
        }
    }

    int defaultTimeout(int urgency) const {
        if (urgency == 0)
            return std::max(0, config.timeoutLow);
        if (urgency == 2)
            return std::max(0, config.timeoutCritical);
        return std::max(0, config.timeout);
    }

    Record &notify(const char *sender, GVariant *args) {
        const char *app, *icon, *summary, *body;
        guint32 replaces;
        gint timeout;
        GVariant *actions, *hints;
        g_variant_get(args, "(&su&s&s&s@as@a{sv}i)", &app, &replaces, &icon, &summary, &body, &actions, &hints,
                      &timeout);
        Value actionValue(actions), hintValue(hints);

        Record next;
        auto &entry = next.entry;
        next.sender = sender;
        entry.app = copyText(*app ? app : hintText(hints, "desktop-entry"), 512);
        entry.summary = copyText(summary, 4096);
        entry.body = copyText(body, 16 * 1024);
        entry.timestamp = g_get_real_time() / 1000;
        entry.sticky = g_ascii_strcasecmp(entry.app.c_str(), "opencode") == 0;
        guchar urgency;
        if (g_variant_lookup(hints, "urgency", "y", &urgency) && urgency <= 2)
            entry.urgency = urgency;
        gboolean resident;
        next.resident = g_variant_lookup(hints, "resident", "b", &resident) && resident;
        next.timeout = timeout >= 0 ? timeout : defaultTimeout(entry.urgency);
        readIcon(entry, icon, hints);

        GVariantIter iter;
        g_variant_iter_init(&iter, actions);
        const char *key, *label;
        for (int i = 0; i < 16 && g_variant_iter_next(&iter, "&s", &key) && g_variant_iter_next(&iter, "&s", &label);
             ++i) {
            if (*key && std::strlen(key) <= 256 && (*label || std::string_view(key) == "default"))
                entry.actions.emplace_back(key, copyText(label, 1024));
        }

        auto previous = find(replaces);
        const bool replacing = previous != records.end() && !previous->sender.empty();
        entry.popup = !config.dnd && !suppressed && config.maxVisible > 0;
        if (replacing) {
            entry.id = previous->entry.id;
            entry.sticky = previous->entry.sticky;
            entry.unread = previous->entry.unread;
        } else {
            entry.id = nextId();
        }
        if (entry.popup && (!replacing || !previous->entry.popup))
            makeRoomForPopup();
        if (entry.popup && next.timeout > 0) {
            const auto dwell = gint64(next.timeout) * 1000;
            if (hovered == entry.id)
                next.pausedFor = dwell;
            else
                next.deadline = g_get_monotonic_time() + dwell;
        }

        if (replacing) {
            *previous = std::move(next);
            records.splice(records.begin(), records, previous);
        } else {
            records.push_front(std::move(next));
        }
        boundHistory();
        dirty = true;
        return records.front();
    }

    static void method(GDBusConnection *, const char *sender, const char *, const char *, const char *member,
                       GVariant *args, GDBusMethodInvocation *invocation, void *data) {
        auto &self = *static_cast<Worker *>(data);
        if (!self.connected) {
            g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN,
                                                  "Afloat does not own the notification service");
            return;
        }

        std::string_view method(member);
        if (method == "Notify") {
            auto &record = self.notify(sender, args);
            g_dbus_method_invocation_return_value(invocation, g_variant_new("(u)", record.entry.id));
            if (!record.entry.popup)
                self.close(record, CloseReason::Undisplayed);
        } else if (method == "CloseNotification") {
            guint32 id;
            g_variant_get(args, "(u)", &id);
            auto record = self.find(id);
            if (record == self.records.end() || record->sender.empty()) {
                g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_FAILED,
                                                      "Notification ID is no longer active");
                return;
            }
            self.close(*record, CloseReason::Client);
            g_dbus_method_invocation_return_value(invocation, nullptr);
        } else if (method == "GetCapabilities") {
            const char *capabilities[] = {"actions", "body", "icon-static", nullptr};
            g_dbus_method_invocation_return_value(invocation, g_variant_new("(^as)", capabilities));
        } else if (method == "GetServerInformation") {
            g_dbus_method_invocation_return_value(invocation,
                                                  g_variant_new("(ssss)", "Afloat", "Afloat", "1.0", "1.3"));
        } else {
            g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                                  "Unknown notification method");
        }
    }

    void invoke(Record &record, const std::string &key) {
        if (!connected || record.sender.empty())
            return;
        if (!std::ranges::any_of(record.entry.actions, [&](const auto &action) { return action.first == key; }))
            return;
        signal(record.sender, "ActionInvoked", g_variant_new("(us)", record.entry.id, key.c_str()));
        if (!record.resident)
            close(record, CloseReason::Dismissed);
    }

    void hover(std::uint32_t id) {
        if (id == hovered)
            return;
        const auto now = g_get_monotonic_time();
        auto old = find(hovered);
        if (old != records.end() && old->entry.popup && old->timeout > 0) {
            old->deadline = now + old->pausedFor;
            old->pausedFor = 0;
        }
        hovered = 0;
        auto next = find(id);
        if (next != records.end() && next->entry.popup) {
            hovered = id;
            if (next->deadline != noDeadline) {
                next->pausedFor = std::max<gint64>(0, next->deadline - now);
                next->deadline = noDeadline;
            }
        }
    }

    void closeAll(CloseReason reason) {
        for (auto &record : records)
            close(record, reason);
    }

    void execute(const Command &command) {
        switch (command.operation) {
        case Operation::Config: {
            const bool changed = config.dnd != command.config.dnd || config.maxVisible != command.config.maxVisible ||
                                 config.timeoutLow != command.config.timeoutLow ||
                                 config.timeout != command.config.timeout ||
                                 config.timeoutCritical != command.config.timeoutCritical;
            config.dnd = command.config.dnd;
            config.maxVisible = std::clamp(command.config.maxVisible, 0, historyLimit);
            config.timeoutLow = command.config.timeoutLow;
            config.timeout = command.config.timeout;
            config.timeoutCritical = command.config.timeoutCritical;
            if (changed)
                dirty = true;
            return;
        }
        case Operation::Dnd:
            if (config.dnd != command.enabled) {
                config.dnd = command.enabled;
                dirty = true;
            }
            return;
        case Operation::Suppress:
            suppressed = command.enabled;
            if (suppressed)
                closeAll(CloseReason::Undisplayed);
            return;
        case Operation::MarkRead:
            for (auto &record : records) {
                if (std::exchange(record.entry.unread, false))
                    dirty = true;
            }
            return;
        case Operation::Clear:
            closeAll(CloseReason::Dismissed);
            dirty |= !records.empty();
            records.clear();
            return;
        case Operation::Hover:
            hover(command.id);
            return;
        case Operation::PostLocal: {
            Record next;
            next.entry.id = nextId();
            next.entry.key = command.local.key.empty() ? ("local:" + std::to_string(next.entry.id)) : command.local.key;
            next.entry.app = copyText(command.local.app.empty() ? "Afloat" : command.local.app, 128);
            next.entry.summary = copyText(command.local.summary, 256);
            next.entry.body = copyText(command.local.body, 2048);
            next.entry.icon = copyText(command.local.icon, 4096);
            next.entry.urgency = std::clamp(command.local.urgency, 0, 2);
            next.entry.actions = command.local.actions;
            next.entry.image = command.local.image;
            next.entry.timestamp = g_get_real_time() / 1000;
            next.sender = "__local__";
            next.timeout = command.local.timeoutMs >= 0 ? command.local.timeoutMs : defaultTimeout(next.entry.urgency);
            const bool showPopup = !suppressed && (!config.dnd || next.entry.urgency == 2) && config.maxVisible > 0;
            if (showPopup) {
                makeRoomForPopup();
                next.entry.popup = true;
                if (next.timeout > 0)
                    next.deadline = g_get_monotonic_time() + gint64(next.timeout) * 1000;
            }
            records.push_front(std::move(next));
            boundHistory();
            dirty = true;
            return;
        }
        default:
            break;
        }
        auto record = find(command.id);
        if (record == records.end())
            return;
        switch (command.operation) {
        case Operation::Dismiss:
            close(*record, CloseReason::Dismissed);
            break;
        case Operation::Remove:
            close(*record, CloseReason::Dismissed);
            records.erase(record);
            dirty = true;
            break;
        case Operation::Invoke:
            invoke(*record, command.action);
            break;
        case Operation::ToggleSticky:
            record->entry.sticky = !record->entry.sticky;
            dirty = true;
            break;
        case Operation::MarkReadOne:
            if (std::exchange(record->entry.unread, false))
                dirty = true;
            break;
        default:
            break;
        }
    }

    gint64 expire() {
        gint64 next = noDeadline;
        const auto now = g_get_monotonic_time();
        for (auto &record : records) {
            const auto due = record.deadline;
            if (due == noDeadline)
                continue;
            if (due <= now)
                close(record, CloseReason::Expired);
            else if (next == noDeadline || due < next)
                next = due;
        }
        return next;
    }

    void publish() {
        if (!dirty)
            return;
        dirty = false;
        auto state = std::make_shared<Snapshot>();
        state->connected = connected;
        state->dnd = config.dnd;
        state->revision = ++revision;
        state->history.reserve(records.size());
        for (const auto &record : records)
            state->history.push_back(record.entry);
        std::shared_ptr<const Snapshot> snapshot = std::move(state);
        {
            std::lock_guard lock(mutex);
            latest.swap(snapshot);
        }
        while (eventfd_write(fd, 1) < 0 && errno == EINTR) {
        }
    }

    bool claim() {
        // DO_NOT_QUEUE: never displace an owner or wait behind one on the bus.
        Value reply(g_dbus_connection_call_sync(bus, busName, busPath, busName, "RequestName",
                                                g_variant_new("(su)", name, 4u), G_VARIANT_TYPE("(u)"),
                                                G_DBUS_CALL_FLAGS_NO_AUTO_START, 900, cancel, nullptr));
        guint32 result = 0;
        if (reply)
            g_variant_get(reply.get(), "(u)", &result);
        return result == 1;
    }

    guint connect() {
        const char *address = g_getenv("DBUS_SESSION_BUS_ADDRESS");
        if (!address || !*address)
            return 0;
        bus =
            g_dbus_connection_new_for_address_sync(address,
                                                   GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                                                        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
                                                   nullptr, cancel, nullptr);
        if (!bus)
            return 0;
        g_dbus_connection_set_exit_on_close(bus, FALSE);
        auto *node = g_dbus_node_info_new_for_xml(protocol, nullptr);
        static const GDBusInterfaceVTable table{method, nullptr, nullptr, {}};
        auto object = g_dbus_connection_register_object(bus, path, node->interfaces[0], &table, this, nullptr, nullptr);
        g_dbus_node_info_unref(node);
        if (!object || !claim()) {
            disconnect(object);
            return 0;
        }
        connected = true;
        dirty = true;
        return object;
    }

    void disconnect(guint object) {
        if (!bus)
            return;
        if (object)
            g_dbus_connection_unregister_object(bus, object);
        if (!g_dbus_connection_is_closed(bus))
            g_dbus_connection_close_sync(bus, nullptr, nullptr);
        g_clear_object(&bus);
    }

    void run() {
        config.maxVisible = std::clamp(config.maxVisible, 0, historyLimit);
        g_main_context_push_thread_default(context);
        auto object = config.claimBus ? connect() : 0;
        // This source only wakes the loop at the earliest unpaused deadline.
        auto *timer = g_timeout_source_new(0);
        g_source_set_callback(timer, [](void *) -> gboolean { return G_SOURCE_CONTINUE; }, nullptr, nullptr);
        g_source_attach(timer, context);
        while (!g_cancellable_is_cancelled(cancel)) {
            if (connected && g_dbus_connection_is_closed(bus)) {
                connected = false;
                closeAll(CloseReason::Undisplayed);
                disconnect(object);
                object = 0;
                dirty = true;
            }
            std::vector<Command> pending;
            {
                std::lock_guard lock(mutex);
                commands.swap(pending);
            }
            for (const auto &command : pending)
                execute(command);
            g_source_set_ready_time(timer, expire());
            publish();
            g_main_context_iteration(context, TRUE);
        }
        g_source_destroy(timer);
        g_source_unref(timer);
        disconnect(object);
        g_main_context_pop_thread_default(context);
    }
};

Notices::Notices(Config config) : dnd(config.dnd), fd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
    if (fd < 0)
        throw std::runtime_error("notifications eventfd");
    try {
        worker = std::make_unique<Worker>(fd, config);
    } catch (...) {
        close(fd);
        throw;
    }
}

Notices::~Notices() {
    worker.reset();
    close(fd);
}

static std::string encodeNoticeToken(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out.push_back(char(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", unsigned(c));
            out.append(buf);
        }
    }
    return out;
}

static std::uint32_t hashNoticeKey(std::string_view key) {
    // Stable FNV-1a 32-bit non-zero ID so ToastStack tracks cards across snapshot updates.
    std::uint32_t h = 2166136261u;
    for (unsigned char c : key) {
        h ^= c;
        h *= 16777619u;
    }
    return h ? h : 1u;
}

bool Notices::applyRemoteSnapshot(std::string_view body, std::string &outPosition) {
    auto data = nlohmann::json::parse(body, nullptr, false);
    if (!data.is_object())
        return false;
    remoteMode = true;
    connected = true;
    if (data.contains("dnd") && data["dnd"].is_boolean())
        dnd = data["dnd"].get<bool>();
    if (data.contains("position") && data["position"].is_string()) {
        auto pos = data["position"].get<std::string>();
        if (pos == "top-left" || pos == "top-right" || pos == "bottom-left" || pos == "bottom-right")
            outPosition = std::move(pos);
    }
    std::vector<Entry> next;
    if (data.contains("items") && data["items"].is_array()) {
        for (const auto &item : data["items"]) {
            if (!item.is_object() || next.size() >= 64)
                break;
            Entry e;
            e.key = item.value("key", std::string{});
            if (e.key.empty())
                continue;
            e.id = hashNoticeKey(e.key);
            e.app = item.value("app", std::string{});
            e.summary = item.value("summary", std::string{});
            e.body = item.value("body", std::string{});
            e.icon = item.value("icon", std::string{});
            if (e.icon.starts_with("file://"))
                e.icon.erase(0, 7);
            e.urgency = std::clamp(item.value("urgency", 1), 0, 2);
            e.unread = item.value("unread", false);
            e.sticky = item.value("sticky", false);
            e.popup = item.value("popup", false);
            e.timestamp = item.value("timestamp", std::int64_t{0});
            if (item.contains("actions") && item["actions"].is_array()) {
                for (const auto &act : item["actions"]) {
                    if (!act.is_object() || e.actions.size() >= 6)
                        break;
                    auto aid = act.value("id", std::string{});
                    auto alabel = act.value("label", std::string{});
                    if (!aid.empty() && !alabel.empty())
                        e.actions.emplace_back(std::move(aid), std::move(alabel));
                }
            }
            next.push_back(std::move(e));
        }
    }
    history = std::move(next);
    ++revision;
    return true;
}

void Notices::drain() {
    eventfd_t count;
    while (eventfd_read(fd, &count) < 0)
        if (errno != EINTR)
            return;
    if (remoteMode)
        return;
    std::shared_ptr<const Snapshot> snapshot;
    {
        std::lock_guard lock(worker->mutex);
        snapshot = worker->latest;
    }
    if (!snapshot || revision == snapshot->revision)
        return;
    history = snapshot->history;
    connected = snapshot->connected;
    dnd = snapshot->dnd;
    revision = snapshot->revision;
}

void Notices::setDnd(bool enabled) {
    if (remoteMode) {
        if (onHostIntent)
            onHostIntent(enabled ? "notice-dnd:1" : "notice-dnd:0");
        return;
    }
    worker->send({Operation::Dnd, 0, enabled});
}
void Notices::configure(const Config &next) {
    if (remoteMode)
        return;
    Command command{Operation::Config};
    command.config = next;
    worker->send(std::move(command));
}
void Notices::suppress(bool enabled) {
    if (remoteMode) {
        if (onHostIntent)
            onHostIntent(enabled ? "notice-hold:1" : "notice-hold:0");
        return;
    }
    worker->send({Operation::Suppress, 0, enabled});
}
void Notices::dismiss(std::uint32_t id) {
    if (remoteMode) {
        auto it = std::ranges::find(history, id, &Entry::id);
        if (it != history.end() && !it->key.empty() && onHostIntent)
            onHostIntent("notice-dismiss:" + encodeNoticeToken(it->key));
        return;
    }
    worker->send({Operation::Dismiss, id});
}
void Notices::remove(std::uint32_t id) {
    if (remoteMode) {
        auto it = std::ranges::find(history, id, &Entry::id);
        if (it != history.end() && !it->key.empty() && onHostIntent)
            onHostIntent("notice-remove:" + encodeNoticeToken(it->key));
        return;
    }
    worker->send({Operation::Remove, id});
}
void Notices::postLocal(LocalRequest request) {
    if (remoteMode)
        return;
    Command cmd{Operation::PostLocal};
    cmd.local = std::move(request);
    worker->send(std::move(cmd));
}

void Notices::invoke(std::uint32_t id, std::string action) {
    if (remoteMode) {
        auto it = std::ranges::find(history, id, &Entry::id);
        if (it != history.end() && !it->key.empty() && onHostIntent)
            onHostIntent("notice-invoke:" + encodeNoticeToken(it->key) + ":" + encodeNoticeToken(action));
        return;
    }
    if (auto it = std::ranges::find(history, id, &Entry::id);
        it != history.end() && it->key.starts_with("local:")) {
        const std::string key = it->key;
        worker->send({Operation::Dismiss, id});
        if (onLocalAction)
            onLocalAction(key, action);
        return;
    }
    worker->send({Operation::Invoke, id, false, std::move(action)});
}
void Notices::toggleSticky(std::uint32_t id) {
    if (remoteMode) {
        auto it = std::ranges::find(history, id, &Entry::id);
        if (it != history.end() && !it->key.empty() && onHostIntent)
            onHostIntent("notice-pin:" + encodeNoticeToken(it->key));
        return;
    }
    worker->send({Operation::ToggleSticky, id});
}
void Notices::markRead() {
    if (remoteMode) {
        if (onHostIntent)
            onHostIntent("notice-mark-read");
        return;
    }
    worker->send({Operation::MarkRead});
}
void Notices::markRead(std::uint32_t id) {
    if (remoteMode) {
        auto it = std::ranges::find(history, id, &Entry::id);
        if (it != history.end() && !it->key.empty() && onHostIntent)
            onHostIntent("notice-read:" + encodeNoticeToken(it->key));
        return;
    }
    worker->send({Operation::MarkReadOne, id});
}
void Notices::clear() {
    if (remoteMode) {
        if (onHostIntent)
            onHostIntent("notice-clear");
        return;
    }
    worker->send({Operation::Clear});
}
void Notices::hover(std::uint32_t id) {
    if (remoteMode)
        return;
    worker->send({Operation::Hover, id});
}
