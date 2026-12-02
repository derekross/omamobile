# SPDX-License-Identifier: MIT
"""omamobile-mobile-network (the Mobile network page's backend) against
made-up sitd states and settings: the view it prints, "No modem" without
the stack, and that changes go to the right commands. Run by test/all."""
import importlib.machinery
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
TOOL = HERE.parent / 'bin' / 'omamobile-mobile-network'
loader = importlib.machinery.SourceFileLoader('omamobile_mobile_network', str(TOOL))
spec = importlib.util.spec_from_loader('omamobile_mobile_network', loader)
mn = importlib.util.module_from_spec(spec)
loader.exec_module(mn)

CONF = dict(apn='auto', attach_apn='auto', roaming=True)


def state(**modem):
    base = dict(stage='running', registration='home', tech='LTE', operator='Example', plmn='00101',
                operator_name='Example', voice=True, sms=True, data=True,
                sim=dict(state='ready', pin_retries=3, puk_retries=10, pin_lock='off'),
                apn=dict(value='internet.example', source='carrier-database', attach='internet.example',
                         attach_source='same'), data_available=True)
    base.update(modem)
    return dict(modem=base, calls=[], sms=dict(unread=0))


class Describe(unittest.TestCase):
    def test_registered(self):
        v = mn.describe(True, state(), CONF, True)
        self.assertEqual((v['carrier'], v['registration'], v['tech'], v['signal']), ('Example', 'home', 'LTE', -1))
        self.assertEqual(v['data'], dict(enabled=True, up=True, available=True))
        self.assertEqual(v['apn'], dict(in_use='internet.example', source='carrier-database', configured='auto',
                                        attach_in_use='internet.example', attach_source='same',
                                        attach_configured='auto'))
        self.assertEqual(v['sim'], dict(state='ready', pin_lock='off'))
        self.assertEqual(v['roaming'], dict(now=False, allowed=True))

    def test_no_stack_and_not_running(self):
        self.assertFalse(mn.describe(False, None, CONF, False)['installed'])
        v = mn.describe(True, None, CONF, False)
        self.assertEqual((v['installed'], v['running']), (True, False))

    def test_signal_from_modemmanager_only_when_recent(self):
        self.assertEqual(mn.describe(True, state(), CONF, True, dict(SignalQuality=(70, True)))['signal'], 70)
        self.assertEqual(mn.describe(True, state(), CONF, True, dict(SignalQuality=(70, False)))['signal'], -1)

    def test_unregistered_shows_no_carrier_and_no_apn_means_unavailable(self):
        v = mn.describe(True, state(registration='searching', data=False, data_available=False,
                                    apn=dict(value='', source='none')), dict(apn='auto', attach_apn='auto', roaming=False), False)
        self.assertEqual((v['carrier'], v['tech'], v['data']['available'], v['roaming']['allowed']),
                         ('', '', False, False))

    def test_modem_switch(self):
        self.assertIsNone(mn.describe(True, None, CONF, False)['modem'])
        sw = dict(available=True, enabled=False, running=True, started=True, provisioned=True,
                  sleep_blocked=True, restart_needed=True, extra='x')
        want = dict(sw)
        del want['extra']
        self.assertEqual(mn.describe(True, state(), CONF, True, switch=sw)['modem'], want)
        # An older helper without "available": the page hides the switch.
        self.assertFalse(mn.describe(True, state(), CONF, True, switch=dict(enabled=True))['modem']['available'])

    def test_no_identifiers_in_the_view(self):
        text = json.dumps(mn.describe(True, state(), CONF, True))
        self.assertNotIn('00101', text)
        self.assertNotIn('retries', text)


