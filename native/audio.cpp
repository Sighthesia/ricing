#include "audio.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <mutex>
#include <optional>
#include <poll.h>
#include <pulse/pulseaudio.h>
#include <string_view>
#include <sys/eventfd.h>
#include <system_error>
#include <thread>
#include <type_traits>
#include <unistd.h>
#include <utility>

namespace {
void notify(int fd) {
    while (eventfd_write(fd, 1) < 0 && errno == EINTR) {}
}

void consume(int fd) {
    eventfd_t value;
    while (eventfd_read(fd, &value) < 0 && errno == EINTR) {}
}

const char *text(const char *value, const char *fallback = "") {
    return value && *value ? value : fallback;
}

const char *property(pa_proplist *props, const char *key, const char *fallback = "") {
    return text(props ? pa_proplist_gets(props, key) : nullptr, fallback);
}

std::string normalizeBtMac(std::string_view raw) {
    std::string hex;
    hex.reserve(12);
    for (char c : raw) {
        if (std::isxdigit(static_cast<unsigned char>(c)))
            hex.push_back(char(std::toupper(static_cast<unsigned char>(c))));
    }
    if (hex.size() != 12)
        return {};
    std::string out;
    out.reserve(17);
    for (size_t i = 0; i < 12; i += 2) {
        if (i)
            out.push_back(':');
        out.push_back(hex[i]);
        out.push_back(hex[i + 1]);
    }
    return out;
}

std::string extractBtMac(const char *cardName, pa_proplist *props) {
    for (const char *key : {"api.bluez5.address", "device.string"}) {
        const char *val = property(props, key);
        if (auto mac = normalizeBtMac(val); !mac.empty())
            return mac;
    }
    std::string_view name = cardName ? cardName : "";
    if (auto dot = name.find('.'); dot != std::string_view::npos) {
        auto rest = name.substr(dot + 1);
        if (rest.size() >= 17) {
            if (auto mac = normalizeBtMac(rest.substr(0, 17)); !mac.empty())
                return mac;
        }
    }
    return {};
}

constexpr unsigned subscriptions = PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE |
                                   PA_SUBSCRIPTION_MASK_SINK_INPUT | PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT |
                                   PA_SUBSCRIPTION_MASK_CARD | PA_SUBSCRIPTION_MASK_SERVER;
constexpr unsigned groups[] = {PA_SUBSCRIPTION_MASK_SINK, PA_SUBSCRIPTION_MASK_SOURCE,
                               PA_SUBSCRIPTION_MASK_SINK_INPUT, PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT};
} // namespace

// All libpulse objects live on a single worker. The two eventfds carry
// wakeups only; never hold the mailbox lock across a Pulse call or a poll.
struct Audio::Backend {
    enum Action { Volume, Mute, Default, MoveStream, MoveCapture, SetPort, SetCardProfile };
    struct Command {
        uint64_t generation;
        Action action;
        Kind kind;
        uint32_t id;
        int value;
        std::string textArg;
    };
    struct Snapshot {
        uint64_t generation; // Zero is offline. Never reuse an old server's indices.
        std::vector<Device> devices;
        std::vector<Card> cards;
    };

    int ready = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    int wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    std::mutex mailbox;
    std::vector<Command> commands;
    std::optional<Snapshot> latest;
    uint64_t displayed = 0; // Wayland thread only
    std::jthread worker;

    ~Backend() {
        if (worker.joinable()) {
            worker.request_stop();
            notify(wake);
            worker.join();
        }
        if (wake >= 0)
            close(wake);
        if (ready >= 0)
            close(ready);
    }

    void send(Action action, Kind kind, uint32_t id, int value, std::string textArg = {}) {
        if (!displayed)
            return;
        {
            std::lock_guard lock(mailbox);
            // A slider may produce several changes before the worker wakes.
            std::erase_if(commands, [&](const Command &c) {
                return c.kind == kind && c.action == action && (action == Default || c.id == id);
            });
            commands.push_back({displayed, action, kind, id, value, std::move(textArg)});
        }
        notify(wake);
    }

    void publish(Snapshot next) {
        std::optional<Snapshot> pending{std::move(next)};
        {
            std::lock_guard lock(mailbox);
            latest.swap(pending);
        }
        notify(ready);
    }

