#pragma once

#include "esp_partition.h"

namespace esp_bootloader {

/// The ota_N partition for a slot, or nullptr.
inline const esp_partition_t *slotPartition(int slot)
{
    if (slot < 0 || slot >= ESP_PARTITION_SUBTYPE_APP_OTA_MAX - ESP_PARTITION_SUBTYPE_APP_OTA_MIN) {
        return nullptr;
    }
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                    static_cast<esp_partition_subtype_t>(ESP_PARTITION_SUBTYPE_APP_OTA_MIN + slot),
                                    nullptr);
}

/// The slot number of an ota_N partition, or -1 for anything else.
inline int partitionSlot(const esp_partition_t *partition)
{
    if (partition == nullptr || partition->type != ESP_PARTITION_TYPE_APP ||
        partition->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MIN || partition->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MAX) {
        return -1;
    }
    return partition->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN;
}

}  // namespace esp_bootloader
