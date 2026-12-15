# SPDX-License-Identifier: MIT
"""Tests for omamobile-call-audio (org.mobian_project.CallAudio -> sitd)."""
import os
import subprocess
import sys
import tempfile
import time
import unittest

from gi.repository import Gio, GLib

import env

CALL_AUDIO_BIN = os.path.abspath(os.path.join(env.HERE, '..', 'bin', 'omamobile-call-audio'))
BUS_NAME = 'org.mobian_project.CallAudio'
OBJECT_PATH = '/org/mobian_project/CallAudio'
INTERFACE = 'org.mobian_project.CallAudio'


class CallAudioBridgeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix='call-audio-')
        self.bus = env.PrivateBus(self.tmp)
        self.sitd = env.FakeSitd(os.path.join(self.tmp, 'sitd.sock'))
        status = env.registered_status()
        status['audio'] = dict(available=True, running=True, mute=False,
                               speaker=False, speaker_available=True, error='')
        self.sitd.status = status
        self.proc = subprocess.Popen(
            [sys.executable, CALL_AUDIO_BIN, '--socket', self.sitd.path,
             '--bus-address', self.bus.address],
            cwd=self.tmp, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                raise RuntimeError('omamobile-call-audio exited early:\n' + self.proc.stdout.read())
            owners = self.bus.connection.call_sync(
                'org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
                'NameHasOwner', GLib.Variant('(s)', (BUS_NAME,)),
                GLib.VariantType('(b)'), Gio.DBusCallFlags.NONE, 2000, None).unpack()[0]
            if owners:
                break
            time.sleep(0.02)
        else:
            raise RuntimeError('omamobile-call-audio did not claim bus name')

    def tearDown(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        if self.proc.stdout:
            self.proc.stdout.close()
        if self.sitd:
            self.sitd.stop()
        self.bus.close()
        env.shutil.rmtree(self.tmp, ignore_errors=True)

    def call(self, method, sig, *args):
        return self.bus.connection.call_sync(
            BUS_NAME, OBJECT_PATH, INTERFACE, method,
            GLib.Variant(sig, args), GLib.VariantType('(b)'),
            Gio.DBusCallFlags.NONE, 5000, None).unpack()[0]

    def prop(self, name):
        return self.bus.connection.call_sync(
            BUS_NAME, OBJECT_PATH, 'org.freedesktop.DBus.Properties', 'Get',
            GLib.Variant('(ss)', (INTERFACE, name)), GLib.VariantType('(v)'),
            Gio.DBusCallFlags.NONE, 5000, None).unpack()[0]

    def test_select_mode_speaker_and_mute_forward_to_sitd(self):
        self.assertTrue(self.call('SelectMode', '(u)', 1))
        self.assertEqual(self.prop('AudioMode'), 1)
        self.assertTrue(self.call('SelectMode', '(u)', 0))
        self.assertEqual(self.prop('AudioMode'), 0)

        for bad_mode in (2, 255):
            with self.assertRaises(GLib.Error) as ctx:
                self.call('SelectMode', '(u)', bad_mode)
            self.assertIn('org.freedesktop.DBus.Error.InvalidArgs', str(ctx.exception))
        self.assertEqual(self.prop('AudioMode'), 0)

        self.sitd.handlers['audio'] = lambda req: dict(
            available=True, running=True,
            mute=req['value'] == 'on' if req['what'] == 'mute' else False,
            speaker=req['value'] == 'on' if req['what'] == 'speaker' else False,
            speaker_available=True, error='')

        self.assertTrue(self.call('EnableSpeaker', '(b)', True))
        self.assertEqual(self.prop('SpeakerState'), 1)
        self.assertTrue(self.call('EnableSpeaker', '(b)', False))
        self.assertEqual(self.prop('SpeakerState'), 0)

        self.assertTrue(self.call('MuteMic', '(b)', True))
        self.assertEqual(self.prop('MicState'), 0)
        self.assertTrue(self.call('MuteMic', '(b)', False))
        self.assertEqual(self.prop('MicState'), 1)

        audio_reqs = [(r['what'], r['value']) for r in self.sitd.requests if r.get('action') == 'audio']
        self.assertEqual(audio_reqs, [
            ('speaker', 'on'), ('speaker', 'off'),
            ('mute', 'on'), ('mute', 'off'),
        ])

    def test_lost_sitd_reports_unknown_255(self):
        self.sitd.stop()
        self.sitd = None
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            if self.prop('SpeakerState') == 255 and self.prop('MicState') == 255:
                break
            time.sleep(0.02)
        self.assertEqual(self.prop('SpeakerState'), 255)
        self.assertEqual(self.prop('MicState'), 255)

    def test_sitd_refusal_returns_false(self):
        def refuse(_req):
            raise env.FakeRefusal('No call audio is running')
        self.sitd.handlers['audio'] = refuse
        self.assertFalse(self.call('EnableSpeaker', '(b)', True))
        self.assertFalse(self.call('MuteMic', '(b)', True))