    struct Row {
        Device device;
        pa_cvolume balance;
    };

    // Only one refresh batch at a time. A subscription during enumeration
    // marks the affected lists for another pass instead of losing the event.
    struct Session {
        Backend &owner;
        uint64_t generation;
        pa_context *context;
        bool failed = false, online = false;
        unsigned dirty = subscriptions, batch = 0, pending = 0;
        std::string defaults[2];
        std::array<std::vector<Row>, 4> rows, incoming;
        std::vector<Card> cards, incomingCards;
        std::vector<Device> previousDevices;
        std::vector<Card> previousCards;

        Session(Backend &owner, uint64_t generation, pa_mainloop_api *api)
            : owner(owner), generation(generation), context(pa_context_new(api, "Afloat")) {}
        ~Session() {
            if (context) {
                pa_context_disconnect(context);
                pa_context_unref(context);
            }
        }

        void submit(pa_operation *op) {
            if (op)
                pa_operation_unref(op);
            else
                failed = true;
        }

        void subscribe() {
            pa_context_set_subscribe_callback(context, [](pa_context *, pa_subscription_event_type_t type,
                                                           uint32_t, void *data) {
                auto &s = *static_cast<Session *>(data);
                s.dirty |= (1u << (type & PA_SUBSCRIPTION_EVENT_FACILITY_MASK)) & subscriptions;
            }, this);
            submit(pa_context_subscribe(context, pa_subscription_mask_t(subscriptions),
                [](pa_context *, int ok, void *data) {
                    if (!ok)
                        static_cast<Session *>(data)->failed = true;
                }, this));
        }

        void append(Device d, const pa_cvolume &volume) {
            const bool valid = pa_cvolume_valid(&volume);
            d.volumeWritable &= valid;
            const auto level = valid ? pa_cvolume_max(&volume) : 0;
            d.volume = int((uint64_t(level) * 100 + PA_VOLUME_NORM / 2) / PA_VOLUME_NORM);
            auto balance = volume;
            // At zero the server no longer encodes the previous channel ratio.
            if (!level && valid) {
                for (const auto &old : rows[d.kind]) {
                    if (old.device.id == d.id && old.device.name == d.name && old.balance.channels == volume.channels)
                        balance = old.balance;
                }
            }
            incoming[d.kind].push_back({std::move(d), balance});
        }

        template <typename Info>
        static void deviceInfo(pa_context *, const Info *info, int eol, void *data) {
            auto &s = *static_cast<Session *>(data);
            if (eol || !info) {
                s.failed |= eol <= 0;
                --s.pending;
                return;
            }
            const auto &i = *info;
            const char *name = text(i.name);
            if constexpr (std::is_same_v<Info, pa_sink_input_info>) {
                const char *binary = property(i.proplist, PA_PROP_APPLICATION_PROCESS_BINARY);
                const char *app = property(i.proplist, PA_PROP_APPLICATION_NAME, text(binary, name));
                const char *icon = property(i.proplist, PA_PROP_APPLICATION_ICON_NAME, binary);
                const char *media = property(i.proplist, PA_PROP_MEDIA_NAME);
                Device d{Stream, i.index, name, app, icon, 0, bool(i.mute), !i.corked,
                         bool(i.has_volume && i.volume_writable), i.sink};
                if (*media && std::string_view(media) != app)
                    d.mediaName = media;
                s.append(std::move(d), i.has_volume ? i.volume : pa_cvolume{});
            } else if constexpr (std::is_same_v<Info, pa_source_output_info>) {
                // Skip internal peak-level monitors (e.g. pavucontrol/afloat spectrum).
                const char *appId = property(i.proplist, PA_PROP_APPLICATION_ID);
                const char *media = property(i.proplist, PA_PROP_MEDIA_NAME);
                if (std::string_view(appId) == "org.PulseAudio.pavucontrol" ||
                    std::string_view(media).find("Peak detect") != std::string_view::npos)
                    return;
                const char *binary = property(i.proplist, PA_PROP_APPLICATION_PROCESS_BINARY);
                const char *app = property(i.proplist, PA_PROP_APPLICATION_NAME, text(binary, name));
                const char *icon = property(i.proplist, PA_PROP_APPLICATION_ICON_NAME, binary);
                Device d{CaptureStream, i.index, name, app, icon, 0, bool(i.mute), !i.corked,
                         bool(i.has_volume && i.volume_writable), i.source};
                if (*media && std::string_view(media) != app)
                    d.mediaName = media;
                s.append(std::move(d), i.has_volume ? i.volume : pa_cvolume{});
            } else {
                constexpr Kind kind = std::is_same_v<Info, pa_sink_info> ? Output : Input;
                if constexpr (kind == Input)
                    if (i.monitor_of_sink != PA_INVALID_INDEX)
                        return;
                const char *icon = property(i.proplist, PA_PROP_DEVICE_ICON_NAME);
                Device d{kind, i.index, name, text(i.description, name), icon, 0, bool(i.mute), false};
                if (i.active_port && i.active_port->name)
                    d.activePort = i.active_port->name;
                for (uint32_t p = 0; p < i.n_ports && i.ports && i.ports[p]; ++p) {
                    const auto *port = i.ports[p];
                    if (!port->name)
                        continue;
                    d.ports.push_back({port->name, text(port->description, port->name),
                                       port->available != PA_PORT_AVAILABLE_NO});
                }
                s.append(std::move(d), i.volume);
            }
        }

