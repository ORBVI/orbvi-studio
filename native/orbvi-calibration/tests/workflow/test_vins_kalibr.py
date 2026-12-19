"""Studio's VINS job steps: each exported bag is solved with its own Kalibr parameter set."""
import copy
import json
import sys
from pathlib import Path

import pytest

from calibration_workflow import ENGINE_ROOT, vins_kalibr
from calibration_workflow.vins import solve_sets
from hscalib_core import vins_solve

ROOT = Path(__file__).resolve().parents[2]
FOUR = json.loads((ROOT / 'config' / 'vins-solve-4vl.json').read_text(encoding="utf-8"))
LITE = json.loads((ENGINE_ROOT / 'examples' / 'vins' / 'lite-front-right-historical.json').read_text(encoding="utf-8"))


def flag(command, name, count=1):
    index = command.index(name)
    return command[index + 1:index + 1 + count]


def test_studio_set_is_the_engine_reference_set_for_4vl():
    assert FOUR == json.loads((ENGINE_ROOT / 'examples' / 'vins' / '4vl-four-directions.json').read_text(encoding="utf-8"))
    assert vins_solve.parameters(FOUR)


FAKE_KALIBR = '''
import json, sys
from pathlib import Path
cli, args = sys.argv[1], sys.argv[2:]
bag = Path(args[args.index('--bag') + 1])
stem = str(bag.with_suffix(''))
with open(Path(stem).parent / 'calls.jsonl', 'a') as calls:
    calls.write(json.dumps([cli, args]) + '\\n')
if cli == 'kalibr_calibrate_cameras':
    Path(stem + '-camchain.yaml').write_text('cam0: {}\\n')
else:
    Path(stem + '-camchain-imucam.yaml').write_text('cam0: {timeshift_cam_imu: 0.001}\\n')
    Path(stem + '-results-imucam.txt').write_text(
        'Reprojection error (cam0) [px]: mean 0.1, median 0.1\\nReprojection error (cam1) [px]: mean 0.2, median 0.2\\n')
    print('[0.0]: J: 100\\n[1]: J: 50, dJ: 50\\n[2]: J: 40, dJ: 10')
'''


def test_job_solve_uses_each_bags_own_parameters_and_records_them(tmp_path, monkeypatch):
    pytest.importorskip('yaml')
    fake = tmp_path / 'fake_kalibr.py'
    fake.write_text(FAKE_KALIBR)
    monkeypatch.setattr(vins_solve, 'imu_stamps', lambda bag, topic: [0, 5_000_000, 10_000_000])
    root = tmp_path / 'job'
    (root / 'inputs').mkdir(parents=True)
    (root / 'output').mkdir()
    for pair in (0, 2):
        (root / 'inputs' / f'{pair}.bag').write_bytes(b'bag')
    windowed = copy.deepcopy(LITE)
    sets = {'0': FOUR, '2': windowed}
    request = dict(parameters=dict(solve=sets), export_dependencies=[dict(pair_id=0), dict(pair_id=2)])
    (root / 'job-input.json').write_text(json.dumps(request))
    (root / 'solve-progress.json').write_text('{}')
    vins_kalibr.solve(root / 'job-input.json', [sys.executable, str(fake)], opencv_version='4.13.0')

    results = json.loads((root / 'output' / 'kalibr-results.json').read_text(encoding="utf-8"))
    assert results['opencv_version'] == '4.13.0'
    assert results['pairs'] == [{'cam0': {'timeshift_cam_imu': 0.001}}] * 2
    assert [s['pair_id'] for s in results['solves']] == [0, 2]
    assert results['solves'][0]['parameters'] == FOUR and results['solves'][1]['parameters'] == windowed
    assert results['solves'][0]['imu']['update_rate'] == 200.0
    assert results['solves'][1]['imu']['update_rate'] == pytest.approx(200.0)  # measured: 2 / 10 ms
    assert results['solves'][1]['sampling'] == dict(
        interval_s=[32.664, 128.664], image_selection_rate_hz=15, imu_samples=3,
        measured_imu_rate_hz=pytest.approx(200.0), imu_rate_hz=pytest.approx(200.0))
    assert results['solves'][1]['optimization']['iterations'] == 2
    calls = [json.loads(line) for line in (root / 'output' / 'calls.jsonl').read_text(encoding="utf-8").splitlines()]
    assert [c[0] for c in calls] == ['kalibr_calibrate_cameras', 'kalibr_calibrate_imu_camera'] * 2
    assert '--bag-from-to' not in calls[1][1] and flag(calls[3][1], '--bag-from-to', 2) == ['32.664', '128.664']
    assert not (root / 'output' / '0.bag').exists() and (root / 'inputs' / '0.bag').read_bytes() == b'bag'
    assert json.loads((root / 'solve-progress.json').read_text(encoding="utf-8"))['vins_pair_id'] == 2


def test_job_parameter_sets_cover_every_selected_bag_and_match_the_board():
    board = dict(columns=11, rows=8, square_mm=50)
    assert solve_sets(LITE, {0}, board) == {'0': LITE}
    assert solve_sets(FOUR, {0, 1, 2, 3}, board) == {str(p): FOUR for p in range(4)}
    assert solve_sets({'1': LITE, '0': FOUR}, {0, 1}, board) == {'0': FOUR, '1': LITE}
    with pytest.raises(ValueError, match='solve_parameters'):
        solve_sets(None, {0}, board)
    with pytest.raises(ValueError, match='各提供一组'):
        solve_sets({'0': FOUR}, {0, 1}, board)
    with pytest.raises(ValueError, match='棋盘'):
        solve_sets(FOUR, {0}, dict(board, square_mm=40))
