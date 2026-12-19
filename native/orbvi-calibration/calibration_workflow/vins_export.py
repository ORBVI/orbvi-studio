# SPDX-License-Identifier: MPL-2.0
"""``export_vins`` job step: write a direction's rectified dataset as ``output/{pair}.bag``.

Runs in the Kalibr Python environment through ``scripts/kalibr_job.py --mode export``. The bag
layout (topics, frame ids, 320 × 256 mono8 images) is the one Studio's Kalibr parameter sets
and result conversion expect; the writing itself is ``hscalib_core.vins_bag.write_bag``.
"""

import json

TOPICS = {'left': '/stereo/left', 'right': '/stereo/right', 'imu': '/timesync/imu/data'}
IMAGE_SIZE = (320, 256)


def export(root, pair):
    from hscalib_core.vins_bag import write_bag

    out = root / 'output'
    frames = {'left': f'pair{pair}_left', 'right': f'pair{pair}_right', 'imu': 'imu'}
    report = write_bag(out / 'dataset', out / f'{pair}.bag', TOPICS, frames, image_size=IMAGE_SIZE)
    report['camera_time'] = 'exposure_midpoint'
    (out / 'bag-report.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8', newline='\n')
