#include "spectrum.h"
#include "panel.h"

#include <aubio/aubio.h>
#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/utils/defs.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <numbers>
#include <string>
#include <string_view>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>

using namespace std;

namespace {

constexpr int kSampleRate = 44100;
constexpr int kHopSize = 512;
constexpr int kFftSize = 2048;
constexpr int kBars = Spectrum::kBars;
constexpr uint_t kTempoBufSize = 2048;
constexpr char kTempoMethod[] = "complex";
constexpr int kAnalysisIntervalMs = 10;
constexpr double kFrameInterval = 1.0 / 30.0;
constexpr size_t kRingCapacity = 1u << 16;
constexpr double kReconnectMinS = 1.0;
constexpr double kReconnectMaxS = 5.0;
constexpr double kHealthySessionS = 5.0;
constexpr char kSinkKey[] = "default.audio.sink";
constexpr char kStreamName[] = "afloat-spectrum";
constexpr float kIdleThreshold = 0.01f;
constexpr int kIdleFramesLimit = 18;

double monotonicSeconds() {
    using Clock = chrono::steady_clock;
    return chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

// Single producer (PipeWire/readback thread) / single consumer (analysis
// timer) ring, copied from the plugin's lock-free sample ring.
class SampleRing {
  public:
    void write(const float *samples, size_t count) {
        const size_t write = m_write.load(memory_order_relaxed);
        const size_t read = m_read.load(memory_order_acquire);
        const size_t free = kRingCapacity - (write - read);
        if (count > free)
            count = free;
        const size_t index = write & (kRingCapacity - 1);
        const size_t first = min(count, kRingCapacity - index);
        memcpy(&m_data[index], samples, first * sizeof(float));
        if (count > first)
            memcpy(m_data.data(), samples + first, (count - first) * sizeof(float));
        m_write.store(write + count, memory_order_release);
    }

    void read(float *out, size_t count) {
        const size_t read = m_read.load(memory_order_relaxed);
        const size_t write = m_write.load(memory_order_acquire);
        if (count > write - read)
            count = write - read;
        const size_t index = read & (kRingCapacity - 1);
        const size_t first = min(count, kRingCapacity - index);
        memcpy(out, &m_data[index], first * sizeof(float));
        if (count > first)
            memcpy(out + first, m_data.data(), (count - first) * sizeof(float));
        m_read.store(read + count, memory_order_release);
    }

    size_t available() const {
        return m_write.load(memory_order_acquire) - m_read.load(memory_order_acquire);
    }

    void reset() {
        m_read.store(0, memory_order_relaxed);
        m_write.store(0, memory_order_release);
    }

  private:
    array<float, kRingCapacity> m_data{};
    atomic<size_t> m_read{0};
    atomic<size_t> m_write{0};
};

string sinkNameFromValue(const char *value) {
    if (!value)
        return {};
    const string text(value);
    const size_t key = text.find("\"name\"");
    if (key == string::npos)
        return {};
    const size_t colon = text.find(':', key);
    if (colon == string::npos)
        return {};
    const size_t open = text.find('"', colon);
    if (open == string::npos)
        return {};
    const size_t close = text.find('"', open + 1);
    if (close == string::npos)
        return {};
    return text.substr(open + 1, close - open - 1);
}

void notify(int fd, uint64_t value = 1) {
    if (fd < 0)
        return;
    while (eventfd_write(fd, value) < 0 && errno == EINTR) {}
}

void consume(int fd) {
    eventfd_t value;
    while (eventfd_read(fd, &value) == 0) {}
}

void radixFft(array<float, kFftSize> &re, array<float, kFftSize> &im) {
    constexpr int n = kFftSize;
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            swap(re[i], re[j]);
            swap(im[i], im[j]);
        }
    }
    constexpr float kPi = numbers::pi_v<float>;
    for (int len = 2; len <= n; len <<= 1) {
        const float angle = -2.f * kPi / float(len);
        const float wLenR = cosf(angle), wLenI = sinf(angle);
        for (int i = 0; i < n; i += len) {
            float wr = 1.f, wi = 0.f;
            for (int j = 0; j < len / 2; ++j) {
                const float ur = re[i + j], ui = im[i + j];
                const float xr = re[i + j + len / 2], xi = im[i + j + len / 2];
                const float vr = xr * wr - xi * wi;
                const float vi = xr * wi + xi * wr;
                re[i + j] = ur + vr;
                im[i + j] = ui + vi;
                re[i + j + len / 2] = ur - vr;
                im[i + j + len / 2] = ui - vi;
                const float nextR = wr * wLenR - wi * wLenI;
                wi = wr * wLenI + wi * wLenR;
                wr = nextR;
            }
        }
    }
}