        static void cardInfo(pa_context *, const pa_card_info *info, int eol, void *data) {
            auto &s = *static_cast<Session *>(data);
            if (eol || !info) {
                s.failed |= eol <= 0;
                --s.pending;
                return;
            }
            Card c;
            c.id = info->index;
            c.name = text(info->name);
            c.title = property(info->proplist, PA_PROP_DEVICE_DESCRIPTION,
                               property(info->proplist, "device.nick", c.name.c_str()));
            if (info->active_profile2 && info->active_profile2->name)
                c.activeProfile = info->active_profile2->name;
            else if (info->active_profile && info->active_profile->name)
                c.activeProfile = info->active_profile->name;
            const char *api = property(info->proplist, "device.api");
            c.btAddress = extractBtMac(info->name, info->proplist);
            c.isBluetooth = std::string_view(api) == "bluez5" ||
                            c.name.starts_with("bluez_card.") || !c.btAddress.empty();
            if (info->profiles2) {
                for (uint32_t i = 0; info->profiles2[i]; ++i) {
                    const auto *pr = info->profiles2[i];
                    if (!pr->name)
                        continue;
                    c.profiles.push_back({pr->name, text(pr->description, pr->name),
                                          pr->available != 0, pr->priority});
                }
            }
            std::ranges::stable_sort(c.profiles, [](const CardProfile &a, const CardProfile &b) {
                if (a.available != b.available)
                    return a.available;
                return a.priority > b.priority;
            });
            s.incomingCards.push_back(std::move(c));
        }

        void refresh() {
            batch = std::exchange(dirty, 0u);
            if (batch & PA_SUBSCRIPTION_MASK_SERVER) {
                ++pending;
                submit(pa_context_get_server_info(context, [](pa_context *, const pa_server_info *i, void *data) {
                    auto &s = *static_cast<Session *>(data);
                    if (i) {
                        s.defaults[Output] = text(i->default_sink_name);
                        s.defaults[Input] = text(i->default_source_name);
                    } else {
                        s.failed = true;
                    }
                    --s.pending;
                }, this));
            }
            if (batch & PA_SUBSCRIPTION_MASK_SINK) {
                ++pending;
                submit(pa_context_get_sink_info_list(context, deviceInfo<pa_sink_info>, this));
            }
            if (batch & PA_SUBSCRIPTION_MASK_SOURCE) {
                ++pending;
                submit(pa_context_get_source_info_list(context, deviceInfo<pa_source_info>, this));
            }
            if (batch & PA_SUBSCRIPTION_MASK_SINK_INPUT) {
                ++pending;
                submit(pa_context_get_sink_input_info_list(context, deviceInfo<pa_sink_input_info>, this));
            }
            if (batch & PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT) {
                ++pending;
                submit(pa_context_get_source_output_info_list(context, deviceInfo<pa_source_output_info>, this));
            }
            if (batch & PA_SUBSCRIPTION_MASK_CARD) {
                ++pending;
                submit(pa_context_get_card_info_list(context, cardInfo, this));
            }
        }

