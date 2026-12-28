#!/usr/bin/env python3
"""Boots the test app in QEMU and switches between apps for real, bootloader included.

    idf.py -C test/device build
    python test/device/run.py [build directory]

The BLE tests also need `pip install -r test/device/requirements.txt`: Bumble stands in for the radio and the phone.
"""

import asyncio
import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE.parents[1] / "tools"))
import app_loader  # noqa: E402

BUILD = Path(sys.argv.pop(1)) if len(sys.argv) > 1 and not sys.argv[1].startswith("-") else HERE / "build"
SLOT_0 = 0x110000
FLASH_SIZE = "4MB"


class Device:
    """A simulated ESP32 with the test app as its launcher and, unless `empty`, in slot 0."""

    def __init__(self, empty=False):
        self._empty = empty
        self.log = ""

    async def __aenter__(self):
        self._directory = tempfile.TemporaryDirectory()
        flash = Path(self._directory.name) / "flash.bin"
        self.hci_socket = Path(self._directory.name) / "hci"
        files = json.loads((BUILD / "flasher_args.json").read_text())["flash_files"]
        self.image = (BUILD / "device_test.bin").read_bytes()
        arguments = [part for offset, name in files.items() for part in (offset, str(BUILD / name))]
        if not self._empty:
            arguments += [hex(SLOT_0), str(BUILD / "device_test.bin")]
        subprocess.run(
            [sys.executable, "-m", "esptool", "--chip", "esp32", "merge-bin", "--pad-to-size", FLASH_SIZE]
            + ["--flash-size", FLASH_SIZE, "-o", str(flash), *arguments],
            check=True,
            stdout=subprocess.DEVNULL,
        )
        self._qemu = await asyncio.create_subprocess_exec(
            "qemu-system-xtensa", "-M", "esp32", "-m", "4M", "-display", "none", "-monitor", "none",
            "-drive", f"file={flash},if=mtd,format=raw",
            "-global", "driver=timer.esp32.timg,property=wdt_disable,value=true",
            "-serial", "stdio",
            "-serial", f"unix:{self.hci_socket},server=on,wait=off",
            stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.STDOUT,
        )  # fmt: skip
        return self

    async def __aexit__(self, failure, *_):
        self._qemu.kill()
        await self._qemu.wait()
        self._directory.cleanup()
        if failure is not None:
            print(self.log, file=sys.stderr)

    async def expect(self, pattern, timeout=30):
        """Returns the match of the next line that contains `pattern`."""

        async def search():
            while True:
                line = (await self._qemu.stdout.readline()).decode(errors="replace")
                if not line:
                    raise AssertionError(f"QEMU exited while waiting for {pattern!r}")
                self.log += line
                match = re.search(pattern, line)
                if match:
                    return match

        try:
            return await asyncio.wait_for(search(), timeout)
        except asyncio.TimeoutError:
            raise AssertionError(f"no line matched {pattern!r} in {timeout} s") from None

    def type(self, command):
        self._qemu.stdin.write(command.encode() + b"\n")

    async def run(self, command):
        """Runs a command that does not restart the device. Returns the name of its esp_err_t."""
        self.type(command)
        return (await self.expect(r"RESULT (\w+)"))[1]

    async def boots(self, slot):
        """Waits for the next start and checks which app it is. -1 is the launcher."""
        started = int((await self.expect(r"READY slot=(-?\d+)"))[1])
        assert started == slot, f"slot {started} started instead of {slot}"

    async def apps(self):
        self.type("list")
        found = []
        while True:
            match = await self.expect(r"APP \d \w+ installed=(\d)|RESULT")
            if match[1] is None:
                return found
            found.append(match[1] == "1")

    async def failure(self):
        self.type("failure")
        match = await self.expect(r"FAILURE (\d) (-?\d)")
        await self.expect("RESULT")
        return int(match[1]), int(match[2])