struct Snapshot {
    uint64_t seq = 0, frameIndex = 0;
    array<float, kBars> values{};
    bool idle = true, active = false, ended = false;
    double bpm = 0.0, beatAt = 0.0;
    uint32_t beats = 0;
};

struct SharedState {
    mutex mutexLock;
    Snapshot snapshot;
    int wakeFd = -1;

    void publish(const Snapshot &next) {
        {
            lock_guard lock(mutexLock);
            const uint64_t seq = snapshot.seq;
            snapshot = next;
            snapshot.seq = seq + 1;
        }
        notify(wakeFd);
    }
};

// Spectrum/beat analyser. One instance per capture worker; only the worker
// thread touches it.
class Analyzer {
  public:
    SampleRing ring;
    aubio_tempo_t *tempo = nullptr;
    fvec_t *in = nullptr, *out = nullptr;
    array<float, kFftSize> window{}, fftRe{}, fftIm{};
    array<float, kBars> smooth{}, values{};
    int idleFrames = 0;
    bool idle = true, active = false;
    uint32_t beats = 0;
    double bpm = 0.0, beatAt = 0.0;
    uint64_t frameIndex = 0;
    double lastFrameAt = 0.0;

    bool createTempo() {
        destroyTempo();
        tempo = new_aubio_tempo(kTempoMethod, kTempoBufSize, kHopSize, kSampleRate);
        in = new_fvec(kHopSize);
        out = new_fvec(2);
        if (!tempo || !in || !out) {
            destroyTempo();
            return false;
        }
        return true;
    }

    void destroyTempo() {
        if (tempo)
            del_aubio_tempo(tempo);
        if (in)
            del_fvec(in);
        if (out)
            del_fvec(out);
        tempo = nullptr;
        in = nullptr;
        out = nullptr;
    }

    void resetSpectrum() {
        ring.reset();
        window.fill(0.f);
        smooth.fill(0.f);
        values.fill(0.f);
        idleFrames = 0;
        idle = true;
        lastFrameAt = 0.0;
        beats = 0;
        bpm = 0.0;
        beatAt = 0.0;
    }

    void feed(const float *samples, size_t count) { ring.write(samples, count); }

    // Consumes complete hops, feeds aubio and publishes no frames itself.
    // Returns true when a spectrum frame was computed.
    bool tick(double now) {
        float hop[kHopSize];
        while (ring.available() >= kHopSize) {
            ring.read(hop, kHopSize);
            memmove(window.data(), window.data() + kHopSize, (kFftSize - kHopSize) * sizeof(float));
            memcpy(window.data() + (kFftSize - kHopSize), hop, sizeof(hop));
            if (tempo && in && out) {
                memcpy(in->data, hop, sizeof(hop));
                aubio_tempo_do(tempo, in, out);
                // aubio keeps reporting a tempo in silence; ignore those beats
                // while the spectrum is idle so they cannot wake an idle shell.
                if (out->data[0] > 0.f && !idle) {
                    beats += 1;
                    bpm = aubio_tempo_get_bpm(tempo);
                    beatAt = now;
                }
            }
        }
        if (lastFrameAt <= 0.0)
            lastFrameAt = now;
        if (now - lastFrameAt < kFrameInterval)
            return false;
        while (lastFrameAt + kFrameInterval <= now)
            lastFrameAt += kFrameInterval;
        computeFrame();
        return true;
    }