        void commit() {
            std::vector<Device> devices;
            for (Kind kind : {Output, Input, Stream, CaptureStream}) {
                if (batch & groups[kind]) {
                    rows[kind].swap(incoming[kind]);
                    incoming[kind].clear();
                    std::ranges::sort(rows[kind], {}, [](const Row &row) { return row.device.id; });
                }
                for (auto &[d, balance] : rows[kind]) {
                    if (kind == Output || kind == Input)
                        d.active = !d.name.empty() && d.name == defaults[kind];
                    devices.push_back(d);
                }
            }
            if (batch & PA_SUBSCRIPTION_MASK_CARD) {
                cards.swap(incomingCards);
                incomingCards.clear();
                std::ranges::sort(cards, {}, &Card::id);
            }
            batch = 0;
            if (!online || previousDevices != devices || previousCards != cards) {
                online = true;
                previousDevices = devices;
                previousCards = cards;
                owner.publish({generation, std::move(devices), cards});
            }
        }

        static void changed(pa_context *context, int ok, void *) {
            if (!ok)
                std::fprintf(stderr, "event=audio_command_failed error=%s\n", pa_strerror(pa_context_errno(context)));
        }

        void apply(const Command &c) {
            if (c.generation != generation)
                return;
            if (c.action == SetCardProfile) {
                if (!c.textArg.empty())
                    submit(pa_context_set_card_profile_by_index(context, c.id, c.textArg.c_str(), changed, nullptr));
                return;
            }
            if (c.kind < Output || c.kind > CaptureStream)
                return;
            auto &list = rows[c.kind];
            auto it = std::ranges::find_if(list, [&](const Row &row) { return row.device.id == c.id; });
            if (it == list.end())
                return;
            const Device &d = it->device;
            if (c.action == Default) {
                if (c.kind == Output)
                    submit(pa_context_set_default_sink(context, d.name.c_str(), changed, nullptr));
                else if (c.kind == Input)
                    submit(pa_context_set_default_source(context, d.name.c_str(), changed, nullptr));
                return;
            }
            if (c.action == SetPort) {
                if (c.kind == Output && !c.textArg.empty())
                    submit(pa_context_set_sink_port_by_index(context, d.id, c.textArg.c_str(), changed, nullptr));
                else if (c.kind == Input && !c.textArg.empty())
                    submit(pa_context_set_source_port_by_index(context, d.id, c.textArg.c_str(), changed, nullptr));
                return;
            }
            if (c.action == MoveStream && c.kind == Stream) {
                submit(pa_context_move_sink_input_by_index(context, d.id, uint32_t(c.value), changed, nullptr));
                return;
            }
            if (c.action == MoveCapture && c.kind == CaptureStream) {
                submit(pa_context_move_source_output_by_index(context, d.id, uint32_t(c.value), changed, nullptr));
                return;
            }
            if (c.action == Volume) {
                auto channels = it->balance;
                const auto volume = pa_volume_t((std::clamp(c.value, 0, 150) * PA_VOLUME_NORM + 50) / 100);
                if (!d.volumeWritable || !pa_cvolume_scale(&channels, volume))
                    return;
                auto set = c.kind == Output        ? pa_context_set_sink_volume_by_index
                           : c.kind == Input       ? pa_context_set_source_volume_by_index
                           : c.kind == Stream      ? pa_context_set_sink_input_volume
                                                   : pa_context_set_source_output_volume;
                submit(set(context, c.id, &channels, changed, nullptr));
                if (!d.muted)
                    return;
            }
            // Like VolumeService.qml, adjusting a muted control unmutes it.
            auto mute = c.kind == Output        ? pa_context_set_sink_mute_by_index
                        : c.kind == Input       ? pa_context_set_source_mute_by_index
                        : c.kind == Stream      ? pa_context_set_sink_input_mute
                                                : pa_context_set_source_output_mute;
            submit(mute(context, c.id, c.action == Mute && c.value, changed, nullptr));
        }

