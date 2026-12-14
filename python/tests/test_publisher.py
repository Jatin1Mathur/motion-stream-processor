import numpy as np

from msp_tools import datasets, publisher
from msp_tools.imu_pb2 import ImuBatch


def _recs(n, length=25):
    return [datasets.Recording(f"s{i}", i % 2, np.full((length, 6), float(i))) for i in range(n)]


def test_assign_deals_all_recordings_round_robin():
    plans = publisher.assign(_recs(10), devices=3, repeat=1, seed=1)
    assert [len(p.recordings) for p in plans] == [4, 3, 3]
    assert sorted(r.session_id for p in plans for r in p.recordings) == sorted(f"s{i}" for i in range(10))


def test_repeat_creates_unique_session_ids():
    plans = publisher.assign(_recs(4), devices=2, repeat=3, seed=1)
    sids = [r.session_id for p in plans for r in p.recordings]
    assert len(sids) == 12 and len(set(sids)) == 12


def test_batches_have_continuous_seq_and_increasing_time():
    plan = publisher.DevicePlan("dev-1", _recs(2, length=25))
    batches = list(publisher.build_batches(plan, rate_hz=10, batch_size=10))
    # 25 samples -> batches of 10, 10, 5 per recording
    assert [len(b.samples) for b in batches] == [10, 10, 5, 10, 10, 5]
    seqs = [s.seq for b in batches for s in b.samples]
    assert seqs == list(range(50))
    times = [s.t_us for b in batches for s in b.samples]
    assert all(b > a for a, b in zip(times, times[1:]))
    # 1 s pause between the two sessions
    assert times[25] - times[24] == 1_000_000 + 100_000
    assert {b.session_id for b in batches} == {"s0", "s1"}


def test_batch_round_trips_through_protobuf():
    plan = publisher.DevicePlan("dev-1", _recs(1, length=3))
    b = next(publisher.build_batches(plan, rate_hz=50, batch_size=10))
    decoded = ImuBatch.FromString(b.SerializeToString())
    assert decoded.device_id == "dev-1"
    assert decoded.sample_rate_hz == 50
    assert decoded.samples[2].seq == 2
