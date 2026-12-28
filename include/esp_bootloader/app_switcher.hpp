#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "esp_err.h"

/**
 * Keep several apps in flash and switch between them.
 *
 * The launcher lives in the `factory` partition. Every other app lives in an `ota_N` partition, called
 * slot N here. A device starts the launcher unless an app has been selected.
 */
namespace esp_bootloader {

struct AppInfo {
    int slot;            ///< N of the ota_N partition
    char label[17];      ///< partition label
    size_t capacity;     ///< partition size in bytes
    bool installed;      ///< an app image starts in this slot; launch() checks the whole image
    bool running;        ///< this is the app that is running now
    char name[33];       ///< project name from the image, empty when nothing is installed
    char version[33];    ///< project version from the image
};

/// Why the launcher is running instead of the app that was selected.
enum class Failure {
    None,
    NotConfirmed,  ///< the app was reset before its first confirm()
    KeptFailing,   ///< the bootloader guard gave up on the app after repeated starts without confirm()
};

struct LastFailure {
    Failure reason;
    int slot;  ///< slot of the app that failed, or -1
};

/// Every app slot in the partition table, in slot order, including empty ones.
std::vector<AppInfo> listApps();

/// Describes one slot. ESP_ERR_NOT_FOUND if the partition table has no such slot.
esp_err_t getApp(int slot, AppInfo &out);

/// Slot holding an app with this project name, or -1.
int findApp(const char *name);

/// True when the launcher itself is running.
bool isLauncher();

/// Slot of the running app, or -1 for the launcher.
int runningSlot();

/**
 * Makes the app in `slot` the one that starts on the next reset, after checking its image.
 *
 * With CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE, the app must call confirm() before it is reset, otherwise the
 * following reset starts the launcher again.
 */
esp_err_t select(int slot);

/// select(), then restart into the app. Returns only on failure.
esp_err_t launch(int slot);

/// Restarts into the launcher. Returns only on failure.
esp_err_t returnToLauncher();

/**
 * Called by an app once it knows that it works. From then on the app stays selected across resets.
 * Call it on every start: it also resets the bootloader guard's counter. Does nothing in the launcher.
 */
esp_err_t confirm();

/// Removes the app from `slot`. Refuses to remove the running app or the one selected to start next.
esp_err_t remove(int slot);

/// Tells the launcher which app failed last, if any. Cleared by the next select().
LastFailure lastFailure();

}  // namespace esp_bootloader
