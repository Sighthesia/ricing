#include "tray.h"
#include <algorithm>
#include <gio/gio.h>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>

namespace {
constexpr auto watcher = "org.kde.StatusNotifierWatcher";
constexpr auto root = "/StatusNotifierWatcher";
constexpr auto sni = "org.kde.StatusNotifierItem";
constexpr auto dbus = "org.freedesktop.DBus";
constexpr auto props = "org.freedesktop.DBus.Properties";
constexpr auto dbusMenu = "com.canonical.dbusmenu";
constexpr auto spec = R"(<node><interface name="org.kde.StatusNotifierWatcher">
<method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method>
<method name="RegisterStatusNotifierHost"><arg type="s" direction="in"/></method>
<property name="RegisteredStatusNotifierItems" type="as" access="read"/>
<property name="IsStatusNotifierHostRegistered" type="b" access="read"/>
<property name="ProtocolVersion" type="i" access="read"/>
<signal name="StatusNotifierItemRegistered"><arg type="s"/></signal>
<signal name="StatusNotifierItemUnregistered"><arg type="s"/></signal>
<signal name="StatusNotifierHostRegistered"/>
<signal name="StatusNotifierHostUnregistered"/>
</interface></node>)";

struct Unref {
    void operator()(GVariant *v) const { g_variant_unref(v); }
};
using Value = std::unique_ptr<GVariant, Unref>;
std::string text(GVariant *dict, const char *key) {
    const char *s = "";
    return g_variant_lookup(dict, key, "&s", &s) ? s : "";
}
bool flag(GVariant *dict, const char *key, bool fallback) {
    gboolean b;
    return g_variant_lookup(dict, key, "b", &b) ? b : fallback;
}

// SNI encodes pixels as network-order ARGB regardless of host endianness.
void pixmap(Tray::Item &item, GVariant *dict, const char *key) {
    Value sizes(g_variant_lookup_value(dict, key, G_VARIANT_TYPE("a(iiay)")));
    if (!sizes)
        return;
    int best = 10000;
    GVariantIter iter;
    g_variant_iter_init(&iter, sizes.get());
    int w, h;
    GVariant *bytes;
    while (g_variant_iter_next(&iter, "(ii@ay)", &w, &h, &bytes)) {
        Value data(bytes);
        if (w < 1 || w > 512 || h < 1 || h > 512)
            continue;
        auto score = std::abs(w - 32) + std::abs(h - 32);
        gsize len;
        auto p = static_cast<const uint8_t *>(g_variant_get_fixed_array(bytes, &len, 1));
        if (score >= best || len != size_t(w * h * 4))
            continue;
        best = score;
        item.width = w;
        item.height = h;
        item.rgba.resize(len);
        for (size_t i = 0; i < len; i += 4) {
            item.rgba[i] = p[i + 1];
            item.rgba[i + 1] = p[i + 2];
            item.rgba[i + 2] = p[i + 3];
            item.rgba[i + 3] = p[i];
        }
    }
}

std::string label(std::string s) {
    std::string clean;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '_' && i + 1 < s.size())
            ++i;
        clean += s[i];
    }
    return clean;
}

std::vector<Tray::Entry> children(GVariant *node, int depth = 0) {
    std::vector<Tray::Entry> rows;
    if (depth >= 12)
        return rows;
    Value array(g_variant_get_child_value(node, 2));
    GVariantIter iter;
    g_variant_iter_init(&iter, array.get());
    GVariant *raw;
    while (g_variant_iter_next(&iter, "v", &raw)) {
        Value row(raw);
        if (!g_variant_is_of_type(raw, G_VARIANT_TYPE("(ia{sv}av)")))
            continue;
        Value dict(g_variant_get_child_value(raw, 1));
        auto *d = dict.get();
        if (!flag(d, "visible", true))
            continue;
        auto &e = rows.emplace_back();
        g_variant_get_child(raw, 0, "i", &e.id);
        e.label = label(text(d, "label"));
        e.iconName = text(d, "icon-name");
        e.separator = text(d, "type") == "separator";
        e.enabled = flag(d, "enabled", true) && !e.separator;
        int checked;
        e.checked = g_variant_lookup(d, "toggle-state", "i", &checked) && checked == 1;
        e.children = children(raw, depth + 1);
        e.submenu = !e.children.empty() || text(d, "children-display") == "submenu";
    }
    return rows;
}

