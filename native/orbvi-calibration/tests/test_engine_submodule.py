# SPDX-License-Identifier: MPL-2.0
"""Drift guard: the calibration engine comes only from the pinned ORBVI/hscalib-engine submodule."""

import shutil
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import studio_calibration  # noqa: E402
import hscalib_core  # noqa: E402

ENGINE = ROOT / "engine"


class EngineSubmoduleTests(unittest.TestCase):
    def test_no_vendored_engine_copy(self) -> None:
        self.assertFalse((ROOT / "hscalib").exists(), "engine code belongs in ORBVI/hscalib-engine, not hscalib/")
        duplicated = {p.name for p in (ROOT / "scripts").glob("*.py")} & {p.name for p in (ENGINE / "scripts").glob("*.py")}
        self.assertFalse(duplicated, f"engine scripts copied into scripts/: {sorted(duplicated)}")

    def test_workflow_and_engine_do_not_overlap(self) -> None:
        workflow = {p.stem for p in (ROOT / "calibration_workflow").glob("*.py")} - {"__init__", "__main__"}
        engine = {p.stem for p in (ENGINE / "hscalib_core").glob("*.py")} - {"__init__", "__main__"}
        self.assertFalse(workflow & engine, f"modules in both calibration_workflow and the engine: {sorted(workflow & engine)}")

    def test_engine_is_imported_from_the_submodule(self) -> None:
        self.assertEqual(Path(studio_calibration.ENGINE_ROOT).resolve(), ENGINE.resolve())
        self.assertEqual(Path(hscalib_core.__file__).resolve().parent, (ENGINE / "hscalib_core").resolve())

    @unittest.skipIf(not shutil.which("git") or not (ENGINE / ".git").exists(), "not a git checkout")
    def test_submodule_matches_pinned_commit_without_local_edits(self) -> None:
        status = subprocess.run(["git", "submodule", "status", "--", "engine"], cwd=ROOT,
                                capture_output=True, text=True, check=True).stdout
        self.assertTrue(status.startswith(" "), f"engine submodule is not at the pinned commit: {status.strip()}")
        dirty = subprocess.run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=ENGINE,
                               capture_output=True, text=True, check=True).stdout
        self.assertEqual(dirty, "", f"commit engine changes to ORBVI/hscalib-engine first:\n{dirty}")


if __name__ == "__main__":
    unittest.main()
