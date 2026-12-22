#!/usr/bin/env python3
"""Shrink a DBRDISK1 APFS Data seed on macOS.

Usage: seed-data-resize.py --gib N BASE.dbr OUTPUT.dbr
The base seed is expanded to a sparse raw image, its APFS container is resized
with diskutil, and the result is repacked with only nonzero pages.  The output
keeps the same volume UUID but has a new seed identity because the size changed.
"""
import argparse
import json
import plistlib
import re
import subprocess
import sys
import time
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "drivers/DarwinBoot/Test"))
import packed_ramdisk

GIB = 1024**3
MIB = 1024**2


def run(*args):
    print("+", " ".join(str(a) for a in args), flush=True)
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


def attached_devices(attached):
    container_hint = "EF57347C-0000-11AA-AA11-00306543ECAC"
    physical, containers = set(), set()
    for entry in attached.get("system-entities", []):
        device = entry.get("dev-entry", "")
        if not re.fullmatch(r"/dev/disk\d+", device):
            continue
        if entry.get("content-hint", "").upper() == container_hint:
            containers.add(device.removeprefix("/dev/"))
        else:
            physical.add(device.removeprefix("/dev/"))
    if len(physical) != 1 or len(containers) > 1:
        sys.exit(f"Unexpected raw image attachment: physical={sorted(physical)}, containers={sorted(containers)}")
    return physical.pop(), next(iter(containers), None)


def wait_for_container(store, expected_uuid, timeout=30, reference=None):
    deadline = time.monotonic() + timeout
    observed = "none"
    print(f"Waiting for APFS container - physical store {store} - UUID {expected_uuid}", flush=True)
    while True:
        try:
            listing = plistlib.loads(subprocess.check_output(
                ["diskutil", "apfs", "list", "-plist", reference or store],
                timeout=min(10, max(0.1, deadline - time.monotonic()))))
            containers = listing.get("Containers", [])
            matches = [entry for entry in containers if any(
                physical.get("DeviceIdentifier") == store for physical in entry.get("PhysicalStores", []))]
            if len(matches) > 1:
                sys.exit(f"Multiple APFS containers claim the attached physical store {store}")
            if matches:
                entry = matches[0]
                if entry.get("APFSContainerUUID", "").lower() != expected_uuid.lower():
                    sys.exit(f"APFS UUID mismatch on {store}: expected {expected_uuid}, "
                             f"found {entry.get('APFSContainerUUID', 'missing')}")
                container = entry["ContainerReference"]
                print(f"APFS container ready - {container} - physical store {store}", flush=True)
                return container
            observed = ", ".join(f"{entry.get('ContainerReference', '?')}:" + "/".join(
                physical.get("DeviceIdentifier", "?") for physical in entry.get("PhysicalStores", []))
                for entry in containers) or "none"
        except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
            observed = f"diskutil query failed ({type(error).__name__})"
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            sys.exit(f"No APFS container found on attached physical store {store} after {timeout}s; "
                     f"expected UUID {expected_uuid}; observed {observed}")
        time.sleep(min(0.5, remaining))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gib", type=int, required=True)
    parser.add_argument("base", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if not 3 <= args.gib <= 1024:
        sys.exit(f"{args.gib} GiB is outside 3..1024")
    if args.output.exists():
        sys.exit("Refuse to overwrite " + str(args.output))

    target = args.gib * GIB
    blob = args.base.read_bytes()
    logical, extents = packed_ramdisk.regions(blob)
    if target >= logical:
        sys.exit(f"The seed already holds {logical // GIB} GiB; resizing needs a smaller size")

    scratch = args.output.parent / "seed-resize-scratch"
    scratch.mkdir(parents=True, exist_ok=True)
    raw = scratch / "seed.raw"
    with raw.open("wb") as handle:
        handle.truncate(logical)
        for offset, data in extents:
            handle.seek(offset)
            handle.write(data)
    with raw.open("rb") as handle:
        header = handle.read(4096)
    if header[32:36] != b"NXSB":
        sys.exit("The seed does not start with an APFS container")
    container_uuid = str(uuid.UUID(bytes=header[72:88]))

    attached = plistlib.loads(run("hdiutil", "attach", "-imagekey", "diskimage-class=CRawDiskImage",
                                  "-nomount", "-nobrowse", "-plist", str(raw)).encode())
    store, reference = attached_devices(attached)
    try:
        container = wait_for_container(store, container_uuid, reference=reference)
        print(f"Shrinking APFS container - {container} - target {args.gib} GiB", flush=True)
        run("diskutil", "apfs", "resizeContainer", container, f"{args.gib}g")
    finally:
        subprocess.run(["hdiutil", "detach", store, "-force"], capture_output=True, check=True)

    with raw.open("rb") as handle:
        header = handle.read(4096)
    if header[32:36] != b"NXSB":
        sys.exit("The resized image does not start with an APFS container")
    if str(uuid.UUID(bytes=header[72:88])) != container_uuid:
        sys.exit("The resized image has a different APFS container UUID")
    block_size = int.from_bytes(header[36:40], "little")
    blocks = int.from_bytes(header[40:48], "little")
    if block_size != 4096 or blocks * block_size > target or blocks * block_size < target - 64 * MIB:
        sys.exit(f"The container is {blocks * block_size} bytes, not the {target} asked for")

    with raw.open("r+b") as handle:
        handle.truncate(target)
    metadata = packed_ramdisk.pack(raw, args.output)
    report = dict(base=str(args.base), gib=args.gib, container_bytes=blocks * block_size, **metadata)
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
