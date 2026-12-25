#include "media.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <gio/gio.h>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>

namespace {
constexpr auto namePrefix = "org.mpris.MediaPlayer2.";
constexpr auto objectPath = "/org/mpris/MediaPlayer2";
constexpr auto rootInterface = "org.mpris.MediaPlayer2";
constexpr auto playerInterface = "org.mpris.MediaPlayer2.Player";
constexpr auto properties = "org.freedesktop.DBus.Properties";
constexpr auto noTrack = "/org/mpris/MediaPlayer2/TrackList/NoTrack";
constexpr auto dbus = "org.freedesktop.DBus";
constexpr auto dbusPath = "/org/freedesktop/DBus";
constexpr int timeoutMs = 1500;

struct UnrefValue {
    void operator()(GVariant *value) const { g_variant_unref(value); }
};
using Value = std::unique_ptr<GVariant, UnrefValue>;

std::string text(GVariant *dict, const char *key, const char *format = "&s") {
    const char *value;
    return dict && g_variant_lookup(dict, key, format, &value) ? value : "";
}

bool flag(GVariant *dict, const char *key) {
    gboolean value;
    return dict && g_variant_lookup(dict, key, "b", &value) && value;
}

std::string localArt(const std::string &source) {
    if (source.starts_with('/'))
        return source;
    if (!source.starts_with("file:"))
        return {};
    char *hostname = nullptr;
    char *filename = g_filename_from_uri(source.c_str(), &hostname, nullptr);
    std::string art;
    if (filename && filename[0] == '/' && (!hostname || g_ascii_strcasecmp(hostname, "localhost") == 0))
        art = filename;
    g_free(hostname);
    g_free(filename);
    return art;
}

std::string artists(GVariant *metadata) {
    Value array(g_variant_lookup_value(metadata, "xesam:artist", G_VARIANT_TYPE_STRING_ARRAY));
    if (!array)
        return {};
    std::string result;
    GVariantIter iter;
    g_variant_iter_init(&iter, array.get());
    const char *artist;
    while (g_variant_iter_next(&iter, "&s", &artist)) {
        if (!*artist)
            continue;
        if (!result.empty())
            result += ", ";
        result += artist;
    }
    return result;
}

bool changedTrackField(const std::string &before, const std::string &after) {
    return !before.empty() && !after.empty() && before != after;
}

struct Snapshot {
    std::vector<Media::Player> players;
    std::string selected, pinned;
    bool operator==(const Snapshot &) const = default;
};

enum class Op { Select, Pin, PlayPause, Next, Previous, Seek };
struct Command {
    Op op;
    std::string key = {};
    int64_t position = 0;
};

bool isPlayerCtld(std::string_view key) {
    return key.find("playerctld") != std::string_view::npos;
}
} // namespace

struct Media::Worker {
    enum class Playback { Unknown, Stopped, Paused, Playing };

    struct Cache {
        Value properties;
        uint64_t revision = 0;
        bool pending = false;
    };

    struct Peer {
        uint64_t generation;
        std::string owner;
        Player player;
        Cache root, playback;
        Playback status = Playback::Unknown;
        std::string trackId, trackUrl, trackTitle;
        int64_t activity = 0;
        bool havePosition = false;
        double rate = 1;
        int64_t positionTime = 0, anchorPosition = 0;

        Peer(uint64_t generation, std::string owner, const std::string &key)
            : generation(generation), owner(std::move(owner)) {
            player.key = key;
            player.identity = key.substr(std::string_view(namePrefix).size());
        }

        int64_t boundedPosition(long double position) const {
            const int64_t upper = player.length > 0 ? player.length : std::numeric_limits<int64_t>::max();
            if (position >= upper)
                return upper;
            return position > 0 ? static_cast<int64_t>(position) : 0;
        }

        int64_t positionAt(int64_t now) const {
            if (!player.playing || !havePosition)
                return anchorPosition;
            long double elapsed = now - positionTime;
            return boundedPosition(anchorPosition + elapsed * rate);
        }

        void setPosition(int64_t position, int64_t now) {
            player.position = anchorPosition = boundedPosition(position);
            positionTime = now;
        }

