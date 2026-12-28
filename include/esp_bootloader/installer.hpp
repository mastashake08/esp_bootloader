#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "esp_ota_ops.h"

namespace esp_bootloader {

/**
 * Writes an app image (the .bin that `idf.py build` produces) into a slot, piece by piece, from any source.
 * An install that is not finished leaves the slot empty.
 */
class Installer {
public:
    Installer() = default;
    ~Installer() { abort(); }
    Installer(const Installer &) = delete;
    Installer &operator=(const Installer &) = delete;

    /// Starts writing an image of exactly `size` bytes. Whatever the slot held is lost.
    esp_err_t begin(int slot, size_t size);
    esp_err_t write(const void *data, size_t length);
    /// Checks the finished image. The app can be launched once this returns ESP_OK.
    esp_err_t finish();
    /// Drops an install in progress. Does nothing if there is none.
    void abort();

    bool active() const { return partition_ != nullptr; }
    size_t written() const { return written_; }

private:
    void clearSlot();

    const esp_partition_t *partition_ = nullptr;
    esp_ota_handle_t handle_ = 0;
    size_t size_ = 0;
    size_t written_ = 0;
};

}  // namespace esp_bootloader
