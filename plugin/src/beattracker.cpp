#include "beattracker.hpp"

#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QtGlobal>

#include <aubio/aubio.h>

#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/utils/defs.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <type_traits>

namespace {

Q_LOGGING_CATEGORY(lcBeat, "afloat.beat", QtInfoMsg)

// Analysis parameters copied from scripts/beat_tracker_bridge.py so the two
// paths report the same tempo: four hops of context, and the phase+magnitude
// onset function, which was the only method whose per-window median stayed
// within 5% of the track's own median on the material measured there.
constexpr int kSampleRate = 44100;
constexpr int kHopSize = 512;
constexpr uint_t kBufSize = 2048;
constexpr char kTempoMethod[] = "complex";

// Drain cadence of the analysis timer. PipeWire delivers one hop every 11.6 ms,
// so a 10 ms tick keeps the backlog at a hop or two without busy waiting.
constexpr int kAnalysisIntervalMs = 10;

// Power of two, ~1.5 s of samples: deep enough that a stalled analysis pass
// costs stale audio instead of an xrun.
constexpr size_t kRingCapacity = 1u << 16;

// Re-open the capture after this long when the monitor stream ends; doubling up
// to the cap keeps a permanently broken audio graph from spinning.
constexpr double kReconnectMinS = 1.0;
constexpr double kReconnectMaxS = 5.0;
// A session that lasted longer than this ended on a device change, not on a
// broken graph, so its retry does not back off.
constexpr double kHealthySessionS = 5.0;

constexpr char kSinkKey[] = "default.audio.sink";
constexpr char kStreamName[] = "afloat-beat";

static_assert(std::is_same_v<smpl_t, float>,
              "aubio is built in double precision; an f32 capture would be read as garbage");

double monotonicSeconds() {
    using Clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

// Single producer (PipeWire's realtime data loop) / single consumer (the
// analysis timer), lock free. The process callback only memcpys, so capture can
// never block on analysis and drop samples — which would silently compress the
// beat timestamps the python bridge kept a whole reader thread to avoid.
class SampleRing {
public:
    void write(const float* samples, size_t count) {
        const size_t write = m_write.load(std::memory_order_relaxed);
        const size_t read = m_read.load(std::memory_order_acquire);
        const size_t free = kRingCapacity - (write - read);
        if (count > free)
            count = free;
        const size_t index = write & (kRingCapacity - 1);
        const size_t first = std::min(count, kRingCapacity - index);
        std::memcpy(&m_data[index], samples, first * sizeof(float));
        if (count > first)
            std::memcpy(m_data.data(), samples + first, (count - first) * sizeof(float));
        m_write.store(write + count, std::memory_order_release);
    }

    void read(float* out, size_t count) {
        const size_t read = m_read.load(std::memory_order_relaxed);
        const size_t write = m_write.load(std::memory_order_acquire);
        if (count > write - read)
            count = write - read;
        const size_t index = read & (kRingCapacity - 1);
        const size_t first = std::min(count, kRingCapacity - index);
        std::memcpy(out, &m_data[index], first * sizeof(float));
        if (count > first)
            std::memcpy(out + first, m_data.data(), (count - first) * sizeof(float));
        m_read.store(read + count, std::memory_order_release);
    }

    [[nodiscard]] size_t available() const {
        return m_write.load(std::memory_order_acquire) - m_read.load(std::memory_order_acquire);
    }

    // Called only while no capture is running, i.e. between sessions.
    void reset() {
        m_read.store(0, std::memory_order_relaxed);
        m_write.store(0, std::memory_order_release);
    }

private:
    std::array<float, kRingCapacity> m_data{};
    std::atomic<size_t> m_read{0};
    std::atomic<size_t> m_write{0};
};

// Metadata values arrive as JSON objects ({"name": "..."}); take the first
// string after "name" rather than linking a JSON parser for one field.
std::string sinkNameFromValue(const char* value) {
    if (!value)
        return {};

    const std::string text(value);
    const size_t key = text.find("\"name\"");
    if (key == std::string::npos)
        return {};
    const size_t colon = text.find(':', key);
    if (colon == std::string::npos)
        return {};
    const size_t open = text.find('"', colon);
    if (open == std::string::npos)
        return {};
    const size_t close = text.find('"', open + 1);
    if (close == std::string::npos)
        return {};

    return text.substr(open + 1, close - open - 1);
}

} // namespace

// Owns the capture thread. Kept out of the header so QML only ever sees the
// properties below; everything here runs on one PipeWire main loop, and the two
// reports that cross back to QML are queued onto the thread that owns the engine.
class BeatTrackerWorker {
public:
    BeatTrackerWorker(BeatTracker* owner, QString filePath)
        : m_owner(owner)
        , m_filePath(std::move(filePath))
        , m_fileMode(!m_filePath.isEmpty()) {}

