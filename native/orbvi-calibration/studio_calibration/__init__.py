# SPDX-License-Identifier: MPL-2.0
"""Standalone local 4VL calibration service for ORBVI Studio.

The calibration engine is ``hscalib_core`` from the ``engine`` git submodule
(ORBVI/hscalib-engine); Studio must not carry a modified copy of it.
"""

import os
import sys
from pathlib import Path

BUNDLE_ROOT = Path(__file__).resolve().parent.parent
ENGINE_ROOT = BUNDLE_ROOT / "engine"

if not (ENGINE_ROOT / "hscalib_core" / "__init__.py").is_file():
    raise ImportError(f"hscalib-engine submodule missing at {ENGINE_ROOT}: run `git submodule update --init`")
if str(ENGINE_ROOT) not in sys.path:
    sys.path.insert(0, str(ENGINE_ROOT))
# Worker, job and device-control subprocesses (python -m hscalib_core.*) inherit the pinned engine.
if str(ENGINE_ROOT) not in os.environ.get("PYTHONPATH", "").split(os.pathsep):
    os.environ["PYTHONPATH"] = os.pathsep.join(filter(None, [str(ENGINE_ROOT), os.environ.get("PYTHONPATH")]))