Tray::Entry *findEntry(std::vector<Tray::Entry> &rows, int id) {
    for (auto &row : rows) {
        if (row.id == id)
            return &row;
        if (auto *match = findEntry(row.children, id))
            return match;
    }
    return nullptr;
}

struct Peer {
    std::string name, path, owner, menuPath;
    Tray::Item item;
    bool visible = false, dirty = true;
    uint64_t pending = 0;
};
struct Snapshot {
    std::vector<Tray::Item> items;
    std::string key;
    std::vector<Tray::Entry> menu;
    bool operator==(const Snapshot &) const = default;
};
enum class Op { Open, Click, Activate, Secondary, Scroll };
struct Command {
    Op op;
    std::string key;
    int arg;
};
} // namespace

struct Tray::Worker {
    int fd;
    GMainContext *context = g_main_context_new();
    GCancellable *cancel = g_cancellable_new();
    GDBusConnection *bus = nullptr;
    std::mutex mutex;
    std::vector<Command> commands;
    std::shared_ptr<const Snapshot> latest;
    std::vector<Peer> peers;
    std::string host = "org.kde.StatusNotifierHost-" + std::to_string(getpid());
    std::string external, active;
    std::vector<Entry> menu;
    bool own = false, rebuild = true, menuDirty = false;
    int submenu = 0;
    uint64_t nextRead = 0;
    size_t outstanding = 0;
    std::jthread thread;

    explicit Worker(int fd) : fd(fd), thread([this] { run(); }) {}
    ~Worker() {
        g_cancellable_cancel(cancel);
        g_main_context_wakeup(context);
        thread.join();
        g_object_unref(cancel);
        g_main_context_unref(context);
    }

    void send(Command c) {
        std::lock_guard lock(mutex);
        if (!commands.empty() && c.op == Op::Open && commands.back().op == Op::Open)
            commands.back() = std::move(c);
        else
            commands.push_back(std::move(c));
        g_main_context_wakeup(context);
    }

    // The worker never holds a shared lock during I/O or image decoding.
    Value call(const std::string &dest, const std::string &path, const char *iface, const char *member,
               GVariant *args, const char *reply = "()") {
        return Value(g_dbus_connection_call_sync(bus, dest.c_str(), path.c_str(), iface, member, args,
                                                 G_VARIANT_TYPE(reply), G_DBUS_CALL_FLAGS_NO_AUTO_START, 900,
                                                 cancel, nullptr));
    }
    std::string owner(const std::string &name) {
        auto result = call(dbus, "/org/freedesktop/DBus", dbus, "GetNameOwner",
                           g_variant_new("(s)", name.c_str()), "(s)");
        const char *s;
        if (!result)
            return {};
        g_variant_get(result.get(), "(&s)", &s);
        return s;
    }
    bool claim(const char *name) {
        // DO_NOT_QUEUE, never replace or ask an existing watcher to leave.
        auto result =
            call(dbus, "/org/freedesktop/DBus", dbus, "RequestName", g_variant_new("(su)", name, 4u), "(u)");
        unsigned code = 0;
        if (result)
            g_variant_get(result.get(), "(u)", &code);
        return code == 1 || code == 4;
    }
    Peer *find(const std::string &key) {
        for (auto &p : peers)
            if (p.item.key == key)
                return &p;
        return nullptr;
    }
    void emit(const char *event, GVariant *args = nullptr) {
        g_dbus_connection_emit_signal(bus, nullptr, root, watcher, event, args, nullptr);
    }
    bool add(std::string key, const char *sender) {
        if (key.starts_with('/'))
            key.insert(0, sender);
        if (key.find('/') == std::string::npos)
            key += "/StatusNotifierItem";
        auto pos = key.find('/');
        auto name = key.substr(0, pos), path = key.substr(pos);
        if (!g_dbus_is_name(name.c_str()) || !g_variant_is_object_path(path.c_str()))
            return false;
        if (auto *p = find(key)) {
            p->dirty = true;
            return true;
        }
        auto &p = peers.emplace_back();
        p.name = name;
        p.path = path;
        p.item.key = key;
        if (own)
            emit("StatusNotifierItemRegistered", g_variant_new("(s)", key.c_str()));
        return true;
    }
    void remove(const std::string &key) {
        if (own)
            emit("StatusNotifierItemUnregistered", g_variant_new("(s)", key.c_str()));
        if (active == key) {
            active.clear();
            menu.clear();
        }
        std::erase_if(peers, [&](auto &p) { return p.item.key == key; });
    }

