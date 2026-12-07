# SPDX-License-Identifier: MIT
import env  # noqa: F401  (paths and sys.path first)
import tempfile
from pathlib import Path
import unittest
from unittest.mock import patch
import radio_settings


class NrModeTests(unittest.TestCase):
    def test_nsa_sets_mode_1_and_keeps_the_original(self):
        class Client:
            value = b'\x11'
            def request(self, ident, payload=b'', **kwargs):
                if ident == 0x0749:
                    return self.value
                self.value = payload
                return b''
        with tempfile.TemporaryDirectory() as directory:
            saved = Path(directory)/'nr'
            with patch.object(radio_settings, 'SAVED_NR', saved), patch('builtins.print'):
                client = Client()
                radio_settings.nr_mode(client, mode=radio_settings.NR_MODE_NSA)
                self.assertEqual(client.value, b'\x01')
                self.assertEqual(saved.read_bytes(), b'\x11')
                # a second start-up this boot finds mode 1 set: read only
                radio_settings.nr_mode(client, mode=radio_settings.NR_MODE_NSA)
                self.assertEqual(client.value, b'\x01')

    def test_nsa_radio_on_is_stocks_order_and_bytes(self):
        sent = []
        class Client:
            def request(self, ident, payload=b'', **kwargs):
                sent.append((ident, payload))
                return b''
        with patch('builtins.print'):
            radio_settings.nsa_radio_on(Client())
        self.assertEqual(sent, [(0x073d, b'\x01\x00'),                    # EN-DC mode 1, no immediate SCG release
                                (0x074f, bytes.fromhex('f8010400')),       # 0x401F8
                                (0x0800, bytes.fromhex('020000000000')),   # radio on, not for an emergency call
                                (0x073d, b'\x01\x00')])                   # applied only after the radio power

    def test_a_second_start_up_this_boot_accepts_mode_0_already_set(self):
        class Client:
            sent = []
            def request(self, ident, payload=b'', **kwargs):
                self.sent.append(ident)
                return b'\0' if ident == 0x0749 else b''
        with tempfile.TemporaryDirectory() as directory:
            saved = Path(directory)/'nr'
            saved.write_bytes(b'\3')
            with patch.object(radio_settings, 'SAVED_NR', saved):
                client = Client()
                radio_settings.nr_mode(client)
                self.assertEqual(client.sent, [0x0749])     # read only, no SET_NR_MODE
                self.assertEqual(saved.read_bytes(), b'\3')  # the original is kept

    def test_saved_original_survives_failure_and_restores_exactly(self):
        class Client:
            value = b'\3'
            fail = True
            def request(self, ident, payload=b'', **kwargs):
                if ident == 0x0749:
                    return self.value
                if self.fail:
                    raise TimeoutError('unknown result')
                self.value = payload
                return b''
        with tempfile.TemporaryDirectory() as directory:
            saved = Path(directory)/'nr'
            with patch.object(radio_settings, 'SAVED_NR', saved):
                client = Client()
                with self.assertRaises(TimeoutError):
                    radio_settings.nr_mode(client)
                self.assertEqual(saved.read_bytes(), b'\3')
                with self.assertRaises(RuntimeError):
                    radio_settings.nr_mode(client)
                client.value = b'\0'
                client.fail = False
                radio_settings.nr_mode(client, restore=True)
                self.assertEqual(client.value, b'\3')
                self.assertFalse(saved.exists())
