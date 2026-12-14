"""Activity classification from the features the C++ processor stored.

Reads ``motion_features`` (PostgreSQL or the processor's CSV output), trains a
classifier and evaluates it with **grouped** cross-validation: all windows of
one recording (session) are in the same fold. Windows of one recording overlap
by 50 % and are nearly identical, so a plain random split would leak test data
into training and report a too-good accuracy.

Example::

    python -m msp_tools.train --db postgresql://msp:msp@localhost/msp --dataset basicmotions
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import numpy as np
import pandas as pd
from sklearn.ensemble import RandomForestClassifier
from sklearn.linear_model import LogisticRegression
from sklearn.metrics import accuracy_score, confusion_matrix, f1_score
from sklearn.model_selection import StratifiedGroupKFold
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler

from . import datasets

FEATURES = [
    "acc_mag_mean", "acc_mag_std", "acc_mag_min", "acc_mag_max",
    "ax_mean", "ay_mean", "az_mean", "ax_std", "ay_std", "az_std",
    "gyro_mag_mean", "gyro_mag_std", "sma", "jerk", "dominant_freq_hz",
    "steps", "cadence_spm", "pitch_deg", "roll_deg",
]

QUERY = f"""
SELECT device_id, session_id, window_start_us, label, {", ".join(FEATURES)}
FROM motion_features
WHERE label >= 0
ORDER BY device_id, session_id, window_start_us
"""


def load_features(db: str | None, csv: str | None) -> pd.DataFrame:
    if db:
        import psycopg

        with psycopg.connect(db) as conn, conn.cursor() as cur:
            cur.execute(QUERY)
            cols = [c.name for c in cur.description]
            df = pd.DataFrame(cur.fetchall(), columns=cols)
    elif csv:
        df = pd.read_csv(csv)
        df = df[df["label"] >= 0]
    else:
        raise ValueError("give --db or --csv")
    if df.empty:
        raise ValueError("no labelled feature rows found - did the processor run?")
    df[FEATURES] = df[FEATURES].astype(float)
    return df.reset_index(drop=True)


def models(seed: int) -> dict:
    return {
        "random_forest": RandomForestClassifier(n_estimators=300, random_state=seed, n_jobs=-1),
        "logistic_regression": make_pipeline(StandardScaler(), LogisticRegression(max_iter=2000)),
    }


def evaluate(df: pd.DataFrame, folds: int, seed: int) -> dict:
    """Grouped CV for each model. Returns metrics and out-of-fold predictions of the best."""
    X = df[FEATURES].to_numpy()
    y = df["label"].to_numpy()
    groups = df["session_id"].to_numpy()
    n_groups = len(np.unique(groups))
    folds = min(folds, n_groups, int(pd.Series(y).groupby(groups).first().value_counts().min()))
    if folds < 2:
        raise ValueError("need at least 2 recordings per class for grouped cross-validation")
    cv = StratifiedGroupKFold(n_splits=folds, shuffle=True, random_state=seed)

    results = {}
    for name, model in models(seed).items():
        pred = np.empty_like(y)
        for train_idx, test_idx in cv.split(X, y, groups):
            model.fit(X[train_idx], y[train_idx])
            pred[test_idx] = model.predict(X[test_idx])
        # Session-level: majority vote over a recording's windows.
        votes = pd.DataFrame({"g": groups, "y": y, "p": pred}).groupby("g").agg(
            y=("y", "first"), p=("p", lambda s: s.mode().iloc[0])
        )
        results[name] = {
            "window_accuracy": float(accuracy_score(y, pred)),
            "window_macro_f1": float(f1_score(y, pred, average="macro")),
            "session_accuracy": float(accuracy_score(votes["y"], votes["p"])),
            "predictions": pred,
        }
    best = max(results, key=lambda k: results[k]["window_macro_f1"])
    return {"folds": folds, "results": results, "best": best}


def feature_importance(df: pd.DataFrame, seed: int) -> list[tuple[str, float]]:
    rf = RandomForestClassifier(n_estimators=300, random_state=seed, n_jobs=-1)
    rf.fit(df[FEATURES].to_numpy(), df["label"].to_numpy())
    return sorted(zip(FEATURES, rf.feature_importances_.tolist()), key=lambda t: -t[1])


def save_confusion(y, pred, labels: list[str], path: Path, title: str) -> None:
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    present = sorted(set(np.unique(y)) | set(np.unique(pred)))
    cm = confusion_matrix(y, pred, labels=present)
    names = [labels[i] for i in present]
    fig, ax = plt.subplots(figsize=(1.2 * len(names) + 2, 1.1 * len(names) + 1.5))
    ax.imshow(cm, cmap="Blues")
    ax.set_xticks(range(len(names)), names, rotation=30, ha="right")
    ax.set_yticks(range(len(names)), names)
    ax.set_xlabel("predicted")
    ax.set_ylabel("true")
    for i in range(len(names)):
        for j in range(len(names)):
            ax.text(j, i, cm[i, j], ha="center", va="center",
                    color="white" if cm[i, j] > cm.max() / 2 else "black")
    ax.set_title(title)
    fig.tight_layout()
    path.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(path, dpi=120)
    plt.close(fig)


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    src = p.add_mutually_exclusive_group(required=True)
    src.add_argument("--db", help="PostgreSQL connection string")
    src.add_argument("--csv", help="CSV written by msp_processor --storage csv:<path>")
    p.add_argument("--dataset", choices=sorted(datasets.DATASETS), default="basicmotions")
    p.add_argument("--folds", type=int, default=5)
    p.add_argument("--seed", type=int, default=7)
    p.add_argument("--out", default="results", help="folder for metrics.json and the confusion matrix")
    args = p.parse_args(argv)

    labels = datasets.DATASETS[args.dataset].labels
    df = load_features(args.db, args.csv)
    ev = evaluate(df, args.folds, args.seed)
    best = ev["best"]
    out = Path(args.out)

    summary = {
        "dataset": args.dataset,
        "windows": int(len(df)),
        "sessions": int(df["session_id"].nunique()),
        "devices": int(df["device_id"].nunique()),
        "cv": f"StratifiedGroupKFold({ev['folds']}) grouped by session",
        "models": {
            k: {m: round(v[m], 4) for m in ("window_accuracy", "window_macro_f1", "session_accuracy")}
            for k, v in ev["results"].items()
        },
        "best_model": best,
        "top_features": [(n, round(v, 4)) for n, v in feature_importance(df, args.seed)[:8]],
    }
    out.mkdir(parents=True, exist_ok=True)
    (out / "metrics.json").write_text(json.dumps(summary, indent=2) + "\n")
    save_confusion(
        df["label"].to_numpy(), ev["results"][best]["predictions"], labels,
        out / "confusion_matrix.png",
        f"{args.dataset}: {best}, grouped CV ({ev['folds']} folds)",
    )
    print(json.dumps(summary, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