    ~BeatTrackerWorker() { stop(); }

    void start() {
        if (m_thread.joinable())
            return;
        m_thread = std::thread([this] { run(); });
    }

    void stop() {
        if (!m_thread.joinable())
            return;
        m_stopping.store(true, std::memory_order_release);
        m_thread.join();
    }

private:
    void run();

    void handleTimer();
    void analyze();
    void feedFile();

    bool createTempo();
    void destroyTempo();
    void openStream();
    void closeStream();
    void sessionEnded();
    void backOff(double now);

    bool connectCore();
    void closeCore();

    void processStream();
    void streamStateChanged(pw_stream_state state);
    void coreError(uint32_t id, int seq, int result, const char* message);
    void registryGlobal(uint32_t id, const char* type, uint32_t version, const spa_dict* props);
    void registryGlobalRemoved(uint32_t id);
    void metadataProperty(uint32_t subject, const char* key, const char* value);

    void reportBeat(double bpm);
    void reportActive(bool active);

    static void onTimer(void* data, uint64_t expirations);
    static void onProcess(void* data);
    static void onStreamStateChanged(void* data, pw_stream_state old, pw_stream_state state, const char* error);
    static void onCoreError(void* data, uint32_t id, int seq, int result, const char* message);
    static void onRegistryGlobal(void* data, uint32_t id, uint32_t permissions, const char* type,
                                 uint32_t version, const spa_dict* props);
    static void onRegistryGlobalRemoved(void* data, uint32_t id);
    static int onMetadataProperty(void* data, uint32_t subject, const char* key, const char* type,
                                  const char* value);

    BeatTracker* m_owner;

    const QString m_filePath;
    const bool m_fileMode;
    std::thread m_thread;
    std::atomic<bool> m_stopping{false};

    pw_main_loop* m_loop = nullptr;
    spa_source* m_timer = nullptr;

    pw_context* m_context = nullptr;
    pw_core* m_core = nullptr;
    spa_hook m_coreHook{};
    pw_registry* m_registry = nullptr;
    spa_hook m_registryHook{};
    pw_metadata* m_metadata = nullptr;
    uint32_t m_metadataId = SPA_ID_INVALID;
    spa_hook m_metadataHook{};

    // The listener keeps a pointer to these, not a copy, so they live here.
    pw_core_events m_coreEvents{};
    pw_registry_events m_registryEvents{};
    pw_metadata_events m_metadataEvents{};
    pw_stream_events m_streamEvents{};

    pw_stream* m_stream = nullptr;
    // Set while this thread tears a stream down, so the UNCONNECTED the destroy
    // reports is not mistaken for a capture that ended.
    bool m_closing = false;
    // Recorded by the state callback; the timer acts on it, because a stream
    // must not be destroyed from inside its own callback.
    bool m_streamEnded = false;
    bool m_coreBroken = false;
    bool m_sinkChanged = false;
    double m_streamStartedAt = 0.0;
    double m_nextConnectAt = 0.0;
    double m_delay = kReconnectMinS;
    std::string m_defaultSink;

    SampleRing m_ring;
    aubio_tempo_t* m_tempo = nullptr;
    fvec_t* m_in = nullptr;
    fvec_t* m_out = nullptr;

