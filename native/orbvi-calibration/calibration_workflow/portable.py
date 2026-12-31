# SPDX-License-Identifier: MPL-2.0
"""File locks and solver process groups on POSIX and Windows.

POSIX: ``flock`` locks, solvers in their own session (killed with ``killpg``), and the
worker lock descriptor is inherited so a surviving solver keeps the data directory locked.
Windows: ``msvcrt`` byte-range locks and ``CREATE_NEW_PROCESS_GROUP``; the lock handle is
not inherited, so on Windows a solver that outlives a killed worker does not hold the lock.
"""
import os
import signal
import subprocess

WINDOWS = os.name == "nt"

if WINDOWS:
    import msvcrt
else:
    import fcntl


def try_lock(stream):
    """Take an exclusive, non-blocking lock on an open file; False if another process holds it."""
    try:
        if WINDOWS:
            stream.seek(0)
            msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
        return True
    except (BlockingIOError, PermissionError):
        return False
    except OSError as error:
        if WINDOWS:  # msvcrt reports a held lock as EACCES / EDEADLOCK
            return False
        raise


def group_options(inherit_fd=None):
    """Popen keyword arguments that start a solver in its own process group."""
    if WINDOWS:
        return {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP}
    return {"start_new_session": True, "pass_fds": () if inherit_fd is None else (inherit_fd,)}


def inherit_options(fd):
    """Popen keyword arguments that let a helper inherit a lock descriptor (POSIX only)."""
    return {} if WINDOWS else {"pass_fds": (fd,)}


def interrupt(process):
    """Ask a solver to stop gracefully (SIGINT / CTRL_BREAK)."""
    process.send_signal(signal.CTRL_BREAK_EVENT if WINDOWS else signal.SIGINT)


def terminate_group(process, force=False):
    """Stop a solver and everything it started."""
    try:
        if WINDOWS:
            if force:
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
            else:
                process.send_signal(signal.CTRL_BREAK_EVENT)
        else:
            os.killpg(process.pid, signal.SIGKILL if force else signal.SIGTERM)
    except (ProcessLookupError, OSError):
        pass
