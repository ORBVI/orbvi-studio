import fcntl
import os
import signal
import subprocess
import sys
import threading
import time
from pathlib import Path
from uuid import uuid4

import pytest

from calibration_workflow import worker
from calibration_workflow.store import Store, sha256


def enqueue(store, kind):
    ident = str(uuid4())
    store.directory(ident).mkdir()
    store.enqueue(ident, {"kind": kind, "sn": "unit scheduler"})
    return ident


def start_worker(monkeypatch, store, runner, once=False):
    handlers, errors = {}, []
    monkeypatch.setattr(worker.signal, "signal", lambda signum, callback: handlers.__setitem__(signum, callback))
    monkeypatch.setattr(worker, "run_job", runner)
    def run():
        try:
            worker.work(store.root, once=once)
        except BaseException as error:
            errors.append(error)
    thread = threading.Thread(target=run)
    thread.start()
    return thread, handlers, errors


def test_compute_runs_alongside_capture_and_stays_serial(monkeypatch, tmp_path):
    store = Store(tmp_path / "data")
    capture, compute, next_compute = [enqueue(store, kind) for kind in ("capture_a", "solve_a", "replay_a")]
    started = {ident: threading.Event() for ident in (capture, compute, next_compute)}
    released = {ident: threading.Event() for ident in started}
    saw_stop, calls, active = [], [], set()
    guard = threading.Lock()
    def runner(store, job, stop, lock_fd):
        ident = job["id"]
        assert lock_fd is not None
        with guard:
            if job["kind"] != "capture_a":
                assert not (active - {capture}), "two compute jobs ran concurrently"
            assert ident not in calls
            calls.append(ident)
            active.add(ident)
            started[ident].set()
        while not stop() and not released[ident].wait(.01):
            pass
        if stop():
            saw_stop.append(ident)
        with guard:
            active.remove(ident)
        store.finish(ident, "interrupted" if stop() else "succeeded")
    thread, handlers, errors = start_worker(monkeypatch, store, runner)
    try:
        assert started[capture].wait(2)
        with pytest.raises(ValueError, match="已有预览"):
            enqueue(store, "capture_b")
        assert started[compute].wait(2), "compute waited behind a still-running capture"
        assert not started[next_compute].wait(.3)
        assert store.get(next_compute)["status"] == "queued"
        with (store.root / "worker.lock").open("a") as competing_lock:
            with pytest.raises(BlockingIOError):
                fcntl.flock(competing_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        released[compute].set()
        assert started[next_compute].wait(2)
        assert not released[capture].is_set()
    finally:
        if signal.SIGTERM in handlers:
            handlers[signal.SIGTERM](signal.SIGTERM, None)
        thread.join(timeout=4)
    assert not thread.is_alive()
    assert not errors
    assert set(saw_stop) == {capture, next_compute}
    assert calls == [capture, compute, next_compute]
    assert all(store.get(ident)["status"] != "running" for ident in started)


def test_once_claims_only_one_oldest_job(monkeypatch, tmp_path):
    store = Store(tmp_path / "data")
    capture = enqueue(store, "capture_a")
    compute = enqueue(store, "solve_a")
    calls = []
    def runner(store, job, stop, lock_fd):
        calls.append(job["id"])
        store.finish(job["id"], "succeeded")
    thread, _, errors = start_worker(monkeypatch, store, runner, once=True)
    thread.join(timeout=3)
    assert not thread.is_alive()
    assert not errors
    assert calls == [capture]
    assert store.get(compute)["status"] == "queued"


def test_filtered_claims_are_atomic_and_keep_other_kinds_queued(tmp_path):
    store = Store(tmp_path / "data")
    capture = enqueue(store, "capture_a")
    computes = [enqueue(store, kind) for kind in ("solve_a", "preview_mcap")]
    barrier = threading.Barrier(3)
    results, errors = [], []
    def claim():
        try:
            barrier.wait(timeout=2)
            results.append(store.claim(kinds=("solve_a", "preview_mcap")))
        except BaseException as error:
            errors.append(error)
    threads = [threading.Thread(target=claim) for _ in range(2)]
    for thread in threads:
        thread.start()
    barrier.wait(timeout=2)
    for thread in threads:
        thread.join(timeout=3)
    assert not errors
    assert {job["id"] for job in results} == set(computes)
    assert store.get(capture)["status"] == "queued"
    assert store.claim(kinds=("solve_a", "preview_mcap")) is None
    assert store.claim(kinds=()) is None
    assert store.claim()["id"] == capture


def wait_until(predicate, timeout=4):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(.02)
    return False


@pytest.mark.parametrize("shutdown", ["terminate", "kill"])
def test_real_children_hold_worker_lock_and_stop_or_recover(tmp_path, shutdown):
    store = Store(tmp_path / "data")
    helper = tmp_path / "blocking-child.py"
    helper.write_text("import os,sys,time\nfrom pathlib import Path\n"
                      "root=Path(sys.argv[sys.argv.index('--output')+1]).parent\n"
                      "(root/'child-ready').write_text(str(os.getpid()))\n"
                      "time.sleep(60)\n")
    executable = str(Path(sys.executable).resolve())
    ids = []
    for kind in ("capture_a", "solve_b"):
        ident = str(uuid4())
        store.directory(ident).mkdir()
        store.enqueue(ident, {"id": ident, "kind": kind, "sn": "unit subprocess", "inputs": [], "timeout_seconds": 30,
                              "tool": {"command": [executable, str(helper)], "executable_sha256": sha256(executable),
                                       "command_file_sha256": {str(helper): sha256(helper)}}})
        ids.append(ident)
    command = [executable, "-m", "calibration_workflow", "worker", "--data", str(store.root)]
    process = subprocess.Popen(command, cwd=Path(__file__).resolve().parents[2], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    ready_files = [store.directory(ident) / "child-ready" for ident in ids]
    try:
        assert wait_until(lambda: all(path.exists() and path.read_text() for path in ready_files))
        if shutdown == "terminate":
            process.terminate()
            process.wait(timeout=6)
            assert process.returncode == 0, process.stderr.read().decode()
            assert all(store.get(ident)["status"] == "interrupted" for ident in ids)
        else:
            process.kill()
            process.wait(timeout=3)
            with (store.root / "worker.lock").open("a") as lock:
                with pytest.raises(BlockingIOError):
                    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            # A replacement cannot recover the queue while orphan children write.
            replacement = subprocess.run(command + ["--once"], cwd=Path(__file__).resolve().parents[2], capture_output=True, timeout=3)
            assert replacement.returncode != 0
            assert "此数据目录已有 worker" in replacement.stderr.decode()
            assert all(store.get(ident)["status"] == "running" for ident in ids)
    finally:
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=6)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=3)
        process.stderr.close()
        for path in ready_files:
            if path.exists() and path.read_text():
                try:
                    os.killpg(int(path.read_text()), signal.SIGTERM)
                except ProcessLookupError:
                    pass
    def lock_released():
        with (store.root / "worker.lock").open("a") as lock:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                return True
            except BlockingIOError:
                return False
    assert wait_until(lock_released)
    if shutdown == "kill":
        recovered = subprocess.run(command + ["--once"], cwd=Path(__file__).resolve().parents[2], capture_output=True, timeout=3)
        assert recovered.returncode == 0, recovered.stderr.decode()
        assert all(store.get(ident)["status"] == "interrupted" for ident in ids)
