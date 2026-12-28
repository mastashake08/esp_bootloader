# esp_bootloader

A C++ component for ESP-IDF that keeps several apps in the flash of an ESP32 and switches between them. New apps can be installed over BLE.

A device has one **launcher** and a number of **slots**, each holding an app. The launcher starts an app, and the app can return to the launcher. If an app crashes before it confirms that it works, the launcher comes back by itself.

```cpp
#include "esp_bootloader.hpp"

// In the launcher
for (const auto &app : esp_bootloader::listApps()) {
    printf("%d: %s\n", app.slot, app.installed ? app.name : "(empty)");
}
esp_bootloader::launch(0);

// In an app
esp_bootloader::confirm();           // "I work": stay selected after a reset
esp_bootloader::returnToLauncher();
```

It builds on the ESP-IDF second-stage bootloader and adds a small hook to it, so flash encryption and secure boot stay in ESP-IDF's hands.

**Requirements:** ESP-IDF 5.5 or newer, and an ESP32, ESP32-S3, ESP32-C3 or ESP32-C6 with at least 4 MB of flash.

**Status:** tested in the ESP32 emulator, with a simulated phone for BLE. It has not been tested on a physical board yet.

## Try it

1. Flash the launcher.

   ```sh
   cd examples/launcher
   idf.py set-target esp32 build flash monitor
   ```

2. In another terminal, build the example app and send it over BLE. The PIN to enter appears in the launcher's monitor.

   ```sh
   cd examples/hello_app
   idf.py set-target esp32 build
   pip install bleak
   python ../../tools/app_loader.py install build/hello_app.bin --slot 0 --launch
   ```

3. Type `q` in the monitor to return to the launcher, and `0` to start the app again.

## Add it to your project

Every project on the device, the launcher as well as the apps, needs steps 1 to 3.

### 1. Add the component

In the project folder, add it from the [ESP Component Registry](https://components.espressif.com/components/mastashake08/esp_bootloader):

```sh
idf.py add-dependency "mastashake08/esp_bootloader^0.1.0"
```

### 2. Use one partition table

The launcher goes in the `factory` partition and the apps go in `ota_0`, `ota_1` and so on, without gaps. All projects must use the same table. For 4 MB of flash:

```csv
# Name,   Type, SubType, Offset,   Size
nvs,      data, nvs,     0x9000,   0x5000
otadata,  data, ota,     0xe000,   0x2000
launcher, app,  factory, 0x10000,  0x100000
app0,     app,  ota_0,   0x110000, 0xf0000
app1,     app,  ota_1,   0x200000, 0xf0000
app2,     app,  ota_2,   0x2f0000, 0xf0000
```

With more flash, add slots (up to 16) or make them larger. App partitions start at multiples of `0x10000`.

### 3. Set these options in `sdkconfig.defaults`

```ini
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
CONFIG_ESP_BOOTLOADER_GUARD=y
CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC=y
CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE=0x18
```

### 4. In the launcher only: add the bootloader guard

In the project's `CMakeLists.txt`, add the middle line:

```cmake
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(BOOTLOADER_EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/managed_components/esp_bootloader/bootloader_components" APPEND)
project(my_launcher)
```

Then create `bootloader_components/guard/CMakeLists.txt` with this line:

```cmake
idf_component_register(REQUIRES esp_bootloader_guard)
```

If the guard is missing from the flashed bootloader, a warning in the log says so.

Flash the launcher with `idf.py flash`: it brings the bootloader and the partition table. Install apps over BLE. Running `idf.py flash` in an app's project would overwrite the launcher.

## How it recovers from bad apps

| What happens | What the device does |
| --- | --- |
| The app is reset before its first `confirm()` | The launcher starts |
| The app has worked before, then starts 3 times in a row without reaching `confirm()` | The guard in the bootloader starts the launcher on the next reset |
| An install is interrupted, or the image is damaged | The slot is left empty, or `launch()` refuses to start it |

So call `confirm()` on every start, once the app has done what it needs to be useful. An app that goes into deep sleep must confirm first. In the launcher, `lastFailure()` tells which app failed and why. Set the number of starts with `CONFIG_ESP_BOOTLOADER_GUARD_MAX_BOOTS`.

An app that does not use this component can be installed too. It runs once, and the next reset returns to the launcher. The exception is an app that marks itself as valid, as Arduino sketches do by default: it stays selected until the guard has counted 3 starts.

## Installing apps

### Over BLE

Enable NimBLE in the launcher's `sdkconfig.defaults`:

```ini
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y
CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=517
```

Then start the service, after `nvs_flash_init()`:

```cpp
esp_bootloader::BleTransferConfig ble;
ble.deviceName = "My device";
ble.onPin = [](uint32_t pin) { showOnDisplay(pin); };  // without this, the PIN goes to the log
esp_bootloader::startBleTransfer(ble);
```

Every connection has to pair with a new random PIN, so only someone who can see the device can install apps on it. The PIN controls who may send an app, not what the app does. To accept only apps that you signed, turn on [secure boot](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/security/secure-boot-v2.html).

`tools/app_loader.py` sends apps from a computer:

```sh
python tools/app_loader.py scan
python tools/app_loader.py list
python tools/app_loader.py install my_app.bin --slot 1 --launch
python tools/app_loader.py remove --slot 1
```

To send apps from your own software, see the [BLE protocol](docs/ble-protocol.md).

### From anywhere else

`Installer` takes an image in pieces, so it can come from an SD card, a USB drive or a download:

```cpp
esp_bootloader::Installer installer;
ESP_ERROR_CHECK(installer.begin(slot, imageSize));
while (/* there is more */) {
    ESP_ERROR_CHECK(installer.write(buffer, length));
}
ESP_ERROR_CHECK(installer.finish());
```

## API

| Function | Use |
| --- | --- |
| `listApps()`, `getApp(slot, info)`, `findApp(name)` | See what is installed |
| `launch(slot)` | Restart into an app |
| `select(slot)` | Choose the app for the next reset without restarting |
| `returnToLauncher()` | Restart into the launcher |
| `confirm()` | Tell the bootloader that the running app works |
| `remove(slot)` | Remove an app |
| `isLauncher()`, `runningSlot()` | See what is running |
| `lastFailure()` | See which app failed, and why |
| `Installer` | Write an app image into a slot |
| `startBleTransfer(config)` | Receive apps over BLE |

The headers in [`include/esp_bootloader`](include/esp_bootloader) describe each one.

## Development

```sh
# The transfer protocol and the Python client, on your computer
cmake -S test/host -B build && cmake --build build && ctest --test-dir build

# Real switching, crashes, recovery and BLE installs, in the emulator
python $IDF_PATH/tools/idf_tools.py install qemu-xtensa && . $IDF_PATH/export.sh
pip install -r test/device/requirements.txt
idf.py -C test/device set-target esp32 build
python test/device/run.py
```

GitHub runs both on every push, and builds the examples for each supported chip.

### Publishing a version

One-time setup: sign in to the [ESP Component Registry](https://components.espressif.com) with GitHub, create the component `esp_bootloader` on the Permissions page, and add `mastashake08/esp_bootloader` with the workflow `publish.yml` as a trusted uploader.

Then, for each version, change `version` in `idf_component.yml`, commit, and push a matching tag:

```sh
git tag v0.1.0 && git push origin v0.1.0
```

The publish workflow tests the tag, uploads it to the registry and creates a GitHub release. You can also create the tag by making a release on GitHub, and the workflow then keeps that release.

## License

[MIT](LICENSE)
