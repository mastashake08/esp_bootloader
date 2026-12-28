# BLE transfer protocol

`tools/app_loader.py` speaks this protocol. Read on to write your own sender, for example a phone app.

| Characteristic | UUID | Access |
| --- | --- | --- |
| Service | `d9f50001-6c1b-4b0e-9c39-3a5d8e7f2b10` | |
| Control | `d9f50002-6c1b-4b0e-9c39-3a5d8e7f2b10` | write |
| Data | `d9f50003-6c1b-4b0e-9c39-3a5d8e7f2b10` | write without response |
| Status | `d9f50004-6c1b-4b0e-9c39-3a5d8e7f2b10` | notify |

With `BleSecurity::Pin`, all three need a connection paired by LE Secure Connections with the PIN that the device shows. Numbers are little-endian. Subscribe to Status before sending a command.

## Commands, written to Control

| Command | Bytes | Answer on Status |
| --- | --- | --- |
| Begin | `01`, slot (1 byte), image size (4 bytes) | Ready |
| Finish | `02` | Done, after the device has checked the image |
| Abort | `03` | Done |
| Launch | `04`, slot (1 byte) | Done, then the device restarts into the app |
| Remove | `05`, slot (1 byte) | Done |
| List | `06` | one App for each slot, then Done |

## Events, sent on Status

| Event | Bytes |
| --- | --- |
| Done | `80`, command |
| Error | `81`, command, `esp_err_t` (4 bytes) |
| Ready | `82`, window in bytes (4 bytes) |
| Acknowledge | `83`, bytes received so far (4 bytes) |
| Gap | `84`, bytes received so far (4 bytes) |
| App | `85`, slot (1 byte), flags (1 byte), slot size (4 bytes), name length (1 byte), name, version length (1 byte), version |

In the flags, bit 0 means that an app is installed and bit 1 that it is running. An App event is up to 73 bytes long, so negotiate an MTU of at least 76.

## Sending an image

1. Send Begin and wait for Ready.
2. Write packets to Data. Each is the offset in the image (4 bytes) followed by up to 508 bytes of it. Stay within one window of the last acknowledged offset.
3. After a Gap, a packet was lost: continue from the offset it gives.
4. If nothing arrives for two seconds, continue from the last acknowledged offset. The device ignores data it already has.
5. Once the whole image is acknowledged, send Finish.

A flash or size error during step 2 arrives as an Error for Begin, and ends the install. So does a lost connection. Either way the slot is left empty.
