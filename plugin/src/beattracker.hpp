#pragma once

#include <QObject>

#include <memory>

#include <qqmlintegration.h>

class BeatTrackerWorker;

// Aubio tempo tracker over the default sink's monitor, in-process.
//
// Behaviourally the same as scripts/beat_tracker_bridge.py, minus the
// subprocess: capture runs on its own PipeWire main loop, aubio runs on that
// loop's 10 ms timer, and only the finished bpm crosses back to the QML thread.
// Setting AFLOAT_BEAT_FILE replaces the capture with a raw f32 mono 44100 file
// fed at the hop rate, which is how the tracker is verified without a session.
class BeatTracker : public QObject {
    Q_OBJECT
    QML_ELEMENT

    // aubio's own estimate, straight through; 0 until the first beat.
    Q_PROPERTY(double bpm READ bpm NOTIFY bpmChanged)
    // Whether the capture stream is connected, for diagnosing a dead capture.
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)

public:
    explicit BeatTracker(QObject* parent = nullptr);
    ~BeatTracker() override;

    [[nodiscard]] double bpm() const;
    [[nodiscard]] bool active() const;

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();

signals:
    void bpmChanged();
    void activeChanged();
    void beat(double bpm);

private:
    friend class BeatTrackerWorker;

    // Both are queued from the worker thread and therefore run here, on the
    // thread that owns the QML engine.
    void handleBeat(double bpm);
    void handleActive(bool active);

    std::unique_ptr<BeatTrackerWorker> m_worker;
    double m_bpm = 0.0;
    bool m_active = false;
};
