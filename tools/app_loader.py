#!/usr/bin/env python3
"""Install, list, launch and remove apps on an esp_bootloader device over BLE.

Needs Python 3.9 or newer and `pip install bleak`.

    app_loader.py scan
    app_loader.py list
    app_loader.py install build/my_app.bin --slot 0 --launch
"""

import argparse
import asyncio
import struct
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import List

SERVICE_UUID = "d9f50001-6c1b-4b0e-9c39-3a5d8e7f2b10"
CONTROL_UUID = "d9f50002-6c1b-4b0e-9c39-3a5d8e7f2b10"
DATA_UUID = "d9f50003-6c1b-4b0e-9c39-3a5d8e7f2b10"
STATUS_UUID = "d9f50004-6c1b-4b0e-9c39-3a5d8e7f2b10"

BEGIN, FINISH, ABORT, LAUNCH, REMOVE, LIST = range(1, 7)
DONE, ERROR, READY, ACK, GAP, APP = range(0x80, 0x86)

IMAGE_MAGIC = 0xE9
ERRORS = {
    0x101: "out of memory",
    0x102: "invalid request",
    0x103: "not possible right now, for example because that app is running or selected to start",
    0x104: "the app is larger than the slot",
    0x105: "no such slot",
    0x1503: "not a valid app image for this device",
    0x1506: "the running app has not called confirm() yet",
}


class LoaderError(Exception):
    pass


@dataclass
class App:
    slot: int
    installed: bool
    running: bool
    capacity: int
    name: str
    version: str


class AppLoader:
    """Speaks the transfer protocol over any link that offers these members:

    max_write: int                         largest value one write can carry
    async write_control(data: bytes)       write with response
    async write_data(data: bytes)          write without response
    """

    PROGRESS_TIMEOUT = 2.0
    # Checking a large image takes the device a few seconds.
    COMMAND_TIMEOUT = 20.0
    MAX_STALLS = 10

    def __init__(self, link):
        self._link = link
        self._events = asyncio.Queue()

    def on_status(self, message: bytes) -> None:
        """Feed every notification of the status characteristic to this."""
        self._events.put_nowait(bytes(message))

    async def list(self) -> List[App]:
        await self._send(LIST)
        apps = []
        while True:
            message = await self._next(self.COMMAND_TIMEOUT)
            if message[0] == APP:
                apps.append(self._parse_app(message))
            elif message[:2] == bytes([DONE, LIST]):
                return apps

    async def remove(self, slot: int) -> None:
        await self._command(REMOVE, slot)

    async def launch(self, slot: int) -> None:
        await self._command(LAUNCH, slot)

    async def install(self, slot: int, image: bytes, progress=lambda sent, total: None) -> None:
        if not image or image[0] != IMAGE_MAGIC:
            raise LoaderError("this is not an ESP app image; use the .bin file from the build directory")
        await self._send(BEGIN, slot, *struct.pack("<I", len(image)))
        window = struct.unpack_from("<I", await self._expect(READY), 1)[0]
        await self._send_image(image, window, progress)
        await self._command(FINISH)

    async def _send_image(self, image, window, progress):
        chunk = self._link.max_write - 4
        sent = acknowledged = stalls = 0
        while acknowledged < len(image):
            can_send = sent < len(image) and sent + chunk - acknowledged <= window
            if can_send:
                part = image[sent : sent + chunk]
                await self._link.write_data(struct.pack("<I", sent) + part)
                sent += len(part)
                if self._events.empty():
                    continue
            try:
                message = await self._next(self.PROGRESS_TIMEOUT)
            except asyncio.TimeoutError:
                stalls += 1
                if stalls > self.MAX_STALLS:
                    raise LoaderError("the device stopped responding") from None
                sent = acknowledged
                continue
            if message[0] in (ACK, GAP):
                offset = struct.unpack_from("<I", message, 1)[0]
                if offset > acknowledged:
                    acknowledged = offset
                    stalls = 0
                    progress(acknowledged, len(image))
                sent = offset if message[0] == GAP else max(sent, offset)

    async def _command(self, command, *arguments):
        await self._send(command, *arguments)
        while (await self._expect(DONE))[1] != command:
            pass

    async def _send(self, command, *arguments):
        while not self._events.empty():  # left over from an earlier command
            self._events.get_nowait()
        await self._link.write_control(bytes([command, *arguments]))

    async def _expect(self, event):
        while True:
            message = await self._next(self.COMMAND_TIMEOUT)
            if message[0] == event:
                return message

    async def _next(self, timeout):
        message = await asyncio.wait_for(self._events.get(), timeout)
        if message[0] == ERROR:
            code = struct.unpack_from("<I", message, 2)[0]
            raise LoaderError(ERRORS.get(code, "the device reported an error") + f" (0x{code:x})")
        return message

    @staticmethod
    def _parse_app(message):
        slot, flags, capacity = struct.unpack_from("<BBI", message, 1)
        name_end = 8 + message[7]
        name = message[8:name_end].decode(errors="replace")
        version = message[name_end + 1 : name_end + 1 + message[name_end]].decode(errors="replace")
        return App(slot, bool(flags & 1), bool(flags & 2), capacity, name, version)


