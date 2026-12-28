#include "esp_bootloader/installer.hpp"

#include "esp_partition.h"
#include "partitions.hpp"

namespace esp_bootloader {

esp_err_t Installer::begin(int slot, size_t size)
{
    if (active()) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_partition_t *partition = slotPartition(slot);
    if (partition == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    if (size == 0 || size > partition->size) {
        return ESP_ERR_INVALID_SIZE;
    }
    // An app that is selected to start must not be half overwritten.
    if (partitionSlot(esp_ota_get_boot_partition()) == slot) {
        return ESP_ERR_INVALID_STATE;
    }
    // Sequential writes erase flash as the data arrives instead of stalling here for seconds.
    const esp_err_t err = esp_ota_begin(partition, OTA_WITH_SEQUENTIAL_WRITES, &handle_);
    if (err != ESP_OK) {
        return err;
    }
    partition_ = partition;
    size_ = size;
    written_ = 0;
    return ESP_OK;
}

esp_err_t Installer::write(const void *data, size_t length)
{
    if (!active()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (length > size_ - written_) {
        return ESP_ERR_INVALID_SIZE;
    }
    const esp_err_t err = esp_ota_write(handle_, data, length);
    if (err == ESP_OK) {
        written_ += length;
    }
    return err;
}

esp_err_t Installer::finish()
{
    if (!active()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (written_ != size_) {
        return ESP_ERR_INVALID_SIZE;
    }
    // esp_ota_end() releases the handle whether or not the image is valid.
    const esp_err_t err = esp_ota_end(handle_);
    if (err != ESP_OK) {
        clearSlot();
    }
    partition_ = nullptr;
    return err;
}

void Installer::abort()
{
    if (!active()) {
        return;
    }
    esp_ota_abort(handle_);
    clearSlot();
    partition_ = nullptr;
}

void Installer::clearSlot()
{
    esp_partition_erase_range(partition_, 0, partition_->erase_size);
}

}  // namespace esp_bootloader