        bool readMetadata(GVariant *props) {
            Value metadata(g_variant_lookup_value(props, "Metadata", G_VARIANT_TYPE_VARDICT));
            auto *dict = metadata.get();
            auto id = text(dict, "mpris:trackid", "&o");
            if (id == noTrack)
                id.clear();
            auto url = text(dict, "xesam:url");
            auto title = text(dict, "xesam:title");
            auto *folded = g_utf8_casefold(title.c_str(), -1);
            std::string normalizedTitle = g_strstrip(folded);
            g_free(folded);
            // Some browser exporters reuse the same object path for different content.
            bool changed = changedTrackField(trackId, id) || changedTrackField(trackUrl, url) ||
                           changedTrackField(trackTitle, normalizedTitle);
            if (changed || !url.empty())
                trackUrl = std::move(url);
            if (changed || !normalizedTitle.empty())
                trackTitle = std::move(normalizedTitle);
            trackId = std::move(id);
            player.title = std::move(title);
            player.artist = dict ? artists(dict) : "";
            player.album = text(dict, "xesam:album");
            player.art = localArt(text(dict, "mpris:artUrl"));
            gint64 length = 0;
            if (dict)
                g_variant_lookup(dict, "mpris:length", "x", &length);
            player.length = std::max<gint64>(0, length);
            return changed;
        }

        void readIdentity() {
            auto identity = text(root.properties.get(), "Identity");
            if (identity.empty())
                identity = text(root.properties.get(), "DesktopEntry");
            player.identity = identity.empty() ? player.key.substr(std::string_view(namePrefix).size())
                                               : std::move(identity);
        }

        void readPlayback(bool metadataChanged, bool positionChanged) {
            auto *props = playback.properties.get();
            auto now = g_get_monotonic_time();
            auto position = positionAt(now);
            auto oldStatus = status;
            auto oldRate = rate;
            bool trackChanged = metadataChanged && readMetadata(props);
            auto state = text(props, "PlaybackStatus");
            status = Playback::Unknown;
            if (state == "Playing")
                status = Playback::Playing;
            else if (state == "Paused")
                status = Playback::Paused;
            else if (state == "Stopped")
                status = Playback::Stopped;
            player.playing = status == Playback::Playing;
            player.paused = status == Playback::Paused;
            if (player.playing && (oldStatus != status || trackChanged))
                activity = now;

            if (!g_variant_lookup(props, "Rate", "d", &rate) || !std::isfinite(rate) || rate == 0)
                rate = 1;
            if (trackChanged || status == Playback::Stopped)
                position = 0;
            if (positionChanged) {
                gint64 value;
                havePosition = g_variant_lookup(props, "Position", "x", &value);
                if (havePosition)
                    position = value;
            }
            // Position has no regular D-Bus change signal. Re-anchor on playback/rate changes,
            // new tracks and Seeked, and sample the clock independently of other properties.
            if (positionChanged || trackChanged || oldStatus != status || oldRate != rate ||
                player.position != boundedPosition(player.position))
                setPosition(position, now);

            bool canControl = flag(props, "CanControl");
            player.canPrev = canControl && flag(props, "CanGoPrevious");
            player.canNext = canControl && flag(props, "CanGoNext");
            player.canPlay = canControl && flag(props, "CanPlay");
            player.canPause = canControl && flag(props, "CanPause");
            player.canSeek = canControl && flag(props, "CanSeek") && !trackId.empty() && player.length > 0;
        }
    };

    int fd;
    GMainContext *context = g_main_context_new();
    GCancellable *cancel = g_cancellable_new();
    GDBusConnection *bus = nullptr;
    std::mutex mutex;
    bool accepting = true;
    std::vector<Command> commands;
    std::shared_ptr<const Snapshot> latest = std::make_shared<Snapshot>();
    std::map<std::string, Peer> peers;
    std::string manual, softPreferred, selected;
    uint64_t generation = 0;
    bool tickDue = false;
    size_t outstanding = 0;
    std::jthread thread;