class SwitchingTest(unittest.IsolatedAsyncioTestCase):
    async def test_confirmed_app_stays_until_it_returns(self):
        async with Device() as device:
            await device.boots(-1)
            self.assertEqual(await device.apps(), [True, False, False])
            self.assertEqual(await device.failure(), (0, -1))
            device.type("launch 0")
            await device.boots(0)
            self.assertEqual(await device.run("confirm"), "ESP_OK")
            for _ in range(5):  # more than the guard allows without confirm()
                device.type("reset")
                await device.boots(0)
                self.assertEqual(await device.run("confirm"), "ESP_OK")
            device.type("home")
            await device.boots(-1)
            self.assertEqual(await device.failure(), (0, -1))
            device.type("reset")
            await device.boots(-1)

    async def test_unconfirmed_app_gives_way_to_the_launcher(self):
        async with Device() as device:
            await device.boots(-1)
            device.type("launch 0")
            await device.boots(0)
            device.type("crash")
            await device.boots(-1)
            self.assertEqual(await device.failure(), (1, 0))
            device.type("launch 0")  # it can be tried again
            await device.boots(0)

    async def test_guard_stops_an_app_that_worked_once(self):
        async with Device() as device:
            await device.boots(-1)
            device.type("launch 0")
            await device.boots(0)
            self.assertEqual(await device.run("confirm"), "ESP_OK")
            for _ in range(3):
                device.type("crash")
                await device.boots(0)
            device.type("crash")
            await device.expect("app in slot 0 never confirmed in 3 starts")
            await device.boots(-1)
            self.assertEqual(await device.failure(), (2, 0))

    async def test_install_and_switch_between_apps(self):
        async with Device() as device:
            size = len(device.image)
            await device.boots(-1)
            self.assertEqual(await device.run("launch 1"), "ESP_ERR_OTA_VALIDATE_FAILED")
            self.assertEqual(await device.run("launch 7"), "ESP_ERR_NOT_FOUND")
            self.assertEqual(await device.run(f"corrupt 1 {size}"), "ESP_ERR_OTA_VALIDATE_FAILED")
            self.assertEqual(await device.apps(), [True, False, False])
            self.assertEqual(await device.run(f"copy 1 {size}"), "ESP_OK")
            self.assertEqual(await device.apps(), [True, True, False])

            device.type("launch 0")
            await device.boots(0)
            self.assertEqual(await device.run("confirm"), "ESP_OK")
            self.assertEqual(await device.run("remove 0"), "ESP_ERR_INVALID_STATE")
            self.assertEqual(await device.run(f"copy 2 {size}"), "ESP_OK")
            # A crash in the second app leads to the launcher and not back to the first app.
            device.type("launch 1")
            await device.boots(1)
            device.type("crash")
            await device.boots(-1)
            self.assertEqual(await device.failure(), (1, 1))
            self.assertEqual(await device.run("remove 1"), "ESP_OK")
            self.assertEqual(await device.apps(), [True, False, True])


class BleTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        try:
            import bumble  # noqa: F401
        except ImportError:
            self.skipTest("needs `pip install -r test/device/requirements.txt`")

    async def test_install_and_launch_with_a_pin(self):
        from bumble.core import ProtocolError
        from simulated_phone import SimulatedPhone

        async with Device(empty=True) as device:
            await device.boots(-1)

            async def read_pin():
                return int((await device.expect(r"PIN (\d{6})"))[1])

            async with SimulatedPhone(device.hci_socket, read_pin) as phone:
                self.assertEqual(await device.run("ble 1"), "ESP_OK")
                await phone.connect()
                with self.assertRaises(ProtocolError):  # nothing works before pairing
                    await phone.write_control(bytes([app_loader.LIST]))
                await phone.pair()
                await phone.subscribe()
                self.assertEqual([app.installed for app in await phone.loader.list()], [False] * 3)
                await phone.loader.install(1, device.image)
                apps = await phone.loader.list()
                self.assertEqual([app.installed for app in apps], [False, True, False])
                self.assertEqual(apps[1].name, "device_test")
                await phone.loader.launch(1)
                await device.boots(1)

    async def test_wrong_pin_is_refused(self):
        from bumble.core import ProtocolError
        from simulated_phone import SimulatedPhone

        async with Device() as device:
            await device.boots(-1)

            async def wrong_pin():
                return (int((await device.expect(r"PIN (\d{6})"))[1]) + 1) % 1000000

            async with SimulatedPhone(device.hci_socket, wrong_pin) as phone:
                self.assertEqual(await device.run("ble 1"), "ESP_OK")
                await phone.connect()
                with self.assertRaises(ProtocolError):
                    await phone.pair()

    async def test_disconnecting_drops_the_install(self):
        from simulated_phone import SimulatedPhone

        async with Device() as device:
            await device.boots(-1)
            async with SimulatedPhone(device.hci_socket) as phone:
                self.assertEqual(await device.run("ble 0"), "ESP_OK")
                await phone.connect()
                await phone.subscribe()

                class Stop(Exception):
                    pass

                def stop_half_way(sent, total):
                    if sent > total / 2:
                        raise Stop

                with self.assertRaises(Stop):
                    await phone.loader.install(1, device.image, stop_half_way)
                await phone.disconnect()
                await phone.connect()
                await phone.subscribe()
                self.assertEqual([app.installed for app in await phone.loader.list()], [True, False, False])


if __name__ == "__main__":
    unittest.main()
