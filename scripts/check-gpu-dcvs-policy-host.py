#!/usr/bin/env python3
"""Host ASan/UBSan test for the SM8550 GPU DCVS policy (package/GpuDcvsPolicy.h)."""
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "package" / "tests" / "gpu_dcvs_policy_host.cpp"

with tempfile.TemporaryDirectory() as tmp:
    exe = pathlib.Path(tmp) / "gpu_dcvs_policy_host"
    subprocess.run(
        [
            "clang++",
            "-std=c++17",
            "-O2",
            "-g",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            "-fno-omit-frame-pointer",
            str(SRC),
            "-o",
            str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
