#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Run Studio's ``export_vins`` / ``solve_vins`` job steps with the engine's ROS-free Kalibr build.

The worker appends ``--job-input <job-input.json>`` and runs this in the job directory. Export
writes ``output/{pair}.bag`` and ``output/bag-report.json``; solve writes
``output/{pair}-{stage}.log``, updates ``solve-progress.json`` and writes
``output/kalibr-results.json``. Kalibr CLIs run through the engine's
``engine/scripts/kalibr_native.py --run``.

Run it with the Python interpreter of the Kalibr environment and point ``--kalibr-prefix`` at the
``site-packages`` directory of the Kalibr install::

    tools.solve_vins.command = [<env>/bin/python, scripts/kalibr_job.py,
                                --kalibr-prefix, <install>/lib/python3.X/site-packages, --mode, solve]
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path

STUDIO_ROOT = Path(__file__).resolve().parent.parent


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0], allow_abbrev=False)
    parser.add_argument("--kalibr-prefix", default=os.environ.get("KALIBR_PREFIX"),
                        help="site-packages directory of the Kalibr install (or KALIBR_PREFIX)")
    parser.add_argument("--mode", choices=("export", "solve"), required=True)
    parser.add_argument("--job-input", type=Path, required=True)
    args = parser.parse_args(argv)
    if not args.kalibr_prefix or not Path(args.kalibr_prefix).is_dir():
        parser.error("--kalibr-prefix must name the Kalibr install's site-packages directory")
    source = args.job_input.resolve(strict=True)
    if not source.is_relative_to(Path.cwd().resolve()):
        parser.error(f"--job-input must be inside the job directory {Path.cwd().resolve()}: {args.job_input}")
    sys.path.insert(0, str(STUDIO_ROOT))
    import calibration_workflow  # puts the engine on sys.path
    from hscalib_core.kalibr import run_prefix

    if args.mode == "export":
        from calibration_workflow.vins_export import export

        export(source.parent, json.loads(source.read_text(encoding="utf-8"))["parameters"]["pair_id"])
        return 0
    from calibration_workflow.vins_kalibr import solve

    info = Path(args.kalibr_prefix) / "kalibr_build_info.json"
    opencv = json.loads(info.read_text(encoding="utf-8")).get("opencv_version") if info.is_file() else None
    solve(source, run_prefix(sys.executable, Path(args.kalibr_prefix).resolve()), opencv_version=opencv)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
