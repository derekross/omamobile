# SPDX-License-Identifier: MIT
"""The compile and run tools, with the chroot and the native programs faked (no phone)."""
import contextlib
import io
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

from omamobile_tpu import run, tpu


class InChrootTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name) / "chroot"
        self.root.mkdir()
        self.outputs = []

    def tearDown(self):
        self.dir.cleanup()

    def test_inside_is_not_copied(self):
        f = self.root / "data" / "g.dgc0"
        f.parent.mkdir()
        f.write_bytes(b"x")
        self.assertEqual(tpu.in_chroot(str(f), str(self.root)), "/data/g.dgc0")

    def test_outside_is_copied_by_hash(self):
        f = Path(self.dir.name) / "m.tflite"
        f.write_bytes(b"model")
        inside = tpu.in_chroot(str(f), str(self.root))
        self.assertTrue(inside.startswith(tpu.CACHE + "/"))
        self.assertEqual((self.root / inside.lstrip("/")).read_bytes(), b"model")
        self.assertEqual(tpu.in_chroot(str(f), str(self.root)), inside)

    def fake_compiler(self, ok):
        def fake_run(command, **kwargs):
            out = self.root / command[-1].lstrip("/")
            self.outputs.append(command[-1])
            out.parent.mkdir(parents=True, exist_ok=True)
            if ok:
                out.write_bytes(b"graph")
            return mock.Mock(returncode=0 if ok else 1, stdout="error: compiler says no")
        return fake_run

    def test_compile_caches(self):
        f = Path(self.dir.name) / "m.tflite"
        f.write_bytes(b"model")
        with mock.patch.object(tpu.subprocess, "run", side_effect=self.fake_compiler(True)) as r:
            g1 = tpu.compile_model(str(f), str(self.root))
            g2 = tpu.compile_model(str(f), str(self.root))
        self.assertEqual(g1, g2)
        self.assertEqual(Path(g1).read_bytes(), b"graph")
        self.assertEqual(r.call_count, 1)

    def test_compiler_writes_to_the_cache(self):
        # A model already in the chroot may lie in root's folder, which the
        # compiler (the TPU user) can't write: its output goes to the cache
        f = self.root / "data" / "omamobile-tpu" / "selftest" / "m.tflite"
        f.parent.mkdir(parents=True)
        f.write_bytes(b"model")
        with mock.patch.object(tpu.subprocess, "run", side_effect=self.fake_compiler(True)):
            graph = tpu.compile_model(str(f), str(self.root))
        self.assertTrue(self.outputs[0].startswith(tpu.CACHE + "/"), self.outputs)
        self.assertEqual(Path(graph), f.with_suffix(".dgc0"))
        self.assertEqual(Path(graph).read_bytes(), b"graph")

    def test_compile_refusal_is_reported(self):
        f = Path(self.dir.name) / "m.tflite"
        f.write_bytes(b"float model")
        with mock.patch.object(tpu.subprocess, "run", side_effect=self.fake_compiler(False)):
            with self.assertRaisesRegex(tpu.TpuError, "compiler says no"):
                tpu.compile_model(str(f), str(self.root))
        self.assertEqual(list(self.root.rglob("*.dgc0")), [])


class CompilerErrorsTest(unittest.TestCase):
    def test_diagnosis(self):
        text = ("noise\nloc(x): error: 'tfl.custom' op is not supported on DarwiNN. See\n"
                "loc(\"main\"): error: dwc-check-illegal-ops failed: found unsupported ops in func main:\n"
                "\ttfl.custom\nerror: error: UNKNOWN: MLIR TFL -> DWC Conversion failed\n")
        got = tpu.compiler_errors(text)
        self.assertIn("'tfl.custom' op is not supported", got)
        self.assertIn("found unsupported ops in func main: tfl.custom", got)
        self.assertNotIn("noise", got)
        self.assertEqual(got.count("tfl.custom"), 2)


class FakeServer:
    def __init__(self, graph, **kwargs):
        self.graph = graph
        self.input_bytes = 4
        self.output_bytes = (2, 3)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        pass

    def run(self, data):
        return [np.frombuffer(b"ab", np.uint8), np.frombuffer(b"cde", np.uint8)], 1000


class RunTest(unittest.TestCase):
    def test_outputs_written(self):
        with tempfile.TemporaryDirectory() as d:
            inp = Path(d) / "in.bin"
            inp.write_bytes(b"1234")
            out = Path(d) / "out"
            with mock.patch.object(tpu, "check_ready"), \
                    mock.patch.object(tpu, "in_chroot", return_value="/g.dgc0"), \
                    mock.patch.object(tpu, "GraphServer", FakeServer), \
                    contextlib.redirect_stdout(io.StringIO()):
                rc = run.run_main(["/x/g.dgc0", str(inp), "-o", str(out), "--repeat", "2"])
            self.assertEqual(rc, 0)
            self.assertEqual((out / "output0.bin").read_bytes(), b"ab")
            self.assertEqual((out / "output1.bin").read_bytes(), b"cde")

    def test_power_passed(self):
        seen = {}

        class Server(FakeServer):
            def __init__(self, graph, **kwargs):
                super().__init__(graph)
                seen.update(kwargs)

        with tempfile.TemporaryDirectory() as d:
            inp = Path(d) / "in.bin"
            inp.write_bytes(b"1234")
            with mock.patch.object(tpu, "check_ready"), \
                    mock.patch.object(tpu, "in_chroot", return_value="/g.dgc0"), \
                    mock.patch.object(tpu, "GraphServer", Server), \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(run.run_main(["/x/g.dgc0", str(inp)]), 0)
                self.assertEqual(seen["power"], "max")
                self.assertEqual(run.run_main(["/x/g.dgc0", str(inp), "--power", "low"]), 0)
                self.assertEqual(seen["power"], "low")


class PowerStateTest(unittest.TestCase):
    def test_server_env(self):
        self.assertEqual(tpu.GraphServer("/g")._env()["TPU_POWER_STATE"], "7")
        self.assertEqual(tpu.GraphServer("/g", power="min")._env()["TPU_POWER_STATE"], "3")

    def test_unknown_refused(self):
        with self.assertRaises(tpu.TpuError):
            tpu.GraphServer("/g", power="turbo")


if __name__ == "__main__":
    unittest.main()
