#include "esp_bootloader/app_switcher.hpp"

#include <cstring>

#include "bootloader_common.h"
#include "esp_app_desc.h"
#include "esp_flash_partitions.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "guard.hpp"
#include "partitions.hpp"

namespace esp_bootloader {
namespace {

const char *TAG = "esp_bootloader";

const esp_partition_t *launcherPartition()
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
}

const esp_partition_t *otadataPartition()
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
}

/// Reads both boot records. The bootloader starts the launcher when neither is valid.
esp_err_t readBootRecords(const esp_partition_t *otadata, esp_ota_select_entry_t (&records)[2])
{
    for (int i = 0; i < 2; i++) {
        const esp_err_t err = esp_partition_read(otadata, i * otadata->erase_size, &records[i], sizeof(records[i]));
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}

/// Erases the record of the app selected before the current one, so that a rollback leads to the launcher
/// and not to that app.
esp_err_t forgetPreviousSelection()
{
    const esp_partition_t *otadata = otadataPartition();
    esp_ota_select_entry_t records[2];
    esp_err_t err = readBootRecords(otadata, records);
    if (err != ESP_OK) {
        return err;
    }
    const int active = bootloader_common_get_active_otadata(records);
    if (active < 0) {
        return ESP_ERR_INVALID_STATE;
    }
    const int previous = 1 - active;
    if (records[previous].ota_seq == UINT32_MAX) {
        return ESP_OK;
    }
    return esp_partition_erase_range(otadata, previous * otadata->erase_size, otadata->erase_size);
}

/// Slot that starts on the next reset, or -1 for the launcher.
int selectedSlot()
{
    return partitionSlot(esp_ota_get_boot_partition());
}

AppInfo describe(int slot, const esp_partition_t *partition)
{
    AppInfo info = {};
    info.slot = slot;
    strlcpy(info.label, partition->label, sizeof(info.label));
    info.capacity = partition->size;
    info.running = slot == runningSlot();
    esp_app_desc_t desc;
    if (esp_ota_get_partition_description(partition, &desc) == ESP_OK) {
        info.installed = true;
        // The fields in the image are not guaranteed to be terminated.
        memcpy(info.name, desc.project_name, sizeof(desc.project_name));
        memcpy(info.version, desc.version, sizeof(desc.version));
    }
    return info;
}

}  // namespace

std::vector<AppInfo> listApps()
{
    std::vector<AppInfo> apps;
    // Slots are numbered without gaps: the bootloader maps its boot records to them by position.
    for (int slot = 0; const esp_partition_t *partition = slotPartition(slot); slot++) {
        apps.push_back(describe(slot, partition));
    }
    return apps;
}

esp_err_t getApp(int slot, AppInfo &out)
{
    const esp_partition_t *partition = slotPartition(slot);
    if (partition == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    out = describe(slot, partition);
    return ESP_OK;
}

int findApp(const char *name)
{
    for (const AppInfo &app : listApps()) {
        if (app.installed && strcmp(app.name, name) == 0) {
            return app.slot;
        }
    }
    return -1;
}

bool isLauncher()
{
    return esp_ota_get_running_partition() == launcherPartition();
}

int runningSlot()
{
    return partitionSlot(esp_ota_get_running_partition());
}

esp_err_t select(int slot)
{
    const esp_partition_t *partition = slotPartition(slot);
    if (partition == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    if (launcherPartition() == nullptr) {
        ESP_LOGE(TAG, "the partition table needs a factory partition for the launcher");
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_ota_set_boot_partition(partition);
    if (err != ESP_OK) {
        return err;
    }
    err = forgetPreviousSelection();
    if (err != ESP_OK) {
        return err;
    }
    guard::reset();
    return ESP_OK;
}

esp_err_t launch(int slot)
{
    const esp_err_t err = select(slot);
    if (err != ESP_OK) {
        return err;
    }
    esp_restart();
}

esp_err_t returnToLauncher()
{
    const esp_partition_t *otadata = otadataPartition();
    if (launcherPartition() == nullptr || otadata == nullptr) {
        ESP_LOGE(TAG, "the partition table needs factory and otadata partitions");
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = esp_partition_erase_range(otadata, 0, otadata->size);
    if (err != ESP_OK) {
        return err;
    }
    guard::reset();
    esp_restart();
}

esp_err_t confirm()
{
    const int slot = runningSlot();
    if (slot < 0) {
        return ESP_OK;
    }
    // Once another app is selected, the boot record is about that app and not about this one.
    if (slot != selectedSlot()) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    if (err != ESP_OK) {
        return err;
    }
    guard::reset();
    return ESP_OK;
}

esp_err_t remove(int slot)
{
    const esp_partition_t *partition = slotPartition(slot);
    if (partition == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    if (slot == runningSlot() || slot == selectedSlot()) {
        return ESP_ERR_INVALID_STATE;
    }
    // An image without its header cannot start, so the rest does not need erasing.
    return esp_partition_erase_range(partition, 0, partition->erase_size);
}

LastFailure lastFailure()
{
    const int tripped = guard::trippedSlot();
    if (tripped >= 0) {
        return {Failure::KeptFailing, tripped};
    }
    const int slot = partitionSlot(esp_ota_get_last_invalid_partition());
    if (slot >= 0) {
        return {Failure::NotConfirmed, slot};
    }
    return {Failure::None, -1};
}

}  // namespace esp_bootloader
