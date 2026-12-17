#pragma once

#include <array>
#include <cstdint>
#include <memory>

// In-process audio spectrum and beat tracker. A background worker captures the
// default PipeWire sink monitor (or replays a raw f32 mono 44100 file for
// offline/isolated runs), publishes 24-band visual values at 30 fps and aubio
// tempo events through an eventfd + snapshot mailbox. The Wayland thread only
// calls drain()/tick() and reads the plain fields below.
class Spectrum {
  public:
    static constexpr int kBars = 24;
    using Values = std::array<float, kBars>;

    Spectrum();
    ~Spectrum();
    Spectrum(const Spectrum &) = delete;
    Spectrum &operator=(const Spectrum &) = delete;

    // Starts or stops the capture thread. Main thread only.
    void setEnabled(bool enabled);
    bool enabled() const;

    // Poll fd (POLLIN) for new snapshots/beat events.
    int fd = -1;
    // Main thread: consume wakeups and apply the latest worker snapshot.
    // Returns true when visible state (values, idle, pulse or beat serial)
    // changed and callers should schedule a visual update.
    bool drain();

    const Values &values() const { return m_values; }
    bool idle() const { return m_idle; }
    bool active() const { return m_active; }
    float pulse() const { return m_pulse; }
    double bpm() const { return m_bpm; }
    // Stabilised sweep duration derived from recent beat intervals.
    double waveDurationMs() const { return m_waveMs; }
    // Monotonic counter incremented on every accepted beat (not while idle).
    uint32_t beatSerial() const { return m_beatSerial; }

    // Whether the visuals need a continuous frame loop (audio is active, the
    // beat pulse is still decaying, or a sweep is still in progress).
    bool animating() const { return m_active || !m_idle || m_pulse > 0.001f; }

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    Values m_values{};
    bool m_idle = true, m_active = false;
    float m_pulse = 0.f;
    double m_bpm = 0.0, m_waveMs = 400.0;
    uint32_t m_beatSerial = 0;
};
