"""Replays IMU recordings as simulated wearables: Protobuf batches over MQTT.

Every simulated device publishes to ``<prefix>/<device_id>``. Devices are split
across several OS processes (``--processes``), each with its own MQTT
connection, so the load generator itself is parallel and one slow process
cannot stall the others.

Example::

    python -m msp_tools.publisher --dataset basicmotions --devices 8 --speed 0
"""

from __future__ import annotations

import argparse
import json
import multiprocessing as mp
import os
import random
import signal
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator

from . import datasets
from .imu_pb2 import ImuBatch

REPO_ROOT = Path(__file__).resolve().parents[2]


@dataclass
class DevicePlan:
    device_id: str
    recordings: list[datasets.Recording]


def assign(recordings: list[datasets.Recording], devices: int, repeat: int, seed: int) -> list[DevicePlan]:
    """Shuffles recordings and deals them round-robin to devices; repeats get new session ids."""
    rng = random.Random(seed)
    pool = []
    for r in range(repeat):
        for rec in recordings:
            sid = rec.session_id if repeat == 1 else f"{rec.session_id}-rep{r}"
            pool.append(datasets.Recording(sid, rec.label, rec.samples))
    rng.shuffle(pool)
    plans = [DevicePlan(f"wearable-{d:03d}", []) for d in range(devices)]
    for i, rec in enumerate(pool):
        plans[i % devices].recordings.append(rec)
    return [p for p in plans if p.recordings]


def build_batches(plan: DevicePlan, rate_hz: int, batch_size: int) -> Iterator[ImuBatch]:
    """Yields the device's batches in order.

    ``seq`` runs continuously across sessions (it is a property of the device),
    and device time advances by 1/rate per sample plus a 1 s pause between
    sessions, like a person stopping one activity and starting another.
    """
    seq = 0
    t_us = 0
    dt_us = int(round(1e6 / rate_hz))
    for rec in plan.recordings:
        n = len(rec.samples)
        for start in range(0, n, batch_size):
            b = ImuBatch(
                device_id=plan.device_id,
                session_id=rec.session_id,
                sample_rate_hz=rate_hz,
                label=rec.label,
            )
            for row in rec.samples[start : start + batch_size]:
                s = b.samples.add()
                s.seq = seq
                s.t_us = t_us
                s.ax, s.ay, s.az, s.gx, s.gy, s.gz = (float(v) for v in row)
                seq += 1
                t_us += dt_us
            yield b
        t_us += 1_000_000


def _worker(
    plans: list[DevicePlan],
    args: argparse.Namespace,
    rate_hz: int,
    results: "mp.Queue[dict]",
) -> None:
    """One OS process: one MQTT connection, several devices interleaved in time."""
    import paho.mqtt.client as mqtt  # imported here so tests do not need paho

    signal.signal(signal.SIGINT, signal.SIG_IGN)  # the parent handles Ctrl+C
    client = mqtt.Client(
        mqtt.CallbackAPIVersion.VERSION2, client_id=f"msp-pub-{os.getpid()}", clean_session=True
    )
    client.max_inflight_messages_set(200)
    client.max_queued_messages_set(0)
    client.connect(args.broker_host, args.broker_port, keepalive=30)
    client.loop_start()

    streams = [build_batches(p, rate_hz, args.batch) for p in plans]
    period = args.batch / rate_hz / args.speed if args.speed > 0 else 0.0
    sent = samples = 0
    last_info = None
    t0 = time.monotonic()
    tick = 0
    while streams:
        alive = []
        for plan, stream in zip(plans, streams):
            batch = next(stream, None)
            if batch is None:
                continue
            last_info = client.publish(
                f"{args.topic_prefix}/{plan.device_id}", batch.SerializeToString(), qos=args.qos
            )
            sent += 1
            samples += len(batch.samples)
            alive.append((plan, stream))
        plans = [a[0] for a in alive]
        streams = [a[1] for a in alive]
        tick += 1
        if period > 0:
            delay = t0 + tick * period - time.monotonic()
            if delay > 0:
                time.sleep(delay)
    if last_info is not None:
        last_info.wait_for_publish(timeout=60)
    elapsed = time.monotonic() - t0
    client.loop_stop()
    client.disconnect()
    results.put({"pid": os.getpid(), "messages": sent, "samples": samples, "seconds": elapsed})


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--dataset", choices=sorted(datasets.DATASETS), default="basicmotions")
    p.add_argument("--data-dir", help="dataset folder (default: data/<dataset>)")
    p.add_argument("--broker-host", default=os.environ.get("MSP_BROKER_HOST", "localhost"))
    p.add_argument("--broker-port", type=int, default=int(os.environ.get("MSP_BROKER_PORT", "1883")))
    p.add_argument("--topic-prefix", default="imu")
    p.add_argument("--devices", type=int, default=8, help="simulated wearables")
    p.add_argument("--processes", type=int, default=min(4, os.cpu_count() or 1))
    p.add_argument("--batch", type=int, default=10, help="samples per MQTT message")
    p.add_argument("--speed", type=float, default=1.0, help="1 = real time, 10 = 10x, 0 = as fast as possible")
    p.add_argument("--repeat", type=int, default=1, help="replay the dataset N times (load tests)")
    p.add_argument("--qos", type=int, choices=(0, 1, 2), default=1)
    p.add_argument("--seed", type=int, default=7)
    args = p.parse_args(argv)
    if args.devices < 1 or args.processes < 1 or args.batch < 1 or args.repeat < 1:
        p.error("--devices, --processes, --batch and --repeat must be >= 1")
    return args


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    info = datasets.DATASETS[args.dataset]
    data_dir = args.data_dir or REPO_ROOT / "data" / args.dataset
    recordings = datasets.load(args.dataset, data_dir)
    plans = assign(recordings, args.devices, args.repeat, args.seed)
    nproc = min(args.processes, len(plans))
    groups = [plans[i::nproc] for i in range(nproc)]

    print(
        f"replaying {len(recordings)} recordings x{args.repeat} from {args.dataset} "
        f"as {len(plans)} devices in {nproc} processes (speed={args.speed or 'max'})",
        file=sys.stderr,
    )
    results: "mp.Queue[dict]" = mp.Queue()
    procs = [mp.Process(target=_worker, args=(g, args, info.sample_rate_hz, results)) for g in groups]
    t0 = time.monotonic()
    for proc in procs:
        proc.start()
    try:
        reports = [results.get() for _ in procs]
    except KeyboardInterrupt:
        print("interrupted, terminating publishers", file=sys.stderr)
        for proc in procs:
            proc.terminate()
        return 130
    finally:
        for proc in procs:
            proc.join(timeout=10)
    elapsed = time.monotonic() - t0
    failed = [proc.exitcode for proc in procs if proc.exitcode not in (0, None)]
    summary = {
        "devices": len(plans),
        "processes": nproc,
        "messages": sum(r["messages"] for r in reports),
        "samples": sum(r["samples"] for r in reports),
        "seconds": round(elapsed, 3),
    }
    summary["messages_per_s"] = round(summary["messages"] / elapsed, 1)
    summary["samples_per_s"] = round(summary["samples"] / elapsed, 1)
    print(json.dumps(summary))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
