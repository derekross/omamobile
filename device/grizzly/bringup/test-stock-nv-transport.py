#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline framing tests for the guarded Grizzly NV USB host."""

from pathlib import Path
from contextlib import ExitStack
import runpy
import socket
import threading
import time
import unittest
from unittest import mock


TRANSPORT = runpy.run_path(str(Path(__file__).with_name("stock-nv-transport.py")))
SYNC_REQUEST = b"NV1 SHA256 __grizzly_sync__\n" * 3
SYNC_REPLY = b"NV1 ERR LABEL\n" * 3


class SerialRecoveryTest(unittest.TestCase):
    def test_discards_stale_binary_reply_before_three_markers(self):
        with ExitStack() as stack:
            host, phone = socket.socketpair()
            stack.enter_context(host)
            stack.enter_context(phone)
            host.setblocking(False)
            observed = []

            def answer():
                request = bytearray()
                while len(request) < len(SYNC_REQUEST):
                    request.extend(phone.recv(len(SYNC_REQUEST) - len(request)))
                observed.append(bytes(request))
                phone.sendall(b"\xff\x00NV1 ERR LABEL\n" * 1024 + b"\x00" + SYNC_REPLY)

            worker = threading.Thread(target=answer)
            worker.start()
            discarded = TRANSPORT["resynchronize_serial"](
                host.fileno(), time.monotonic() + 5)
            worker.join(timeout=5)
            self.assertFalse(worker.is_alive())
            self.assertEqual(observed, [SYNC_REQUEST])
            self.assertGreater(discarded, len(SYNC_REPLY))

    def test_closed_phone_does_not_claim_resynchronization(self):
        with ExitStack() as stack:
            host, phone = socket.socketpair()
            stack.enter_context(host)
            stack.enter_context(phone)
            host.setblocking(False)
            phone.close()
            with self.assertRaises((BrokenPipeError, TRANSPORT["TransportError"])):
                TRANSPORT["resynchronize_serial"](
                    host.fileno(), time.monotonic() + 1)

    def test_backup_waits_for_bounded_serial_recovery(self):
        attempts = 0

        def delayed_recovery(_path, _request):
            nonlocal attempts
            attempts += 1
            if attempts <= 6:
                raise TRANSPORT["TransportError"]("serial recovering")
            return b"recovered"

        backup_request = TRANSPORT["backup_request"]
        with mock.patch.dict(backup_request.__globals__,
                             request_local=delayed_recovery), \
             mock.patch.object(time, "sleep", return_value=None):
            self.assertEqual(backup_request("fake", "READ", "modem_a", 0, 512),
                             b"recovered")
        self.assertEqual(attempts, 7)


if __name__ == "__main__":
    unittest.main()
