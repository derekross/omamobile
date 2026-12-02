#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Replay bounded stock-init exec traces without touching a phone."""

from pathlib import Path
import os
import shutil
import subprocess
from tempfile import TemporaryDirectory


SOURCE = Path(__file__).with_name("stock-composer-exec-trace.c")
GOOD = """\
# tracer: nop
# entries-in-buffer/entries-written: 6/6
init-1 [000] d.... 30.100: enter: (do_execveat_common+0x0/0x2c4) filename="/system/bin/init"
init-1 [000] d..1. 30.110: exit: (__arm64_sys_execve+0x40/0x58 <- do_execveat_common) result=0
init-101 [000] d.... 31.100: enter: (do_execveat_common+0x0/0x2c4) filename="/system/bin/init"
init-101 [000] d.... 31.101: interpreter_enter: (open_exec+0x0/0x40) filename="/system/bin/bootstrap/linker64"
init-101 [000] d..1. 31.102: interpreter_exit: (load_elf_binary+0x40/0x58 <- open_exec) result=-2
init-101 [000] d..1. 31.110: exit: (__arm64_sys_execve+0x40/0x58 <- do_execveat_common) result=-2
"""

SERVICE = """\
# tracer: nop
# entries-in-buffer/entries-written: 6/6
init-102 [000] d.... 36.100: enter: (do_execveat_common+0x0/0x2c4) filename="/system/bin/servicemanager"
init-102 [000] d.... 36.100: main_enter: (alloc_bprm+0x0/0x40) filename="/system/bin/servicemanager"
init-102 [000] d..1. 36.100: main_exit: (do_execveat_common+0x40/0x58 <- alloc_bprm) result=0xffff800012340000
init-102 [000] d.... 36.101: interpreter_enter: (open_exec+0x0/0x40) filename="/system/bin/bootstrap/linker64"
init-102 [000] d..1. 36.102: interpreter_exit: (load_elf_binary+0x40/0x58 <- open_exec) result=-13
init-102 [000] d..1. 36.110: exit: (__arm64_sys_execve+0x40/0x58 <- do_execveat_common) result=-13
"""

MAIN_DENIED = """\
# tracer: nop
# entries-in-buffer/entries-written: 4/4
init-103 [000] d.... 36.100: enter: (do_execveat_common+0x0/0x2c4) filename="/system/bin/servicemanager"
init-103 [000] d.... 36.101: main_enter: (alloc_bprm+0x0/0x40) filename="/system/bin/servicemanager"
init-103 [000] d..1. 36.102: main_exit: (do_execveat_common+0x40/0x58 <- alloc_bprm) result=-13
init-103 [000] d..1. 36.110: exit: (__arm64_sys_execve+0x40/0x58 <- do_execveat_common) result=-13
"""


def replay(binary, directory, name, content):
    path = directory / name
    path.write_text(content)
    return subprocess.run([binary, "replay", path], capture_output=True, text=True)


