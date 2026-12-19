# SPDX-License-Identifier: MPL-2.0
"""Standalone local 4VL calibration service for ORBVI Studio.

The workflow (jobs, queue, devices, rules) is ``calibration_workflow`` next to this package; the
algorithms are ``hscalib_core`` from the ``engine`` git submodule (ORBVI/hscalib-engine), which
Studio must not modify. Importing ``calibration_workflow`` puts both on ``sys.path`` and on
``PYTHONPATH`` for the worker and job subprocesses.
"""

from calibration_workflow import ENGINE_ROOT, STUDIO_ROOT as BUNDLE_ROOT

__all__ = ["BUNDLE_ROOT", "ENGINE_ROOT"]
