#pragma once

#include <vector>

#include "transfer_session.hpp"

/// Slots in memory. Slot 0 is running, so it cannot be written.
class FakeStore : public esp_bootloader::AppStore {
public:
    static constexpr uint32_t kCapacity = 256 * 1024;
    static constexpr int kNotFound = 0x105;

    struct Entry {
        bool installed;
        std::vector<uint8_t> data;
    };
    std::vector<Entry> slots = {{true, {}}, {false, {}}, {false, {}}};
    int selected = -1;
    int target = -1;
    int aborts = 0;
    int writeError = 0;
    int finishError = 0;

    int slotCount() override { return static_cast<int>(slots.size()); }
    Slot slot(int i) override
    {
        const bool installed = slots[i].installed;
        return {installed, i == 0, kCapacity, installed ? "app" + std::to_string(i) : "", installed ? "1.0" : ""};
    }
    int begin(int slot, uint32_t size) override
    {
        if (slot >= slotCount()) return kNotFound;
        if (slot == 0) return esp_bootloader::TransferSession::kInvalidState;
        if (size == 0 || size > kCapacity) return esp_bootloader::TransferSession::kInvalidSize;
        target = slot;
        slots[slot] = {false, {}};
        return 0;
    }
    int write(const uint8_t *data, size_t length) override
    {
        if (writeError != 0) return writeError;
        slots[target].data.insert(slots[target].data.end(), data, data + length);
        return 0;
    }
    int finish() override
    {
        slots[target].installed = finishError == 0;
        target = -1;
        return finishError;
    }
    void abort() override
    {
        aborts++;
        slots[target] = {false, {}};
        target = -1;
    }
    int remove(int slot) override
    {
        if (slot >= slotCount()) return kNotFound;
        slots[slot] = {false, {}};
        return 0;
    }
    int select(int slot) override
    {
        if (slot >= slotCount() || !slots[slot].installed) return kNotFound;
        selected = slot;
        return 0;
    }
};
