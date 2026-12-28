#pragma once

namespace esp_bootloader::guard {

/// Forgets counted starts and any recorded failure.
void reset();

/// Slot that the bootloader guard gave up on, or -1.
int trippedSlot();

}  // namespace esp_bootloader::guard
