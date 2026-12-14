#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests for omamobile-modem-uecapd: made-up files and requests, a socket pair
for the modem's channel and a pseudo-terminal for its node. Nothing here
opens a modem device."""
import importlib.machinery
import importlib.util
import os
import signal
import socket
import subprocess
import sys
import tempfile
import time

PROGRAM = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'lib', 'omamobile-modem-uecapd')
sys.dont_write_bytecode = True
loader = importlib.machinery.SourceFileLoader('uecapd', PROGRAM)
u = importlib.util.module_from_spec(importlib.util.spec_from_loader('uecapd', loader))
loader.exec_module(u)

heard = []
u.say = heard.append
checks = 0


def check(condition, what):
    global checks
    checks += 1
    if not condition:
        raise SystemExit(f'not ok - uecapd: {what}')


def ask(name=b'NET.binarypb', size=500000, block=4000, directory=3, token=0x01020304, kind=u.REQUEST):
    inner = b''
    if size is not None:
        inner += u.number_field(1, size)
    if block is not None:
        inner += u.number_field(2, block)
    if directory is not None:
        inner += u.number_field(3, directory)
    if name is not None:
        inner += u.bytes_field(4, name)
    out = u.number_field(1, kind) + u.fixed_field(2, u.FILE_MESSAGE)
    if token is not None:
        out += u.fixed_field(3, token)
    return out + u.bytes_field(u.FILE_MESSAGE, u.bytes_field(1, inner))


def unpack(message):
    top = {n: v for n, w, v in u.fields(message)}
    part = {n: v for n, w, v in u.fields({n: v for n, w, v in u.fields(top[u.FILE_MESSAGE])}[2])}
    return top, part


def answers(frame, folder):
    return u.answers(u.read_request(frame), folder)


def write(folder, name, content):
    with open(os.path.join(folder, name), 'wb') as handle:
        handle.write(content)


def wire_format():
    # the request as the modem sends it (39 bytes with a 12-letter name)
    frame = ask(b'ABC.binarypb')
    check(len(frame) == 39, 'request length')
    check(frame[:12] == bytes.fromhex('0801150c0000001d04030201'), 'request head')
    check(frame[12:27] == bytes.fromhex('62190a1708a0c21e10a01f1803220c'), 'request body head')
    request = u.read_request(frame)
    check((request.size, request.block, request.directory, request.name, request.token)
          == (500000, 4000, 3, b'ABC.binarypb', 0x01020304), 'request fields')

    with tempfile.TemporaryDirectory() as folder:
        content = bytes((i * 7 + i // 251) & 0xff for i in range(9575))
        write(folder, 'NET.binarypb', content)
        write(folder, 'TINY.binarypb', b'\x08\x01\x02\x03\x04\x05')
        write(folder, 'EMPTY.binarypb', b'')

        # a whole file in blocks
        messages = answers(ask(), folder)
        check(len(messages) == 3, 'three blocks for 9575 bytes')
        joined = b''
        for index, message in enumerate(messages):
            top, part = unpack(message)
            check(top[1] == u.RESPONSE and top[2] == u.FILE_MESSAGE and top[4] == u.SUCCESS, 'envelope')
            check(top[3] == 0x01020304 + index, 'token counts up')
            check(part[1] == index * 4000 and part[3] == u.FILE_OK, 'offset and result')
            check(part[4] == (1 if index == 2 else 0), 'last-block flag')
            check([n for n, w, v in u.fields(message)] == [1, 2, 3, 4, 12], 'envelope field order')
            joined += part[2]
        check(joined == content, 'blocks join to the file')
        check(len(messages[0]) == 4029 and len(messages[2]) == 1575 + 30, 'message sizes')
        expected = (bytes.fromhex('0802150c0000001d040302012000') + b'\x62' + u.varint(4012)
                    + b'\x12' + u.varint(4009) + b'\x08\x00\x12' + u.varint(4000) + content[:4000]
                    + bytes.fromhex('18002000'))
        check(messages[0] == expected, 'first block byte for byte')
        check(messages[2].endswith(bytes.fromhex('18002001')), 'last block ends with the flag set')

        # an exact multiple of the block size: the last full block carries the flag
        messages = answers(ask(size=8000), folder)
        check(len(messages) == 2 and unpack(messages[1])[1][4] == 1, 'size limit and last flag')
        check(sum(len(unpack(m)[1][2]) for m in messages) == 8000, 'size limit obeyed')

        messages = answers(ask(b'TINY.binarypb'), folder)
        check(len(messages) == 1 and unpack(messages[0])[1][2] == b'\x08\x01\x02\x03\x04\x05'
              and unpack(messages[0])[1][4] == 1, 'six-byte file')
        check(answers(ask(b'EMPTY.binarypb'), folder) == [], 'empty file: nothing to send')

        messages = answers(ask(token=0xffffffff), folder)
        check([unpack(m)[0][3] for m in messages] == [0xffffffff, 0, 1], 'token wraps')
        messages = answers(ask(token=None), folder)
        check([unpack(m)[0][3] for m in messages] == [0, 1, 2], 'no token: count from zero')

        def refusal(frame, result, file_result, token=0x01020304):
            messages = answers(frame, folder)
            check(len(messages) == 1, 'one refusal message')
            top, part = unpack(messages[0])
            check((top[1], top[2], top.get(3), top[4]) == (u.RESPONSE, u.FILE_MESSAGE, token, result),
                  'refusal envelope')
            check((part[1], part[2], part[3], part[4]) == (0, b'', file_result, 0), 'refusal body')

        for name in (b'MISSING.binarypb', b'../NET.binarypb', b'/etc/passwd', b'..',
                     b'NET.binarypb\x00x', b'\xff\xfe'):
            refusal(ask(name), u.FAILED, u.FILE_NO_DIRECTORY)
        for directory in (1, 2, 4):
            refusal(ask(directory=directory), u.FAILED, u.FILE_NO_DIRECTORY)
        for frame in (ask(directory=0), ask(directory=5), ask(directory=None), ask(name=None),
                      ask(block=0), ask(block=None), ask(block=0x10001)):
            refusal(frame, u.BAD_REQUEST, u.FILE_BAD_REQUEST)
        refusal(ask(b'MISSING.binarypb', token=None), u.FAILED, u.FILE_NO_DIRECTORY, token=None)
        check(u.reply(7, u.FAILED, u.FILE_NO_DIRECTORY)
              == bytes.fromhex('0802150c0000001d070000002005620a12080800120018022000'), 'refusal byte for byte')
        check(answers(ask(), None)[0] == u.reply(0x01020304, u.FAILED, u.FILE_NO_DIRECTORY),
              'no directory configured')


def other_traffic():
    log = u.number_field(1, 3) + u.fixed_field(2, 8) + u.fixed_field(3, 5) + u.bytes_field(8, u.bytes_field(3, b'text'))
    check(u.read_request(log) is None, 'log message is not a request')
    check(u.read_request(ask(kind=u.RESPONSE)) is None, 'a response is not a request')
    check(u.read_request(ask(kind=3)) is None, 'an indication is not a request')
    check(u.read_request(u.number_field(1, 1) + u.fixed_field(2, 12) + u.bytes_field(12, u.bytes_field(2, b'')))
          is None, 'a file message without a read request')
    check(u.read_request(b'') is None, 'empty frame')
    for damaged in (b'\x62', b'\x62\x05\x01', b'\x0f', b'\x15\x01', b'\x80' * 12, ask()[:20]):
        try:
            u.read_request(damaged)
            refused = False
        except ValueError:
            refused = True
        check(refused, 'damaged frame is rejected, not answered')

    # in the log: a type and a kind, nothing from inside the message
    check(u.other(log) == 'indication of kind 8 (log text)', 'log text is named')
    write_property = (u.number_field(1, 1) + u.fixed_field(2, 7)
                      + u.bytes_field(7, u.bytes_field(3, u.bytes_field(1, b'persist.example')
                                                       + u.bytes_field(2, b'SECRET'))))
    check(u.other(write_property) == 'request of kind 7 (property)', 'no property name or value')
    check(u.other(u.number_field(1, 3) + u.fixed_field(2, 99)) == 'indication of kind 99 (not known)', 'unknown kind')
    check(u.other(b'') == 'message of kind None (not known)', 'empty message')
    return log


def pair():
    ours, modem = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    modem.setblocking(False)
    for end in (ours, modem):       # room for every answer: nothing reads while the loop runs
        end.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1 << 18)
        end.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 18)
    return ours, modem


def received(modem):
    got = []
    while True:
        try:
            got.append(modem.recv(65536))
        except BlockingIOError:
            return got


def the_loop(log):
    with tempfile.TemporaryDirectory() as folder:
        write(folder, 'CARRIER.binarypb', bytes((i * 11) & 0xff for i in range(9000)))
        check(u.verdict(answers(ask(b'CARRIER.binarypb'), folder)) == 'sent', 'verdict: sent')
        check(u.verdict(answers(ask(b'NONE.binarypb'), folder)) == 'refused (no such file)', 'verdict: no file')
        check(u.verdict(answers(ask(directory=9), folder)).startswith('refused (not a request'), 'verdict: bad')
        check(u.verdict([]) == 'the file is empty, nothing to send', 'verdict: empty')

        # requests replayed into the loop, with a socket pair as the channel
        ours, modem = pair()
        with ours, modem:
            service = u.Service(ours.fileno(), folder, pause=0)
            modem.send(log)
            modem.send(ask(b'CARRIER.binarypb', token=77, block=1000))
            modem.send(b'\x62')                       # damaged
            modem.send(ask(b'OTHER.binarypb', token=5))
            for _ in range(12):
                modem.send(log)                       # the same thing again and again
            del heard[:]
            began = time.monotonic()
            service.run(began + 0.4)
            check(time.monotonic() - began < 3, 'the loop ends on time')
            got = received(modem)
            expected = (answers(ask(b'CARRIER.binarypb', token=77, block=1000), folder)
                        + [u.reply(5, u.FAILED, u.FILE_NO_DIRECTORY)])
            check(len(expected) == 10, 'nine blocks and a refusal are expected')
            check(got == expected, 'the loop answers a request byte for byte and nothing else')
            check((service.served, service.others) == (2, 14), 'the loop counts what it did')
            check(sum('log text' in line for line in heard) == 2, 'a repeated message is said the first and tenth time')
            check(any(': sent, up to 64 KiB' in line for line in heard), 'a served file is logged')
            check(any('refused (no such file)' in line for line in heard), 'a refusal is logged')
            check(any('cannot be read' in line for line in heard), 'a damaged message is logged')
            check(not any('CARRIER' in line or 'OTHER' in line or 'binarypb' in line for line in heard),
                  'no file name in the log')

        # two files asked for alike are each logged: their sizes differ
        write(folder, 'SHORT.binarypb', b'x' * 10)
        ours, modem = pair()
        with ours, modem:
            service = u.Service(ours.fileno(), folder, pause=0)
            del heard[:]
            service.message(ask(b'CARRIER.binarypb'))
            service.message(ask(b'SHORT.binarypb'))
            check(sum(': sent, ' in line for line in heard) == 2, 'two files, two lines')
            check(all(line.endswith(': sent, up to 64 KiB') for line in heard), 'no exact size in the log')

        # a write that fails (the modem went away in the middle) does not end the loop
        reader, writer = os.pipe()
        service = u.Service(reader, folder, pause=0)     # a descriptor that cannot be written to
        del heard[:]
        service.message(ask(b'CARRIER.binarypb', token=1))
        check(service.served == 0 and any('sending stopped' in line for line in heard),
              'a failed write is logged and survived')
        check(not any('CARRIER' in line for line in heard), 'no file name when sending stops')
        os.close(writer)
        if sys.platform == 'linux':
            # the modem is not running: the channel says so, and nothing is read
            del heard[:]
            began = time.monotonic()
            u.Service(reader, folder, pause=0).run(began + 0.3)
            check(time.monotonic() - began < 3, 'waiting for the modem ends on time')
            check(heard.count('the modem is not running: waiting for it') == 1, 'a stopped modem is said once')
        os.close(reader)


def recording():
    with tempfile.TemporaryDirectory() as folder:
        keep = os.path.join(folder, 'record.bin')
        record = u.Record(keep, limit=100)
        del heard[:]
        for _ in range(5):
            record.add(b'x' * 20)
        record.close()
        check(os.path.getsize(keep) == 3 * 33, 'a recording holds whole messages up to its size')
        check(heard == ['the recording is full: no more is kept'], 'a full recording is said once')
        check(os.stat(keep).st_mode & 0o777 == 0o600, 'a recording is for its owner only')

        write(folder, 'CARRIER.binarypb', b'y' * 9000)
        os.remove(keep)
        record = u.Record(keep)
        for frame in (ask(b'CARRIER.binarypb', token=1), ask(b'CARRIER.binarypb', token=4), b'\x62',
                      u.number_field(1, 3) + u.fixed_field(2, 8)):
            record.add(frame)
        record.close()
        del heard[:]
        check(u.replay(keep, folder, True) == 0, 'a recording can be replayed')
        check(sum('request for a file' in line for line in heard) == 2, 'both requests replayed')
        check(any('token +3' in line for line in heard), 'token step shown')
        check(any('damaged frame' in line for line in heard), 'a damaged frame is shown')
        check(any('log text' in line for line in heard), 'other messages with everything')
        check(heard[-1] == '2 requests in the recording', 'the count')
        check(not any('CARRIER' in line for line in heard), 'no file name in a replay')
        check(not any(' bytes, ' in line and 'request for' in line for line in heard), 'no exact size in a replay')
        check([u.roughly(n) for n in (0, 1, 65536, 65537)]
              == ['up to 0 KiB', 'up to 64 KiB', 'up to 64 KiB', 'up to 128 KiB'], 'sizes in steps')
        bare = subprocess.run([sys.executable, '-I', PROGRAM, '--replay', keep], capture_output=True)
        check(bare.returncode == 2, '--replay wants the directory')


def one_reader():
    with tempfile.TemporaryDirectory() as folder:
        run = os.path.join(folder, 'run')
        first = u.take_lock(run, '/dev/oem_ipc1')
        check(first is not None and os.path.exists(os.path.join(run, 'oem_ipc1.lock')), 'the lock is taken')
        check(os.stat(run).st_mode & 0o777 == 0o700, 'the run directory is private')
        check(u.take_lock(run, '/dev/oem_ipc1') is None, 'a second instance does not get it')
        del heard[:]
        check(u.serve(folder, '/nonexistent/oem_ipc1', 1, run=run) == 0 and
              heard == ['another instance has /nonexistent/oem_ipc1: not starting'],
              'a second instance refuses cleanly, before the device')
        os.close(first)

        del heard[:]
        check(u.open_device('/nonexistent/channel', time.monotonic() + 0.01) is None, 'a missing device: the wait ends')
        check(len(heard) == 1 and 'waiting for it' in heard[0], 'a missing device is said once')
        check(u.held_elsewhere('/nonexistent/channel') is False, 'a missing device is held by nobody')

        if sys.platform != 'linux':
            return
        master, slave = os.openpty()
        node = os.ttyname(slave)
        check(not u.held_elsewhere(node), 'our own descriptor does not count')
        del heard[:]
        check(u.serve(folder, node, 1, run=run) == 0 and any(line.startswith('listening on ') for line in heard),
              'alone on the channel: it listens')

        holder = subprocess.Popen(['sleep', '30'], pass_fds=[slave])
        try:
            check(u.held_elsewhere(node), 'another process holding the node is seen')
            del heard[:]
            check(u.serve(folder, node, 1, run=run) == 0 and
                  any('not starting' in line for line in heard) and
                  not any(line.startswith('listening') for line in heard), 'held elsewhere: it does not start')
            check(u.take_lock(run, node) is not None, 'a refusal gives the lock back')
        finally:
            holder.kill()
            holder.wait()

        # the unit's ExecCondition, from another process: this one holds the node
        def check_free():
            return subprocess.run([sys.executable, '-I', PROGRAM, '--check-free', node],
                                  capture_output=True).returncode
        check(check_free() == 1, '--check-free: held')
        os.close(slave)
        check(check_free() == 0, '--check-free: free')

        # SIGTERM (systemctl stop) ends it with status 0
        program = subprocess.Popen([sys.executable, '-I', PROGRAM, folder, '--device', node],
                                   stdout=subprocess.PIPE, text=True,
                                   env={**os.environ, 'OMAMOBILE_MODEM_UECAP_RUN': os.path.join(folder, 'run2')})
        check(program.stdout.readline().startswith('listening on '), 'run as a program')
        program.send_signal(signal.SIGTERM)
        out = program.communicate(timeout=20)[0]
        check(program.returncode == 0 and 'done: 0 request(s)' in out, 'SIGTERM is a clean stop')
        os.close(master)


wire_format()
the_loop(other_traffic())
recording()
one_reader()
print(f'ok - uecapd: {checks} checks on Python {sys.version.split()[0]}')