    std::FILE* m_file = nullptr;
    QElapsedTimer m_fileClock;
    qint64 m_fileHops = 0;
};

void BeatTrackerWorker::run() {
    pw_init(nullptr, nullptr);

    m_loop = pw_main_loop_new(nullptr);
    if (!m_loop) {
        qCWarning(lcBeat) << "capture: cannot create the PipeWire main loop";
        pw_deinit();
        return;
    }

    m_timer = pw_loop_add_timer(pw_main_loop_get_loop(m_loop), &BeatTrackerWorker::onTimer, this);
    if (!m_timer) {
        qCWarning(lcBeat) << "capture: cannot create the analysis timer";
        pw_main_loop_destroy(m_loop);
        m_loop = nullptr;
        pw_deinit();
        return;
    }
    timespec interval = {
        .tv_sec = 0,
        .tv_nsec = static_cast<long>(kAnalysisIntervalMs) * SPA_NSEC_PER_MSEC,
    };
    pw_loop_update_timer(pw_main_loop_get_loop(m_loop), m_timer, &interval, &interval, false);

    bool running = true;
    if (m_fileMode) {
        // Verification path: the same tracker fed from a raw capture, no daemon.
        m_file = std::fopen(m_filePath.toLocal8Bit().constData(), "rb");
        if (!m_file) {
            qCWarning(lcBeat) << "capture: cannot open" << m_filePath;
            running = false;
        } else if (!createTempo()) {
            std::fclose(m_file);
            m_file = nullptr;
            running = false;
        } else {
            qCInfo(lcBeat) << "capture: feeding" << m_filePath << "as f32 mono" << kSampleRate;
            m_fileClock.start();
            reportActive(true);
        }
    } else {
        qCInfo(lcBeat) << "capture: following the default sink monitor";
    }

    if (running)
        pw_main_loop_run(m_loop);

    closeStream();
    closeCore();
    if (m_file)
        std::fclose(m_file);
    m_file = nullptr;

    pw_loop_destroy_source(pw_main_loop_get_loop(m_loop), m_timer);
    m_timer = nullptr;
    pw_main_loop_destroy(m_loop);
    m_loop = nullptr;
    pw_deinit();
}

void BeatTrackerWorker::handleTimer() {
    if (m_stopping.load(std::memory_order_acquire)) {
        pw_main_loop_quit(m_loop);
        return;
    }

    const double now = monotonicSeconds();

    if (m_coreBroken) {
        qCWarning(lcBeat) << "capture: PipeWire core error, reconnecting";
        m_coreBroken = false;
        closeStream();
        closeCore();
        m_delay = kReconnectMinS;
        m_nextConnectAt = now;
    }

    if (m_streamEnded) {
        m_streamEnded = false;
        sessionEnded();
    }

    if (m_fileMode)
        feedFile();
    else if (!m_stream && now >= m_nextConnectAt)
        openStream();

    analyze();
}

void BeatTrackerWorker::analyze() {
    if (!m_tempo || !m_in || !m_out) {
        m_ring.reset();
        return;
    }

    float hop[kHopSize];
    while (m_ring.available() >= static_cast<size_t>(kHopSize)) {
        m_ring.read(hop, kHopSize);
        std::memcpy(m_in->data, hop, sizeof(hop));
        aubio_tempo_do(m_tempo, m_in, m_out);
        if (m_out->data[0] > 0.0f)
            reportBeat(static_cast<double>(aubio_tempo_get_bpm(m_tempo)));
    }
}

void BeatTrackerWorker::feedFile() {
    if (!m_file)
        return;

    // Pace by the analysis clock, not by the timer: a 10 ms tick against an
    // 11.61 ms hop would otherwise run the tracker 14% fast and report the
    // interval wrong.
    const qint64 elapsedMs = m_fileClock.elapsed();
    const qint64 due = elapsedMs * kSampleRate / (1000LL * kHopSize);

    while (m_fileHops < due) {
        float hop[kHopSize];
        const size_t got = std::fread(hop, sizeof(float), kHopSize, m_file);
        if (got != static_cast<size_t>(kHopSize)) {
            std::fclose(m_file);
            m_file = nullptr;
            qCInfo(lcBeat) << "capture: beat file ended after" << m_fileHops << "hops";
            reportActive(false);
            // Nothing left to drive: end the loop instead of leaving the timer
            // ticking over an exhausted file.
            pw_main_loop_quit(m_loop);
            return;
        }
        m_fileHops += 1;
        m_ring.write(hop, kHopSize);
    }
}

bool BeatTrackerWorker::createTempo() {
    destroyTempo();
    m_tempo = new_aubio_tempo(kTempoMethod, kBufSize, kHopSize, kSampleRate);
    m_in = new_fvec(kHopSize);
    m_out = new_fvec(2);
    if (!m_tempo || !m_in || !m_out) {
        qCWarning(lcBeat) << "capture: cannot create the aubio tempo tracker";
        destroyTempo();
        return false;
    }
    return true;
}

void BeatTrackerWorker::destroyTempo() {
    if (m_tempo)
        del_aubio_tempo(m_tempo);
    if (m_in)
        del_fvec(m_in);
    if (m_out)
        del_fvec(m_out);
    m_tempo = nullptr;
    m_in = nullptr;
    m_out = nullptr;
}

void BeatTrackerWorker::openStream() {
    if (!connectCore()) {
        qCWarning(lcBeat) << "capture: cannot connect to PipeWire, retrying";
        backOff(monotonicSeconds());
        return;
    }

    // A fresh tracker per capture session: after a long gap the old one would
    // keep reporting its stale tempo into the new audio.
    if (!createTempo()) {
        backOff(monotonicSeconds());
        return;
    }

    pw_properties* props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio",
                                             PW_KEY_MEDIA_CATEGORY, "Capture",
                                             PW_KEY_MEDIA_ROLE, "Music", nullptr);
    pw_properties_set(props, PW_KEY_STREAM_CAPTURE_SINK, "true");
    pw_properties_set(props, PW_KEY_NODE_PASSIVE, "true");
    pw_properties_set(props, PW_KEY_NODE_VIRTUAL, "true");
    // caelestia's formula (one 48 kHz hop, rounded up to a power of two)
    // resolves to exactly kHopSize at this rate.
    pw_properties_setf(props, PW_KEY_NODE_LATENCY, "%d/%d", kHopSize, kSampleRate);