    static GVariant *property(GDBusConnection *, const char *, const char *, const char *, const char *key,
                              GError **, void *ptr) {
        auto &self = *static_cast<Worker *>(ptr);
        if (!self.own)
            return nullptr;
        std::string_view name(key);
        if (name == "ProtocolVersion")
            return g_variant_new_int32(0);
        if (name == "IsStatusNotifierHostRegistered")
            return g_variant_new_boolean(true);
        GVariantBuilder items;
        g_variant_builder_init(&items, G_VARIANT_TYPE("as"));
        for (auto &p : self.peers)
            g_variant_builder_add(&items, "s", p.item.key.c_str());
        return g_variant_builder_end(&items);
    }
    static void method(GDBusConnection *, const char *sender, const char *, const char *, const char *method,
                       GVariant *args, GDBusMethodInvocation *inv, void *ptr) {
        auto &self = *static_cast<Worker *>(ptr);
        const char *name;
        g_variant_get(args, "(&s)", &name);
        if (!self.own ||
            (std::string_view(method) == "RegisterStatusNotifierItem" && !self.add(name, sender))) {
            g_dbus_method_invocation_return_error(inv, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                                                  "Invalid registration");
            return;
        }
        if (std::string_view(method) == "RegisterStatusNotifierHost")
            self.emit("StatusNotifierHostRegistered");
        g_dbus_method_invocation_return_value(inv, nullptr);
    }

    void attach() {
        rebuild = false;
        own = claim(watcher);
        external.clear();
        peers.clear();
        active.clear();
        menu.clear();
        if (own) {
            emit("StatusNotifierHostRegistered");
            return;
        }
        external = owner(watcher);
        if (external.empty())
            return;
        call(external, root, watcher, "RegisterStatusNotifierHost", g_variant_new("(s)", host.c_str()));
        auto result = call(external, root, props, "Get",
                           g_variant_new("(ss)", watcher, "RegisteredStatusNotifierItems"), "(v)");
        if (!result)
            return;
        GVariant *raw;
        g_variant_get(result.get(), "(v)", &raw);
        Value array(raw);
        if (!g_variant_is_of_type(raw, G_VARIANT_TYPE("as")))
            return;
        GVariantIter iter;
        g_variant_iter_init(&iter, raw);
        const char *key;
        while (g_variant_iter_next(&iter, "&s", &key))
            add(key, external.c_str());
    }

    void signal(const char *sender, std::string_view path, std::string_view iface, std::string_view member,
                GVariant *args) {
        if (iface == dbus) {
            const char *name, *oldOwner, *newOwner;
            if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(sss)")))
                return;
            g_variant_get(args, "(&s&s&s)", &name, &oldOwner, &newOwner);
            if (std::string_view(name) == watcher) {
                auto current = own ? g_dbus_connection_get_unique_name(bus) : external.c_str();
                if (std::string_view(newOwner) != current)
                    rebuild = true;
                return;
            }
            if (!*oldOwner) {
                for (auto &p : peers)
                    if (p.name == name && p.owner.empty())
                        p.dirty = true;
                return;
            }
            std::vector<std::string> removed;
            for (auto &p : peers)
                if (p.name == name || p.owner == name)
                    removed.push_back(p.item.key);
            for (auto &key : removed)
                remove(key);
        } else if (iface == watcher) {
            if (own || external != sender || !g_variant_is_of_type(args, G_VARIANT_TYPE("(s)")))
                return;
            const char *key;
            g_variant_get(args, "(&s)", &key);
            if (member == "StatusNotifierItemRegistered")
                add(key, sender);
            if (member == "StatusNotifierItemUnregistered") {
                std::string id(key);
                remove(id.contains('/') ? id : id + "/StatusNotifierItem");
            }
        } else {
            for (auto &p : peers) {
                if (p.owner != sender)
                    continue;
                if (p.path == path && (iface == sni || iface == props))
                    p.dirty = true;
                if (p.item.key == active && path == p.menuPath && iface == dbusMenu &&
                    (member == "LayoutUpdated" || member == "ItemsPropertiesUpdated"))
                    menuDirty = true;
            }
        }
    }

