#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Repack the exact private D1 Composer stream as four labeled RAM EROFS images.

The input is the restricted-init ``composer-egl.tar.zst`` fixture. Its D1
contents stay private; this script contains only hashes, layout, and labels.
The resulting archive is meant for a RAM-backed receiver, not a UFS partition.
"""

import argparse
import hashlib
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tarfile
from tempfile import NamedTemporaryFile, TemporaryDirectory


PARTS = ("product", "system", "system_ext", "vendor")
UUIDS = {
    "product": "0e07a38c-f82b-551d-8d86-8beeef56efa6",
    "system": "69be56ca-3674-5b9c-988a-09cadd6447c6",
    "system_ext": "413031a1-1603-5c20-afc2-bf55ba69c8e7",
    "vendor": "59f40e6b-a7a5-5c62-9895-484c87587f89",
}
IMAGE_HASHES = {
    "product": (10_731_520, "bd8d0eef88e50ceaccce0cb9e6e3743d323f28fa26ee2eb6d970614b6fdde76f"),
    "system": (65_724_416, "c6f0ae1618c8a2e17bcaff2a13bb6f75a300c2e24cc685717c84de19469b5bb2"),
    "system_ext": (69_632, "91b38410e2f0fb543f15ce0d38341201fe870832f2575b954e58afedeab01c10"),
    "vendor": (52_322_304, "05cbd55bced6ca430c9970abe0eaa8820f6047223080ef8c388c83a5d9b1a720"),
}
CONTEXT_PATHS = (
    "system/etc/selinux/plat_file_contexts",
    "system_ext/etc/selinux/system_ext_file_contexts",
    "product/etc/selinux/product_file_contexts",
    "vendor/etc/selinux/vendor_file_contexts",
    "vendor/odm/etc/selinux/odm_file_contexts",
)
EXTRA_CONTEXTS = (
    b"/system/etc/grizzly-composer/apex-root u:object_r:apex_mnt_dir:s0\n",
    rb"/system/etc/grizzly-composer/apex-root/com\.android\.runtime(@1)? u:object_r:apex_mnt_dir:s0" + b"\n",
    rb"/system/etc/grizzly-composer/apex-root/com\.android\.i18n(@1)? u:object_r:apex_mnt_dir:s0" + b"\n",
    rb"/system/etc/grizzly-composer/apex-root/apex-info-list\.xml u:object_r:apex_info_file:s0" + b"\n",
    b"/system/etc/grizzly-composer/linkerconfig-root(/.*)? u:object_r:linkerconfig_file:s0\n",
)
APEX_LINKS = {
    "system/bin/linker64": "/apex/com.android.runtime/bin/linker64",
    **{f"system/lib64/{name}.so": f"/apex/com.android.runtime/lib64/bionic/{name}.so"
       for name in ("libc", "libdl", "libdl_android", "libm")},
    "odm/etc": "/vendor/odm/etc",
}
INPUT_SIZE = 123_929_245
INPUT_SHA256 = "2a1ee3e0ed9d76192ad84d59457c53c55513eaa50beaa1c4619bd739c569d090"
CONTEXT_SHA256 = "6b06eff6cd7cc9f8103ca373d15ab3e9665f847fb06dcc0e002b6252a763866f"
GENERATED_CONTEXT_SHA256 = "3ecc696df799c3bc6ea0d0d2dcb25c5bb307e252fc42e2526cbb1c06bb81e14f"
INIT_RC_SHA256 = "6e01b402f692c30ae1f6e10594a8265232a0213c52688c693653fce1ae0236bd"
MKFS_SHA256 = "2d788644a67d905e6d2e5d27d35533f7e2207133526d575bfed905e1e8140f09"
OUTPUT_SIZE = 127_569_766
OUTPUT_SHA256 = "f96e714dfaca1bb6c77998fbcaea5a056f9b1158a114ceb38c6e9dfc9e575dbe"
MAX_PAYLOAD = 150_000_000


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def checked_member_path(root, name):
    path = PurePosixPath(name)
    if name.startswith("/") or any(bit in ("", ".", "..") for bit in name.split("/")):
        raise ValueError(f"unsafe archive path {name!r}")
    if path.parts[0] not in (*PARTS, "odm", "linkerconfig"):
        raise ValueError(f"unexpected archive root {name!r}")
    target = root.joinpath(*path.parts)
    if any(parent.is_symlink() for parent in target.parents if parent != root.parent):
        raise ValueError(f"archive member traverses a symlink: {name!r}")
    return target


def extract_pinned_input(archive, root):
    if archive.stat().st_size != INPUT_SIZE or digest(archive) != INPUT_SHA256:
        raise ValueError("Composer input differs from the pinned exact D1 stream")
    counts = {"file": 0, "link": 0, "dir": 0}
    links = {}
    seen = set()
    with subprocess.Popen(["zstd", "-q", "-d", "-c", str(archive)],
                          stdout=subprocess.PIPE) as decompressor:
        with tarfile.open(fileobj=decompressor.stdout, mode="r|") as stream:
            for member in stream:
                name = member.name.rstrip("/")
                if name in seen:
                    raise ValueError(f"duplicate archive member {name!r}")
                seen.add(name)
                target = checked_member_path(root, name)
                if member.isdir():
                    target.mkdir(parents=True, exist_ok=True)
                    target.chmod(member.mode & 0o777)
                    counts["dir"] += 1
                elif member.isfile():
                    target.parent.mkdir(parents=True, exist_ok=True)
                    with stream.extractfile(member) as source, target.open("xb") as dest:
                        shutil.copyfileobj(source, dest)
                    if target.stat().st_size != member.size:
                        raise ValueError(f"short Composer member {name!r}")
                    target.chmod(member.mode & 0o777)
                    counts["file"] += 1
                elif member.issym():
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.symlink_to(member.linkname)
                    links[name] = member.linkname
                    counts["link"] += 1
                else:
                    raise ValueError(f"unsupported Composer member {name!r}")
        decompressor.stdout.close()
        if decompressor.wait():
            raise ValueError("Composer input decompression failed")
    if counts != {"file": 509, "link": 6, "dir": 42} or links != APEX_LINKS:
        raise ValueError(f"unexpected restricted Composer inventory: {counts}")
    if not (root / "system/bin/init").is_file() or not (
            root / "vendor/bin/hw/android.hardware.composer.drm-hwc3-service").is_file():
        raise ValueError("missing D1 init or Composer executable")


def make_contexts(root, destination):
    contexts = b"".join((root / name).read_bytes() + b"\n" for name in CONTEXT_PATHS)
    if hashlib.sha256(contexts).hexdigest() != CONTEXT_SHA256:
        raise ValueError("stock D1 file contexts changed")
    contexts += b"".join(EXTRA_CONTEXTS)
    if hashlib.sha256(contexts).hexdigest() != GENERATED_CONTEXT_SHA256:
        raise ValueError("generated D1 file contexts changed")
    destination.write_bytes(contexts)


def stage_labeled_parents(root):
    system = root / "system"
    composer = system / "etc/grizzly-composer"
    apex = composer / "apex-root"
    linkerconfig = composer / "linkerconfig-root"
    for directory in (apex, linkerconfig):
        directory.mkdir(mode=0o755)
        directory.chmod(0o755)
    for name in ("com.android.runtime", "com.android.i18n"):
        mountpoint = apex / name
        mountpoint.mkdir(mode=0o755)
        mountpoint.chmod(0o755)
        (apex / f"{name}@1").symlink_to(f"/apex/{name}")
    shutil.copyfile(composer / "apex-info-list.xml", apex / "apex-info-list.xml")
    shutil.copyfile(composer / "ld.config.txt", linkerconfig / "ld.config.txt")
    (apex / "apex-info-list.xml").chmod(0o644)
    (linkerconfig / "ld.config.txt").chmod(0o644)
    init_rc = Path(__file__).with_name("stock-composer-init.rc")
    if digest(init_rc) != INIT_RC_SHA256:
        raise ValueError("restricted Composer init.rc changed")
    target = system / "etc/init/hw/init.rc"
    shutil.copyfile(init_rc, target)
    target.chmod(0o644)


def build_images(work, image, offline_tools=False):
    commands = ([
        "test -x /usr/bin/mkfs.erofs",
        "test -x /usr/bin/fsck.erofs",
    ] if offline_tools else [
        "if ! command -v mkfs.erofs >/dev/null; then",
        "  apt-get update -qq",
        "  DEBIAN_FRONTEND=noninteractive apt-get install -y -qq erofs-utils >/dev/null",
        "fi",
    ]) + [
        f'test "$(sha256sum /usr/bin/mkfs.erofs | cut -d " " -f1)" = "{MKFS_SHA256}"',
    ]
    for part in PARTS:
        commands.extend((
            "mkfs.erofs "
            f"--mount-point=/{part} --file-contexts=/work/combined_file_contexts "
            "--force-uid=0 --force-gid=0 --workers=1 -T 0 "
            f"-U {UUIDS[part]} -z zstd,level=9 -C 65536 "
            f"/work/images/{part}.erofs /work/root/{part} "
            f">/work/images/{part}.mkfs.log 2>&1",
            f"fsck.erofs --extract /work/images/{part}.erofs",
        ))
    docker = ["docker", "run", "--rm"]
    if offline_tools:
        docker.extend(("--pull=never", "--network=none"))
    subprocess.run([*docker, "-v", f"{work}:/work", image,
                    "sh", "-ec", "\n".join(commands)], check=True)
    for part, expected in IMAGE_HASHES.items():
        path = work / "images" / f"{part}.erofs"
        if (path.stat().st_size, digest(path)) != expected:
            raise ValueError(f"non-reproducible {part} EROFS image")


def pack_images(images, output):
    with NamedTemporaryFile(prefix=".grizzly-erofs-", suffix=".tar.zst",
                            dir=output.parent, delete=False) as temporary:
        temporary_path = Path(temporary.name)
        try:
            with subprocess.Popen(["zstd", "-q", "-3", "-c"],
                                  stdin=subprocess.PIPE, stdout=temporary) as compressor:
                with tarfile.open(fileobj=compressor.stdin, mode="w|",
                                  format=tarfile.USTAR_FORMAT) as stream:
                    for part in PARTS:
                        path = images / f"{part}.erofs"
                        entry = tarfile.TarInfo(path.name)
                        entry.size = path.stat().st_size
                        entry.mtime = entry.uid = entry.gid = 0
                        entry.mode = 0o644
                        with path.open("rb") as source:
                            stream.addfile(entry, source)
                compressor.stdin.close()
                if compressor.wait():
                    raise ValueError("Composer image compression failed")
            size = temporary_path.stat().st_size
            sha256 = digest(temporary_path)
            if size > MAX_PAYLOAD or (size, sha256) != (OUTPUT_SIZE, OUTPUT_SHA256):
                raise ValueError(f"non-reproducible Composer archive: {size} bytes {sha256}")
            os.replace(temporary_path, output)
        finally:
            temporary_path.unlink(missing_ok=True)


def main():
    os.umask(0o077)
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("composer_tar_zst", type=Path, help="private exact D1 restricted Composer stream")
    cli.add_argument("output", type=Path, help="private four-image EROFS tar.zst")
    cli.add_argument("--docker-image", default="grizzly-d1-kbuild:local",
                     help="Debian arm64 image providing exact erofs-utils 1.8.6")
    cli.add_argument("--offline-tools", action="store_true",
                     help="require local Docker image and pinned preinstalled EROFS tools; disable network and pulls")
    args = cli.parse_args()
    try:
        archive = args.composer_tar_zst.resolve(strict=True)
        output = args.output.resolve()
        if output.is_relative_to(Path(__file__).resolve().parents[3]):
            raise ValueError("private D1 images must be written outside the repository")
        if output.exists():
            raise ValueError(f"output already exists: {output}")
        output.parent.mkdir(parents=True, exist_ok=True)
        scratch_base = Path("/private/tmp") if Path("/private/tmp").is_dir() else None
        with TemporaryDirectory(prefix="grizzly-composer-erofs.", dir=scratch_base) as directory:
            work = Path(directory)
            root = work / "root"
            root.mkdir()
            (work / "images").mkdir()
            extract_pinned_input(archive, root)
            stage_labeled_parents(root)
            make_contexts(root, work / "combined_file_contexts")
            build_images(work, args.docker_image, args.offline_tools)
            pack_images(work / "images", output)
        print(f"{output}: {OUTPUT_SIZE} bytes sha256={OUTPUT_SHA256}")
    except (OSError, ValueError, subprocess.SubprocessError, tarfile.TarError) as error:
        cli.exit(1, f"D1 Composer EROFS repack failed: {error}\n")


if __name__ == "__main__":
    main()