    uint8_t podBuffer[1024];
    spa_pod_builder builder;
    spa_pod_builder_init(&builder, podBuffer, sizeof(podBuffer));

    spa_audio_info_raw info{};
    info.format = SPA_AUDIO_FORMAT_F32;
    info.rate = kSampleRate;
    info.channels = 1;

    const spa_pod* params[1];
    params[0] = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info);

    m_streamEvents = {};
    m_streamEvents.version = PW_VERSION_STREAM_EVENTS;
    m_streamEvents.state_changed = &BeatTrackerWorker::onStreamStateChanged;
    m_streamEvents.process = &BeatTrackerWorker::onProcess;

    m_stream = pw_stream_new_simple(pw_main_loop_get_loop(m_loop), kStreamName, props, &m_streamEvents, this);
    if (!m_stream) {
        qCWarning(lcBeat) << "capture: cannot create the stream, retrying";
        backOff(monotonicSeconds());
        return;
    }

    const auto flags = static_cast<pw_stream_flags>(static_cast<unsigned>(PW_STREAM_FLAG_AUTOCONNECT)
                                                    | static_cast<unsigned>(PW_STREAM_FLAG_MAP_BUFFERS)
                                                    | static_cast<unsigned>(PW_STREAM_FLAG_RT_PROCESS));
    if (pw_stream_connect(m_stream, PW_DIRECTION_INPUT, PW_ID_ANY, flags, params, 1) < 0) {
        qCWarning(lcBeat) << "capture: cannot connect the stream, retrying";
        closeStream();
        backOff(monotonicSeconds());
        return;
    }

    m_ring.reset();
    m_streamStartedAt = 0.0;
}

void BeatTrackerWorker::closeStream() {
    if (m_stream) {
        pw_stream* stream = m_stream;
        m_stream = nullptr;
        m_closing = true;
        pw_stream_disconnect(stream);
        pw_stream_destroy(stream);
        m_closing = false;
    }

    destroyTempo();
    m_ring.reset();
    m_streamStartedAt = 0.0;
    reportActive(false);
}

void BeatTrackerWorker::sessionEnded() {
    const double now = monotonicSeconds();
    const bool healthy = m_streamStartedAt > 0.0 && now - m_streamStartedAt > kHealthySessionS;

    closeStream();

    if (m_sinkChanged) {
        // The default sink moved: the old monitor no longer carries the music.
        m_sinkChanged = false;
        m_delay = kReconnectMinS;
        m_nextConnectAt = now;
        return;
    }

    qCInfo(lcBeat) << "capture: monitor stream ended, reopening";
    if (healthy)
        m_delay = kReconnectMinS;
    backOff(now);
}

void BeatTrackerWorker::backOff(double now) {
    m_nextConnectAt = now + m_delay;
    m_delay = std::min(m_delay * 2.0, kReconnectMaxS);
}

