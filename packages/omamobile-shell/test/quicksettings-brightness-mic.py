#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise QuickSettings.qml's brightness streaming and virtual mic fallback
under real Qt bindings via qmltestrunner. Exits 77 without qmltestrunner."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
PLUGIN = HERE.parent / "plugins" / "omamobile.quicksettings"


def extract_section(source, start_marker, end_marker):
    start = source.index(start_marker)
    end = source.index(end_marker, start)
    return source[start:end]


def main():
    source_path = Path(sys.argv[1]) if len(sys.argv) > 1 else PLUGIN / "QuickSettings.qml"
    source = source_path.read_text()
    mic_section = extract_section(
        source,
        "  // ---------------------------------------------------------------- microphone",
        "  // ---------------------------------------------------------------- screenshot",
    )
    brightness_section = extract_section(
        source,
        "  // ---------------------------------------------------------------- brightness",
        "  // ---------------------------------------------------------------- volume",
    )
    template = (HERE / "quicksettings-brightness-mic.qml.in").read_text()
    if template.count("@MIC@") != 1 or template.count("@BRIGHTNESS@") != 1:
        raise RuntimeError("Unexpected template placeholders")

    runner = (
        shutil.which("qmltestrunner6")
        or shutil.which("/usr/lib/qt6/bin/qmltestrunner")
        or shutil.which("/usr/lib64/qt6/bin/qmltestrunner")
        or shutil.which("qmltestrunner")
    )
    if not runner:
        print("quicksettings-brightness-mic: no qmltestrunner")
        return 77

    with tempfile.TemporaryDirectory(prefix="qs-br-mic-") as directory:
        root = Path(directory)
        runtime = root / "runtime"
        runtime.mkdir(mode=0o700)
        stub_dir = root / "StubPipewire"
        stub_dir.mkdir()
        (stub_dir / "qmldir").write_text("singleton Pipewire 1.0 Pipewire.qml\n")
        (stub_dir / "Pipewire.qml").write_text(
            "pragma Singleton\nimport QtQuick\nQtObject { property var defaultAudioSource: null }\n"
        )
        test = root / "tst_brightness_mic.qml"
        qml = template.replace("@MIC@", mic_section).replace("@BRIGHTNESS@", brightness_section)
        test.write_text(qml)

        env = os.environ.copy()
        env.update(
            QT_QPA_PLATFORM="offscreen",
            QT_QUICK_BACKEND="software",
            QT_QPA_PLATFORMTHEME="generic",
            XDG_RUNTIME_DIR=str(runtime),
            QML_DISABLE_DISK_CACHE="1",
        )
        env.pop("QT_PLUGIN_PATH", None)
        env.pop("QT_QPA_GENERIC_PLUGINS", None)
        result = subprocess.run(
            [runner, "-import", str(root), "-input", str(test)],
            env=env,
            capture_output=True,
            text=True,
            timeout=20,
        )
        print(result.stdout + result.stderr, end="")
        return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
