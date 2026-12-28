// The smallest app that a launcher can start: confirm that it works, and go back when asked.

#include <cstdio>

#include "esp_bootloader.hpp"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" void app_main()
{
    // A real app checks its display, sensors or network before this line.
    ESP_ERROR_CHECK(esp_bootloader::confirm());

    printf("\nHello from slot %d. Type q to return to the launcher.\n", esp_bootloader::runningSlot());
    while (true) {
        if (getchar() == 'q') {
            ESP_ERROR_CHECK(esp_bootloader::returnToLauncher());
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
