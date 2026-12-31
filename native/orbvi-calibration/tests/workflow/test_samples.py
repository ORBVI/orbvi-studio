import copy
import json
import os

import pytest

from calibration_workflow.samples import candidate_groups, select_groups
from test_guidance import BOARD, IDS, record, view


def group(seq, stamp, x=640, roles=("front", "right"), recording=True):
    return record(seq, {r: view(r, stamp, cx=x, cy=400, size=280) if r in roles
                        else view(r, stamp, "no_board") for r in IDS}, recording)


def source(records, absent=()):
    return {"records": records, "index": {"complete": True, "roles": {
        role: {"camera_id": ident, "timestamps_ns": [v["views"][role]["timestamp_ns"]
                   for v in records if (v["seq"], role) not in absent]}
        for role, ident in IDS.items()}}}


def test_samples_exclude_preview_empty_duplicates_and_unarchived_groups():
    rows = [group(1, 10, recording=False), group(2, 20, roles=()), group(3, 30),
            group(4, 40), group(5, 50, x=200), group(6, 60, x=1000)]
    chosen = select_groups([source(rows, absent=((6, "rear"),))], BOARD, 0, "sensor", max_images=400)
    assert [v["sequence"] for v in chosen] == [3, 5]
    assert all(v["usable_roles"] == ["front", "right"] for v in chosen)
    assert all(set(v["views"]) == set(IDS) for v in chosen)


def test_capture_candidates_keep_same_pose_until_solve_selection():
    rows = [group(1, 0, recording=False), group(2, 100, roles=()),
            group(3, 200_000_000), group(4, 400_000_000),
            group(5, 600_000_000, roles=('rear',)), group(6, 800_000_000)]
    data = [source(rows, absent=((6, 'left'),))]
    candidates = candidate_groups(data, BOARD, 0, 'sensor')
    assert [g['sequence'] for g in candidates] == [3, 4, 5]
    assert all(set(g['views']) == set(IDS) for g in candidates)
    assert [g['sequence'] for g in select_groups(data, BOARD, 0, 'sensor')] == [3, 5]


def test_candidate_archive_validates_identity_clock_and_sync():
    row = group(1, 100)
    with pytest.raises(ValueError, match='时间域'):
        candidate_groups([source([row])], BOARD, 0, 'realtime')
    wrong = copy.deepcopy(row)
    wrong['views']['right']['camera_id'] = '3'
    with pytest.raises(ValueError, match='身份'):
        candidate_groups([source([wrong])], BOARD, 0, 'sensor')
    row['views']['right']['timestamp_ns'] = '101'
    assert candidate_groups([source([row])], BOARD, 0, 'sensor') == []


def test_supplement_groups_keep_source_boundaries_and_deduplicate_existing_pose():
    chosen = select_groups([source([group(1, 100)]), source([group(1, 100), group(2, 200, x=200)])],
                           BOARD, 0, "sensor", max_images=400)
    assert [(v["source_index"], v["sequence"]) for v in chosen] == [(0, 1), (1, 2)]
    assert len({v["key"] for v in chosen}) == 2


def test_selection_rejects_wrong_identity_clock_and_skew():
    row = group(1, 100)
    wrong = copy.deepcopy(row)
    wrong["views"]["front"]["camera_id"] = "2"
    with pytest.raises(ValueError, match="身份"):
        select_groups([source([wrong])], BOARD, 0, "sensor")
    with pytest.raises(ValueError, match="时间域"):
        select_groups([source([row])], BOARD, 0, "realtime")
    skewed = copy.deepcopy(row)
    skewed["views"]["right"]["timestamp_ns"] = "101"
    assert select_groups([source([skewed])], BOARD, 0, "sensor") == []


def test_sampling_limit_preserves_late_rare_covisibility():
    rows = [group(i, i*100, x=100+i*65) for i in range(1, 12)]
    rows += [group(12, 1200, x=800, roles=("rear", "left"))]
    chosen = select_groups([source(rows)], BOARD, 0, "sensor", max_images=6)
    assert len(chosen) <= 6
    assert any(v["usable_roles"] == ["rear", "left"] for v in chosen)


@pytest.mark.skipif(not os.getenv("HSCALIB_SDK_BRIDGE") or not os.getenv("HSCALIB_MCAP_FIXTURE"), reason="需真实 SDK 与 MCAP")
def test_real_selected_export_preserves_jpeg_bytes_and_rejects_wrong_identity(tmp_path):
    from calibration_workflow.native_sdk import SDK
    sdk = SDK(os.environ["HSCALIB_SDK_BRIDGE"])
    recording = os.environ["HSCALIB_MCAP_FIXTURE"]
    sdk.image_index(recording, tmp_path / "index.json")
    index = json.loads((tmp_path / "index.json").read_text(encoding="utf-8"))
    selection = tmp_path / "selected.tsv"
    selection.write_text("".join(f"0\t{r}\t{IDS[r]}\t{index['roles'][r]['timestamps_ns'][0]}\n" for r in IDS))
    sdk.export_selected(recording, selection, tmp_path / "dataset")
    sdk.mcap_preview(recording, tmp_path / "preview")
    preview = json.loads((tmp_path / "preview/preview.json").read_text(encoding="utf-8"))
    for role in IDS:
        expected = tmp_path / "preview" / preview["frames"][role]["file"]
        actual = tmp_path / "dataset/frames" / role / "0.jpg"
        assert actual.read_bytes() == expected.read_bytes()
    selection.write_text("0\tfront\t2\t1\n")
    with pytest.raises(RuntimeError, match="identity"):
        sdk.export_selected(recording, selection, tmp_path / "wrong")
    assert not list((tmp_path/'wrong').rglob('*.jpg'))
    assert not (tmp_path/'wrong/.selected-export-pending').exists()
    # The exporter may see every requested image before discovering a bad EOF.
    selection.write_text(''.join(f"0\t{r}\t{IDS[r]}\t{index['roles'][r]['timestamps_ns'][0]}\n" for r in IDS))
    from pathlib import Path
    damaged=tmp_path/'truncated.mcap'
    damaged.write_bytes(Path(recording).read_bytes()[:-16])
    with pytest.raises(RuntimeError):
        sdk.export_selected(damaged,selection,tmp_path/'rejected')
    assert not list((tmp_path/'rejected').rglob('*.jpg'))
    assert not (tmp_path/'rejected/.selected-export-pending').exists()
