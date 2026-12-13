#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Private D-Bus integration test for omamobile-bt-agent-c.
Exits 77 when dbus-daemon, dbus-send, python-dbus or PyGObject is missing."""

import json
import os
import select
import shutil
import subprocess
import sys
import tempfile
import time

BUS_CONFIG = """<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-BUS Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>omamobile-bt-agent-c-test</type>
  <listen>unix:path={path}</listen>
  <auth>EXTERNAL</auth>
  <policy context="default">
    <allow user="*"/>
    <allow own="*"/>
    <allow send_destination="*"/>
    <allow receive_sender="*"/>
  </policy>
</busconfig>
"""

FAKE_BLUEZ = r'''
import json, os, sys
import dbus, dbus.mainloop.glib, dbus.service
from gi.repository import GLib

ADAPTER = "/org/bluez/hci0"
ADAPTER_IFACE = "org.bluez.Adapter1"
DEVICE = ADAPTER + "/dev_02_00_00_00_00_01"
STALE_DEV = ADAPTER + "/dev_02_00_00_00_00_02"
DEVICE_IFACE = "org.bluez.Device1"
PROPS_IFACE = "org.freedesktop.DBus.Properties"
log_path = sys.argv[1]

def log(**entry):
    with open(log_path, "a") as f:
        f.write(json.dumps(entry) + "\n")

class Busy(dbus.DBusException):
    _dbus_error_name = "org.bluez.Error.Busy"

class Adapter(dbus.service.Object):
    def __init__(self, bus):
        super().__init__(bus, ADAPTER)
        self.props = {"Pairable": dbus.Boolean(False), "PairableTimeout": dbus.UInt32(0),
                      "Discovering": dbus.Boolean(False)}
        self.pending = False

    def change(self, name, value):
        if self.props.get(name) != value:
            self.props[name] = value
            self.PropertiesChanged(ADAPTER_IFACE, {name: value}, [])

    @dbus.service.signal(PROPS_IFACE, signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass

    @dbus.service.method(PROPS_IFACE, in_signature="ss", out_signature="v")
    def Get(self, interface, name):
        return self.props[name]

    @dbus.service.method(PROPS_IFACE, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        return self.props

    @dbus.service.method(PROPS_IFACE, in_signature="ssv", out_signature="")
    def Set(self, interface, name, value):
        if name == "Pairable" and self.pending:
            log(busy=name, value=bool(value))
            raise Busy("Busy")
        val = bool(value) if name == "Pairable" else int(value)
        log(set=name, value=val)
        self.change(name, dbus.Boolean(val) if name == "Pairable" else dbus.UInt32(val))

    @dbus.service.method(ADAPTER_IFACE, in_signature="", out_signature="")
    def StartDiscovery(self):
        self.change("Discovering", dbus.Boolean(True))

    @dbus.service.method(ADAPTER_IFACE, in_signature="", out_signature="")
    def StopDiscovery(self):
        self.change("Discovering", dbus.Boolean(False))

    @dbus.service.method(ADAPTER_IFACE, in_signature="o", out_signature="")
    def RemoveDevice(self, path):
        log(removed=str(path))

    def agent_bondable(self, on):
        self.pending = True
        def done():
            self.pending = False
            self.change("Pairable", dbus.Boolean(on))
            return False
        GLib.timeout_add(250, done)

class Device(dbus.service.Object):
    def __init__(self, bus, manager, path, addr, paired=True, bonded=True, trusted=True):
        super().__init__(bus, path)
        self.path = path
        self.manager = manager
        self.props = {
            "Address": dbus.String(addr),
            "Paired": dbus.Boolean(paired),
            "Bonded": dbus.Boolean(bonded),
            "Trusted": dbus.Boolean(trusted),
            "Blocked": dbus.Boolean(False),
            "Connected": dbus.Boolean(False),
            "RSSI": dbus.Int16(-58),
            "Class": dbus.UInt32(0x240418),
        }

    @dbus.service.signal(PROPS_IFACE, signature="sa{sv}as")
    def PropertiesChanged(self, interface, changed, invalidated):
        pass

    @dbus.service.method(PROPS_IFACE, in_signature="ss", out_signature="v")
    def Get(self, interface, name):
        return self.props[name]

    @dbus.service.method(PROPS_IFACE, in_signature="s", out_signature="a{sv}")
    def GetAll(self, interface):
        return self.props

    @dbus.service.method(PROPS_IFACE, in_signature="ssv", out_signature="")
    def Set(self, interface, name, value):
        log(device_set=name, value=bool(value))
        self.props[name] = dbus.Boolean(bool(value))

    @dbus.service.method(DEVICE_IFACE, in_signature="", out_signature="")
    def Connect(self):
        log(device_call="Connect", trusted=bool(self.props["Trusted"]))
        self.props["Connected"] = dbus.Boolean(True)

    @dbus.service.method(DEVICE_IFACE, in_signature="", out_signature="")
    def Disconnect(self):
        log(device_call="Disconnect", trusted=bool(self.props["Trusted"]))
        self.props["Connected"] = dbus.Boolean(False)

    @dbus.service.method(DEVICE_IFACE, in_signature="", out_signature="")
    def Pair(self):
        log(device_call="Pair")
        self.props["Paired"] = dbus.Boolean(True)
        self.props["Bonded"] = dbus.Boolean(True)

    @dbus.service.method("org.omamobile.Test", in_signature="", out_signature="")
    def Reconnect(self):
        if self.props["Blocked"]:
            log(reconnect="rejected", why="blocked")
            return
        if self.props["Trusted"]:
            log(reconnect="trusted")
            return
        agent = self.manager.agent
        if not agent:
            log(reconnect="rejected", why="no agent")
            return
        bus = dbus.SystemBus()
        dbus.Interface(bus.get_object(agent[0], agent[1]), "org.bluez.Agent1").AuthorizeService(
            dbus.ObjectPath(self.path), "0000110b-0000-1000-8000-00805f9b34fb",
            reply_handler=lambda: log(reconnect="authorized"),
            error_handler=lambda e: log(reconnect="rejected", why=e.get_dbus_name()))

    @dbus.service.method("org.omamobile.Test", in_signature="", out_signature="")
    def IncomingPair(self):
        self.props["Paired"] = dbus.Boolean(False)
        self.props["Bonded"] = dbus.Boolean(False)
        self.props["Trusted"] = dbus.Boolean(False)
        agent = self.manager.agent
        def paired():
            log(incoming="paired")
            self.props["Paired"] = dbus.Boolean(True)
            self.props["Bonded"] = dbus.Boolean(True)
            self.PropertiesChanged(DEVICE_IFACE, {"Paired": dbus.Boolean(True), "Bonded": dbus.Boolean(True)}, [])
        bus = dbus.SystemBus()
        dbus.Interface(bus.get_object(agent[0], agent[1]), "org.bluez.Agent1").RequestConfirmation(
            dbus.ObjectPath(self.path), dbus.UInt32(123456), reply_handler=paired,
            error_handler=lambda e: log(incoming="rejected", why=e.get_dbus_name()))

class Root(dbus.service.Object):
    def __init__(self, bus, adapter, devices):
        super().__init__(bus, "/")
        self.adapter = adapter
        self.devices = devices

    @dbus.service.method("org.freedesktop.DBus.ObjectManager", in_signature="", out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        objs = {ADAPTER: {ADAPTER_IFACE: self.adapter.props}}
        for d in self.devices:
            objs[d.path] = {DEVICE_IFACE: d.props}
        return objs

class AgentManager(dbus.service.Object):
    def __init__(self, bus, adapter):
        super().__init__(bus, "/org/bluez")
        self.adapter = adapter
        self.agent = None

    @dbus.service.method("org.bluez.AgentManager1", in_signature="os", out_signature="", sender_keyword="sender")
    def RegisterAgent(self, path, capability, sender=None):
        log(call="RegisterAgent", capability=str(capability))
        self.agent = (sender, path)
        self.adapter.agent_bondable(True)

    @dbus.service.method("org.bluez.AgentManager1", in_signature="o", out_signature="")
    def RequestDefaultAgent(self, path):
        log(call="RequestDefaultAgent")

    @dbus.service.method("org.bluez.AgentManager1", in_signature="o", out_signature="")
    def UnregisterAgent(self, path):
        log(call="UnregisterAgent")
        self.agent = None
        self.adapter.change("Pairable", dbus.Boolean(False))

dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
bus = dbus.SystemBus()
adapter = Adapter(bus)
mgr = AgentManager(bus, adapter)
d1 = Device(bus, mgr, DEVICE, "02:00:00:00:00:01", paired=True, bonded=True, trusted=True)
d2 = Device(bus, mgr, STALE_DEV, "02:00:00:00:00:02", paired=True, bonded=False, trusted=False)
Root(bus, adapter, [d1, d2])
name = dbus.service.BusName("org.bluez", bus)
log(call="ready")
GLib.MainLoop().run()
'''

try:
    import dbus  # noqa: F401
    from gi.repository import GLib  # noqa: F401
except ImportError:
    sys.exit(77)

if not shutil.which("dbus-daemon") or not shutil.which("dbus-send"):
    sys.exit(77)

if len(sys.argv) < 2 or not os.access(sys.argv[1], os.X_OK):
    print("Usage: test_bt_agent_bus.py /path/to/omamobile-bt-agent-c", file=sys.stderr)
    sys.exit(2)

AGENT_BIN = sys.argv[1]
failed = 0


def wait_for(pred, seconds=6.0):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if pred():
            return True
        time.sleep(0.05)
    return pred()


class BusRun:
    def __init__(self, args):
        self.dir = tempfile.mkdtemp(prefix="bt-agent-c-bus.")
        path = os.path.join(self.dir, "bus")
        cfg = os.path.join(self.dir, "bus.conf")
        fake_py = os.path.join(self.dir, "fake_bluez.py")
        with open(cfg, "w") as f:
            f.write(BUS_CONFIG.format(path=path))
        with open(fake_py, "w") as f:
            f.write(FAKE_BLUEZ)
        self.log = os.path.join(self.dir, "bluez.log")
        self.timers = os.path.join(self.dir, "timers.log")
        recorder = os.path.join(self.dir, "systemd-run")
        with open(recorder, "w") as f:
            f.write('#!/bin/sh\nprintf "%%s\\n" "$*" >> %s\n' % self.timers)
        os.chmod(recorder, 0o755)
        self.procs = []
        self.start(["dbus-daemon", "--nofork", "--config-file=" + cfg])
        assert wait_for(lambda: os.path.exists(path)), "private bus started"
        self.env = dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS="unix:path=" + path,
                        OMAMOBILE_BT_SYSTEMD_RUN=recorder)
        self.start([sys.executable, "-I", fake_py, self.log], env=self.env)
        assert wait_for(lambda: any(e.get("call") == "ready" for e in self.entries())), "fake bluez ready"
        self.agent = self.start([AGENT_BIN] + args, env=self.env,
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.lines = []
        self.pending = b""
        assert wait_for(lambda: self.read() and any(e.get("event") == "ready" for e in self.lines)), \
            "agent ready (%r)" % (self.lines,)

    def start(self, argv, **kwargs):
        kwargs.setdefault("stdout", subprocess.DEVNULL)
        p = subprocess.Popen(argv, stderr=subprocess.DEVNULL, **kwargs)
        self.procs.append(p)
        return p

    def read(self):
        fd = self.agent.stdout.fileno()
        while select.select([fd], [], [], 0)[0]:
            chunk = os.read(fd, 65536)
            if not chunk:
                break
            self.pending += chunk
        *whole, self.pending = self.pending.split(b"\n")
        self.lines += [json.loads(line) for line in whole if line.strip()]
        return True

    def send(self, cmd):
        self.agent.stdin.write((json.dumps(cmd) + "\n").encode())
        self.agent.stdin.flush()

    def test_call(self, method):
        subprocess.run(["dbus-send", "--system", "--print-reply", "--dest=org.bluez",
                        "/org/bluez/hci0/dev_02_00_00_00_00_01", "org.omamobile.Test." + method],
                       env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, timeout=10)

    def entries(self):
        try:
            with open(self.log) as f:
                return [json.loads(line) for line in f]
        except FileNotFoundError:
            return []

    def sets(self, name="Pairable"):
        vals = []
        for e in self.entries():
            if e.get("set") == name and (name != "Pairable" or not vals or vals[-1] != e["value"]):
                vals.append(e["value"])
        return vals

    def close(self):
        self.agent.stdin.close()
        self.agent.wait(10)

    def end(self):
        for p in reversed(self.procs):
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(5)
                except subprocess.TimeoutExpired:
                    p.kill()
        shutil.rmtree(self.dir, ignore_errors=True)


def run_case(name, args, fn):
    global failed
    run = None
    try:
        run = BusRun(args)
        fn(run)
        print("ok - bt-agent-c bus: " + name)
    except AssertionError as e:
        failed += 1
        print("not ok - bt-agent-c bus: %s (%s)" % (name, e), file=sys.stderr)
    finally:
        if run:
            run.end()


def case_disconnect_and_connect(run):
    run.send({"cmd": "disconnect", "address": "02:00:00:00:00:01"})
    assert wait_for(lambda: run.read() and any(e.get("op") == "disconnect" for e in run.lines)), run.lines
    assert [e for e in run.lines if e.get("op") == "disconnect"][-1]["ok"], run.lines
    timers = open(run.timers).read().strip() if os.path.exists(run.timers) else ""
    assert timers == "--user --quiet --collect --on-active=120 bluetoothctl unblock 02:00:00:00:00:01", timers
    run.test_call("Reconnect")
    assert wait_for(lambda: any(e.get("reconnect") == "rejected" for e in run.entries())), run.entries()
    run.send({"cmd": "connect", "address": "02:00:00:00:00:01"})
    assert wait_for(lambda: run.read() and any(e.get("op") == "connect" for e in run.lines)), run.lines
    assert [e for e in run.lines if e.get("op") == "connect"][-1]["ok"], run.lines
    run.close()


def case_incoming_pair_and_stale_bond(run):
    # Accepted incoming pair trusts device.
    run.test_call("IncomingPair")
    assert wait_for(lambda: run.read() and any(e.get("event") == "request" for e in run.lines)), run.lines
    req = [e for e in run.lines if e.get("event") == "request"][-1]
    assert req["type"] == "confirm" and req["passkey"] == 123456, req
    run.send({"cmd": "reply", "id": req["id"], "accept": True})
    assert wait_for(lambda: any(e.get("incoming") == "paired" for e in run.entries())), run.entries()
    assert wait_for(lambda: {"device_set": "Trusted", "value": True} in run.entries()), run.entries()

    # Stale bond (Paired=True, Bonded=False) triggers stale-bond event and RemoveDevice repair.
    run.send({"cmd": "pair", "address": "02:00:00:00:00:02"})
    assert wait_for(lambda: run.read() and any(e.get("event") == "stale-bond" for e in run.lines)), run.lines
    assert wait_for(lambda: any(e.get("removed") == "/org/bluez/hci0/dev_02_00_00_00_00_02" for e in run.entries())), run.entries()
    run.close()


def case_pairable_window(run):
    assert wait_for(lambda: run.sets() == [False]), run.entries()
    assert any(e.get("busy") == "Pairable" for e in run.entries()), run.entries()
    assert run.sets("PairableTimeout") == [120], run.entries()
    run.send({"cmd": "pairable", "on": True})
    assert wait_for(lambda: run.sets() == [False, True]), run.sets()
    run.close()
    assert run.agent.returncode == 0
    entries = run.entries()
    unreg = [i for i, e in enumerate(entries) if e.get("call") == "UnregisterAgent"]
    assert unreg, entries
    before = [e["value"] for e in entries[:unreg[0]] if e.get("set") == "Pairable"]
    assert before and before[-1] is False, entries


run_case("disconnect holds block with timed unblock; connect restores", [], case_disconnect_and_connect)
run_case("incoming pair trusted + Bonded/Paired stale-bond repair", [], case_incoming_pair_and_stale_bond)
run_case("--pairable-window 120 handles Busy retry and turns off on exit", ["--pairable-window", "120"], case_pairable_window)
sys.exit(1 if failed else 0)