    void update(Peer &p) {
        p.dirty = false;
        if (p.owner.empty())
            p.owner = owner(p.name);
        if (p.owner.empty())
            return;
        // A client may synchronously register several paths before it can
        // serve properties. Keep dispatching watcher methods in the meantime.
        struct Read {
            Worker &worker;
            std::string key;
            uint64_t serial;
        };
        p.pending = ++nextRead;
        ++outstanding;
        g_dbus_connection_call(
            bus, p.owner.c_str(), p.path.c_str(), props, "GetAll", g_variant_new("(s)", sni),
            G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, cancel,
            [](GObject *source, GAsyncResult *res, void *data) {
                std::unique_ptr<Read> read(static_cast<Read *>(data));
                auto &worker = read->worker;
                --worker.outstanding;
                Value result(g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, nullptr));
                auto *peer = worker.find(read->key);
                // A removed and re-registered peer can reuse a path.
                if (!peer || peer->pending != read->serial)
                    return;
                peer->pending = 0;
                if (result)
                    worker.apply(*peer, result);
            },
            new Read{*this, p.item.key, p.pending});
    }

    void apply(Peer &p, const Value &result) {
        Value dict(g_variant_get_child_value(result.get(), 0));
        auto *d = dict.get();
        auto status = text(d, "Status");
        p.visible = status != "Passive";
        auto &item = p.item;
        item.id = text(d, "Id");
        item.title = text(d, "Title");
        if (item.title.empty())
            item.title = item.id;
        item.menuOnly = flag(d, "ItemIsMenu", false);
        const char *menuPath;
        std::string path = g_variant_lookup(d, "Menu", "&o", &menuPath) ? menuPath : "";
        if (path == "/" || path == "/NO_DBUSMENU")
            path.clear();
        item.hasMenu = !path.empty();
        if (active == item.key && (path != p.menuPath || !p.visible)) {
            menu.clear();
            if (path.empty() || !p.visible)
                active.clear();
            else
                menuDirty = true;
        }
        p.menuPath = path;
        item.iconName.clear();
        item.rgba.clear();
        item.width = item.height = 0;
        if (status == "NeedsAttention") {
            item.iconName = text(d, "AttentionIconName");
            pixmap(item, d, "AttentionIconPixmap");
        }
        if (item.iconName.empty() && item.rgba.empty()) {
            item.iconName = text(d, "IconName");
            pixmap(item, d, "IconPixmap");
        }
    }

    void layout(Peer &p, int parent = 0) {
        auto result =
            call(p.owner, p.menuPath, dbusMenu, "GetLayout",
                 g_variant_new("(ii@as)", parent, -1, g_variant_new_strv(nullptr, 0)), "(u(ia{sv}av))");
        if (!result)
            return;
        Value node(g_variant_get_child_value(result.get(), 1));
        auto rows = children(node.get());
        if (parent == 0)
            menu = std::move(rows);
        else if (auto *entry = findEntry(menu, parent))
            entry->children = std::move(rows);
    }

    void reloadMenu(Peer &p) {
        // Exporters may inline children or populate them lazily after AboutToShow.
        // Always refresh the root and refill the current lazy branch if necessary.
        layout(p);
        if (submenu) {
            auto *row = findEntry(menu, submenu);
            if (row && row->children.empty())
                layout(p, submenu);
        }
    }

    void execute(const Command &cmd) {
        auto *p = find(cmd.key);
        if (cmd.op == Op::Open && active != cmd.key) {
            active.clear();
            menu.clear();
            menuDirty = false;
        }
        if (!p || !p->visible)
            return;
        switch (cmd.op) {
        case Op::Open:
            if (!p->item.hasMenu)
                break;
            active = cmd.key;
            call(p->owner, p->menuPath, dbusMenu, "AboutToShow", g_variant_new("(i)", cmd.arg), "(b)");
            submenu = cmd.arg;
            menuDirty = false;
            reloadMenu(*p);
            break;
        case Op::Click:
            if (p->item.hasMenu)
                call(p->owner, p->menuPath, dbusMenu, "Event",
                     g_variant_new("(isvu)", cmd.arg, "clicked", g_variant_new_int32(0),
                                   guint32(g_get_monotonic_time() / 1000)));
            break;
        case Op::Activate:
        case Op::Secondary:
            call(p->owner, p->path, sni, cmd.op == Op::Secondary ? "SecondaryActivate" : "Activate",
                 g_variant_new("(ii)", 0, 0));
            break;
        case Op::Scroll:
            call(p->owner, p->path, sni, "Scroll", g_variant_new("(is)", cmd.arg, "vertical"));
            break;
        }
    }

    void publish() {
        auto state = std::make_shared<Snapshot>();
        for (const auto &p : peers)
            if (p.visible)
                state->items.push_back(p.item);
        state->key = active;
        state->menu = menu;
        if (latest && *state == *latest)
            return;
        std::shared_ptr<const Snapshot> snapshot = std::move(state);
        {
            std::lock_guard lock(mutex);
            // A newer open/close may have arrived during a slow AboutToShow.
            if (std::ranges::any_of(commands, [](auto &cmd) { return cmd.op == Op::Open; }))
                return;
            latest.swap(snapshot);
        }
        while (eventfd_write(fd, 1) < 0 && errno == EINTR) {
        }
    }

    void run() {
        const char *address = g_getenv("DBUS_SESSION_BUS_ADDRESS");
        if (!address || !*address)
            return;
        g_main_context_push_thread_default(context);
        bus = g_dbus_connection_new_for_address_sync(
            address,
            GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                 G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
            nullptr, cancel, nullptr);
        if (bus) {
            g_dbus_connection_set_exit_on_close(bus, FALSE);
            serve();
            g_object_unref(bus);
        }
        g_main_context_pop_thread_default(context);
    }

    void serve() {
        claim(host.c_str());
        auto *node = g_dbus_node_info_new_for_xml(spec, nullptr);
        static const GDBusInterfaceVTable table{method, property, nullptr, {}};
        guint object =
            g_dbus_connection_register_object(bus, root, node->interfaces[0], &table, this, nullptr, nullptr);
        std::vector<guint> subscriptions;
        for (auto iface : {dbus, watcher, sni, props, dbusMenu}) {
            subscriptions.push_back(g_dbus_connection_signal_subscribe(
                bus, iface == dbus ? dbus : nullptr, iface,
                iface == dbus    ? "NameOwnerChanged"
                : iface == props ? "PropertiesChanged"
                                 : nullptr,
                iface == watcher ? root : nullptr, iface == props ? sni : nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
                [](GDBusConnection *, const char *sender, const char *path, const char *iface,
                   const char *what, GVariant *args,
                   void *ptr) { static_cast<Worker *>(ptr)->signal(sender, path, iface, what, args); },
                this, nullptr));
        }
        while (!g_cancellable_is_cancelled(cancel)) {
            if (g_dbus_connection_is_closed(bus)) {
                peers.clear();
                active.clear();
                menu.clear();
                publish();
                break;
            }
            if (rebuild)
                attach();
            std::vector<Command> actions;
            {
                std::lock_guard lock(mutex);
                actions.swap(commands);
            }
            for (auto &cmd : actions)
                execute(cmd);
            if (menuDirty) {
                menuDirty = false;
                if (auto *p = find(active))
                    reloadMenu(*p);
            }
            // Yield to incoming registrations and actions between clients.
            auto dirty = std::ranges::find_if(peers, [](const Peer &p) { return p.dirty && !p.pending; });
            if (dirty != peers.end())
                update(*dirty);
            publish();
            g_main_context_iteration(context, dirty == peers.end());
            for (int i = 0; i < 32 && g_main_context_pending(context); ++i)
                g_main_context_iteration(context, FALSE);
        }
        for (auto id : subscriptions)
            g_dbus_connection_signal_unsubscribe(bus, id);
        if (object)
            g_dbus_connection_unregister_object(bus, object);
        g_cancellable_cancel(cancel);
        while (outstanding)
            g_main_context_iteration(context, TRUE);
        g_dbus_node_info_unref(node);
    }
};