bool BeatTrackerWorker::connectCore() {
    if (m_core)
        return true;

    if (!m_context) {
        m_context = pw_context_new(pw_main_loop_get_loop(m_loop), nullptr, 0);
        if (!m_context)
            return false;
    }

    m_core = pw_context_connect(m_context, nullptr, 0);
    if (!m_core) {
        pw_context_destroy(m_context);
        m_context = nullptr;
        return false;
    }

    m_coreEvents = {};
    m_coreEvents.version = PW_VERSION_CORE_EVENTS;
    m_coreEvents.error = &BeatTrackerWorker::onCoreError;
    pw_core_add_listener(m_core, &m_coreHook, &m_coreEvents, this);

    // Watching "default" metadata is what catches a move to another device
    // (Bluetooth, HDMI): the capture has to follow the default sink or it keeps
    // recording one that no longer plays.
    m_registry = pw_core_get_registry(m_core, PW_VERSION_REGISTRY, 0);
    if (!m_registry)
        return true;

    m_registryEvents = {};
    m_registryEvents.version = PW_VERSION_REGISTRY_EVENTS;
    m_registryEvents.global = &BeatTrackerWorker::onRegistryGlobal;
    m_registryEvents.global_remove = &BeatTrackerWorker::onRegistryGlobalRemoved;
    pw_registry_add_listener(m_registry, &m_registryHook, &m_registryEvents, this);

    return true;
}

void BeatTrackerWorker::closeCore() {
    if (m_metadata) {
        spa_hook_remove(&m_metadataHook);
        m_metadata = nullptr;
    }
    m_metadataId = SPA_ID_INVALID;
    if (m_registry) {
        spa_hook_remove(&m_registryHook);
        m_registry = nullptr;
    }
    if (m_core) {
        spa_hook_remove(&m_coreHook);
        pw_core_disconnect(m_core);
        m_core = nullptr;
    }
    if (m_context) {
        pw_context_destroy(m_context);
        m_context = nullptr;
    }
}

void BeatTrackerWorker::processStream() {
    pw_buffer* buffer = pw_stream_dequeue_buffer(m_stream);
    if (!buffer)
        return;

    const spa_buffer* spaBuffer = buffer->buffer;
    if (spaBuffer && spaBuffer->n_datas > 0 && spaBuffer->datas[0].data && spaBuffer->datas[0].chunk) {
        const spa_data& data = spaBuffer->datas[0];
        const uint32_t offset = std::min(data.chunk->offset, data.maxsize);
        const uint32_t size = std::min(data.chunk->size, data.maxsize - offset);
        const auto* samples = reinterpret_cast<const float*>(static_cast<const uint8_t*>(data.data) + offset);
        m_ring.write(samples, size / sizeof(float));
    }

    pw_stream_queue_buffer(m_stream, buffer);
}

void BeatTrackerWorker::streamStateChanged(pw_stream_state state) {
    if (m_closing)
        return;

    switch (state) {
    case PW_STREAM_STATE_PAUSED:
    case PW_STREAM_STATE_STREAMING:
        if (state == PW_STREAM_STATE_STREAMING && m_streamStartedAt <= 0.0)
            m_streamStartedAt = monotonicSeconds();
        reportActive(true);
        break;
    case PW_STREAM_STATE_ERROR:
    case PW_STREAM_STATE_UNCONNECTED:
        m_streamEnded = true;
        break;
    default:
        break;
    }
}

void BeatTrackerWorker::coreError(uint32_t id, int seq, int result, const char* message) {
    qCWarning(lcBeat) << "capture: PipeWire reported" << message << "(" << id << seq << result << ")";
    m_coreBroken = true;
}

void BeatTrackerWorker::registryGlobal(uint32_t id, const char* type, uint32_t version, const spa_dict* props) {
    if (m_metadata || !type || std::strcmp(type, PW_TYPE_INTERFACE_Metadata) != 0)
        return;

    const char* name = props ? spa_dict_lookup(props, PW_KEY_METADATA_NAME) : nullptr;
    if (!name || std::strcmp(name, "default") != 0)
        return;

    const uint32_t bindVersion = std::min(version, static_cast<uint32_t>(PW_VERSION_METADATA));
    m_metadata = static_cast<pw_metadata*>(
        pw_registry_bind(m_registry, id, PW_TYPE_INTERFACE_Metadata, bindVersion, 0));
    if (!m_metadata)
        return;

    m_metadataId = id;
    m_metadataEvents = {};
    m_metadataEvents.version = PW_VERSION_METADATA_EVENTS;
    m_metadataEvents.property = &BeatTrackerWorker::onMetadataProperty;
    spa_zero(m_metadataHook);
    pw_metadata_add_listener(m_metadata, &m_metadataHook, &m_metadataEvents, this);
}

