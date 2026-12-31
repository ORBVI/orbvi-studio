# SPDX-License-Identifier: MPL-2.0
"""``solve_vins`` job step: solve every exported bag with its own Kalibr parameter set.

Runs in the Kalibr Python environment through ``scripts/kalibr_job.py --mode solve``. The
solve of one bag is the engine's ``hscalib_core.vins_solve.solve_bag``; this module adds the
job directory layout, ``solve-progress.json`` and ``output/kalibr-results.json``.
"""

import json
import time

from hscalib_core.vins_solve import save, solve_bag


def solve(source, kalibr, opencv_version=None):
    """Job step: solve every exported bag with its own parameter set (``parameters.solve``)."""
    request = json.loads(source.read_text(encoding="utf-8"))
    root = source.parent
    out = root / 'output'
    progress = root / 'solve-progress.json'
    sets = request['parameters']['solve']
    solves = []
    for exported in request['export_dependencies']:
        pair = exported['pair_id']
        # Kalibr writes its reports beside the bag. Keep the inputs untouched.
        bag = out / f'{pair}.bag'
        bag.symlink_to(root / 'inputs' / bag.name)

        def report(stage, pair=pair):
            state = json.loads(progress.read_text(encoding="utf-8"))
            state.update(vins_pair_id=pair, vins_stage=stage, updated_unix_ms=round(time.time() * 1000))
            save(progress, state)
            print(f'pair {pair}: {stage}', flush=True)

        try:
            solves.append(dict(pair_id=pair, **solve_bag(kalibr, bag, sets[str(pair)], report)))
        finally:
            bag.unlink()
    save(out / 'kalibr-results.json', dict(
        pairs=[s.pop('camchain_imucam') for s in solves], solves=solves,
        **({'opencv_version': opencv_version} if opencv_version else {})))
