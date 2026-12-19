import copy

import pytest

from calibration_workflow.products import bindings
from calibration_workflow.samples import select_groups
from test_guidance import BOARD
from test_samples import group, source


def test_lite_uses_existing_selection_with_its_own_camera_ids():
    rows = [group(1, 100), group(2, 200), group(3, 300, x=200)]
    legacy = select_groups([source(copy.deepcopy(rows))], BOARD, 0, "sensor")
    lite_rows = copy.deepcopy(rows)
    lite_source = source(lite_rows)
    for role, camera_id in bindings("4V Lite").items():
        lite_source["index"]["roles"][role]["camera_id"] = camera_id
        for row in lite_rows:
            row["views"][role]["camera_id"] = camera_id
    selected = select_groups([lite_source], BOARD, 0, "sensor", model="4V Lite")
    assert [g["sequence"] for g in selected] == [g["sequence"] for g in legacy] == [1, 3]
    assert selected[0]["views"]["front"]["camera_id"] == "1"
    lite_rows[0]["views"]["front"]["camera_id"] = "3"
    with pytest.raises(ValueError, match="身份"):
        select_groups([lite_source], BOARD, 0, "sensor", model="4V Lite")
