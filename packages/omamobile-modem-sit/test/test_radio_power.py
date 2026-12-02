# SPDX-License-Identifier: MIT
import configparser
import env  # noqa: F401 (private paths before imports)
import os
import struct
import unittest
from unittest.mock import Mock, patch
import bringup
import data_call
import paths
import radio_power
import sit
from sit import ModemError

ESIM, PHYSICAL = paths.SIM_CHANNELS['esim'], paths.SIM_CHANNELS['physical']
SETTINGS = paths.config('/nonexistent')
SETTINGS['network']['apn'] = 'internet.example'
SETTINGS['network']['attach_apn'] = 'internet.example'


def client(device=ESIM, radio=b'\x00\x00\x00\x00'):
    c = Mock()
    c.device = device
    c.request.return_value = radio
    return c


class RadioPowerTests(unittest.TestCase):
    def test_only_the_esim_channel_is_the_second_stack(self):
        self.assertTrue(radio_power.second_stack(client(ESIM)))
        self.assertFalse(radio_power.second_stack(client(PHYSICAL)))
        self.assertFalse(radio_power.second_stack(Mock()))  # no device string: the first stack
        self.assertEqual((radio_power.stack(client(ESIM)), radio_power.stack(client(PHYSICAL))), (1, 0))

    def test_state_reads_get_radio_power(self):
        for value, level in ((10, 1), (2, 1), (0, 0), (1, 0), (3, 0), (4, None)):
            c = client(radio=struct.pack('<I', value))
            self.assertEqual(radio_power.state(c), level, value)
            c.request.assert_called_once_with(0x0801)
        self.assertIsNone(radio_power.state(client(radio=b'\x0a')))

    def test_switch_sends_set_radio_power_on_its_own_stack(self):
        c = client()
        radio_power.switch(c, True)
        radio_power.switch(c, False)
        self.assertEqual([call.args[:2] for call in c.request.call_args_list],
                         [(0x0800, struct.pack('<IBB', 2, 0, 0)), (0x0800, struct.pack('<IBB', 1, 0, 0))])

    def test_prefer_data_through_the_first_stack_then_its_own(self):
        c = client()
        with patch('builtins.print'):
            radio_power.prefer_data(c)
        c.side_request.assert_called_once_with(PHYSICAL, 0x0740, b'\x01', timeout=60)
        c.request.assert_called_once_with(0x0740, b'\x01', timeout=60)

    def test_prefer_data_goes_on_when_the_first_stack_does_not_answer(self):
        for error in (TimeoutError('SIT SET_PREFERRED_DATA_MODEM'), ModemError(6, b'')):
            c = client()
            c.side_request.side_effect = error
            with patch('builtins.print'):
                radio_power.prefer_data(c)
            c.request.assert_called_once_with(0x0740, b'\x01', timeout=60)
        c = client()
        c.request.side_effect = TimeoutError('own stack')
        with patch('builtins.print'), self.assertRaises(TimeoutError):
            radio_power.prefer_data(c)

    def test_mobile_data_state_carries_the_roaming_flag(self):
        for roaming, payload in ((True, b'\x01\x01'), (False, b'\x01\x00')):
            c = Mock()
            c.request.side_effect = lambda ident, *a, **k: b'\x01'
            with patch('builtins.print'):
                data_call.allow_data(c, roaming)
            self.assertIn(((0x0625, payload),), [call[:1] for call in c.request.call_args_list])

    def test_the_modem_roams_with_data_only_when_asked(self):
        import configparser
        for values, expected in (({}, False), ({'modem_roaming': 'yes'}, True),
                                 ({'modem_roaming': 'yes', 'roaming': 'no'}, False),
                                 ({'roaming': 'yes'}, False)):
            settings = configparser.ConfigParser()
            settings.read_dict({'data': {'roaming': 'yes', 'modem_roaming': 'no', **values}})
            self.assertIs(data_call.modem_roaming(settings), expected, values)


