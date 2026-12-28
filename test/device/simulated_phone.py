"""A simulated radio and phone: the device under test is reached over HCI, the way a real controller would be."""

import asyncio
import collections
import struct

from bumble.controller import Controller
from bumble.device import Device, Peer
from bumble.hci import (
    HCI_COMMAND_STATUS_PENDING,
    Address,
    HCI_AclDataPacket,
    HCI_Read_Remote_Version_Information_Complete_Event,
)
from bumble.host import Host
from bumble.link import LocalLink
from bumble.pairing import PairingConfig, PairingDelegate
from bumble.transport import open_transport

from app_loader import CONTROL_UUID, DATA_UUID, SERVICE_UUID, STATUS_UUID, AppLoader


class DeviceRadio(Controller):
    """Bumble's controller, plus what a real one does and NimBLE depends on.

    It splits data to fit the buffers that the host announced, and never has more packets outstanding than
    the host has room for. It also answers the version request that NimBLE sends on every connection.
    """

    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self._buffer_size = 27
        self._credits = self._total_credits = 0
        self._waiting = collections.deque()

    def on_hci_host_buffer_size_command(self, command):
        self._buffer_size = command.host_acl_data_packet_length
        self._credits = self._total_credits = command.host_total_num_acl_data_packets
        return super().on_hci_host_buffer_size_command(command)

    def on_hci_host_number_of_completed_packets_command(self, command):
        # One connection per command: a count byte, the handle and the number of packets.
        self._credits += struct.unpack_from("<BHH", command.parameters)[2]
        self._send_waiting()

    def on_hci_read_remote_version_information_command(self, command):
        self._send_hci_command_status(HCI_COMMAND_STATUS_PENDING, command.op_code)
        self.send_hci_packet(
            HCI_Read_Remote_Version_Information_Complete_Event(
                status=0, connection_handle=command.connection_handle, version=12, manufacturer_name=0xFFFF, subversion=0
            )
        )

    def on_le_disconnected(self, connection, reason):
        # The host discards what it had, and does not report those packets as completed.
        self._waiting.clear()
        self._credits = self._total_credits
        super().on_le_disconnected(connection, reason)

    def send_hci_packet(self, packet):
        if not isinstance(packet, HCI_AclDataPacket):
            super().send_hci_packet(packet)
            return
        for start in range(0, len(packet.data), self._buffer_size):
            part = packet.data[start : start + self._buffer_size]
            boundary = packet.pb_flag if start == 0 else 1  # 1 marks a continuation
            self._waiting.append(HCI_AclDataPacket(packet.connection_handle, boundary, 0, len(part), part))
        self._send_waiting()

    def _send_waiting(self):
        while self._waiting and self._credits > 0:
            self._credits -= 1
            super().send_hci_packet(self._waiting.popleft())


class PinEntry(PairingDelegate):
    def __init__(self, get_pin):
        super().__init__(PairingDelegate.KEYBOARD_INPUT_ONLY)
        self._get_pin = get_pin

    async def get_number(self):
        return await self._get_pin()


class SimulatedPhone:
    """Connects to the device and offers the link that AppLoader needs."""

    def __init__(self, hci_socket, get_pin=None):
        self._hci_socket = hci_socket
        self._get_pin = get_pin
        self.loader = AppLoader(self)

    async def __aenter__(self):
        self._transport = await open_transport(f"unix:{self._hci_socket}")
        link = LocalLink()
        self._device_radio = DeviceRadio("esp32", self._transport.source, self._transport.sink, link)
        radio = Controller("phone", link=link)
        self._phone = Device("phone", address=Address("F0:F1:F2:F3:F4:F5"), host=Host(radio, radio))
        if self._get_pin is not None:
            self._phone.pairing_config_factory = lambda _: PairingConfig(
                sc=True, mitm=True, bonding=False, delegate=PinEntry(self._get_pin)
            )
        await self._phone.power_on()
        return self

    async def __aexit__(self, *_):
        await self._transport.close()

    async def connect(self):
        found = asyncio.get_running_loop().create_future()

        def on_advertisement(advertisement):
            if SERVICE_UUID.replace("-", "").upper() in str(advertisement.data).replace("-", "").upper():
                if not found.done():
                    found.set_result(advertisement.address)

        self._phone.on("advertisement", on_advertisement)
        await self._phone.start_scanning()
        address = await asyncio.wait_for(found, 20)
        await self._phone.stop_scanning()
        self.connection = await self._phone.connect(address)
        self.peer = Peer(self.connection)
        self.max_write = min(await self.peer.request_mtu(517) - 3, 512)
        await self.peer.discover_services()
        await self.peer.discover_characteristics()
        self._control, self._data, self._status = (
            self.peer.get_characteristics_by_uuid(uuid)[0] for uuid in (CONTROL_UUID, DATA_UUID, STATUS_UUID)
        )

    async def pair(self):
        await self.connection.pair()

    async def subscribe(self):
        await self.peer.subscribe(self._status, self.loader.on_status)

    async def disconnect(self):
        await self.connection.disconnect()

    async def write_control(self, data):
        await self.peer.write_value(self._control, data, with_response=True)

    async def write_data(self, data):
        await self.peer.write_value(self._data, data, with_response=False)
        # About as fast as a real connection. The serial port to the device has no flow control.
        await asyncio.sleep(0.01)
