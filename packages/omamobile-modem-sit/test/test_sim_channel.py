# SPDX-License-Identifier: MIT
import env  # noqa: F401 (private paths before imports)
import configparser
import contextlib
import io
import os
import unittest
from unittest.mock import patch
import paths
import service

PHYSICAL, ESIM = '/dev/umts_ipc0', '/dev/umts_ipc1'


def settings(sim=None, timeout=4):
    parser = configparser.ConfigParser(interpolation=None)
    parser.read_dict(paths.DEFAULTS)
    parser['network']['sim_timeout'] = str(timeout)
    if sim is not None:
        parser['network']['sim'] = sim
    return parser


class Clock:
    """time.monotonic and time.sleep, with sleep advancing the clock."""
    def __init__(self):
        self.now = 0.0

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class SimChannelTests(unittest.TestCase):
    def choose(self, cfg, states, fixed=False):
        """states: {device: [card state per look]} (the last one repeats)."""
        looks = []
        clock = Clock()

        def card_state(device):
            looks.append(device)
            seq = states.get(device, [None])
            return seq.pop(0) if len(seq) > 1 else seq[0]
        out = io.StringIO()
        with patch.object(service, 'card_state', card_state), \
                patch.object(service.time, 'monotonic', clock.monotonic), \
                patch.object(service.time, 'sleep', clock.sleep), \
                patch.object(paths, 'IPC_FIXED', fixed), \
                patch.dict(paths.SIM_CHANNELS, {'physical': PHYSICAL, 'esim': ESIM}), \
                contextlib.redirect_stdout(out):
            device = service.sim_channel(cfg, poll=1.0, grace=3.0)
        return device, looks, out.getvalue(), clock.now

    def test_default_is_the_physical_slot_without_a_look(self):
        device, looks, out, _ = self.choose(settings(), {})
        self.assertEqual(device, PHYSICAL)
        self.assertEqual(looks, [])
        self.assertIn('physical SIM slot', out)

    def test_esim_setting_takes_the_esim_channel(self):
        device, looks, _, _ = self.choose(settings('esim'), {})
        self.assertEqual((device, looks), (ESIM, []))

    def test_an_environment_channel_wins(self):
        device, looks, _, _ = self.choose(settings('auto'), {}, fixed=True)
        self.assertEqual(device, paths.IPC)
        self.assertEqual(looks, [])

    def test_a_bad_value_is_refused(self):
        with self.assertRaises(RuntimeError):
            self.choose(settings('both'), {})

    def test_auto_takes_a_present_physical_card_first(self):
        device, looks, _, _ = self.choose(settings('auto'), {PHYSICAL: [1], ESIM: [1]})
        self.assertEqual(device, PHYSICAL)
        self.assertEqual(looks, [PHYSICAL])

    def test_auto_takes_the_esim_after_the_grace_with_no_physical_card(self):
        device, _, out, now = self.choose(settings('auto', timeout=60), {PHYSICAL: [0], ESIM: [1]})
        self.assertEqual(device, ESIM)
        self.assertGreaterEqual(now, 3.0)
        self.assertIn('the eSIM', out)

    def test_auto_waits_for_a_late_physical_card_within_the_grace(self):
        device, _, _, _ = self.choose(settings('auto', timeout=60), {PHYSICAL: [0, 0, 1], ESIM: [1]})
        self.assertEqual(device, PHYSICAL)

    def test_auto_takes_the_esim_at_once_without_a_physical_channel(self):
        device, _, _, now = self.choose(settings('auto'), {PHYSICAL: [None], ESIM: [1]})
        self.assertEqual((device, now), (ESIM, 0.0))

    def test_auto_falls_back_to_the_physical_slot_when_no_card_shows(self):
        device, _, out, now = self.choose(settings('auto', timeout=4), {PHYSICAL: [0], ESIM: [0]})
        self.assertEqual(device, PHYSICAL)
        self.assertGreaterEqual(now, 4.0)
        self.assertIn('no card in either slot', out)

    def test_a_device_default_sets_sim_and_the_owner_wins(self):
        os.makedirs(paths.DEVICE_DEFAULTS, exist_ok=True)
        conf = paths.DEVICE_DEFAULTS / '50-test.conf'
        conf.write_text('[network]\nsim = auto\napn = ignored\n')
        try:
            cfg = paths.config(path=os.path.join(env.TMP, 'absent.conf'))
            self.assertEqual(cfg['network']['sim'], 'auto')
            self.assertEqual(cfg['network']['apn'], 'auto')  # only sim is read from a device file
            owner = os.path.join(env.TMP, 'owner.conf')
            with open(owner, 'w') as f:
                f.write('[network]\nsim = physical\n')
            self.assertEqual(paths.config(path=owner)['network']['sim'], 'physical')
        finally:
            conf.unlink()


if __name__ == '__main__':
    unittest.main()