def main():
    with TemporaryDirectory() as temporary:
        directory = Path(temporary)
        binary = directory / "collector"
        prebuilt = os.environ.get("TRACE_REPLAY_BINARY")
        if prebuilt:
            shutil.copyfile(prebuilt, binary)
            binary.chmod(0o700)
        else:
            subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                            "-DTRACE_REPLAY", SOURCE, "-o", binary], check=True)
        good = replay(binary, directory, "good", GOOD)
        assert good.returncode == 0, good.stderr
        assert "first failed init exec tid=101 path=/system/bin/init ret=-2" in good.stdout
        assert "first failed stock-init exec tid=101 path=/system/bin/init ret=-2" in good.stdout
        assert "stock-init interpreter open path=/system/bin/bootstrap/linker64 errno=-2" in good.stdout
        assert "first failed init interpreter open path=/system/bin/bootstrap/linker64 errno=-2" in good.stdout
        assert "argv" not in good.stdout and "envp" not in good.stdout

        service = replay(binary, directory, "service", SERVICE)
        assert service.returncode == 0, service.stderr
        assert "first failed init exec tid=102 path=/system/bin/servicemanager ret=-13" in service.stdout
        assert "first failed init executable open path=/system/bin/servicemanager result=bprm" in service.stdout
        assert "first failed init interpreter open path=/system/bin/bootstrap/linker64 errno=-13" in service.stdout

        security_stages = SERVICE.replace(
            "# entries-in-buffer/entries-written: 6/6",
            "# entries-in-buffer/entries-written: 9/9").replace(
            "init-102 [000] d.... 36.101: interpreter_enter:",
            "init-102 [000] d..1. 36.100: creds_result: result=0\n"
            "init-102 [000] d..1. 36.100: check_result: result=0\n"
            "init-102 [000] d..1. 36.100: file_creds_result: result=-13\n"
            "init-102 [000] d.... 36.101: interpreter_enter:")
        staged = replay(binary, directory, "security-stages", security_stages)
        assert staged.returncode == 0, staged.stderr
        assert "security returns creds_for_exec=1/0 check=1/0 creds_from_file=1/-13" in staged.stdout

        early_security = MAIN_DENIED.replace(
            "# entries-in-buffer/entries-written: 4/4",
            "# entries-in-buffer/entries-written: 5/5").replace(
            "result=-13\ninit-103 [000] d..1. 36.110: exit:",
            "result=0xffff800012340000\n"
            "init-103 [000] d..1. 36.105: creds_result: result=-13\n"
            "init-103 [000] d..1. 36.110: exit:")
        early = replay(binary, directory, "early-security", early_security)
        assert early.returncode == 0, early.stderr
        assert "security returns creds_for_exec=1/-13 check=0/0 creds_from_file=0/0" in early.stdout

        # Correlate only the first failed service exec; a denied AVC within
        # its SELinux hook must remain distinct from earlier init activity.
        denied_lsm = early_security.replace(
            "# entries-in-buffer/entries-written: 5/5",
            "# entries-in-buffer/entries-written: 9/9").replace(
            "init-103 [000] d..1. 36.105: creds_result:",
            "init-103 [000] d..1. 36.102: transition_result: result=0\n"
            "init-103 [000] d..1. 36.103: nnp_result: result=0\n"
            "init-103 [000] d..1. 36.104: avc_result: result=-13\n"
            "init-103 [000] d..1. 36.104: selinux_result: result=-13\n"
            "init-103 [000] d..1. 36.105: creds_result:")
        lsm = replay(binary, directory, "denied-lsm", denied_lsm)
        assert lsm.returncode == 0, lsm.stderr
        assert "SELinux returns hook=1/-13 transition=1/0 nnp_nosuid=1/0 avc=1/-13" in lsm.stdout
        assert "0xffff800012340000" not in lsm.stdout

        # The parent computes a service context before forking. Preserve
        # its recent numeric inputs separately from the child exec lookup.
        transition = """\
# tracer: nop
# entries-in-buffer/entries-written: 8/8
init-1 [000] d.... 36.090: parent_transition: ssid=0x63 tsid=0x1e tclass=0x2
init-1 [000] d.... 36.099: parent_transition: ssid=0x63 tsid=0x1d tclass=0x2
init-103 [000] d.... 36.100: enter: filename="/system/bin/servicemanager"
init-103 [000] d.... 36.101: main_enter: filename="/system/bin/servicemanager"
init-103 [000] d..1. 36.102: main_exit: result=0xffff800012340000
init-103 [000] d.... 36.103: kernel_transition: ssid=0x63 tsid=0x1d tclass=0x2
init-103 [000] d..1. 36.104: transition_result: result=0
init-103 [000] d..1. 36.110: exit: result=-13
"""
        sid = replay(binary, directory, "transition", transition)
        assert sid.returncode == 0, sid.stderr
        assert "default transition count=1 ssid=99 tsid=29 tclass=2 paired=1" in sid.stdout
        assert "preceding PID1 transition queries=2" in sid.stdout
        assert "preceding PID1 query 1 ssid=99 tsid=30 tclass=2" in sid.stdout
        assert "preceding PID1 query 2 ssid=99 tsid=29 tclass=2" in sid.stdout

        # A successful transition check followed by a denied entrypoint
        # check must retain both numeric AVC tuples and their return order.
        paired = denied_lsm.replace(
            "# entries-in-buffer/entries-written: 9/9",
            "# entries-in-buffer/entries-written: 12/12").replace(
            "init-103 [000] d..1. 36.104: avc_result: result=-13",
            "init-103 [000] d.... 36.104: avc_args: ssid=0x00000001 tsid=0x00000002 tclass=0x0003 requested=0x00000004\n"
            "init-103 [000] d..1. 36.104: avc_result: result=0\n"
            "init-103 [000] d.... 36.104: avc_args: ssid=0x00000002 tsid=0x00000003 tclass=0x0004 requested=0x00000008\n"
            "init-103 [000] d..1. 36.104: avc_result: result=-13")
        avc = replay(binary, directory, "paired-avc", paired)
        assert avc.returncode == 0, avc.stderr
        assert "first failed init AVC calls=2 complete=1 overflow=0" in avc.stdout
        assert "first failed init AVC 1 ssid=1 tsid=2 tclass=3 requested=0x00000004 result=0" in avc.stdout
        assert "first failed init AVC 2 ssid=2 tsid=3 tclass=4 requested=0x00000008 result=-13" in avc.stdout
        assert "SELinux returns hook=1/-13 transition=1/0 nnp_nosuid=1/0 avc=2/-13" in avc.stdout

        incomplete = paired.replace(
            "# entries-in-buffer/entries-written: 12/12",
            "# entries-in-buffer/entries-written: 11/11").replace(
            "init-103 [000] d.... 36.104: avc_args: ssid=0x00000002 tsid=0x00000003 tclass=0x0004 requested=0x00000008\n", "")
        missing = replay(binary, directory, "unpaired-avc", incomplete)
        assert missing.returncode == 0, missing.stderr
        assert "first failed init AVC calls=1 complete=0 overflow=0" in missing.stdout
        assert "first failed init AVC 1 ssid=" not in missing.stdout

        main_denied = replay(binary, directory, "main-denied", MAIN_DENIED)
        assert main_denied.returncode == 0, main_denied.stderr
        assert "first failed init executable open path=/system/bin/servicemanager errno=-13" in main_denied.stdout
        assert "first failed init interpreter open count=0 complete=0" in main_denied.stdout

        service_opened = replay(binary, directory, "service-opened", SERVICE.replace(
            "interpreter_exit: (load_elf_binary+0x40/0x58 <- open_exec) result=-13",
            "interpreter_exit: (load_elf_binary+0x40/0x58 <- open_exec) result=0xffff800012340000"))
        assert service_opened.returncode == 0, service_opened.stderr
        assert "first failed init interpreter open path=/system/bin/bootstrap/linker64 result=file" in service_opened.stdout
        assert "0xffff800012340000" not in service_opened.stdout

        opened = replay(binary, directory, "opened", GOOD.replace(
            "interpreter_exit: (load_elf_binary+0x40/0x58 <- open_exec) result=-2",
            "interpreter_exit: (load_elf_binary+0x40/0x58 <- open_exec) result=0xffff800012340000"))
        assert opened.returncode == 0, opened.stderr
        assert "stock-init interpreter open path=/system/bin/bootstrap/linker64 result=file" in opened.stdout
        assert "0xffff800012340000" not in opened.stdout

        no_open = replay(binary, directory, "no-open", GOOD.replace(
            "# entries-in-buffer/entries-written: 6/6", "# entries-in-buffer/entries-written: 4/4"
        ).replace(
            'init-101 [000] d.... 31.101: interpreter_enter: (open_exec+0x0/0x40) filename="/system/bin/bootstrap/linker64"\n', ""
        ).replace(
            'init-101 [000] d..1. 31.102: interpreter_exit: (load_elf_binary+0x40/0x58 <- open_exec) result=-2\n', ""))
        assert no_open.returncode == 0 and "stock-init interpreter open count=0 complete=0" in no_open.stdout

        # The old 64-attempt summary can fill with service launches before a
        # later vendor_init failure. Keep the target diagnostic independent.
        early = "".join(
            f'init-{200 + i} [000] d.... 31.{i:03d}: enter: (do_execveat_common+0x0/0x2c4) filename="/apex/bin/service"\n'
            for i in range(64)
        )
        late = GOOD.replace("# entries-in-buffer/entries-written: 6/6",
                            "# entries-in-buffer/entries-written: 70/70").replace(
                                "init-101 [000] d.... 31.100: enter:",
                                early + "init-101 [000] d.... 31.100: enter:")
        later = replay(binary, directory, "later", late)
        assert later.returncode == 0, later.stderr
        assert "first failed stock-init exec tid=101 path=/system/bin/init ret=-2" in later.stdout
        assert "stock-init interpreter open path=/system/bin/bootstrap/linker64 errno=-2" in later.stdout

        lost = replay(binary, directory, "lost", GOOD.replace("6/6", "5/6"))
        assert lost.returncode != 0 and not lost.stdout
        missing = replay(binary, directory, "missing", GOOD.replace(
            "# entries-in-buffer/entries-written: 6/6\n", ""))
        assert missing.returncode != 0 and not missing.stdout
        overflow = replay(binary, directory, "overflow", GOOD + "x" * 1024 + "\n")
        assert overflow.returncode != 0 and not overflow.stdout
        deleted = replay(binary, directory, "deleted", GOOD.replace(
            'filename="/system/bin/init"', 'filename="/system/bin/init (deleted)"'))
        assert deleted.returncode == 0 and "path=/system/bin/init (deleted)" in deleted.stdout
    print("Composer exec trace replay and loss checks passed")


if __name__ == "__main__":
    main()