Tray::Tray() : fd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
    if (fd < 0)
        throw std::runtime_error("tray eventfd");
    worker = std::make_unique<Worker>(fd);
}
Tray::~Tray() {
    worker.reset();
    close(fd);
}
void Tray::drain() {
    eventfd_t count = 0;
    while (eventfd_read(fd, &count) < 0)
        if (errno != EINTR)
            return;
    std::shared_ptr<const Snapshot> snapshot;
    {
        std::lock_guard lock(worker->mutex);
        snapshot = worker->latest;
    }
    if (!snapshot)
        return;
    if (items != snapshot->items) {
        items = snapshot->items;
        ++itemsRevision;
    } else if (menuKey == snapshot->key && menu == snapshot->menu)
        return;
    menuKey = snapshot->key;
    menu = snapshot->menu;
    ++revision;
}
void Tray::openMenu(std::string key, int parent) { worker->send({Op::Open, std::move(key), parent}); }
void Tray::click(std::string key, int id) { worker->send({Op::Click, std::move(key), id}); }
void Tray::activate(std::string key, bool secondary) {
    worker->send({secondary ? Op::Secondary : Op::Activate, std::move(key), 0});
}
void Tray::scroll(std::string key, int delta) { worker->send({Op::Scroll, std::move(key), delta}); }
