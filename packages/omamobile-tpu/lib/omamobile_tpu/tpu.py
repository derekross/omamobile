# SPDX-License-Identifier: MIT
"""The Edge TPU from the host: compile a model, run a compiled graph.

Google's runtime is bionic and lives in the TPU's chroot
(/var/lib/omamobile-tpu/chroot, set up by tools/tpu-provision). Two of our
programs do the work there (omamobile-tpu-exec runs them in the stack's mount
namespace, as uid 1000):

- /vendor/bin/tpu-compile MODEL OUT (bionic/tpu-compile.c): Google's compiler
  (libedgetpu_tflite_compiler.so, CPU only) turns a quantized TFLite model
  into a graph for the TPU, or fails when the TPU can't run all of it;
- /vendor/bin/tpu-server GRAPH (bionic/tpu-server.c): registers the graph
  with Google's runtime (libedgetpu_util) and answers requests on fd 3 and 4,
  little-endian:
    hello   "TPUS" u32 version(1) u32 input_bytes u32 n_outputs
            u32 output_bytes[n_outputs]
    request "TREQ" u64 seq u32 length, then the input bytes
    reply   "TRSP" u64 seq i32 status u32 device_us, then (status 0) every
            output tensor in order

The kernel powers the TPU up for a request and down when the server has been
idle for a second (TPU_IDLE_MS). Any number of servers can run at once; the
driver shares the TPU between them.
"""
import hashlib
import os
from pathlib import Path
import select
import shutil
import signal
import struct
import subprocess
import sys
import time

import numpy as np

HELLO = struct.Struct("<4sIII")
REQUEST = struct.Struct("<4sQI")
REPLY = struct.Struct("<4sQiI")

ROOT = os.environ.get("OMAMOBILE_TPU_ROOT", "/var/lib/omamobile-tpu/chroot")
LIB = os.environ.get("OMAMOBILE_TPU_LIB", "/usr/lib/omamobile-tpu")
RUN = os.environ.get("OMAMOBILE_TPU_RUN", "/run/omamobile-tpu")
SERVER = "/vendor/bin/tpu-server"
COMPILER = "/vendor/bin/tpu-compile"
PRELOAD = "/system/lib64/liblogstderr.so"
# Inside the chroot: where models and graphs are put for the vendor programs.
CACHE = "/data/omamobile-tpu/cache"
# The runtime's per-request power state; the firmware sets the TPU clock from
# it (measured on gs201). Without one the TPU runs at its lowest clock.
POWER_STATES = {"min": 3, "low": 5, "medium": 6, "max": 7}
DEFAULT_POWER = "max"


class TpuError(RuntimeError):
    pass


GraphServerError = TpuError


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def check_ready(root=ROOT):
    """Raise TpuError unless the stack is up with a provisioned chroot."""
    if os.geteuid() != 0:
        raise TpuError("the TPU runtime runs in its chroot: run as root")
    if not os.path.exists(f"{root}/vendor/lib64/libedgetpu_util.so"):
        raise TpuError(f"no TPU runtime at {root} (tools/tpu-provision sets it up)")
    if not os.path.exists("/dev/janeiro") or not os.path.exists(f"{RUN}/sm.pid"):
        raise TpuError("the TPU stack is not running (systemctl start omamobile-tpu-stack)")


def in_chroot(path, root=ROOT, suffix=None):
    """Return PATH as seen inside the chroot, copying it into the cache if needed."""
    real = os.path.realpath(path)
    base = os.path.realpath(root).rstrip("/")
    if real.startswith(base + "/"):
        return real[len(base):]
    name = sha256(real) + (suffix or Path(real).suffix)
    target = Path(f"{root}{CACHE}/{name}")
    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        tmp = target.with_name(target.name + f".tmp{os.getpid()}")
        shutil.copyfile(real, tmp)
        os.replace(tmp, target)
    return f"{CACHE}/{name}"


def compiler_errors(text, limit=8):
    """The compiler's own diagnosis: its error lines and the unsupported ops."""
    keep, seen = [], set()
    lines = text.splitlines()
    for index, line in enumerate(lines):
        line = line.strip()
        if "error:" in line:
            if "unsupported ops" in line and index + 1 < len(lines):
                line += " " + lines[index + 1].strip()
            line = line if len(line) <= 300 else line[:300] + "..."
            if line not in seen:
                seen.add(line)
                keep.append("  " + line)
    return "\n".join(keep[:limit]) or "  (no diagnosis in the compiler's output)"


def compile_model(model, root=ROOT, log=None):
    """Compile a TFLite model for the TPU; return the graph's path on the host.

    The graph is cached next to the model's copy in the chroot, keyed by the
    model's SHA-256, so a model is compiled once."""
    inside = in_chroot(model, root, ".tflite")
    graph = Path(f"{root}{Path(inside).with_suffix('.dgc0')}")
    if graph.exists() and graph.stat().st_size:
        return str(graph)
    if log:
        log(f"compiling {model} for the TPU (CPU only)")
    env = {"PATH": "/usr/bin:/bin", "OMAMOBILE_TPU_ROOT": root, "OMAMOBILE_TPU_RUN": RUN,
           "TPU_TIMEOUT": "300"}
    # The compiler runs as the TPU user, so its output goes to the cache, which
    # the stack gives that user at every start: a model's own folder may be
    # root's (the self-test makes its folder after the stack has started)
    tmp = Path(CACHE) / f"{Path(inside).stem}.tmp{os.getpid()}.dgc0"
    result = subprocess.run(
        [sys.executable, "-I", f"{LIB}/omamobile-tpu-exec", "run", COMPILER, inside, str(tmp)],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False)
    built = Path(f"{root}{tmp}")
    if result.returncode or not built.exists() or not built.stat().st_size:
        built.unlink(missing_ok=True)
        log_path = graph.with_suffix(".compile.log")
        log_path.write_text(result.stdout)
        raise TpuError("Google's compiler refused the model (it takes a quantized TFLite "
                       "model the TPU can run whole):\n" + compiler_errors(result.stdout)
                       + f"\n(full log: {log_path})")
    with open(built, "rb") as handle:
        os.fsync(handle.fileno())
    os.replace(built, graph)
    return str(graph)


