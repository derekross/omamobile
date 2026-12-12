# SPDX-License-Identifier: MIT
"""org.mobian_project.CallAudio D-Bus bridge over omamobile-sitd.

Serves the session-bus CallAudio interface expected by omatel-agent, omaphone,
the shell's call card and GNOME Calls:

  - SelectMode(u mode) -> (b success)
  - EnableSpeaker(b enable) -> (b success)
  - MuteMic(b mute) -> (b success)

Read-only properties AudioMode, SpeakerState and MicState track sitd's live
audio status through SitdLink. Nothing here starts the modem or touches audio
hardware directly: sitd remains the sole owner of the AoC call route.
"""
import argparse
import os
import signal

from gi.repository import Gio, GLib

import sitd_link

BUS_NAME = 'org.mobian_project.CallAudio'
OBJECT_PATH = '/org/mobian_project/CallAudio'
INTERFACE = 'org.mobian_project.CallAudio'
DEFAULT_SOCKET = '/run/omamobile-sit/socket'

INTROSPECTION_XML = f'''<node>
  <interface name="{INTERFACE}">
    <method name="SelectMode">
      <arg name="mode" type="u" direction="in"/>
      <arg name="success" type="b" direction="out"/>
    </method>
    <method name="EnableSpeaker">
      <arg name="enable" type="b" direction="in"/>
      <arg name="success" type="b" direction="out"/>
    </method>
    <method name="MuteMic">
      <arg name="mute" type="b" direction="in"/>
      <arg name="success" type="b" direction="out"/>
    </method>
    <property name="AudioMode" type="u" access="read"/>
    <property name="SpeakerState" type="u" access="read"/>
    <property name="MicState" type="u" access="read"/>
  </interface>
</node>'''

STATE_OFF, STATE_ON, STATE_UNKNOWN = 0, 1, 255


class CallAudioService:
    def __init__(self, connection, socket_path):
        self.connection = connection
        self.audio_mode = 0
        self.speaker_state = STATE_UNKNOWN
        self.mic_state = STATE_UNKNOWN
        self.info = Gio.DBusNodeInfo.new_for_xml(INTROSPECTION_XML).interfaces[0]
        self.reg_id = connection.register_object(
            OBJECT_PATH, self.info, self._method_call, self._get_property, None)
        self.link = sitd_link.SitdLink(socket_path, self._on_status, self._on_lost)
        self.link.start()

    def stop(self):
        self.link.stop()
        if self.reg_id:
            self.connection.unregister_object(self.reg_id)
            self.reg_id = 0

    def _emit_changed(self, changed):
        if not changed:
            return
        variants = {k: GLib.Variant('u', v) for k, v in changed.items()}
        self.connection.emit_signal(
            None, OBJECT_PATH, 'org.freedesktop.DBus.Properties', 'PropertiesChanged',
            GLib.Variant('(sa{sv}as)', (INTERFACE, variants, [])))

    def _update_states(self, *, mode=None, speaker=None, mic=None):
        changed = {}
        if mode is not None and mode != self.audio_mode:
            self.audio_mode = mode
            changed['AudioMode'] = mode
        if speaker is not None and speaker != self.speaker_state:
            self.speaker_state = speaker
            changed['SpeakerState'] = speaker
        if mic is not None and mic != self.mic_state:
            self.mic_state = mic
            changed['MicState'] = mic
        self._emit_changed(changed)

    def _on_status(self, status):
        audio = status.get('audio') or {}
        if audio.get('running'):
            self._update_states(
                mode=1,
                speaker=STATE_ON if audio.get('speaker') else STATE_OFF,
                mic=STATE_OFF if audio.get('mute') else STATE_ON,
            )
        else:
            self._update_states(mode=0, speaker=STATE_OFF, mic=STATE_ON)

    def _on_lost(self):
        self._update_states(mode=0, speaker=STATE_UNKNOWN, mic=STATE_UNKNOWN)

    def _get_property(self, _conn, _sender, _path, _iface, name):
        if name == 'AudioMode':
            return GLib.Variant('u', self.audio_mode)
        if name == 'SpeakerState':
            return GLib.Variant('u', self.speaker_state)
        if name == 'MicState':
            return GLib.Variant('u', self.mic_state)
        return None

    def _method_call(self, _conn, _sender, _path, _iface, method, params, invocation):
        args = params.unpack()
        if method == 'SelectMode':
            mode = args[0]
            if mode not in (0, 1):
                invocation.return_dbus_error(
                    'org.freedesktop.DBus.Error.InvalidArgs',
                    f'Unknown audio mode: {mode}')
                return
            self._update_states(mode=mode)
            invocation.return_value(GLib.Variant('(b)', (True,)))
            return
        if method == 'EnableSpeaker':
            enable = bool(args[0])
            def done(result, error):
                if error is not None:
                    print(f'EnableSpeaker({enable}) failed: {error}', flush=True)
                    invocation.return_value(GLib.Variant('(b)', (False,)))
                    return
                speaker = bool((result or {}).get('speaker', enable))
                self._update_states(speaker=STATE_ON if speaker else STATE_OFF)
                invocation.return_value(GLib.Variant('(b)', (True,)))
            self.link.request('audio', done, timeout=95, what='speaker',
                              value='on' if enable else 'off')
            return
        if method == 'MuteMic':
            mute = bool(args[0])
            def done(result, error):
                if error is not None:
                    print(f'MuteMic({mute}) failed: {error}', flush=True)
                    invocation.return_value(GLib.Variant('(b)', (False,)))
                    return
                muted = bool((result or {}).get('mute', mute))
                self._update_states(mic=STATE_OFF if muted else STATE_ON)
                invocation.return_value(GLib.Variant('(b)', (True,)))
            self.link.request('audio', done, timeout=25, what='mute',
                              value='on' if mute else 'off')
            return
        invocation.return_dbus_error(
            'org.freedesktop.DBus.Error.UnknownMethod', f'Unknown method: {method}')


def connect_bus(address):
    if address:
        return Gio.DBusConnection.new_for_address_sync(
            address,
            Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT
            | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION,
            None, None)
    return Gio.bus_get_sync(Gio.BusType.SESSION, None)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description='Serve org.mobian_project.CallAudio on the session bus over omamobile-sitd.')
    parser.add_argument('--socket', default=os.environ.get('OMAMOBILE_SIT_SOCKET', DEFAULT_SOCKET),
                        help='omamobile-sitd Unix socket path')
    parser.add_argument('--bus-address', default=None,
                        help='D-Bus address (default: session bus; for tests)')
    args = parser.parse_args(argv)

    connection = connect_bus(args.bus_address)
    service = CallAudioService(connection, args.socket)
    loop = GLib.MainLoop()

    def on_name_lost(_conn, name):
        print(f'Lost bus name {name}; exiting', flush=True)
        loop.quit()

    owner_id = Gio.bus_own_name_on_connection(
        connection, BUS_NAME, Gio.BusNameOwnerFlags.NONE, None, on_name_lost)

    for sig in (signal.SIGINT, signal.SIGTERM):
        GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, sig, lambda: (loop.quit(), False)[1])

    try:
        loop.run()
    finally:
        Gio.bus_unown_name(owner_id)
        service.stop()
    return 0
