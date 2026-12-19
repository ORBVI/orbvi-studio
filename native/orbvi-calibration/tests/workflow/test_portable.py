# SPDX-License-Identifier: MPL-2.0
"""Locks and solver process groups used by the worker, store and installer."""
import os
from pathlib import Path
import subprocess
import sys
import time

from calibration_workflow.portable import group_options, terminate_group, try_lock

ENGINE = Path(__file__).resolve().parents[2]
CHILD_ENV = {**os.environ, "PYTHONPATH": str(ENGINE)}  # works from consumer repositories too


def test_lock_is_exclusive_across_processes(tmp_path):
    path = tmp_path / "worker.lock"
    with path.open("a") as held:
        assert try_lock(held)
        probe = ("import sys; from calibration_workflow.portable import try_lock\n"
                 f"sys.exit(0 if try_lock(open({str(path)!r}, 'a')) else 3)")
        assert subprocess.run([sys.executable, "-c", probe], env=CHILD_ENV).returncode == 3
    assert subprocess.run([sys.executable, "-c", probe], env=CHILD_ENV).returncode == 0


def test_terminate_group_stops_the_solver_and_its_children(tmp_path):
    marker = tmp_path / "child.pid"
    script = ("import subprocess, sys, time\n"
              f"child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'])\n"
              f"open({str(marker)!r}, 'w').write(str(child.pid))\n"
              "time.sleep(60)\n")
    process = subprocess.Popen([sys.executable, "-c", script], **group_options())
    deadline = time.monotonic() + 10
    while not marker.exists() and time.monotonic() < deadline:
        time.sleep(0.05)
    terminate_group(process, force=True)
    assert process.wait(timeout=10) != 0
    child = int(marker.read_text(encoding="utf-8"))
    if sys.platform != "win32":
        time.sleep(0.2)
        try:
            os.kill(child, 0)
            alive = True
        except ProcessLookupError:
            alive = False
        assert not alive