def _read_exact(fd, size, deadline):
    chunks = []
    while size:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("the native server's reply timed out")
        ready, _, _ = select.select([fd], [], [], remaining)
        if not ready:
            continue
        chunk = os.read(fd, min(size, 1 << 20))
        if not chunk:
            raise EOFError("the native server closed its reply pipe")
        chunks.append(chunk)
        size -= len(chunk)
    return b"".join(chunks)


class GraphServer:
    """One native server process for one compiled graph (a path in the chroot)."""

    def __init__(self, graph, root=ROOT, server=SERVER, preload=PRELOAD,
                 log=os.devnull, start_timeout_s=60.0, extra_env=None,
                 power=DEFAULT_POWER):
        if power not in POWER_STATES:
            raise TpuError(f"unknown power state {power!r}; one of {', '.join(POWER_STATES)}")
        self.graph = graph
        self.power = power
        self.root = root
        self.server = server
        self.preload = preload
        self.log = log
        self.start_timeout_s = start_timeout_s
        self.extra_env = dict(extra_env or {})
        self._proc = self._req = self._rsp = None
        self.input_bytes = None
        self.output_bytes = ()
        self._sequence = 0

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, *exc):
        self.close()

    def _env(self):
        env = {"TPU_POWER_STATE": str(POWER_STATES[self.power])}
        env.update(self.extra_env)
        return env

    def start(self):
        req_r, req_w = os.pipe()
        rsp_r, rsp_w = os.pipe()
        # A fresh launcher joins the stack's namespace and does the chroot;
        # only the bionic server sees the chroot's environment (LD_PRELOAD
        # would break any glibc process).
        command = [sys.executable, "-I", f"{LIB}/omamobile-tpu-exec", "serve", "--log", self.log]
        for key, value in self._env().items():
            command += ["--env", f"{key}={value}"]
        command += ["--", self.server, self.graph]
        env = {"PATH": "/usr/bin:/bin", "OMAMOBILE_TPU_ROOT": self.root, "OMAMOBILE_TPU_RUN": RUN}
        if self.preload:
            env["PRELOAD"] = self.preload
        try:
            self._proc = subprocess.Popen(
                command, stdin=req_r, stdout=rsp_w, stderr=subprocess.DEVNULL,
                env=env, close_fds=True, start_new_session=True,
            )
        finally:
            os.close(req_r)
            os.close(rsp_w)
        self._req, self._rsp = req_w, rsp_r
        deadline = time.monotonic() + self.start_timeout_s
        try:
            magic, version, input_bytes, outputs = HELLO.unpack(
                _read_exact(self._rsp, HELLO.size, deadline))
            if magic != b"TPUS" or version != 1 or not 1 <= outputs <= 8:
                raise TpuError("the native server sent a bad hello")
            sizes = np.frombuffer(_read_exact(self._rsp, 4 * outputs, deadline), "<u4")
        except (TimeoutError, EOFError, OSError) as error:
            self.close()
            raise TpuError(f"the native server did not start: {error}") from error
        except TpuError:
            self.close()
            raise
        self.input_bytes = input_bytes
        self.output_bytes = tuple(int(size) for size in sizes)

    def run(self, data, timeout_s=10.0):
        """Run one input; return ([output byte arrays], device microseconds)."""
        if len(data) != self.input_bytes:
            raise TpuError(
                f"the input is {len(data)} bytes, the graph takes {self.input_bytes}")
        self._sequence += 1
        deadline = time.monotonic() + timeout_s
        try:
            os.write(self._req, REQUEST.pack(b"TREQ", self._sequence, len(data)))
            view = memoryview(data)
            while view:
                view = view[os.write(self._req, view):]
            magic, echoed, status, us = REPLY.unpack(
                _read_exact(self._rsp, REPLY.size, deadline))
            if magic != b"TRSP" or echoed != self._sequence:
                raise TpuError("the native server's reply is out of step")
            if status != 0:
                raise TpuError(f"the TPU request failed with status {status}")
            payload = _read_exact(self._rsp, sum(self.output_bytes), deadline)
        except (TimeoutError, EOFError, OSError) as error:
            self.close()
            raise TpuError(f"the native server was lost: {error}") from error
        except TpuError:
            self.close()
            raise
        outputs, offset = [], 0
        for size in self.output_bytes:
            outputs.append(np.frombuffer(payload, np.uint8, size, offset))
            offset += size
        return outputs, us

    def close(self):
        for fd in (self._req, self._rsp):
            if fd is not None:
                try:
                    os.close(fd)
                except OSError:
                    pass
        self._req = self._rsp = None
        proc, self._proc = self._proc, None
        if proc is not None and proc.poll() is None:
            try:
                os.killpg(proc.pid, signal.SIGTERM)
                proc.wait(timeout=5)
            except (OSError, subprocess.TimeoutExpired):
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                    proc.wait(timeout=5)
                except (OSError, subprocess.TimeoutExpired):
                    pass