class BleakLink:
    def __init__(self, client):
        self._client = client
        # 512 is the longest value BLE allows; 3 bytes of each packet are its header.
        self.max_write = min(client.mtu_size - 3, 512)

    async def write_control(self, data):
        await self._client.write_gatt_char(CONTROL_UUID, data, response=True)

    async def write_data(self, data):
        await self._client.write_gatt_char(DATA_UUID, data, response=False)


async def find_device(address, timeout=10.0):
    from bleak import BleakScanner

    if address:
        device = await BleakScanner.find_device_by_address(address, timeout)
    else:
        device = await BleakScanner.find_device_by_filter(lambda _, adv: SERVICE_UUID in adv.service_uuids, timeout)
    if device is None:
        raise LoaderError("no device found; check that the launcher is running and in range")
    return device


async def scan():
    from bleak import BleakScanner

    found = await BleakScanner.discover(timeout=5.0, return_adv=True, service_uuids=[SERVICE_UUID])
    for device, advertisement in found.values():
        print(f"{device.address}  {advertisement.local_name or '(no name)'}  {advertisement.rssi} dBm")
    if not found:
        print("No devices found.")


def show_progress(sent, total):
    print(f"\r{sent * 100 // total:3d}%  {sent // 1024} of {total // 1024} KiB", end="", flush=True)


async def run(args):
    if args.command == "scan":
        await scan()
        return

    from bleak import BleakClient

    image = args.image.read_bytes() if args.command == "install" else None
    device = await find_device(args.address)
    async with BleakClient(device) as client:
        if not args.open:
            # The operating system asks for the PIN that the device shows.
            try:
                await client.pair()
            except NotImplementedError:
                pass  # macOS pairs by itself when it has to
        if hasattr(client, "_backend") and hasattr(client._backend, "_acquire_mtu"):
            await client._backend._acquire_mtu()  # BlueZ reports the real MTU only after this
        loader = AppLoader(BleakLink(client))
        await client.start_notify(STATUS_UUID, lambda _, data: loader.on_status(data))

        if args.command == "list":
            for app in await loader.list():
                name = f"{app.name} {app.version}" if app.installed else "(empty)"
                print(f"{app.slot}: {name}  [{app.capacity // 1024} KiB]{'  running' if app.running else ''}")
        elif args.command == "install":
            await loader.install(args.slot, image, show_progress)
            print(f"\nInstalled in slot {args.slot}.")
            if args.launch:
                await loader.launch(args.slot)
                print("Launching.")
        elif args.command == "launch":
            await loader.launch(args.slot)
            print("Launching.")
        elif args.command == "remove":
            await loader.remove(args.slot)
            print(f"Removed the app in slot {args.slot}.")


def parse_args():
    parser = argparse.ArgumentParser(description="Manage the apps on an esp_bootloader device over BLE.")
    parser.add_argument("--address", help="device address; the first device found is used without it")
    parser.add_argument("--open", action="store_true", help="skip pairing, for a device set to BleSecurity::Open")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("scan", help="show devices in range")
    commands.add_parser("list", help="show the apps on the device")
    install = commands.add_parser("install", help="send an app to the device")
    install.add_argument("image", type=Path, help="the .bin file from the app's build directory")
    install.add_argument("--launch", action="store_true", help="start the app afterwards")
    launch = commands.add_parser("launch", help="start an app")
    remove = commands.add_parser("remove", help="remove an app")
    for command in (install, launch, remove):
        command.add_argument("--slot", type=int, required=True)
    return parser.parse_args()


def main():
    args = parse_args()
    try:
        from bleak.exc import BleakError
    except ImportError:
        sys.exit("error: this tool needs bleak; run `pip install bleak`")
    try:
        asyncio.run(run(args))
    except asyncio.TimeoutError:
        sys.exit("error: the device did not answer in time")
    except (LoaderError, BleakError, OSError) as error:
        sys.exit(f"error: {error}")


if __name__ == "__main__":
    main()
