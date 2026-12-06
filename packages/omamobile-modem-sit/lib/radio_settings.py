# SPDX-License-Identifier: MIT
"""Saved, reversible radio settings; the originals are kept in RAM only."""
import struct

from data_call import private_write
from paths import RUN

SAVED_USAGE = RUN / 'original-usage-setting.bin'
SAVED_NR = RUN / 'original-nr-mode.bin'
# [network] nr = nsa: NR mode 1, the value stock's RIL left on a Videotron
# SIM (the CP's trace: AP_NR_CONFIG(1), NR_CONFIG(1); its own default is
# 0x11), with EN-DC as stock turns it on (nsa_radio_on).
NR_MODE_NSA = 1
# SET_ENDC_MODE as stock's BuildSetEndcMode(1) builds it: mode 1, then
# Immediate_Scg_rel 0 (the CP's default is 1: an SCG released at once).
ENDC_MODE_ON = b'\x01\x00'
# SET_ALLOW_NETWORK as stock sent it (the CP's trace: ApBitMode 0x401F8):
# EDGE, the HSPA family, LTE, LTE-CA and NR.
NSA_ALLOWED_RATS = 0x000401f8
# SET_RADIO_POWER as stock's BuildRadioPower(on, 0, 0): u32 state (2 on,
# 1 off), then the two emergency-call bytes.
RADIO_POWER_ON = struct.pack('<IBB', 2, 0, 0)


def nr_mode(client, restore=False, mode=0):
    # SET_NR_MODE: one byte; GET_NR_MODE returns it. On this phone,
    # changing 3 to 0 returned NR (RAT 21) to LTE (RAT 14) and recovered
    # actual DNS/HTTPS traffic. Preserve the opaque original byte.
    current = client.request(0x0749)
    if len(current) != 1:
        raise RuntimeError('unexpected NR mode response')
    if restore:
        target = SAVED_NR.read_bytes()
        if len(target) != 1:
            raise RuntimeError('invalid saved NR mode')
    else:
        if SAVED_NR.exists():
            # An earlier start-up on this CP (sitd started again in the same
            # boot) already set this mode and kept the original: nothing to do.
            if current == bytes([mode]):
                print(f'verified NR mode {mode} (set by an earlier start-up this boot)', flush=True)
                return
            raise RuntimeError('NR experiment already active')
        private_write(SAVED_NR, current)
        target = bytes([mode])
    client.request(0x0748, target, timeout=30)
    if client.request(0x0749) != target:
        raise RuntimeError('NR mode did not reach requested value')
    if restore:
        SAVED_NR.unlink()
    print('verified NR mode', target[0], flush=True)


def nsa_radio_on(client):
    """[network] nr = nsa, after the carrier config and before registration:
    EN-DC mode 1, the allowed RATs, then the radio on through SIT, in stock's
    order. The radio itself goes on with AT+CFUN (at.py), but until a SIT
    SET_RADIO_POWER the CP only stores network settings ("Save new mode
    before SET_RADIO_POWER", SET_ENDC_MODE logged InitialSend[0]): then the
    attach carries no EN-DC (DCNR 0) and the anchor cell's 5G is never used.
    Sent before the carrier config is applied, it starts the CP in
    emergency AUTO mode, with the same result. SET_ENDC_MODE before the
    radio power is only stored (InitialSend[0]); the one after it is
    applied (InitialSend[1], "Requested ENDC mode 1, Current 1"), still
    before the attach."""
    client.request(0x073d, ENDC_MODE_ON, timeout=30)
    client.request(0x074f, struct.pack('<I', NSA_ALLOWED_RATS), timeout=30)
    client.request(0x0800, RADIO_POWER_ON, timeout=30)
    client.request(0x073d, ENDC_MODE_ON, timeout=30)
    print('NSA: EN-DC mode 1, allowed RATs 0x%x, SIT radio power on' % NSA_ALLOWED_RATS, flush=True)


def usage_setting(client, restore=False):
    # Stock usage-setting handler accepts 1/2 unchanged; the builder sends
    # a u32. Android's UsageSetting defines voice=1, data=2.
    current = client.request(0x0957)
    valid = (struct.pack('<I', 1), struct.pack('<I', 2))
    if current not in valid:
        raise RuntimeError('unexpected usage setting')
    if restore:
        target = SAVED_USAGE.read_bytes()
        if target not in valid:
            raise RuntimeError('invalid saved usage setting')
    else:
        if SAVED_USAGE.exists():
            raise RuntimeError('usage experiment already active')
        private_write(SAVED_USAGE, current)
        target = valid[1]
    client.request(0x0956, target)
    if client.request(0x0957) != target:
        raise RuntimeError('usage setting did not reach requested value')
    if restore:
        SAVED_USAGE.unlink()
    print('verified usage setting', struct.unpack('<I', target)[0], flush=True)
