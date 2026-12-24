#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class Audio {
  public:
    enum Kind { Output, Input, Stream, CaptureStream };
    struct Port {
        std::string name, description;
        bool available = true;
        bool operator==(const Port &) const = default;
    };
    struct Device {
        Kind kind;
        uint32_t id;
        std::string name, title, icon;
        int volume; // Peak channel, 100 == PA_VOLUME_NORM.
        bool muted, active; // Default device, or uncorked stream.
        bool volumeWritable = true;
        uint32_t sinkId = 0; // For Stream: sink index; for CaptureStream: source index.
        std::string mediaName; // Optional stream media title (PA_PROP_MEDIA_NAME).
        std::string activePort;
        std::vector<Port> ports;
        bool operator==(const Device &) const = default;
    };
    struct CardProfile {
        std::string name, description;
        bool available = true;
        uint32_t priority = 0;
        bool operator==(const CardProfile &) const = default;
    };
    struct Card {
        uint32_t id = 0;
        std::string name, title, activeProfile, btAddress;
        bool isBluetooth = false;
        std::vector<CardProfile> profiles;
        bool operator==(const Card &) const = default;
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
    std::vector<Card> cards;

    void setVolume(Kind kind, uint32_t id, int percent);
    void setMuted(Kind kind, uint32_t id, bool mute);
    void setDefault(Kind kind, uint32_t id);
    void moveStream(uint32_t streamId, uint32_t sinkId);
    void moveCaptureStream(uint32_t streamId, uint32_t sourceId);
    void setPort(Kind kind, uint32_t id, std::string port);
    void setCardProfile(uint32_t cardId, std::string profile);

  private:
    struct Backend;
    std::unique_ptr<Backend> backend;
};