  private:
    void computeFrame() {
        constexpr float kPi = numbers::pi_v<float>;
        const float hannDenom = float(kFftSize - 1);
        for (int i = 0; i < kFftSize; ++i) {
            const float w = 0.5f - 0.5f * cosf(2.f * kPi * float(i) / hannDenom);
            fftRe[i] = window[i] * w;
            fftIm[i] = 0.f;
        }
        radixFft(fftRe, fftIm);
        constexpr float lowHz = 50.f, highHz = 12000.f;
        const float ratio = highHz / lowHz;
        const float binHz = float(kSampleRate) / float(kFftSize);
        bool allZero = true;
        for (int band = 0; band < kBars; ++band) {
            const float fLo = lowHz * powf(ratio, float(band) / float(kBars));
            const float fHi = lowHz * powf(ratio, float(band + 1) / float(kBars));
            int lo = max(1, int(floorf(fLo / binHz)));
            int hi = min(kFftSize / 2 - 1, max(lo, int(ceilf(fHi / binHz))));
            float magnitude = 0.f;
            for (int k = lo; k <= hi; ++k)
                magnitude = max(magnitude, hypotf(fftRe[k], fftIm[k]));
            const float amplitude = 4.f * magnitude / float(kFftSize);
            const float db = 20.f * log10f(max(amplitude, 1e-7f));
            float target = clamp((db + 45.f) / 45.f, 0.f, 1.f);
            // Noise gate roughly matching cava's noise_reduction=77: values
            // below the floor collapse to zero instead of twinkling.
            if (amplitude < 0.0008f)
                target = 0.f;
            if (target > smooth[band])
                smooth[band] += (target - smooth[band]) * 0.55f;
            else
                smooth[band] += (target - smooth[band]) * 0.16f;
            if (smooth[band] < 0.012f)
                smooth[band] = 0.f;
            values[band] = smooth[band];
            if (values[band] >= kIdleThreshold)
                allZero = false;
        }
        if (allZero) {
            idleFrames += 1;
            if (idleFrames >= kIdleFramesLimit) {
                values.fill(0.f);
                smooth.fill(0.f);
                idle = true;
                idleFrames = 0;
            }
        } else {
            idleFrames = 0;
            idle = false;
        }
        frameIndex += 1;
    }
};

class Worker {
  public:
    Worker(SharedState &shared, string filePath)
        : m_shared(shared), m_filePath(std::move(filePath)), m_fileMode(!m_filePath.empty()) {}

    ~Worker() { stop(); }

    void start() {
        if (m_thread.joinable())
            return;
        m_stopping.store(false, memory_order_release);
        // A re-enabled Spectrum reuses this Worker; clear every session flag
        // so an old file EOF/ended snapshot cannot poison the new run.
        m_lastIdle = true;
        m_lastActive = false;
        m_ended = false;
        m_lastBeats = 0;
        m_tailUntil = 0.0;
        m_pipe = PipeState{};
        m_thread = jthread([this] { run(); });
    }

    void stop() {
        m_stopping.store(true, memory_order_release);
        if (m_thread.joinable())
            m_thread.join();
    }

  private:
    struct PipeState {
        pw_main_loop *loop = nullptr;
        spa_source *timer = nullptr;
        pw_context *context = nullptr;
        pw_core *core = nullptr;
        spa_hook coreHook{};
        pw_registry *registry = nullptr;
        spa_hook registryHook{};
        pw_metadata *metadata = nullptr;
        uint32_t metadataId = SPA_ID_INVALID;
        spa_hook metadataHook{};
        pw_core_events coreEvents{};
        pw_registry_events registryEvents{};
        pw_metadata_events metadataEvents{};
        pw_stream_events streamEvents{};
        pw_stream *stream = nullptr;
        bool closing = false, streamEnded = false, coreBroken = false, sinkChanged = false;
        double streamStartedAt = 0.0, nextConnectAt = 0.0, delay = kReconnectMinS;
        string defaultSink;
    };

    SharedState &m_shared;
    string m_filePath;
    bool m_fileMode = false;
    atomic<bool> m_stopping{false};
    jthread m_thread;
    Analyzer m_analyzer;
    PipeState m_pipe;
    bool m_lastIdle = true, m_lastActive = false, m_ended = false;
    uint32_t m_lastBeats = 0;
    // Keep publishing idle frames briefly after the last audible beat so the
    // main thread can decay its beat pulse at 30 fps, then stop waking.
    double m_tailUntil = 0.0;

