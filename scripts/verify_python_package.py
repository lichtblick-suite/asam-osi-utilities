# SPDX-License-Identifier: MPL-2.0
# SPDX-FileCopyrightText: Copyright (c) 2026, Bayerische Motoren Werke Aktiengesellschaft (BMW AG)

"""Verify built Python distribution archives in a clean, isolated virtualenv."""

from __future__ import annotations

import os
import subprocess
import sys
import tarfile
import tempfile
import venv
import zipfile
from pathlib import Path

_SMOKE_TEST_SCRIPT = """
import pathlib
import sys
import tempfile

import osi3
import osi_utilities
from osi3.osi_groundtruth_pb2 import GroundTruth
from osi_utilities import MessageType, MultiTraceReader, MultiTraceWriter, create_reader

venv_root = pathlib.Path(sys.argv[1]).resolve()
osi3_path = pathlib.Path(osi3.__file__).resolve()
pkg_path = pathlib.Path(osi_utilities.__file__).resolve()

if not osi3_path.is_relative_to(venv_root):
    raise AssertionError(f"osi3 imported from outside isolated venv: {osi3_path}")
if not pkg_path.is_relative_to(venv_root):
    raise AssertionError(f"osi_utilities imported from outside isolated venv: {pkg_path}")

with tempfile.TemporaryDirectory() as tmp:
    trace_path = pathlib.Path(tmp) / "verify.mcap"
    with MultiTraceWriter() as writer:
        assert writer.open(trace_path)
        writer.add_channel("osi/gt", GroundTruth)
        writer.add_custom_channel("custom/json", "json")
        gt = GroundTruth()
        gt.timestamp.seconds = 1
        assert writer.write_message(gt, "osi/gt")
        assert writer.write_custom_message("custom/json", b'{"ok":true}', log_time=1_000_000_000)

    reader = create_reader(trace_path)
    with reader:
        assert reader.open(trace_path)
        results = list(reader)
        assert len(results) == 1
        assert results[0].message_type == MessageType.GROUND_TRUTH

print(f"[OK] Isolated wheel import & roundtrip verified (osi3 {osi3.__version__})")
"""


def _verify_wheel_contents(wheel_path: Path) -> None:
    with zipfile.ZipFile(wheel_path) as zf:
        names = set(zf.namelist())

    required = {
        "osi_utilities/__init__.py",
        "osi3/__init__.py",
        "osi3/osi_groundtruth_pb2.py",
        "osi3/osi_version_pb2.py",
    }
    missing = sorted(required - names)
    if missing:
        raise RuntimeError(
            f"Wheel '{wheel_path.name}' is missing required files: {', '.join(missing)}"
        )

    proto_files = sorted(name for name in names if name.endswith(".proto"))
    if proto_files:
        raise RuntimeError(
            f"Wheel '{wheel_path.name}' unexpectedly contains .proto files: {', '.join(proto_files)}"
        )

    osi3_count = sum(1 for name in names if name.startswith("osi3/"))
    print(f"[OK] Wheel '{wheel_path.name}' contents verified ({osi3_count} osi3 files)")


def _verify_sdist_contents(sdist_path: Path) -> None:
    with tarfile.open(sdist_path, "r:gz") as tf:
        names = tf.getnames()

    if not any(name.endswith("/osi3/__init__.py") for name in names):
        raise RuntimeError(
            f"Sdist '{sdist_path.name}' is missing vendored osi3/__init__.py"
        )
    if not any(name.endswith("/osi3/osi_groundtruth_pb2.py") for name in names):
        raise RuntimeError(
            f"Sdist '{sdist_path.name}' is missing vendored osi3/osi_groundtruth_pb2.py"
        )
    print(f"[OK] Sdist '{sdist_path.name}' contents verified")


def _verify_isolated_install(wheel_path: Path) -> None:
    with tempfile.TemporaryDirectory(prefix="osi-pkg-verify-") as tmp:
        tmp_path = Path(tmp)
        venv_dir = tmp_path / "venv"
        venv.create(venv_dir, with_pip=True)

        if os.name == "nt":
            venv_python = venv_dir / "Scripts" / "python.exe"
        else:
            venv_python = venv_dir / "bin" / "python"

        subprocess.run(
            [
                str(venv_python),
                "-m",
                "pip",
                "install",
                "--quiet",
                str(wheel_path.resolve()),
            ],
            check=True,
            cwd=tmp_path,
        )
        subprocess.run(
            [str(venv_python), "-I", "-c", _SMOKE_TEST_SCRIPT, str(venv_dir.resolve())],
            check=True,
            cwd=tmp_path,
        )


def main() -> int:
    dist_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("dist")
    wheels = sorted(dist_dir.glob("*.whl"))
    sdists = sorted(dist_dir.glob("*.tar.gz"))

    if len(wheels) != 1:
        raise RuntimeError(
            f"Expected exactly 1 wheel in '{dist_dir}', found {len(wheels)}: {[w.name for w in wheels]}"
        )
    if len(sdists) != 1:
        raise RuntimeError(
            f"Expected exactly 1 sdist in '{dist_dir}', found {len(sdists)}: {[s.name for s in sdists]}"
        )

    _verify_wheel_contents(wheels[0])
    _verify_sdist_contents(sdists[0])
    _verify_isolated_install(wheels[0])
    return 0


if __name__ == "__main__":
    sys.exit(main())