        void run(pa_mainloop *loop, std::stop_token stop) {
            if (!context || pa_context_connect(context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0)
                return;
            bool subscribed = false;
            while (!stop.stop_requested() && !failed) {
                const auto state = pa_context_get_state(context);
                if (!PA_CONTEXT_IS_GOOD(state))
                    break;
                if (state == PA_CONTEXT_READY) {
                    if (!subscribed) {
                        subscribe();
                        subscribed = true;
                    }
                    if (batch && !pending)
                        commit();
                    if (owner.commandsReady) {
                        owner.commandsReady = false;
                        std::vector<Command> actions;
                        {
                            std::lock_guard lock(owner.mailbox);
                            actions.swap(owner.commands);
                        }
                        for (const auto &action : actions)
                            apply(action);
                    }
                    if (dirty && !pending)
                        refresh();
                }
                if (failed || pa_mainloop_iterate(loop, 1, nullptr) < 0)
                    break;
            }
        }
    };

    bool commandsReady = false; // Worker only
    void run(std::stop_token stop) {
        std::unique_ptr<pa_mainloop, decltype(&pa_mainloop_free)> loop(pa_mainloop_new(), pa_mainloop_free);
        if (!loop)
            return;
        auto *api = pa_mainloop_get_api(loop.get());
        auto *event = api->io_new(api, wake, PA_IO_EVENT_INPUT,
            [](pa_mainloop_api *, pa_io_event *, int fd, pa_io_event_flags_t, void *data) {
                consume(fd);
                static_cast<Backend *>(data)->commandsReady = true;
            }, this);
        if (!event)
            return;

        int delay = 250;
        for (uint64_t generation = 1; !stop.stop_requested(); ++generation) {
            {
                Session session(*this, generation, api);
                session.run(loop.get(), stop);
                if (session.online) {
                    publish({0, {}, {}});
                    delay = 250;
                }
            }
            // Interruptible exponential backoff, including when the server
            // was absent at startup. Never replay controls after reconnect.
            pollfd p{wake, POLLIN, 0};
            if (!stop.stop_requested() && poll(&p, 1, delay) > 0) {
                consume(wake);
                commandsReady = true;
            }
            delay = std::min(delay * 2, 4000);
        }
        api->io_free(event);
    }
};

Audio::Audio() : backend(std::make_unique<Backend>()) {
    if (backend->ready < 0 || backend->wake < 0)
        return;
    try {
        backend->worker = std::jthread([b = backend.get()](std::stop_token stop) { b->run(stop); });
        fd = backend->ready;
    } catch (const std::system_error &e) {
        std::fprintf(stderr, "event=audio_unavailable error=%s\n", e.what());
    }
}

Audio::~Audio() = default;

void Audio::drain() {
    if (fd < 0)
        return;
    consume(fd);
    std::optional<Backend::Snapshot> next;
    {
        std::lock_guard lock(backend->mailbox);
        next.swap(backend->latest);
    }
    if (!next || (backend->displayed == next->generation && devices == next->devices && cards == next->cards))
        return;
    backend->displayed = next->generation;
    connected = next->generation != 0;
    devices = std::move(next->devices);
    cards = std::move(next->cards);
    ++revision;
}

void Audio::setVolume(Kind kind, uint32_t id, int percent) { backend->send(Backend::Volume, kind, id, percent); }
void Audio::setMuted(Kind kind, uint32_t id, bool mute) { backend->send(Backend::Mute, kind, id, mute); }
void Audio::setDefault(Kind kind, uint32_t id) { backend->send(Backend::Default, kind, id, 0); }
void Audio::moveStream(uint32_t streamId, uint32_t sinkId) { backend->send(Backend::MoveStream, Stream, streamId, int(sinkId)); }
void Audio::moveCaptureStream(uint32_t streamId, uint32_t sourceId) {
    backend->send(Backend::MoveCapture, CaptureStream, streamId, int(sourceId));
}
void Audio::setPort(Kind kind, uint32_t id, std::string port) {
    backend->send(Backend::SetPort, kind, id, 0, std::move(port));
}
void Audio::setCardProfile(uint32_t cardId, std::string profile) {
    backend->send(Backend::SetCardProfile, Output, cardId, 0, std::move(profile));
}