    void publishSnapshot(bool force = false) {
        const double now = monotonicSeconds();
        // Keep publishing at 30 Hz for 1.5 s after the last beat AND after the
        // idle transition, so the main thread can finish decaying its beat
        // pulse and fade the view before the worker goes quiet.
        if ((m_analyzer.beats > m_lastBeats && !m_analyzer.idle) ||
            (m_analyzer.idle && !m_lastIdle))
            m_tailUntil = now + 1.5;
        const bool tail = now < m_tailUntil;
        const bool changed = force || !m_analyzer.idle || m_analyzer.idle != m_lastIdle ||
                             m_analyzer.active != m_lastActive || m_analyzer.beats != m_lastBeats || m_ended || tail;
        if (!changed)
            return;
        Snapshot next;
        next.frameIndex = m_analyzer.frameIndex;
        next.values = m_analyzer.values;
        next.idle = m_analyzer.idle;
        next.active = m_analyzer.active;
        next.bpm = m_analyzer.bpm;
        next.beats = m_analyzer.beats;
        next.beatAt = m_analyzer.beatAt;
        next.ended = m_ended;
        m_lastIdle = next.idle;
        m_lastActive = next.active;
        m_lastBeats = next.beats;
        m_shared.publish(next);
    }

    void run() {
        if (m_fileMode)
            runFile();
        else
            runPipe();
    }

