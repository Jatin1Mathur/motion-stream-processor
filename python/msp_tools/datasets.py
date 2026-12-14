"""Loaders that turn public IMU datasets into continuous recordings.

A *recording* is one uninterrupted stream of 6-axis samples (ax, ay, az, gx,
gy, gz) with one activity label. The publisher sends each recording as one
session, so the processor never builds a window across two activities.

Supported datasets
------------------
basicmotions
    UEA *BasicMotions* (bundled in ``data/basicmotions``): smartwatch, 10 Hz,
    80 recordings of 10 s, 4 activities. Acceleration is user acceleration in
    m/s^2 (gravity removed), gyroscope in rad/s.
ucihar
    UCI *Human Activity Recognition Using Smartphones* (download with
    ``scripts/download_ucihar.sh``): waist-mounted phone, 50 Hz, 30 subjects,
    6 activities. Uses ``total_acc`` (in g, gravity included) and ``body_gyro``
    (rad/s) from the "Inertial Signals" folders.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

import numpy as np

BASICMOTIONS_LABELS = ["Standing", "Walking", "Running", "Badminton"]
UCIHAR_LABELS = [
    "WALKING",
    "WALKING_UPSTAIRS",
    "WALKING_DOWNSTAIRS",
    "SITTING",
    "STANDING",
    "LAYING",
]


@dataclass(frozen=True)
class DatasetInfo:
    name: str
    sample_rate_hz: int
    labels: list[str]
    # Recommended processor settings for this dataset
    window: int
    hop: int
    step_threshold: float
    acc_unit: str


DATASETS = {
    "basicmotions": DatasetInfo("basicmotions", 10, BASICMOTIONS_LABELS, 50, 25, 1.0, "m/s^2"),
    "ucihar": DatasetInfo("ucihar", 50, UCIHAR_LABELS, 128, 64, 0.1, "g"),
}


@dataclass
class Recording:
    session_id: str
    label: int
    samples: np.ndarray  # shape (n, 6): ax, ay, az, gx, gy, gz

    def __post_init__(self) -> None:
        if self.samples.ndim != 2 or self.samples.shape[1] != 6:
            raise ValueError(f"{self.session_id}: expected (n, 6) samples, got {self.samples.shape}")
        if not np.isfinite(self.samples).all():
            raise ValueError(f"{self.session_id}: non-finite values")


# --------------------------------------------------------------------------- BasicMotions


def _parse_ts(path: Path) -> list[tuple[np.ndarray, str]]:
    """Parses a multivariate sktime/aeon .ts file -> [(array (dims, length), label)]."""
    cases = []
    in_data = False
    for line in path.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if line.lower().startswith("@data"):
            in_data = True
            continue
        if line.startswith("@") or not in_data:
            continue
        *dims, label = line.split(":")
        arr = np.array([[float(v) for v in d.split(",")] for d in dims], dtype=np.float64)
        cases.append((arr, label))
    return cases


def load_basicmotions(data_dir: str | Path) -> list[Recording]:
    data_dir = Path(data_dir)
    recordings = []
    for split in ("TRAIN", "TEST"):
        path = data_dir / f"BasicMotions_{split}.ts"
        if not path.exists():
            raise FileNotFoundError(path)
        for i, (arr, label) in enumerate(_parse_ts(path)):
            if arr.shape[0] != 6:
                raise ValueError(f"{path}: case {i} has {arr.shape[0]} dimensions, expected 6")
            recordings.append(
                Recording(
                    session_id=f"bm-{split.lower()}-{i:03d}",
                    label=BASICMOTIONS_LABELS.index(label),
                    samples=arr.T.copy(),
                )
            )
    return recordings


# --------------------------------------------------------------------------- UCI HAR


def _stitch(windows: np.ndarray, hop: int) -> np.ndarray:
    """Rebuilds a continuous signal from 50 %-overlapping windows (n_windows, length)."""
    if len(windows) == 0:
        return np.empty(0)
    head = windows[:, :hop].reshape(-1)
    return np.concatenate([head, windows[-1, hop:]])


def load_ucihar(data_dir: str | Path) -> list[Recording]:
    """Reads 'UCI HAR Dataset/{train,test}'. Consecutive windows of the same subject and
    activity are stitched back into one continuous recording (they overlap by 50 %)."""
    root = Path(data_dir)
    if (root / "UCI HAR Dataset").is_dir():
        root = root / "UCI HAR Dataset"
    channels = ["total_acc_x", "total_acc_y", "total_acc_z", "body_gyro_x", "body_gyro_y", "body_gyro_z"]
    recordings = []
    for split in ("train", "test"):
        base = root / split
        subjects = np.loadtxt(base / f"subject_{split}.txt", dtype=int)
        labels = np.loadtxt(base / f"y_{split}.txt", dtype=int) - 1  # 1-based in the files
        signals = np.stack(
            [np.loadtxt(base / "Inertial Signals" / f"{c}_{split}.txt") for c in channels], axis=-1
        )  # (n_windows, 128, 6)
        hop = signals.shape[1] // 2
        start = 0
        run = 0
        for i in range(1, len(labels) + 1):
            if i == len(labels) or subjects[i] != subjects[start] or labels[i] != labels[start]:
                chunk = signals[start:i]
                stitched = np.stack([_stitch(chunk[:, :, c], hop) for c in range(6)], axis=1)
                recordings.append(
                    Recording(
                        session_id=f"har-{split}-s{subjects[start]:02d}-r{run:03d}",
                        label=int(labels[start]),
                        samples=stitched,
                    )
                )
                run += 1
                start = i
    return recordings


def load(name: str, data_dir: str | Path) -> list[Recording]:
    if name == "basicmotions":
        return load_basicmotions(data_dir)
    if name == "ucihar":
        return load_ucihar(data_dir)
    raise ValueError(f"unknown dataset '{name}', choose from {sorted(DATASETS)}")
