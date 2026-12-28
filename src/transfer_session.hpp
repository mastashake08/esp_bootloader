#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

/**
 * The app transfer protocol, independent of BLE and of ESP-IDF so that it can be tested on a computer.
 * docs/ble-protocol.md describes the messages.
 */
namespace esp_bootloader {

/// What the protocol needs from the device. Every int is an esp_err_t, 0 for success.
class AppStore {
public:
    struct Slot {
        bool installed;
        bool running;
        uint32_t capacity;
        std::string name;
        std::string version;
    };

    virtual ~AppStore() = default;
    virtual int slotCount() = 0;
    virtual Slot slot(int index) = 0;
    virtual int begin(int slot, uint32_t size) = 0;
    virtual int write(const uint8_t *data, size_t length) = 0;
    virtual int finish() = 0;
    virtual void abort() = 0;
    virtual int remove(int slot) = 0;
    virtual int select(int slot) = 0;
};

class TransferSession {
public:
    enum Command : uint8_t {
        kBegin = 0x01,
        kFinish = 0x02,
        kAbort = 0x03,
        kLaunch = 0x04,
        kRemove = 0x05,
        kList = 0x06,
    };
    enum Event : uint8_t {
        kDone = 0x80,
        kError = 0x81,
        kReady = 0x82,
        kAck = 0x83,
        kGap = 0x84,
        kApp = 0x85,
    };
    /// Error codes sent to the client, with the values ESP-IDF gives them.
    enum : int {
        kInvalidArg = 0x102,
        kInvalidState = 0x103,
        kInvalidSize = 0x104,
    };

    using Send = std::function<void(const uint8_t *data, size_t length)>;

    /// `window` is how many bytes a client may send ahead of the last acknowledgement.
    TransferSession(AppStore &store, uint32_t window, Send send)
        : store_(store), window_(window), send_(std::move(send)) {}

    void onControl(const uint8_t *data, size_t length);
    void onData(const uint8_t *data, size_t length);
    /// Drops an install in progress. Called when the client goes away.
    void reset();

    /// True once a client has asked to launch an app. The caller restarts the device.
    bool launchRequested() const { return launchRequested_; }

private:
    void reply(uint8_t command, int error);
    void sendOffset(Event event);
    void listApps();

    AppStore &store_;
    const uint32_t window_;
    const Send send_;
    bool receiving_ = false;
    bool gapReported_ = false;
    bool launchRequested_ = false;
    uint32_t size_ = 0;
    uint32_t received_ = 0;
    uint32_t acknowledged_ = 0;
};

}  // namespace esp_bootloader