    void runFile() {
        trace("spectrum_source", "mode=file");
        FILE *file = fopen(m_filePath.c_str(), "rb");
        if (!file) {
            trace("spectrum_file_failed");
            m_ended = true;
            m_analyzer.active = false;
            publishSnapshot(true);
            return;
        }
        m_analyzer.resetSpectrum();
        if (!m_analyzer.createTempo()) {
            trace("spectrum_tempo_failed");
            fclose(file);
            m_ended = true;
            publishSnapshot(true);
            return;
        }
        m_analyzer.active = true;
        publishSnapshot(true);
        const auto clockStart = chrono::steady_clock::now();
        uint64_t fedHops = 0;
        while (!m_stopping.load(memory_order_acquire)) {
            const auto elapsedMs =
                chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - clockStart).count();
            const uint64_t due = uint64_t(elapsedMs) * kSampleRate / (1000ULL * kHopSize);
            bool ended = false;
            while (fedHops < due && !m_stopping.load(memory_order_acquire)) {
                float hop[kHopSize];
                if (fread(hop, sizeof(float), kHopSize, file) != size_t(kHopSize)) {
                    ended = true;
                    break;
                }
                fedHops += 1;
                m_analyzer.feed(hop, kHopSize);
            }
            if (ended) {
                trace("spectrum_file_end", "hops=%llu", (unsigned long long)fedHops);
                m_analyzer.destroyTempo();
                m_analyzer.active = false;
                m_analyzer.values.fill(0.f);
                m_analyzer.idle = true;
                m_ended = true;
                publishSnapshot(true);
                fclose(file);
                return;
            }
            const double now = monotonicSeconds();
            if (m_analyzer.tick(now))
                publishSnapshot();
            this_thread::sleep_for(chrono::milliseconds(kAnalysisIntervalMs));
        }
        m_analyzer.destroyTempo();
        fclose(file);
    }

    void runPipe() {
        pw_init(nullptr, nullptr);
        m_pipe.loop = pw_main_loop_new(nullptr);
        if (!m_pipe.loop) {
            trace("spectrum_start_failed", "mode=pipewire");
            pw_deinit();
            return;
        }
        m_pipe.timer = pw_loop_add_timer(pw_main_loop_get_loop(m_pipe.loop), &Worker::onTimer, this);
        if (!m_pipe.timer) {
            pw_main_loop_destroy(m_pipe.loop);
            m_pipe.loop = nullptr;
            pw_deinit();
            return;
        }
        timespec interval{.tv_sec = 0, .tv_nsec = long(kAnalysisIntervalMs) * SPA_NSEC_PER_MSEC};
        pw_loop_update_timer(pw_main_loop_get_loop(m_pipe.loop), m_pipe.timer, &interval, &interval, false);
        trace("spectrum_source", "mode=pipewire");
        pw_main_loop_run(m_pipe.loop);
        stopStream();
        closeCore();
        if (m_pipe.timer) {
            pw_loop_destroy_source(pw_main_loop_get_loop(m_pipe.loop), m_pipe.timer);
            m_pipe.timer = nullptr;
        }
        pw_main_loop_destroy(m_pipe.loop);
        m_pipe.loop = nullptr;
        pw_deinit();
        trace("spectrum_stop");
    }

    void handleTimer() {
        if (m_stopping.load(memory_order_acquire)) {
            pw_main_loop_quit(m_pipe.loop);
            return;
        }
        const double now = monotonicSeconds();
        if (m_pipe.coreBroken) {
            trace("spectrum_reconnect", "reason=core");
            m_pipe.coreBroken = false;
            stopStream();
            closeCore();
            m_pipe.delay = kReconnectMinS;
            m_pipe.nextConnectAt = now;
        }
        if (m_pipe.streamEnded) {
            m_pipe.streamEnded = false;
            sessionEnded(now);
        }
        if (!m_pipe.stream && now >= m_pipe.nextConnectAt)
            openStream();
        if (m_analyzer.tick(now))
            publishSnapshot();
    }

    void backOff(double now) {
        m_pipe.nextConnectAt = now + m_pipe.delay;
        m_pipe.delay = min(m_pipe.delay * 2.0, kReconnectMaxS);
    }

    void sessionEnded(double now) {
        const bool healthy = m_pipe.streamStartedAt > 0.0 && now - m_pipe.streamStartedAt > kHealthySessionS;
        stopStream();
        if (m_pipe.sinkChanged) {
            m_pipe.sinkChanged = false;
            m_pipe.delay = kReconnectMinS;
            m_pipe.nextConnectAt = now;
            return;
        }
        trace("spectrum_reconnect", "reason=stream");
        if (healthy)
            m_pipe.delay = kReconnectMinS;
        backOff(now);
    }

    bool connectCore() {
        if (m_pipe.core)
            return true;
        if (!m_pipe.context) {
            m_pipe.context = pw_context_new(pw_main_loop_get_loop(m_pipe.loop), nullptr, 0);
            if (!m_pipe.context)
                return false;
        }
        m_pipe.core = pw_context_connect(m_pipe.context, nullptr, 0);
        if (!m_pipe.core) {
            pw_context_destroy(m_pipe.context);
            m_pipe.context = nullptr;
            return false;
        }
        m_pipe.coreEvents = {};
        m_pipe.coreEvents.version = PW_VERSION_CORE_EVENTS;
        m_pipe.coreEvents.error = &Worker::onCoreError;
        pw_core_add_listener(m_pipe.core, &m_pipe.coreHook, &m_pipe.coreEvents, this);
        m_pipe.registry = pw_core_get_registry(m_pipe.core, PW_VERSION_REGISTRY, 0);
        if (!m_pipe.registry)
            return true;
        m_pipe.registryEvents = {};
        m_pipe.registryEvents.version = PW_VERSION_REGISTRY_EVENTS;
        m_pipe.registryEvents.global = &Worker::onRegistryGlobal;
        m_pipe.registryEvents.global_remove = &Worker::onRegistryGlobalRemoved;
        pw_registry_add_listener(m_pipe.registry, &m_pipe.registryHook, &m_pipe.registryEvents, this);
        return true;
    }

    void closeCore() {
        if (m_pipe.metadata) {
            spa_hook_remove(&m_pipe.metadataHook);
            m_pipe.metadata = nullptr;
        }
        m_pipe.metadataId = SPA_ID_INVALID;
        if (m_pipe.registry) {
            spa_hook_remove(&m_pipe.registryHook);
            m_pipe.registry = nullptr;
        }
        if (m_pipe.core) {
            spa_hook_remove(&m_pipe.coreHook);
            pw_core_disconnect(m_pipe.core);
            m_pipe.core = nullptr;
        }
        if (m_pipe.context) {
            pw_context_destroy(m_pipe.context);
            m_pipe.context = nullptr;
        }
    }

    void openStream() {
        if (!connectCore()) {
            trace("spectrum_reconnect", "reason=connect");
            backOff(monotonicSeconds());
            return;
        }
        m_analyzer.resetSpectrum();
        if (!m_analyzer.createTempo()) {
            backOff(monotonicSeconds());
            return;
        }
        pw_properties *props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture",
                                                 PW_KEY_MEDIA_ROLE, "Music", nullptr);
        pw_properties_set(props, PW_KEY_STREAM_CAPTURE_SINK, "true");
        pw_properties_set(props, PW_KEY_NODE_PASSIVE, "true");
        pw_properties_set(props, PW_KEY_NODE_VIRTUAL, "true");
        pw_properties_setf(props, PW_KEY_NODE_LATENCY, "%d/%d", kHopSize, kSampleRate);
        uint8_t podBuffer[1024];
        spa_pod_builder builder;
        spa_pod_builder_init(&builder, podBuffer, sizeof(podBuffer));
        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.rate = kSampleRate;
        info.channels = 1;
        const spa_pod *params[1];
        params[0] = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info);
        m_pipe.streamEvents = {};
        m_pipe.streamEvents.version = PW_VERSION_STREAM_EVENTS;
        m_pipe.streamEvents.state_changed = &Worker::onStreamStateChanged;
        m_pipe.streamEvents.process = &Worker::onProcess;
        m_pipe.stream =
            pw_stream_new_simple(pw_main_loop_get_loop(m_pipe.loop), kStreamName, props, &m_pipe.streamEvents, this);
        if (!m_pipe.stream) {
            trace("spectrum_reconnect", "reason=stream_new");
            backOff(monotonicSeconds());
            return;
        }
        const auto flags = static_cast<pw_stream_flags>(static_cast<unsigned>(PW_STREAM_FLAG_AUTOCONNECT) |
                                                        static_cast<unsigned>(PW_STREAM_FLAG_MAP_BUFFERS) |
                                                        static_cast<unsigned>(PW_STREAM_FLAG_RT_PROCESS));
        if (pw_stream_connect(m_pipe.stream, PW_DIRECTION_INPUT, PW_ID_ANY, flags, params, 1) < 0) {
            trace("spectrum_reconnect", "reason=stream_connect");
            stopStream();
            backOff(monotonicSeconds());
            return;
        }
        m_analyzer.active = true;
        m_pipe.streamStartedAt = 0.0;
        publishSnapshot(true);
    }

    void stopStream() {
        if (m_pipe.stream) {
            pw_stream *stream = m_pipe.stream;
            m_pipe.stream = nullptr;
            m_pipe.closing = true;
            pw_stream_disconnect(stream);
            pw_stream_destroy(stream);
            m_pipe.closing = false;
        }
        m_analyzer.destroyTempo();
        m_analyzer.resetSpectrum();
        m_tailUntil = 0.0;
        m_pipe.streamStartedAt = 0.0;
        if (m_analyzer.active) {
            m_analyzer.active = false;
            publishSnapshot(true);
        }
    }

    void streamState(pw_stream_state state) {
        if (m_pipe.closing)
            return;
        switch (state) {
        case PW_STREAM_STATE_PAUSED:
        case PW_STREAM_STATE_STREAMING:
            if (state == PW_STREAM_STATE_STREAMING && m_pipe.streamStartedAt <= 0.0)
                m_pipe.streamStartedAt = monotonicSeconds();
            if (!m_analyzer.active) {
                m_analyzer.active = true;
                publishSnapshot(true);
            }
            break;
        case PW_STREAM_STATE_ERROR:
        case PW_STREAM_STATE_UNCONNECTED:
            m_pipe.streamEnded = true;
            break;
        default:
            break;
        }
    }

    void processStream() {
        pw_buffer *buffer = pw_stream_dequeue_buffer(m_pipe.stream);
        if (!buffer)
            return;
        const spa_buffer *spaBuffer = buffer->buffer;
        if (spaBuffer && spaBuffer->n_datas > 0 && spaBuffer->datas[0].data && spaBuffer->datas[0].chunk) {
            const spa_data &data = spaBuffer->datas[0];
            const uint32_t offset = min(data.chunk->offset, data.maxsize);
            const uint32_t size = min(data.chunk->size, data.maxsize - offset);
            const auto *samples =
                reinterpret_cast<const float *>(static_cast<const uint8_t *>(data.data) + offset);
            m_analyzer.feed(samples, size / sizeof(float));
        }
        pw_stream_queue_buffer(m_pipe.stream, buffer);
    }

    void metadataProperty(uint32_t subject, const char *key, const char *value) {
        if (subject != PW_ID_CORE || !key || strcmp(key, kSinkKey) != 0)
            return;
        const string name = sinkNameFromValue(value);
        if (name.empty())
            return;
        if (m_pipe.defaultSink.empty()) {
            m_pipe.defaultSink = name;
            return;
        }
        if (name == m_pipe.defaultSink)
            return;
        m_pipe.defaultSink = name;
        m_pipe.sinkChanged = true;
        m_pipe.streamEnded = true;
    }

    void registryGlobal(uint32_t id, const char *type, uint32_t version, const spa_dict *props) {
        if (m_pipe.metadata || !type || strcmp(type, PW_TYPE_INTERFACE_Metadata) != 0)
            return;
        const char *name = props ? spa_dict_lookup(props, PW_KEY_METADATA_NAME) : nullptr;
        if (!name || strcmp(name, "default") != 0)
            return;
        const uint32_t bindVersion = min(version, uint32_t(PW_VERSION_METADATA));
        m_pipe.metadata =
            static_cast<pw_metadata *>(pw_registry_bind(m_pipe.registry, id, PW_TYPE_INTERFACE_Metadata, bindVersion, 0));
        if (!m_pipe.metadata)
            return;
        m_pipe.metadataId = id;
        m_pipe.metadataEvents = {};
        m_pipe.metadataEvents.version = PW_VERSION_METADATA_EVENTS;
        m_pipe.metadataEvents.property = &Worker::onMetadataProperty;
        spa_zero(m_pipe.metadataHook);
        pw_metadata_add_listener(m_pipe.metadata, &m_pipe.metadataHook, &m_pipe.metadataEvents, this);
    }

    void registryGlobalRemoved(uint32_t id) {
        if (id != m_pipe.metadataId)
            return;
        if (m_pipe.metadata) {
            spa_hook_remove(&m_pipe.metadataHook);
            m_pipe.metadata = nullptr;
        }
        m_pipe.metadataId = SPA_ID_INVALID;
    }

    static void onTimer(void *data, uint64_t) { static_cast<Worker *>(data)->handleTimer(); }
    static void onProcess(void *data) { static_cast<Worker *>(data)->processStream(); }
    static void onStreamStateChanged(void *data, pw_stream_state, pw_stream_state state, const char *) {
        static_cast<Worker *>(data)->streamState(state);
    }
    static void onCoreError(void *data, uint32_t, int, int, const char *) {
        static_cast<Worker *>(data)->m_pipe.coreBroken = true;
    }
    static void onRegistryGlobal(void *data, uint32_t id, uint32_t, const char *type, uint32_t version,
                                 const spa_dict *props) {
        static_cast<Worker *>(data)->registryGlobal(id, type, version, props);
    }
    static void onRegistryGlobalRemoved(void *data, uint32_t id) {
        static_cast<Worker *>(data)->registryGlobalRemoved(id);
    }
    static int onMetadataProperty(void *data, uint32_t subject, const char *key, const char *, const char *value) {
        static_cast<Worker *>(data)->metadataProperty(subject, key, value);
        return 0;
    }
};

} // namespace