    explicit Worker(int fd) : fd(fd) {
        try {
            thread = std::jthread([this] { run(); });
        } catch (...) {
            g_object_unref(cancel);
            g_main_context_unref(context);
            throw;
        }
    }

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
            if (!accepting)
                return;
            commands.push_back(std::move(command));
        }
        g_main_context_wakeup(context);
    }

    Value busCall(const char *method, GVariant *args, const char *reply) {
        // Only talk synchronously to the bus daemon, never to a remote player.
        return Value(g_dbus_connection_call_sync(bus, dbus, dbusPath, dbus, method, args,
                                                 G_VARIANT_TYPE(reply), G_DBUS_CALL_FLAGS_NO_AUTO_START,
                                                 timeoutMs, cancel, nullptr));
    }

    void onPeerPlaybackUpdated(const Peer &peer, Playback oldStatus, bool trackChanged) {
        if (oldStatus == Playback::Playing && peer.status != Playback::Playing) {
            if (softPreferred == peer.player.key)
                softPreferred.clear();
        } else if (peer.player.playing && (oldStatus != Playback::Playing || trackChanged)) {
            if (!softPreferred.empty() && softPreferred != peer.player.key) {
                auto it = peers.find(softPreferred);
                if (it == peers.end() || !it->second.player.playing)
                    softPreferred.clear();
            }
        }
    }

    void readProperties(Peer &peer, bool isRoot) {
        struct Request {
            Worker &worker;
            std::string key;
            uint64_t generation;
            uint64_t revision;
            bool isRoot;
        };
        auto &cache = isRoot ? peer.root : peer.playback;
        if (cache.pending || g_cancellable_is_cancelled(cancel))
            return;
        cache.pending = true;
        ++outstanding;
        g_dbus_connection_call(
            bus, peer.owner.c_str(), objectPath, properties, "GetAll",
            g_variant_new("(s)", isRoot ? rootInterface : playerInterface), G_VARIANT_TYPE("(a{sv})"),
            G_DBUS_CALL_FLAGS_NO_AUTO_START, timeoutMs, cancel,
            [](GObject *source, GAsyncResult *result, void *data) {
                std::unique_ptr<Request> req(static_cast<Request *>(data));
                auto &self = req->worker;
                --self.outstanding;
                Value reply(g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, nullptr));
                auto it = self.peers.find(req->key);
                if (it == self.peers.end() || it->second.generation != req->generation)
                    return;
                auto &peer = it->second;
                auto &cache = req->isRoot ? peer.root : peer.playback;
                cache.pending = false;
                // An event delivered after this request must not be overwritten by its snapshot.
                if (req->revision != cache.revision) {
                    self.readProperties(peer, req->isRoot);
                    return;
                }
                if (!reply)
                    return;
                cache.properties.reset(g_variant_get_child_value(reply.get(), 0));
                if (req->isRoot) {
                    peer.readIdentity();
                } else {
                    const auto oldStatus = peer.status;
                    const auto oldActivity = peer.activity;
                    peer.readPlayback(true, true);
                    self.onPeerPlaybackUpdated(peer, oldStatus, peer.activity != oldActivity);
                }
            },
            new Request{*this, peer.player.key, peer.generation, cache.revision, isRoot});
    }

    static bool watchedProperty(bool isRoot, std::string_view name) {
        constexpr std::string_view playerProperties[] = {
            "PlaybackStatus", "Rate", "Metadata", "Position", "CanGoPrevious", "CanGoNext",
            "CanPlay", "CanPause", "CanSeek", "CanControl"};
        if (isRoot)
            return name == "Identity" || name == "DesktopEntry";
        return std::ranges::find(playerProperties, name) != std::end(playerProperties);
    }

    void updateProperties(Peer &peer, bool isRoot, GVariant *changed, GVariant *invalidated) {
        auto &cache = isRoot ? peer.root : peer.playback;
        GVariantDict merged;
        g_variant_dict_init(&merged, cache.properties.get());
        GVariantIter iter;
        const char *name;
        GVariant *value;
        bool updated = false, metadata = false, position = false;
        g_variant_iter_init(&iter, changed);
        while (g_variant_iter_next(&iter, "{&sv}", &name, &value)) {
            Value property(value);
            if (!watchedProperty(isRoot, name))
                continue;
            g_variant_dict_insert_value(&merged, name, value);
            updated = true;
            metadata |= std::string_view(name) == "Metadata";
            position |= std::string_view(name) == "Position";
        }
        if (updated) {
            cache.properties.reset(g_variant_ref_sink(g_variant_dict_end(&merged)));
            if (isRoot) {
                peer.readIdentity();
            } else {
                const auto oldStatus = peer.status;
                const auto oldActivity = peer.activity;
                peer.readPlayback(metadata, position);
                onPeerPlaybackUpdated(peer, oldStatus, peer.activity != oldActivity);
            }
        } else {
            g_variant_dict_clear(&merged);
        }
        bool refresh = false;
        g_variant_iter_init(&iter, invalidated);
        while (g_variant_iter_next(&iter, "&s", &name)) {
            if (watchedProperty(isRoot, name)) {
                refresh = true;
                break;
            }
        }
        if (updated || refresh)
            ++cache.revision;
        if (refresh)
            readProperties(peer, isRoot);
    }

    static void propertiesChanged(GDBusConnection *, const char *sender, const char *, const char *, const char *,
                                  GVariant *args, void *data) {
        if (!sender || !g_variant_is_of_type(args, G_VARIANT_TYPE("(sa{sv}as)")))
            return;
        auto &self = *static_cast<Worker *>(data);
        const char *interfaceName;
        GVariant *changed, *invalidated;
        g_variant_get(args, "(&s@a{sv}@as)", &interfaceName, &changed, &invalidated);
        Value changes(changed), missing(invalidated);
        bool isRoot = std::string_view(interfaceName) == rootInterface;
        if (!isRoot && std::string_view(interfaceName) != playerInterface)
            return;
        for (auto &[key, peer] : self.peers)
            if (peer.owner == sender)
                self.updateProperties(peer, isRoot, changes.get(), missing.get());
    }

    static void seeked(GDBusConnection *, const char *sender, const char *, const char *, const char *,
                       GVariant *args, void *data) {
        if (!sender || !g_variant_is_of_type(args, G_VARIANT_TYPE("(x)")))
            return;
        auto &self = *static_cast<Worker *>(data);
        gint64 position;
        g_variant_get(args, "(x)", &position);
        for (auto &[key, peer] : self.peers) {
            if (peer.owner != sender)
                continue;
            ++peer.playback.revision;
            peer.havePosition = true;
            peer.setPosition(position, g_get_monotonic_time());
        }
    }

    void ownerChanged(const std::string &key, const char *owner) {
        if (isPlayerCtld(key))
            return;
        auto it = peers.find(key);
        if (it != peers.end()) {
            if (it->second.owner == owner)
                return;
            peers.erase(it);
        }
        if (!*owner) {
            if (manual == key)
                manual.clear();
            if (softPreferred == key)
                softPreferred.clear();
            return;
        }
        auto &peer = peers.try_emplace(key, ++generation, owner, key).first->second;
        readProperties(peer, false);
        readProperties(peer, true);
    }

    static void nameChanged(GDBusConnection *, const char *, const char *, const char *, const char *,
                            GVariant *args, void *data) {
        if (!g_variant_is_of_type(args, G_VARIANT_TYPE("(sss)")))
            return;
        const char *name, *newOwner;
        g_variant_get(args, "(&s&s&s)", &name, nullptr, &newOwner);
        if (std::string_view(name).starts_with(namePrefix))
            static_cast<Worker *>(data)->ownerChanged(name, newOwner);
    }

    void discover() {
        auto names = busCall("ListNames", nullptr, "(as)");
        if (!names)
            return;
        Value array(g_variant_get_child_value(names.get(), 0));
        GVariantIter iter;
        g_variant_iter_init(&iter, array.get());
        const char *name;
        while (!g_cancellable_is_cancelled(cancel) && g_variant_iter_next(&iter, "&s", &name)) {
            if (!std::string_view(name).starts_with(namePrefix))
                continue;
            auto owner = busCall("GetNameOwner", g_variant_new("(s)", name), "(s)");
            if (!owner)
                continue;
            const char *uniqueName;
            g_variant_get(owner.get(), "(&s)", &uniqueName);
            ownerChanged(name, uniqueName);
        }
    }

    void choosePlayer() {
        auto usable = [](const Peer &p) {
            return p.status == Playback::Playing || p.status == Playback::Paused;
        };
        auto pinned = peers.find(manual);
        if (pinned != peers.end() && usable(pinned->second)) {
            selected = manual;
            return;
        }
        auto preferred = peers.find(softPreferred);
        if (preferred != peers.end() && usable(preferred->second)) {
            selected = softPreferred;
            return;
        }
        const Peer *first = nullptr, *paused = nullptr, *playing = nullptr, *current = nullptr;
        for (const auto &[key, peer] : peers) {
            if (peer.status == Playback::Unknown)
                continue;
            if (!first)
                first = &peer;
            if (!paused && peer.status == Playback::Paused)
                paused = &peer;
            if (peer.player.playing && (!playing || peer.activity > playing->activity ||
                                        (peer.activity == playing->activity && key == selected)))
                playing = &peer;
            if (key == selected)
                current = &peer;
        }
        auto *choice = playing ? playing : current ? current : paused ? paused : first;
        selected = choice ? choice->player.key : "";
    }

    void execute(const Command &command) {
        if (command.op == Op::Select) {
            if (command.key.empty()) {
                manual.clear();
                softPreferred.clear();
            } else if (peers.contains(command.key)) {
                softPreferred = command.key;
                if (!manual.empty() && manual != command.key)
                    manual.clear();
            }
            return;
        }
        if (command.op == Op::Pin) {
            if (command.key.empty()) {
                manual.clear();
            } else if (peers.contains(command.key)) {
                manual = command.key;
                softPreferred.clear();
            }
            return;
        }
        choosePlayer();
        auto it = peers.find(selected);
        if (it == peers.end())
            return;
        const auto &peer = it->second;
        const auto &player = peer.player;
        const char *method = nullptr;
        GVariant *args = nullptr;
        switch (command.op) {
        case Op::Select:
        case Op::Pin:
            break;
        case Op::PlayPause:
            if (player.playing ? player.canPause : player.canPlay)
                method = player.canPlay && player.canPause ? "PlayPause" : player.playing ? "Pause" : "Play";
            break;
        case Op::Next:
            if (player.canNext)
                method = "Next";
            break;
        case Op::Previous:
            if (player.canPrev)
                method = "Previous";
            break;
        case Op::Seek:
            if (player.canSeek) {
                method = "SetPosition";
                args = g_variant_new("(ox)", peer.trackId.c_str(), gint64(peer.boundedPosition(command.position)));
            }
            break;
        }
        if (method)
            g_dbus_connection_call(bus, peer.owner.c_str(), objectPath, playerInterface, method, args,
                                   nullptr, G_DBUS_CALL_FLAGS_NO_AUTO_START, timeoutMs, cancel, nullptr, nullptr);
    }

    void publish() {
        Snapshot snapshot;
        choosePlayer();
        snapshot.selected = selected;
        snapshot.pinned = manual;
        for (const auto &[key, peer] : peers)
            if (peer.status != Playback::Unknown)
                snapshot.players.push_back(peer.player);
        if (*latest == snapshot)
            return;
        auto next = std::make_shared<const Snapshot>(std::move(snapshot));
        {
            std::lock_guard lock(mutex);
            latest.swap(next);
        }
        while (eventfd_write(fd, 1) < 0 && errno == EINTR) {
        }
    }

    void serve() {
        const guint subscriptions[] = {
            g_dbus_connection_signal_subscribe(bus, dbus, dbus, "NameOwnerChanged", dbusPath, rootInterface,
                                               G_DBUS_SIGNAL_FLAGS_MATCH_ARG0_NAMESPACE, nameChanged, this, nullptr),
            g_dbus_connection_signal_subscribe(bus, nullptr, properties, "PropertiesChanged", objectPath,
                                               rootInterface, G_DBUS_SIGNAL_FLAGS_MATCH_ARG0_NAMESPACE,
                                               propertiesChanged, this, nullptr),
            g_dbus_connection_signal_subscribe(bus, nullptr, playerInterface, "Seeked", objectPath, nullptr,
                                               G_DBUS_SIGNAL_FLAGS_NONE, seeked, this, nullptr),
        };
        // Subscribe before discovery so later owner changes cannot be missed.
        discover();
        GSource *tick = nullptr;
        while (!g_cancellable_is_cancelled(cancel) && !g_dbus_connection_is_closed(bus)) {
            for (int i = 0; i < 32 && g_main_context_pending(context); ++i)
                g_main_context_iteration(context, FALSE);
            std::vector<Command> actions;
            {
                std::lock_guard lock(mutex);
                actions.swap(commands);
            }
            for (const auto &command : actions) {
                if (g_cancellable_is_cancelled(cancel))
                    break;
                execute(command);
            }
            if (tickDue) {
                tickDue = false;
                auto now = g_get_monotonic_time();
                for (auto &[key, peer] : peers)
                    peer.player.position = peer.positionAt(now);
            }
            publish();
            bool advancing = std::ranges::any_of(peers, [](const auto &entry) {
                const auto &peer = entry.second;
                if (!peer.player.playing || !peer.havePosition)
                    return false;
                if (peer.rate < 0)
                    return peer.player.position > 0;
                return peer.player.length <= 0 || peer.player.position < peer.player.length;
            });
            if (advancing && !tick) {
                tick = g_timeout_source_new(1000);
                g_source_set_callback(tick, [](void *data) -> gboolean {
                    static_cast<Worker *>(data)->tickDue = true;
                    return G_SOURCE_CONTINUE;
                }, this, nullptr);
                g_source_attach(tick, context);
            } else if (!advancing && tick) {
                g_source_destroy(tick);
                g_clear_pointer(&tick, g_source_unref);
            }
            if (!g_cancellable_is_cancelled(cancel) && !g_dbus_connection_is_closed(bus))
                g_main_context_iteration(context, TRUE);
        }
        if (tick) {
            g_source_destroy(tick);
            g_source_unref(tick);
        }
        for (auto id : subscriptions)
            g_dbus_connection_signal_unsubscribe(bus, id);
        peers.clear();
        if (!g_cancellable_is_cancelled(cancel))
            publish(); // The bus went away while the shell is still running.
        g_cancellable_cancel(cancel);
        while (outstanding)
            g_main_context_iteration(context, TRUE);
    }

    void run() {
        // No implicit session lookup or bus autolaunch; usable with a private bus.
        const char *address = g_getenv("DBUS_SESSION_BUS_ADDRESS");
        if (address && *address) {
            g_main_context_push_thread_default(context);
            bus = g_dbus_connection_new_for_address_sync(
                address, GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                              G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
                nullptr, cancel, nullptr);
            if (bus) {
                g_dbus_connection_set_exit_on_close(bus, FALSE);
                // Wake the private loop when disconnected even if no position timer is running.
                auto closed = g_signal_connect(bus, "closed", G_CALLBACK(+[](
                    GDBusConnection *, gboolean, GError *, void *data) {
                    g_main_context_wakeup(static_cast<GMainContext *>(data));
                }), context);
                serve();
                g_signal_handler_disconnect(bus, closed);
                g_object_unref(bus);
            }
            g_main_context_pop_thread_default(context);
        }
        std::lock_guard lock(mutex);
        accepting = false;
        commands.clear();
    }
};

Media::Media() : fd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
    if (fd < 0)
        throw std::runtime_error("media eventfd");
    try {
        worker = std::make_unique<Worker>(fd);
    } catch (...) {
        close(fd);
        throw;
    }
}

Media::~Media() {
    worker.reset();
    close(fd);
}

void Media::drain() {
    eventfd_t count;
    while (eventfd_read(fd, &count) < 0)
        if (errno != EINTR)
            return;
    std::shared_ptr<const Snapshot> snapshot;
    {
        std::lock_guard lock(worker->mutex);
        snapshot = worker->latest;
    }
    if (snapshot && (players != snapshot->players || selected != snapshot->selected || pinned != snapshot->pinned)) {
        players = snapshot->players;
        selected = snapshot->selected;
        pinned = snapshot->pinned;
        ++revision;
    }
}

void Media::select(std::string key) { worker->send({Op::Select, std::move(key)}); }
void Media::pin(std::string key) { worker->send({Op::Pin, std::move(key)}); }
void Media::playPause() { worker->send({Op::PlayPause}); }
void Media::next() { worker->send({Op::Next}); }
void Media::previous() { worker->send({Op::Previous}); }
void Media::seek(int64_t microseconds) { worker->send({Op::Seek, {}, microseconds}); }