class Cli(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        d = Path(self.dir.name)
        (d / 'run').mkdir()
        (d / 'bin').mkdir()
        self.log = d / 'log'
        for name in ('systemctl', 'pkexec', 'omamobile-sit'):
            fake = d / 'bin' / name
            fake.write_text(f'#!/bin/sh\necho "{name} $*" >> "{self.log}"\n'
                            + ('exit 1\n' if name == 'systemctl' else ''))
            fake.chmod(0o755)
        self.helper = d / 'omamobile-sit-config'
        self.helper.write_text('#!/bin/sh\n')
        self.helper.chmod(0o755)
        (d / 'modem-sit.conf').write_text('[network]\napn = internet.example\n[data]\nroaming = no\n')
        self.switch = d / 'omamobile-modem-switch'
        self.switch.write_text('#!/bin/sh\n[ "$1" = status ] && echo \'{"available": true, "enabled": false, '
                               '"running": false, "started": false, "provisioned": true, "sleep_blocked": false, '
                               '"restart_needed": false}\'\n')
        self.switch.chmod(0o755)
        self.env = dict(os.environ, OMAMOBILE_SIT_RUN=str(d / 'run'), OMAMOBILE_SIT_CONFIG=str(d / 'modem-sit.conf'),
                        OMAMOBILE_SIT_CONFIG_HELPER=str(self.helper), OMAMOBILE_MM='none',
                        OMAMOBILE_MODEM_SWITCH=str(self.switch), PATH=str(d / 'bin'))
        self.d = d

    def tearDown(self):
        self.dir.cleanup()

    def run_tool(self, *args):
        return subprocess.run([sys.executable, str(TOOL), *args], env=self.env, capture_output=True,
                              text=True, timeout=20)

    def test_status(self):
        (self.d / 'run' / 'state.json').write_text(json.dumps(state()))
        v = json.loads(self.run_tool('status').stdout)
        self.assertEqual((v['installed'], v['running'], v['data']['enabled']), (True, True, False))
        self.assertEqual((v['apn']['configured'], v['roaming']['allowed']), ('internet.example', False))
        self.assertEqual((v['modem']['enabled'], v['modem']['provisioned']), (False, True))
        self.switch.unlink()
        self.assertIsNone(json.loads(self.run_tool('status').stdout)['modem'])

    def test_not_installed(self):
        self.helper.unlink()
        v = json.loads(self.run_tool('status').stdout)
        self.assertFalse(v['installed'])

    def test_changes(self):
        if os.geteuid() == 0:
            self.skipTest('runs the helper directly as root')
        self.run_tool('data', 'on')
        self.run_tool('roaming', 'off')
        self.run_tool('apn', 'internet.example')
        self.run_tool('attach-apn', 'ims')
        self.run_tool('modem', 'off')
        self.run_tool('modem', 'on')
        self.assertEqual(self.log.read_text().splitlines(), [
            'omamobile-sit data on',
            f'pkexec {self.helper} set roaming off',
            f'pkexec {self.helper} set apn internet.example',
            f'pkexec {self.helper} set attach_apn ims',
            f'pkexec {self.switch} off',
            f'pkexec {self.switch} on'])
        self.assertEqual(self.run_tool('data', 'maybe').returncode, 2)
        self.assertEqual(self.run_tool('modem', 'restart').returncode, 2)


class DescribeMm(unittest.TestCase):
    def mm(self, **over):
        base = dict(State=10, StateFailedReason=0, AccessTechnologies=(1 << 14), UnlockRequired=1,
                    Sim='/', SimOperatorName='', RegistrationState=1, OperatorName='Example',
                    OperatorCode='00101', PrimaryPort='wwan0qmi0', SignalQuality=(70, True))
        base.update(over)
        return base

    def test_registered_lte(self):
        v = mn.describe_mm(self.mm(), {'device': 'wwan0qmi0', 'active': True, 'apn': ''})
        self.assertEqual((v['installed'], v['running'], v['stage']), (True, True, 'running'))
        self.assertEqual((v['carrier'], v['registration'], v['tech'], v['signal']), ('Example', 'home', 'LTE', 70))
        self.assertEqual(v['sim'], dict(state='ready', pin_lock='off'))
        self.assertEqual(v['data'], dict(enabled=True, up=False, available=True))
        self.assertEqual(v['roaming'], dict(now=False, allowed=True))
        self.assertEqual(v['apn']['source'], 'auto')
        self.assertEqual(v['apn']['configured'], 'auto')

    def test_roaming(self):
        v = mn.describe_mm(self.mm(RegistrationState=5), {'active': False, 'home_only': True})
        self.assertEqual((v['registration'], v['roaming']['now']), ('roaming', True))
        self.assertEqual(v['roaming']['allowed'], False)

    def test_sim_locked(self):
        v = mn.describe_mm(self.mm(State=2, UnlockRequired=2, RegistrationState=0), {})
        self.assertEqual(v['stage'], 'locked')
        self.assertEqual(v['sim'], dict(state='locked', pin_lock='on'))
        self.assertEqual(v['carrier'], '')

    def test_no_sim(self):
        v = mn.describe_mm(self.mm(StateFailedReason=2, State=-1, RegistrationState=0), {})
        self.assertEqual(v['sim'], dict(state='absent', pin_lock='off'))
        self.assertEqual(v['stage'], 'running')

    def test_connected_data(self):
        v = mn.describe_mm(self.mm(State=11), {'active': True})
        self.assertEqual(v['data'], dict(enabled=True, up=True, available=True))

    def test_apn_configured(self):
        v = mn.describe_mm(self.mm(), {'device': 'wwan0qmi0', 'active': True, 'apn': 'internet.example'})
        self.assertEqual(v['apn']['in_use'], 'internet.example')
        self.assertEqual(v['apn']['source'], 'configured')
        self.assertEqual(v['apn']['configured'], 'internet.example')

    def test_numeric_carrier_code_stays_out(self):
        v = mn.describe_mm(self.mm(OperatorName='00101'), {})
        self.assertEqual(v['carrier'], '')

    def test_signal_not_recent_is_minus_one(self):
        v = mn.describe_mm(self.mm(SignalQuality=(70, False)), {})
        self.assertEqual(v['signal'], -1)

if __name__ == '__main__':
    unittest.main()