struct Spectrum::Impl {
    Spectrum &owner;
    SharedState shared;
    unique_ptr<Worker> worker;
    bool wantEnabled = false;
    uint64_t lastSeq = 0, lastFrameIndex = 0;
    uint32_t lastBeats = 0;
    array<double, 6> intervals{};
    int intervalCount = 0, intervalsSeen = 0;
    double lastBeatAt = 0.0;
    bool traceBeats = false;

    explicit Impl(Spectrum &target) : owner(target) {
        shared.wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        owner.fd = shared.wakeFd;
        traceBeats = getenv("AFLOAT_SPECTRUM_TRACE") != nullptr;
    }

    ~Impl() {
        stopWorker();
        if (shared.wakeFd >= 0)
            close(shared.wakeFd);
    }

    static double foldOctave(double ms, double low = 280.0, double high = 1000.0) {
        if (!(ms > 0.0) || !isfinite(ms))
            return 400.0;
        while (ms < low && ms * 2.0 <= high * 2.0)
            ms *= 2.0;
        while (ms > high)
            ms /= 2.0;
        return clamp(ms, low, high);
    }

    void resetMainState() {
        owner.m_values.fill(0.f);
        owner.m_idle = true;
        owner.m_active = false;
        owner.m_pulse = 0.f;
        owner.m_waveMs = 400.0;
        lastSeq = 0;
        lastFrameIndex = 0;
        lastBeats = 0;
        intervalCount = intervalsSeen = 0;
        lastBeatAt = 0.0;
    }

