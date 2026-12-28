#include "transfer_session.hpp"

#include <algorithm>

namespace esp_bootloader {
namespace {

uint32_t readU32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24;
}

void writeU32(uint8_t *p, uint32_t value)
{
    for (int i = 0; i < 4; i++) {
        p[i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

}  // namespace

void TransferSession::onControl(const uint8_t *data, size_t length)
{
    if (length == 0) {
        return;
    }
    const uint8_t command = data[0];
    const size_t expected = command == kBegin ? 6 : (command == kLaunch || command == kRemove) ? 2 : 1;
    if (length != expected) {
        reply(command, kInvalidArg);
        return;
    }

    switch (command) {
    case kBegin: {
        reset();
        const uint32_t size = readU32(data + 2);
        const int error = store_.begin(data[1], size);
        if (error != 0) {
            reply(command, error);
            return;
        }
        receiving_ = true;
        size_ = size;
        uint8_t ready[5] = {kReady};
        writeU32(ready + 1, window_);
        send_(ready, sizeof(ready));
        return;
    }
    case kFinish: {
        if (!receiving_) {
            reply(command, kInvalidState);
            return;
        }
        if (received_ != size_) {
            reply(command, kInvalidSize);
            return;
        }
        const int error = store_.finish();
        receiving_ = false;
        reply(command, error);
        return;
    }
    case kAbort:
        reset();
        reply(command, 0);
        return;
    case kLaunch: {
        const int error = receiving_ ? kInvalidState : store_.select(data[1]);
        reply(command, error);
        launchRequested_ = error == 0;
        return;
    }
    case kRemove:
        reply(command, receiving_ ? kInvalidState : store_.remove(data[1]));
        return;
    case kList:
        listApps();
        reply(command, 0);
        return;
    default:
        reply(command, kInvalidArg);
    }
}

void TransferSession::onData(const uint8_t *data, size_t length)
{
    // Late packets from an install that has ended are expected, so they are not an error.
    if (!receiving_ || length <= 4) {
        return;
    }
    const uint32_t offset = readU32(data);
    data += 4;
    length -= 4;

    if (offset > received_) {
        // A packet was dropped. Say so once, not for every packet already in flight behind it.
        if (!gapReported_) {
            gapReported_ = true;
            sendOffset(kGap);
        }
        return;
    }
    const uint32_t overlap = received_ - offset;
    if (overlap >= length) {
        // Already have it, so the client missed an acknowledgement.
        sendOffset(kAck);
        return;
    }
    data += overlap;
    length -= overlap;

    int error = length > size_ - received_ ? static_cast<int>(kInvalidSize) : store_.write(data, length);
    if (error != 0) {
        reset();
        reply(kBegin, error);
        return;
    }
    received_ += length;
    gapReported_ = false;
    if (received_ == size_ || received_ - acknowledged_ >= window_ / 4) {
        sendOffset(kAck);
    }
}

void TransferSession::reset()
{
    if (receiving_) {
        store_.abort();
    }
    receiving_ = false;
    gapReported_ = false;
    size_ = received_ = acknowledged_ = 0;
}

void TransferSession::reply(uint8_t command, int error)
{
    if (error == 0) {
        const uint8_t message[] = {kDone, command};
        send_(message, sizeof(message));
        return;
    }
    uint8_t message[6] = {kError, command};
    writeU32(message + 2, static_cast<uint32_t>(error));
    send_(message, sizeof(message));
}

void TransferSession::sendOffset(Event event)
{
    uint8_t message[5] = {event};
    writeU32(message + 1, received_);
    acknowledged_ = received_;
    send_(message, sizeof(message));
}

void TransferSession::listApps()
{
    const int count = store_.slotCount();
    for (int i = 0; i < count; i++) {
        const AppStore::Slot slot = store_.slot(i);
        const std::string name = slot.name.substr(0, 32);
        const std::string version = slot.version.substr(0, 32);
        uint8_t message[7 + 1 + 32 + 1 + 32] = {kApp, static_cast<uint8_t>(i),
                                                static_cast<uint8_t>((slot.installed ? 1 : 0) | (slot.running ? 2 : 0))};
        writeU32(message + 3, slot.capacity);
        uint8_t *p = message + 7;
        for (const std::string *text : {&name, &version}) {
            *p++ = static_cast<uint8_t>(text->size());
            p = std::copy(text->begin(), text->end(), p);
        }
        send_(message, p - message);
    }
}

}  // namespace esp_bootloader
