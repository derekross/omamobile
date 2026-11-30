# SPDX-License-Identifier: MIT
"""Radio power and the data stack for the service's SIT channel.

The first stack (umts_ipc0, the physical SIM slot) switches its radio with
AT+CFUN on the router channel (at.py), the order that registered the 7 Pro
and the 9a. AT+CFUN reaches the first stack only, so the second stack
(umts_ipc1, the Pixel 10a's eSIM) switches with SET_RADIO_POWER on its own
channel, and the modem is told that stack carries data
(SET_PREFERRED_DATA_MODEM, through the first stack and on the second, as
stock's RIL sends it): the order that registered the 10a's eSIM and carried
its data (device/stallion/MODEM-PLAN.md M6.1).
"""
import struct

import paths
from sit import ModemError

# GET_RADIO_POWER's state: 10 (and 2) on; 0, 1 and 3 off; 4 unavailable.
ON, OFF = (2, 10), (0, 1, 3)


def second_stack(client):
    """Whether the client's channel is the second stack's (the eSIM's)."""
    device = getattr(client, 'device', None)
    return isinstance(device, str) and device == paths.SIM_CHANNELS['esim'] \
        and device != paths.SIM_CHANNELS['physical']


def stack(client):
    return 1 if second_stack(client) else 0


def state(client):
    """The stack's radio as AT+CFUN? reports it: 1 on, 0 off, None when
    the modem reports it unavailable or the answer can't be read."""
    payload = client.request(0x0801)
    if len(payload) != 4:
        return None
    value = struct.unpack('<I', payload)[0]
    return 1 if value in ON else 0 if value in OFF else None


def switch(client, enabled):
    """SET_RADIO_POWER on the client's own stack: 2 on, 1 off."""
    client.request(0x0800, struct.pack('<IBB', 2 if enabled else 1, 0, 0), timeout=30)


def prefer_data(client):
    """SET_PREFERRED_DATA_MODEM: this stack carries data, sent through the
    first stack (where the modem's stack-wide settings go) and on the
    client's own."""
    choice = bytes([stack(client)])
    try:
        client.side_request(paths.SIM_CHANNELS['physical'], 0x0740, choice, timeout=60)
    except (ModemError, TimeoutError) as error:
        # Once seen to time out there while the modem remapped its slots:
        # the stack's own request below still decides.
        print('Preferred data modem through the first stack not confirmed:', error, flush=True)
    client.request(0x0740, choice, timeout=60)
    print('Preferred data modem: stack', choice[0], flush=True)