    void startWorker() {
        if (!worker) {
            const char *file = getenv("AFLOAT_SPECTRUM_FILE");
            if (!file || !*file)
                file = getenv("AFLOAT_BEAT_FILE");
            worker = make_unique<Worker>(shared, file ? file : "");
        }
        {
            lock_guard lock(shared.mutexLock);
            shared.snapshot = Snapshot{};
        }
        lastSeq = 0;
        lastFrameIndex = 0;
        lastBeats = 0;
        lastBeatAt = 0.0;
        intervalCount = intervalsSeen = 0;
        worker->start();
    }

    void stopWorker() {
        if (worker)
            worker->stop();
    }

    void recordBeat(double bpm, double beatAt) {
        if (lastBeatAt > 0.0) {
            const double gap = beatAt - lastBeatAt;
            if (gap > 3.0) {
                intervalCount = intervalsSeen = 0;
            } else if (gap > 0.08 && gap < 3.0) {
                const double ms = gap * 1000.0;
                if (intervalCount < int(intervals.size()))
                    intervals[intervalCount++] = ms;
                else {
                    for (int i = 1; i < int(intervals.size()); ++i)
                        intervals[i - 1] = intervals[i];
                    intervals.back() = ms;
                }
                intervalsSeen += 1;
            }
        }
        lastBeatAt = beatAt;
        if (intervalsSeen >= 16 && intervalCount >= 3) {
            auto sorted = intervals;
            const int count = intervalCount;
            for (int i = 1; i < count; ++i) {
                const double item = sorted[i];
                int j = i - 1;
                while (j >= 0 && sorted[j] > item) {
                    sorted[j + 1] = sorted[j];
                    --j;
                }
                sorted[j + 1] = item;
            }
            const double median = count % 2 ? sorted[count / 2] : 0.5 * (sorted[count / 2 - 1] + sorted[count / 2]);
            owner.m_waveMs = foldOctave(median);
        } else if (bpm > 0.0) {
            owner.m_waveMs = foldOctave(clamp(60000.0 / bpm, 240.0, 1200.0));
        } else if (intervalsSeen > 0 && intervalCount > 0) {
            owner.m_waveMs = foldOctave(intervals[intervalCount - 1]);
        }
        if (traceBeats)
            trace("spectrum_beat", "bpm=%.2f wave_ms=%.1f seen=%d", bpm, owner.m_waveMs, intervalsSeen);
    }

