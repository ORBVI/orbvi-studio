# SPDX-License-Identifier: MPL-2.0
"""ORBVI Studio calibration workflow: jobs, queue and worker, device steps, sample selection,
guidance, quality rules, device packages and product profiles.

The algorithms (TSCM, FAST-Calib2, Kalibr) come from the hscalib-engine git submodule in
``engine/`` (package ``hscalib_core``). Importing this package puts the engine and this
directory on ``sys.path`` and on ``PYTHONPATH`` for the job subprocesses.
"""

import os
import sys
from pathlib import Path

STUDIO_ROOT = Path(__file__).resolve().parent.parent
ENGINE_ROOT = STUDIO_ROOT / "engine"

if not (ENGINE_ROOT / "hscalib_core" / "__init__.py").is_file():
    raise ImportError(f"hscalib-engine submodule missing at {ENGINE_ROOT}: run `git submodule update --init`")


def pythonpath(existing=None):
    """PYTHONPATH for subprocesses that import calibration_workflow and hscalib_core."""
    parts = [str(STUDIO_ROOT), str(ENGINE_ROOT)]
    rest = [p for p in (existing or "").split(os.pathsep) if p and p not in parts]
    return os.pathsep.join(parts + rest)


for _path in (ENGINE_ROOT, STUDIO_ROOT):
    if str(_path) not in sys.path:
        sys.path.insert(0, str(_path))
os.environ["PYTHONPATH"] = pythonpath(os.environ.get("PYTHONPATH"))
