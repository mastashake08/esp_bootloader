"""Runs the Python client against the C++ protocol, over a link that loses packets."""

import asyncio
import random
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parents[2] / "tools"))
from app_loader import AppLoader, LoaderError  # noqa: E402

BRIDGE = sys.argv.pop(1)


def fnv1a(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


class BridgeLink:
    def __init__(self, max_write, loss, seed=1):
        self.max_write = max_write
        self._loss = loss
        self._random = random.Random(seed)
        self._hash = asyncio.Queue()
        self.loader = AppLoader(self)
        self.loader.PROGRESS_TIMEOUT = 0.05

    async def __aenter__(self):
        self._process = await asyncio.create_subprocess_exec(
            BRIDGE, stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE
        )
        self._reader = asyncio.create_task(self._read())
        return self

    async def __aexit__(self, *_):
        self._process.stdin.close()
        assert await self._process.wait() == 0
        await self._reader

    async def _read(self):
        try:
            while True:
                kind, length = struct.unpack("<cH", await self._process.stdout.readexactly(3))
                body = await self._process.stdout.readexactly(length)
                if kind == b"H":
                    self._hash.put_nowait(struct.unpack("<I", body)[0])
                # Acknowledgements and gap reports may be lost as well.
                elif body[0] not in (0x83, 0x84) or self._random.random() >= self._loss:
                    self.loader.on_status(body)
        except asyncio.IncompleteReadError:
            pass

    async def _write(self, kind, data):
        self._process.stdin.write(struct.pack("<cH", kind, len(data)) + data)
        await self._process.stdin.drain()

    async def write_control(self, data):
        await self._write(b"C", data)

    async def write_data(self, data):
        assert len(data) <= self.max_write
        if self._random.random() >= self._loss:
            await self._write(b"D", data)

    async def installed_hash(self):
        await self._write(b"H", b"")
        return await self._hash.get()


class ClientTest(unittest.IsolatedAsyncioTestCase):
    IMAGE = b"\xe9" + random.Random(0).randbytes(99_999)

    async def test_install(self):
        for max_write, loss in ((512, 0), (20, 0), (244, 0.02), (512, 0.1)):
            with self.subTest(max_write=max_write, loss=loss):
                async with BridgeLink(max_write, loss) as link:
                    await link.loader.install(1, self.IMAGE)
                    self.assertEqual(await link.installed_hash(), fnv1a(self.IMAGE))
                    apps = await link.loader.list()
                    self.assertEqual([app.installed for app in apps], [True, True, False])
                    self.assertEqual((apps[1].name, apps[1].version), ("app1", "1.0"))
                    await link.loader.launch(1)

    async def test_errors(self):
        async with BridgeLink(512, 0) as link:
            with self.assertRaisesRegex(LoaderError, "not an ESP app image"):
                await link.loader.install(1, b"hello")
            with self.assertRaisesRegex(LoaderError, "0x103"):
                await link.loader.install(0, self.IMAGE)
            with self.assertRaisesRegex(LoaderError, "larger than the slot"):
                await link.loader.install(1, self.IMAGE * 3)
            with self.assertRaisesRegex(LoaderError, "no such slot"):
                await link.loader.remove(9)

    async def test_gives_up(self):
        async with BridgeLink(512, 1) as link:
            with self.assertRaisesRegex(LoaderError, "stopped responding"):
                await link.loader.install(1, self.IMAGE)


if __name__ == "__main__":
    unittest.main()