    bool apply() {
        Snapshot s;
        {
            lock_guard lock(shared.mutexLock);
            if (shared.snapshot.seq == lastSeq)
                return false;
            s = shared.snapshot;
            lastSeq = s.seq;
        }
        const uint64_t delta = s.frameIndex >= lastFrameIndex ? s.frameIndex - lastFrameIndex : 1;
        lastFrameIndex = s.frameIndex;
        if (owner.m_pulse > 0.f) {
            const float factor = powf(0.85f, float(min<uint64_t>(max<uint64_t>(delta, 1), 64)));
            owner.m_pulse *= factor;
            if (owner.m_pulse < 0.01f)
                owner.m_pulse = 0.f;
        }
        owner.m_values = s.values;
        const bool wasIdle = owner.m_idle;
        owner.m_idle = s.idle;
        if (wasIdle != owner.m_idle)
            trace("spectrum_idle", "idle=%d", owner.m_idle ? 1 : 0);
        owner.m_active = s.active;
        if (s.ended) {
            owner.m_pulse = 0.f;
            owner.m_idle = true;
            owner.m_active = false;
            owner.m_values.fill(0.f);
            return true;
        }
        if (s.beats > lastBeats) {
            lastBeats = s.beats;
            if (!owner.m_idle) {
                if (s.bpm > 0.0)
                    owner.m_bpm = s.bpm;
                owner.m_pulse = 1.f;
                owner.m_beatSerial += 1;
                const double at = s.beatAt > 0.0 ? s.beatAt : monotonicSeconds();
                recordBeat(owner.m_bpm, at);
            }
        }
        return true;
    }
};

Spectrum::Spectrum() : impl(make_unique<Impl>(*this)) {}
Spectrum::~Spectrum() = default;

bool Spectrum::enabled() const { return impl->wantEnabled; }

void Spectrum::setEnabled(bool enabled) {
    if (impl->wantEnabled == enabled)
        return;
    impl->wantEnabled = enabled;
    if (enabled)
        impl->startWorker();
    else {
        impl->stopWorker();
        impl->resetMainState();
        m_values.fill(0.f);
        m_idle = true;
        m_active = false;
        m_pulse = 0.f;
        m_bpm = 0.0;
        m_waveMs = 400.0;
    }
}

bool Spectrum::drain() {
    if (fd >= 0)
        consume(fd);
    return impl->apply();
}
