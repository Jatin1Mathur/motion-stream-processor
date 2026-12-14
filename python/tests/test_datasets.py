from pathlib import Path

import numpy as np
import pytest

from msp_tools import datasets

DATA = Path(__file__).resolve().parents[2] / "data" / "basicmotions"


def test_basicmotions_has_80_recordings_of_100_samples():
    recs = datasets.load_basicmotions(DATA)
    assert len(recs) == 80
    assert all(r.samples.shape == (100, 6) for r in recs)
    counts = np.bincount([r.label for r in recs])
    assert counts.tolist() == [20, 20, 20, 20]
    assert len({r.session_id for r in recs}) == 80


def test_stitch_rebuilds_overlapping_windows():
    signal = np.arange(10.0)
    windows = np.stack([signal[0:4], signal[2:6], signal[4:8], signal[6:10]])
    assert datasets._stitch(windows, hop=2).tolist() == signal.tolist()


def _write_fake_har(root: Path, split: str, subjects, labels, length=8):
    base = root / split
    (base / "Inertial Signals").mkdir(parents=True)
    np.savetxt(base / f"subject_{split}.txt", subjects, fmt="%d")
    np.savetxt(base / f"y_{split}.txt", labels, fmt="%d")
    n = len(labels)
    # continuous ramp per channel, cut into 50 %-overlapping windows
    hop = length // 2
    for c in ["total_acc_x", "total_acc_y", "total_acc_z", "body_gyro_x", "body_gyro_y", "body_gyro_z"]:
        ramp = np.arange(hop * (n + 1), dtype=float)
        windows = np.stack([ramp[i * hop : i * hop + length] for i in range(n)])
        np.savetxt(base / "Inertial Signals" / f"{c}_{split}.txt", windows)


def test_ucihar_splits_runs_by_subject_and_activity(tmp_path):
    # subject 1: activity 1 x3 windows, activity 2 x2; subject 2: activity 1 x2
    _write_fake_har(tmp_path, "train", [1, 1, 1, 1, 1, 2, 2], [1, 1, 1, 2, 2, 1, 1])
    _write_fake_har(tmp_path, "test", [3, 3], [4, 4])
    recs = datasets.load_ucihar(tmp_path)
    # runs: (s1, act1) x3, (s1, act2) x2, (s2, act1) x2, (s3, act4) x2; labels are 0-based
    assert [r.label for r in recs] == [0, 1, 0, 3]
    assert [len(r.samples) for r in recs] == [16, 12, 12, 12]  # (n_windows + 1) * hop
    first = recs[0].samples[:, 0]
    assert np.all(np.diff(first) == 1)  # continuous after stitching


def test_recording_rejects_bad_shapes():
    with pytest.raises(ValueError):
        datasets.Recording("x", 0, np.zeros((5, 3)))
    with pytest.raises(ValueError):
        datasets.Recording("x", 0, np.full((5, 6), np.nan))