class SideRequestTests(unittest.TestCase):
    def owner(self):
        owner = object.__new__(sit.Sit)
        owner.token = 5
        return owner

    def test_the_lists_apply_on_the_side_channel(self):
        with patch.object(sit, 'open_channel', side_effect=lambda d: os.open(os.devnull, os.O_RDWR)) as opened:
            with self.assertRaises(ValueError):
                self.owner().side_request(PHYSICAL, 0x4600, b'\x00')  # the manifest: never by this path
            with self.assertRaises(ValueError):
                self.owner().side_request(PHYSICAL, 0x0208)          # SIM_IO
        self.assertEqual(opened.call_count, 2)

    def test_a_side_reply_is_read_on_its_channel(self):
        r, w = os.pipe()
        written = []
        real_write = os.write

        def fake_write(fd, data):
            written.append(bytes(data))
            token = struct.unpack_from('<I', data, 6)[0]
            real_write(w, struct.pack('<BBHHIBB', 1, 0, 0x0740, 12, token, 0, 0))
            return len(data)
        with patch.object(sit, 'open_channel', return_value=r), patch.object(sit.os, 'write', side_effect=fake_write), \
                patch('builtins.print'):
            self.assertEqual(self.owner().side_request(PHYSICAL, 0x0740, b'\x01'), b'')
        os.close(w)
        self.assertEqual(struct.unpack_from('<H', written[0], 2)[0], 0x0740)
        with self.assertRaises(OSError):
            os.fstat(r)  # closed after the request


class SecondStackStartTests(unittest.TestCase):
    """On the eSIM's stack: the radio by SIT power, never AT+CFUN; the
    manifest sent unasked and the data stack set before the attach
    settings; radio on once."""

    def run_start(self, level, settings=SETTINGS):
        order = []
        service = Mock()
        service.client.device = ESIM
        service.client.request.side_effect = lambda ident, *a, **k: (
            order.append('reg') or bytes([5, 0, 0, 14]))
        service.answer_carrier_request.side_effect = lambda unasked=False: order.append(
            'manifest' if unasked else 'manifest-asked')

        def wait(svc, predicate, seconds, stopped):
            if seconds == settings['network'].getint('sim_timeout'):
                return
            while not predicate():
                pass

        def note(name):
            return lambda *a, **k: order.append(name)
        patches = [patch.object(bringup, 'wait_for', wait),
                   patch.object(bringup, 'radio_state', side_effect=AssertionError('AT+CFUN? on the second stack')),
                   patch.object(bringup, 'radio', side_effect=AssertionError('AT+CFUN on the second stack')),
                   patch.object(radio_power, 'state', side_effect=lambda c: order.append('state') or level),
                   patch.object(radio_power, 'switch', side_effect=lambda c, on: order.append('on' if on else 'off')),
                   patch.object(radio_power, 'prefer_data', side_effect=note('dds')),
                   patch.object(bringup, 'initial_attach', side_effect=note('attach')),
                   patch.object(bringup, 'provision_profiles', side_effect=note('profiles')),
                   patch.object(bringup, 'nr_mode', side_effect=note('nr')),
                   patch.object(bringup, 'data_snapshot'),
                   patch.object(bringup, 'activate', side_effect=lambda *a, **k: order.append(
                       'data roaming' if k.get('roaming') else 'data') or (_ for _ in ()).throw(TimeoutError('stop'))),
                   patch('builtins.print')]
        for item in patches:
            item.start()
        try:
            with self.assertRaises(TimeoutError):
                bringup.start(service, settings)
        finally:
            for item in reversed(patches):
                item.stop()
        return order

    def test_radio_off_manifest_and_data_stack_first_then_sit_radio_on(self):
        order = self.run_start(0)
        self.assertEqual(order[:8], ['state', 'manifest', 'dds', 'attach', 'profiles', 'nr', 'on', 'reg'])
        self.assertEqual(order.count('on'), 1)
        self.assertIn('data', order, 'the modem is not told it may roam with data by default')
        settings = configparser.ConfigParser()
        settings.read_dict({s: dict(SETTINGS[s]) for s in SETTINGS.sections()})
        settings['data']['modem_roaming'] = 'yes'
        self.assertIn('data roaming', self.run_start(0, settings))

    def test_radio_already_on_sends_no_manifest_and_no_switch(self):
        order = self.run_start(1)
        self.assertEqual(order[:5], ['state', 'dds', 'attach', 'profiles', 'nr'])
        self.assertNotIn('manifest', order)
        self.assertNotIn('on', order)

    def test_unreadable_state_switches_the_stack_off_first(self):
        order = self.run_start(None)
        self.assertEqual(order[:4], ['state', 'off', 'manifest', 'dds'])

    def test_data_roaming_off_reaches_the_bearer_setup(self):
        settings = paths.config('/nonexistent')
        settings['network']['apn'] = 'internet.example'
        settings['data']['roaming'] = 'no'
        order = self.run_start(0, settings)
        self.assertIn('data', order)
        self.assertNotIn('data roaming', order)


if __name__ == '__main__':
    unittest.main()
