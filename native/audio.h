#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class Audio {
  public:
    enum Kind { Output, Input, Stream };
    struct Device {
        Kind kind;
        uint32_t id;
        std::string name, title, icon;
        int volume; // Peak channel, 100 == PA_VOLUME_NORM.
        bool muted, active; // Default device, or uncorked playback stream.
        bool volumeWritable = true;
        uint32_t sinkId = 0; // For Stream: current sink index.
        bool operator==(const Device &) const = default;
    };

    Audio();
    ~Audio();
    Audio(const Audio &) = delete;
    Audio &operator=(const Audio &) = delete;

    // Only the Wayland thread reads or writes this snapshot. Poll fd for
    // POLLIN; drain() consumes the notification, not the other way around.
    int fd = -1;
    void drain();
    uint64_t revision = 0;
    bool connected = false;
    std::vector<Device> devices;

    void setVolume(Kind kind, uint32_t id, int percent);
    void setMuted(Kind kind, uint32_t id, bool mute);
    void setDefault(Kind kind, uint32_t id);
    void moveStream(uint32_t streamId, uint32_t sinkId);

  private:
    struct Backend;
    std::unique_ptr<Backend> backend;
};
