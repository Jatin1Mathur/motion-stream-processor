# Motion Stream Processor

![CI](https://github.com/Jatin1Mathur/motion-stream-processor/actions/workflows/ci.yml/badge.svg)
![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![Python](https://img.shields.io/badge/Python-3.12-3776AB?logo=python&logoColor=white)
![PostgreSQL](https://img.shields.io/badge/PostgreSQL-16-4169E1?logo=postgresql&logoColor=white)
![MQTT](https://img.shields.io/badge/MQTT-Mosquitto-660066?logo=eclipsemosquitto&logoColor=white)

A **C++17 IoT data pipeline for motion sensors**. Simulated wearables stream real
accelerometer and gyroscope recordings as **Protobuf** messages over **MQTT**. A
multithreaded C++ service decodes and validates them, computes **motion features**
(step count, cadence, activity level, dominant frequency, orientation) on sliding
windows in a **thread pool**, and stores them in **PostgreSQL** with batched `COPY`.
A **Python** job then classifies the activity from the stored features.

Study guide with every concept explained and interview questions: **[LEARNING.md](LEARNING.md)**

```mermaid
flowchart LR
    subgraph Devices["Simulated wearables (Python, 1 OS process per group)"]
        P1["publisher proc 1<br/>devices 0,2,4..."]
        P2["publisher proc 2<br/>devices 1,3,5..."]
    end
    P1 & P2 -- "Protobuf ImuBatch<br/>topic imu/&lt;device&gt;, QoS 1" --> B[("Mosquitto<br/>broker")]
    B --> M["MQTT thread<br/>(libmosquitto)"]
    subgraph Proc["msp_processor (C++17)"]
        M -- "hash(device) mod N" --> Q1["shard queue 1"] & Q2["shard queue N"]
        Q1 --> W1["worker 1<br/>decode, validate,<br/>window, features"]
        Q2 --> W2["worker N"]
        W1 & W2 --> O["output queue<br/>(bounded)"]
        O --> WR["writer<br/>batch + retry"]
    end
    WR -- "COPY -> staging<br/>INSERT ON CONFLICT" --> DB[("PostgreSQL<br/>motion_features")]
    DB --> T["train.py<br/>grouped CV"]
```

## Results

All numbers were measured on a **2-core cloud VM** and can be reproduced with the commands below.

**Activity recognition** on real smartwatch data (UEA *BasicMotions*: 4 activities, 80
recordings, 10 Hz). Features come from the C++ processor via PostgreSQL. Evaluation is
**5-fold cross-validation grouped by recording**, so no recording is in both train and test.

| Model | Window accuracy | Window macro F1 | Recording accuracy (majority vote) |
|---|---|---|---|
| **Random forest** | **99.6 %** | **0.996** | **100 %** |
| Logistic regression | 99.2 % | 0.992 | 100 % |

![Confusion matrix](results/confusion_matrix.png)

**End-to-end load test:** 64 devices, dataset replayed 100× (`scripts/run_demo.sh --devices 64 --repeat 100`)

| | |
|---|---|
| Messages / samples | 80,000 / 800,000 |
| Sustained rate through broker → processor → PostgreSQL | **~17,900 msg/s = 179,000 samples/s** (limited by the Python publishers sharing the 2 cores) |
| Feature rows written | 24,000 of 24,000 |
| Lost / duplicate / invalid | **0 / 0 / 0** |

**Processing throughput without network and database** (`build/msp_bench 64 600 50 10`,
64 devices × 10 min at 50 Hz, windows of 128 samples):

| Workers | Messages/s | Samples/s |
|---|---|---|
| 1 | 39,600 | 396,000 |
| 2 | 87,000 | 870,000 |
| 4 | 92,500 | 925,000 (2 cores: no further gain) |

**Two failure tests:**

- **Broker overload.** With Mosquitto's default `max_queued_messages 1000`, the first load test
  lost 2,832 messages inside the broker. The processor's **sequence-gap check reported exactly the
  28,320 missing samples** (`gaps=149 lost=28320`). After raising the limit in
  [`deploy/mosquitto.conf`](deploy/mosquitto.conf), nothing was lost.
- **Database outage.** PostgreSQL was stopped during a replay and restarted later. The writer
  retried with exponential backoff (5 failed attempts), reconnected, and wrote all 240 rows with
  `rows_failed=0`.

## Quick start

### On the host (Ubuntu 24.04)

```bash
sudo apt install g++ cmake ninja-build pkg-config protobuf-compiler libprotobuf-dev \
     libmosquitto-dev libpqxx-dev libgtest-dev libgmock-dev mosquitto postgresql
pip install -e ".[dev]"

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build                     # 46 tests (2 need MSP_TEST_PG, see below)
pytest -q                                  # 11 tests

# database (once)
sudo -u postgres psql -c "CREATE USER msp PASSWORD 'msp'" -c "CREATE DATABASE msp OWNER msp"

# broker -> processor -> PostgreSQL -> classifier
MSP_DB=postgresql://msp:msp@localhost/msp scripts/run_demo.sh
```

### With Podman (or Docker)

```bash
podman compose -f deploy/compose.yaml up --build          # broker, DB, processor, 8 wearables
podman compose -f deploy/compose.yaml run --rm train       # classifier on the stored features
podman compose -f deploy/compose.yaml down                 # processor drains on SIGTERM
```

### Larger dataset: UCI HAR (50 Hz, 30 people, 6 activities)

```bash
scripts/download_ucihar.sh
./build/msp_processor --storage postgresql://msp:msp@localhost/msp --window 128 --hop 64 &
python -m msp_tools.publisher --dataset ucihar --devices 30 --speed 0
python -m msp_tools.train --db postgresql://msp:msp@localhost/msp --dataset ucihar
```

## What each part does

| Part | Where | Details |
|---|---|---|
| Wire format | [`proto/imu.proto`](proto/imu.proto) | `ImuBatch` with `repeated ImuSample`; 10 samples per MQTT message |
| MQTT client | [`mqtt_subscriber.cpp`](src/mqtt_subscriber.cpp) | RAII wrapper around libmosquitto; async connect, auto-reconnect, re-subscribe on reconnect |
| Bounded queue | [`bounded_queue.hpp`](include/msp/bounded_queue.hpp) | mutex + 2 condition variables; `close()` for shutdown; source of backpressure |
| Sharded thread pool | [`pipeline.cpp`](src/pipeline.cpp) | device → `hash % N` → its own worker: per-device order kept, no locks on window state |
| Validation | [`validator.cpp`](src/validator.cpp) | topic/payload device match, NaN/Inf, physical ranges, monotonic time |
| Windowing | [`windower.cpp`](src/windower.cpp) | sliding windows per device; drops duplicates (QoS 1 redelivery), resets on sequence gaps and session changes |
| Motion algorithms | [`feature_extractor.cpp`](src/feature_extractor.cpp) | \|a\| statistics, SMA activity level, jerk, DFT dominant frequency, peak-based step detection with a refractory period, pitch/roll from gravity |
| Storage | [`postgres_storage.cpp`](src/postgres_storage.cpp) | `COPY` into a temp staging table, then `INSERT … ON CONFLICT DO NOTHING`: fast and idempotent on retries |
| Writer | [`pipeline.cpp`](src/pipeline.cpp) | batches by size (500 rows) or time (250 ms); exponential backoff; counts rows it had to drop |
| Process handling | [`main.cpp`](src/main.cpp) | signals blocked in all threads, handled synchronously with `sigtimedwait`; SIGTERM = drain and flush, SIGHUP = log metrics; meaningful exit codes |
| Publisher | [`publisher.py`](python/msp_tools/publisher.py) | `multiprocessing`: devices split over OS processes, each with its own MQTT connection; real-time or max speed |
| Analysis | [`train.py`](python/msp_tools/train.py) | random forest vs. logistic regression, `StratifiedGroupKFold` by recording |
| Deployment | [`deploy/`](deploy) | multi-stage Containerfile, compose stack, Mosquitto config, nftables rules |
| Firewall | [`deploy/msp.nft`](deploy/msp.nft) | MQTT only from the sensor subnet, PostgreSQL only from localhost; own table, atomic replace |
| Scripts | [`scripts/`](scripts) | Bash: demo with process cleanup via `trap`, firewall setup, dataset download (shellcheck-clean) |
| Docs | [`Doxyfile`](Doxyfile) | `doxygen Doxyfile` → `docs/api/html` |

## Design decisions

- **Shard by device, not round-robin.** A device's windows depend on its previous samples. If
  two threads could get messages from the same device, they would need a lock per device and
  could reorder samples. Hashing the device id to one worker gives order and lock-free state for
  free; parallelism comes from having many devices.
- **Decode on the workers, not on the MQTT thread.** The network thread only copies the payload
  into a queue. Protobuf parsing scales with the number of workers.
- **Every queue is bounded.** If PostgreSQL slows down, memory does not grow without limit: the
  backlog moves back to the broker, which is built to hold it.
- **At-least-once + idempotent writes.** QoS 1 can deliver a message twice, and a retried database
  batch can arrive twice. Duplicate samples are dropped by sequence number, and duplicate rows by
  the primary key `(device_id, session_id, window_start_us)`.
- **Windows never cross a gap or a session change.** Features over a discontinuity describe
  nothing real, so the window is restarted and the gap is counted.
- **Grouped evaluation.** Windows of one recording overlap by 50 %. With a random split, almost
  identical windows land in train and test and the accuracy looks better than it is.

## Configuration

`build/msp_processor --help` lists all options. Each one can also be set through an
environment variable (`MSP_BROKER_HOST`, `MSP_STORAGE`, `MSP_WORKERS`, `MSP_WINDOW`, …). The
command line takes priority.

| Option | Default | Meaning |
|---|---|---|
| `--storage` | `csv:features.csv` | `postgresql://…`, `csv:<path>` or `null` |
| `--workers` | 4 | worker threads (shards) |
| `--window` / `--hop` | 50 / 25 | samples per window / between window starts |
| `--step-threshold` | 0.1 | minimum peak height for a step, in the device's unit (0.1 g, or 1.0 for m/s²) |
| `--db-batch` / `--flush-ms` | 500 / 250 | write when 500 rows are buffered or after 250 ms |
| `--run-seconds` | 0 | stop automatically (0 = until SIGINT/SIGTERM) |

## Testing

| Suite | Count | What it checks |
|---|---|---|
| GoogleTest | 46 | queue semantics and an MPMC stress test, Protobuf round trip, validation rules, feature maths against signals with known answers (2 Hz walking → 20 steps in 10 s, 30° roll), windowing with duplicates/gaps/session changes, pipeline ordering with 16 devices × 4 workers, write retry and give-up, config parsing |
| PostgreSQL integration | 2 of the 46 | `COPY` path and idempotent retries against a real database (`MSP_TEST_PG=postgresql://… ctest`) |
| pytest | 11 | dataset loaders (including UCI HAR window stitching), publisher sequencing, grouped CV |
| CI | | GCC + Clang × {release, ASan+UBSan, ThreadSanitizer}, `-Werror`; end-to-end replay; shellcheck; `nft -c`; Doxygen |

## Limitations

- BasicMotions is small (4 people, 80 recordings of 10 s), so the near-perfect accuracy says the
  features separate these four activities well, not that the model generalises to new people.
  UCI HAR with 30 subjects is the harder test.
- BasicMotions acceleration has gravity removed, so pitch/roll carry little information there;
  they matter for UCI HAR (`total_acc` includes gravity).
- On a wrist at 10 Hz, the step detector mostly counts arm swings (about one per stride), so
  "cadence" for walking is lower than the true step rate.
- MQTT runs without TLS or passwords in the demo; `deploy/mosquitto.conf` notes what to add.

## Project layout

```
proto/imu.proto            wire format
include/msp/, src/         C++17 core library + msp_processor
tests/                     GoogleTest (unit + PostgreSQL integration)
bench/                     throughput benchmark
sql/schema.sql             table, index, view (also compiled into the binary)
python/msp_tools/          publisher, dataset loaders, classifier
deploy/                    Containerfiles, compose, mosquitto.conf, nftables
scripts/                   demo, firewall, dataset download
data/basicmotions/         bundled dataset (see data/README.md)
results/                   metrics.json, confusion matrix
```

## Data

UEA *BasicMotions* (Bagnall et al., UEA & UCR Time Series Classification Archive), bundled in
`data/basicmotions`; see [`data/README.md`](data/README.md). UCI HAR (Anguita et al., 2013),
CC BY 4.0, downloaded with `scripts/download_ucihar.sh`.

## License

MIT
