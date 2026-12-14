import json

import numpy as np
import pandas as pd

from msp_tools import train


def _synthetic(sessions_per_class=6, windows=8, seed=0):
    """Two classes that differ clearly in acc_mag_std and cadence."""
    rng = np.random.default_rng(seed)
    rows = []
    for label in (0, 1):
        for s in range(sessions_per_class):
            for w in range(windows):
                row = {f: rng.normal(0, 0.1) for f in train.FEATURES}
                row["acc_mag_std"] = (0.2 if label == 0 else 2.0) + rng.normal(0, 0.05)
                row["cadence_spm"] = (0 if label == 0 else 110) + rng.normal(0, 5)
                row.update(device_id="d", session_id=f"c{label}-s{s}", window_start_us=w, label=label)
                rows.append(row)
    return pd.DataFrame(rows)


def test_grouped_cv_keeps_sessions_together_and_separates_easy_classes():
    df = _synthetic()
    ev = train.evaluate(df, folds=3, seed=1)
    assert ev["folds"] == 3
    for res in ev["results"].values():
        assert res["window_accuracy"] > 0.95
        assert res["session_accuracy"] > 0.95


def test_main_reads_csv_and_writes_metrics(tmp_path):
    csv = tmp_path / "features.csv"
    _synthetic().to_csv(csv, index=False)
    out = tmp_path / "results"
    assert train.main(["--csv", str(csv), "--folds", "3", "--out", str(out)]) == 0
    metrics = json.loads((out / "metrics.json").read_text())
    assert metrics["sessions"] == 12
    assert (out / "confusion_matrix.png").exists()


def test_unlabelled_rows_are_ignored(tmp_path):
    df = _synthetic()
    df.loc[:5, "label"] = -1
    csv = tmp_path / "f.csv"
    df.to_csv(csv, index=False)
    assert (train.load_features(None, str(csv))["label"] >= 0).all()