void BeatTrackerWorker::registryGlobalRemoved(uint32_t id) {
    // WirePlumber restarting takes the metadata object with it; without dropping
    // the dead proxy the default sink would never be watched again.
    if (id != m_metadataId)
        return;
    m_metadataId = SPA_ID_INVALID;
    m_metadata = nullptr;
    qCInfo(lcBeat) << "capture: default sink metadata disappeared, waiting for its return";
}

void BeatTrackerWorker::metadataProperty(uint32_t subject, const char* key, const char* value) {
    if (subject != PW_ID_CORE || !key || std::strcmp(key, kSinkKey) != 0)
        return;

    const std::string name = sinkNameFromValue(value);
    if (name.empty())
        return;

    if (m_defaultSink.empty()) {
        m_defaultSink = name;
        return;
    }
    if (name == m_defaultSink)
        return;

    qCInfo(lcBeat) << "capture: default sink moved to" << name.c_str() << "- reopening";
    m_defaultSink = name;
    m_sinkChanged = true;
    m_streamEnded = true;
}

void BeatTrackerWorker::reportBeat(double bpm) {
    QMetaObject::invokeMethod(
        m_owner, [owner = m_owner, bpm] { owner->handleBeat(bpm); }, Qt::QueuedConnection);
}

void BeatTrackerWorker::reportActive(bool active) {
    QMetaObject::invokeMethod(
        m_owner, [owner = m_owner, active] { owner->handleActive(active); }, Qt::QueuedConnection);
}

void BeatTrackerWorker::onTimer(void* data, uint64_t) {
    static_cast<BeatTrackerWorker*>(data)->handleTimer();
}

void BeatTrackerWorker::onProcess(void* data) {
    static_cast<BeatTrackerWorker*>(data)->processStream();
}

void BeatTrackerWorker::onStreamStateChanged(void* data, pw_stream_state, pw_stream_state state, const char*) {
    static_cast<BeatTrackerWorker*>(data)->streamStateChanged(state);
}

void BeatTrackerWorker::onCoreError(void* data, uint32_t id, int seq, int result, const char* message) {
    static_cast<BeatTrackerWorker*>(data)->coreError(id, seq, result, message);
}

void BeatTrackerWorker::onRegistryGlobal(void* data, uint32_t id, uint32_t, const char* type, uint32_t version,
                                         const spa_dict* props) {
    static_cast<BeatTrackerWorker*>(data)->registryGlobal(id, type, version, props);
}

void BeatTrackerWorker::onRegistryGlobalRemoved(void* data, uint32_t id) {
    static_cast<BeatTrackerWorker*>(data)->registryGlobalRemoved(id);
}

int BeatTrackerWorker::onMetadataProperty(void* data, uint32_t subject, const char* key, const char*, const char* value) {
    static_cast<BeatTrackerWorker*>(data)->metadataProperty(subject, key, value);
    return 0;
}

BeatTracker::BeatTracker(QObject* parent)
    : QObject(parent) {
    // QML instantiates this by type; there is no Component.onCompleted for a C++
    // element, so the capture starts here.
    start();
}

BeatTracker::~BeatTracker() {
    // The queued bpm/active reports die with the object, so nothing is emitted.
    if (m_worker) {
        m_worker->stop();
        m_worker.reset();
    }
}

double BeatTracker::bpm() const {
    return m_bpm;
}

bool BeatTracker::active() const {
    return m_active;
}

void BeatTracker::start() {
    if (m_worker)
        return;

    m_worker = std::make_unique<BeatTrackerWorker>(this, qEnvironmentVariable("AFLOAT_BEAT_FILE").trimmed());
    m_worker->start();
}

void BeatTracker::stop() {
    if (m_worker) {
        m_worker->stop();
        m_worker.reset();
    }
    handleActive(false);
}

void BeatTracker::handleBeat(double bpm) {
    // A beat queued before stop() must not resurrect the readout.
    if (!m_worker || !std::isfinite(bpm))
        return;

    if (!qFuzzyCompare(m_bpm, bpm)) {
        m_bpm = bpm;
        emit bpmChanged();
    }
    emit beat(bpm);
}

void BeatTracker::handleActive(bool active) {
    if (m_active == active)
        return;
    m_active = active;
    emit activeChanged();
}
