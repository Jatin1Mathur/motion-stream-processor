# Learning guide: Motion Stream Processor

This guide explains every part of the project so you can rebuild it, change it and
defend it in a technical interview. Work through it in order. Each chapter ends with
**self-check questions**; if you cannot answer one, reread the chapter and the code it
points to.

---

## 0. The 60-second pitch

> "I built a C++17 pipeline for motion-sensor data. Simulated wearables replay real
> smartwatch recordings as Protobuf messages over MQTT. The C++ service shards devices
> across a thread pool, so each device's samples stay in order without locks. It
> validates the data, detects duplicates and sequence gaps, and computes motion features
> on sliding windows: step count with peak detection, dominant frequency with a DFT,
> activity level and orientation. Rows go to PostgreSQL in batches with COPY, and writes
> are idempotent so retries are safe. A Python job classifies the activity with
> grouped cross-validation: 99.6 % window accuracy. Under load it sustained 180,000
> samples per second on 2 cores with zero loss, and its gap detection caught the broker
> dropping messages when its queue limit was too small."

Practise saying this until it feels natural. Every sentence is backed by code you can show.

---

## 1. The data flow

```
publisher.py ──MQTT──► Mosquitto ──► MqttSubscriber ──► Pipeline::submit
                                     (network thread)         │ hash(device) % N
                                                              ▼
                                                  shard queue i (bounded)
                                                              ▼
                                                  worker i: decode → validate
                                                          → Windower → FeatureExtractor
                                                              ▼
                                                  output queue (bounded)
                                                              ▼
                                                  writer: batch → PostgresStorage (COPY)
```

Read the code in this order:

1. `proto/imu.proto`: what a message contains
2. `include/msp/types.hpp`: the C++ structs
3. `include/msp/bounded_queue.hpp`: the building block for threads
4. `src/pipeline.cpp`: how the threads connect
5. `src/windower.cpp`, `src/feature_extractor.cpp`: the algorithms
6. `src/postgres_storage.cpp`: the database
7. `src/main.cpp`: start-up, signals, shutdown
8. `python/msp_tools/publisher.py`, `train.py`

---

## 2. MQTT

**What it is.** A publish/subscribe protocol for IoT. Devices *publish* to a *topic*. A
*broker* (Mosquitto) forwards each message to every client *subscribed* to a matching
topic filter. Publishers and subscribers never talk to each other directly.

**Topics.** We use `imu/<device_id>`. The processor subscribes to `imu/+`: `+` matches
exactly one level, and `#` matches any number of levels.

**QoS levels**

| QoS | Guarantee | Cost |
|---|---|---|
| 0 | at most once (may be lost) | fire and forget |
| 1 | **at least once** (may be duplicated) | PUBACK per message |
| 2 | exactly once | 4-way handshake, slowest |

We use **QoS 1**, so duplicates can happen (a PUBACK gets lost and the broker resends).
That is why `Windower` drops samples whose `seq` is not greater than the last one. This
is the usual pattern: at-least-once delivery plus idempotent processing gives
effectively-once results, without the cost of QoS 2.

**Broker queues: a real incident from this project.** If a subscriber is slower than the
publishers, the broker queues QoS 1 messages for it. Mosquitto's default
`max_queued_messages` is 1000; beyond that it **drops** messages. In the first load test,
2,832 messages vanished this way. The processor noticed because sequence numbers jumped
(`gaps=149 lost=28320`). The fix was in `deploy/mosquitto.conf`. Lesson: always number
your messages, otherwise silent loss stays silent.

**In the code:** `src/mqtt_subscriber.cpp`
- `mosquitto_connect_async` + `mosquitto_loop_start`: the library runs its own network
  thread and keeps retrying until the broker is up.
- The subscription is sent in `on_connect`, so it is renewed after every reconnect.
- `on_message` runs on the network thread. It must be fast, so it only copies the
  payload into a queue.

**Self-check**
1. Why `imu/+` and not `imu/#`?
2. What can go wrong with QoS 0? With QoS 1? How does this project handle each?
3. Why is the subscription made in the connect callback and not once after connecting?

---

## 3. Protocol Buffers

**What it is.** A schema-based binary format. `protoc` generates C++ and Python classes
from `imu.proto`, so both languages agree on the bytes.

**Why not JSON?** One sample in JSON is about 150 bytes of text that must be parsed. In
Protobuf it is about 40 bytes, and parsing is much faster. On battery-powered devices and
radio links that matters.

**Encoding basics**
- Each field is written as *(field number, wire type)* + value. Field **numbers**, not
  names, go on the wire, so you can rename fields freely but must never reuse a number.
- Integers use **varints**: small numbers take 1 byte.
- `label` is `sint32` (ZigZag encoding) because it is often −1. A plain `int32` −1
  would take 10 bytes; ZigZag maps −1 → 1, which takes 1 byte. The test
  `NegativeLabelSurvivesZigZagEncoding` checks it.
- `float` is a fixed 4 bytes.

**Schema evolution.** Adding a new field (e.g. `float temperature = 9;`) is backward
compatible: old readers skip unknown fields, and new readers see the default (0) in old
messages.

**Batching.** One MQTT message carries 10 samples. The MQTT and TCP headers are paid once
per message, not once per sample.

**Self-check**
1. What happens if a new firmware sends field 9 to an old processor?
2. Why is `label` `sint32`?
3. Where is the Python module generated, and how does CI check it is up to date?

---

## 4. C++ concurrency

### 4.1 The bounded queue (`bounded_queue.hpp`)
- **One mutex** protects the deque. It is held only to move an element, never while
  doing work, so threads barely wait for each other.
- **Two condition variables**: `not_empty_` (consumers wait here) and `not_full_`
  (producers wait here).
- `wait(lock, predicate)`: the predicate is re-checked after every wake-up, because
  condition variables can wake up *spuriously*. Never wait without a predicate.
- `notify_one()` is called **after** unlocking, so the woken thread doesn't immediately
  block on the mutex.
- **`close()`** sets a flag and calls `notify_all()` on both variables. Consumers drain
  what is left, then get `std::nullopt`. That is the shutdown signal for every thread.

### 4.2 Sharding instead of a plain thread pool (`pipeline.cpp`)
A normal thread pool gives each task to any free thread. Here that would be wrong:
windows need the samples of one device **in order**, and the per-device window state
would need a lock. So `shard_of(device) = hash(device) % workers`: a device always goes
to the same worker. Order is kept, the `Windower` needs no locks, and different devices
still run in parallel.

Trade-off: with very few devices, or one extremely busy device, the work is uneven.
With many devices, hashing spreads them well.

### 4.3 Backpressure
Every queue is bounded. If PostgreSQL is slow:
writer blocks → output queue fills → workers block on `push` → shard queues fill →
`submit()` waits up to 200 ms, then drops and counts `dropped_full`. Memory never grows
without limit. With QoS 1 the broker holds the backlog, and it is built for that.

### 4.4 Atomics (`Pipeline::Counters`)
Counters are `std::atomic<uint64_t>` with `memory_order_relaxed`. Relaxed means "the
increment itself is atomic, but it does not order other memory operations". That is
enough for statistics, because nothing else depends on the counter's value. For flags
that *publish* data to another thread you would need acquire/release, as in the SPSC
ring buffer of the `embedded-hal-testbench` project.

### 4.5 Shutdown order (`Pipeline::stop`)
1. Close the shard queues: no new input. Workers finish what is queued and exit.
2. Join the workers: every window is now computed.
3. Close the output queue: the writer flushes the last batch and exits.
4. Join the writer.

The wrong order loses data. For example, closing the output queue first would make
workers fail to push their last rows.

### 4.6 How it is tested
- `MultiProducerMultiConsumerStress`: 4 producers and 4 consumers on a queue of 16; the
  sum of all received values must match exactly.
- `ProcessesAllDevicesInParallelAndKeepsPerDeviceOrder`: 16 devices from 2 submit
  threads; each device's windows must be sorted.
- The whole suite runs under **ThreadSanitizer**, which reports data races (two threads
  touching the same memory without synchronisation, at least one writing), and under
  **AddressSanitizer + UBSan** (use-after-free, overflow, undefined behaviour).

**Self-check**
1. Why does `wait` need a predicate?
2. What happens if one device sends 100× more data than the others?
3. Why is `memory_order_relaxed` correct for the counters but not for a "data ready" flag?
4. Explain step by step what happens when the database is down for 3 seconds.

---

## 5. Process handling

### 5.1 Signals in a multithreaded C++ program (`main.cpp`)
A signal can be delivered to *any* thread, and a classic signal handler may only call
*async-signal-safe* functions: no `malloc`, no locks, no logging. The robust pattern:

1. **Block** SIGINT, SIGTERM and SIGHUP with `pthread_sigmask` **before** creating any
   thread. New threads inherit the mask, so no thread will be interrupted.
2. The main thread waits for them **synchronously** with `sigtimedwait` (1 s timeout, so
   it can also log metrics periodically).
3. When SIGTERM arrives, `main` is ordinary code: stop MQTT, `pipeline.stop()`, log,
   return an exit code.

| Signal | Action |
|---|---|
| SIGTERM / SIGINT | stop input, drain, flush, exit |
| SIGHUP | log current metrics, keep running (`kill -HUP <pid>`) |

**Exit codes:** 0 clean, 1 rows lost, 2 bad configuration, 3 start-up failure. Scripts and
orchestrators (systemd, Kubernetes) rely on them.

### 5.2 Containers
`podman stop` sends SIGTERM and, after a grace period (`stop_grace_period: 30s`),
SIGKILL. Because `ENTRYPOINT` uses the exec form (`["/usr/local/bin/msp_processor"]`),
the processor is PID 1 and receives the signal directly. With the shell form
(`ENTRYPOINT msp_processor`), a shell would be PID 1 and might not forward it.

### 5.3 Bash (`scripts/run_demo.sh`)
- `set -euo pipefail`: stop on errors, unset variables, and failures inside pipes.
- `cmd &` then `$!` gives the PID; `wait $PID` returns that process's exit code.
- `trap cleanup EXIT INT TERM`: always stop what we started, even after Ctrl+C or an error.

### 5.4 Python multiprocessing (`publisher.py`)
Devices are split over OS **processes**, not threads. Python's GIL lets only one thread
run Python code at a time, so processes are the way to use several cores. Children
ignore SIGINT; the parent catches Ctrl+C and terminates them, so one keypress doesn't
leave half-dead children behind.

**Self-check**
1. Why not use `signal(SIGTERM, handler)` and call `pipeline.stop()` inside the handler?
2. What happens to queued data on `podman stop`? On `kill -9`?
3. Why processes and not threads in the Python publisher?

---

## 6. Motion-analysis algorithms (`feature_extractor.cpp`)

A window is N samples (50 at 10 Hz = 5 s). With 50 % overlap a new window starts every
25 samples, so an event at a window edge also appears in the middle of the next window.

| Feature | Formula / idea | Why it helps |
|---|---|---|
| \|a\| | √(ax²+ay²+az²) | independent of how the device is worn |
| mean, std, min, max of \|a\| | two-pass statistics | intensity; std ≈ 0 at rest |
| SMA (activity level) | mean(\|ax−x̄\|+\|ay−ȳ\|+\|az−z̄\|) | classic activity-intensity measure |
| jerk | mean \|Δ\|a\|\| · fs | how abrupt the motion is (badminton ≫ walking) |
| dominant frequency | argmax over k of the DFT power \|X(k)\|² | stride rate; resolution = fs / N |
| steps | peaks in the smoothed, detrended \|a\| | gait |
| cadence | steps / duration · 60 | steps per minute |
| pitch, roll | atan2 of the mean acceleration vector | orientation, when gravity is in the signal |

**Two-pass standard deviation.** First the mean, then Σ(x−mean)². The one-pass formula
E[x²]−E[x]² loses precision when the mean is large (e.g. gravity ≈ 9.81 plus small
movements).

**DFT.** X(k) = Σ x[t]·e^(−2πi·k·t/N). It is O(N²) here, which is fine for N ≤ 256. For
long windows use an FFT (O(N log N)). The test checks that a 2 Hz signal gives 2 Hz.

**Step detection** (`count_steps`):
1. Detrend (subtract the mean) and smooth (moving average over 0.1 s).
2. A step is a local maximum above `step_min_amplitude`.
3. **Refractory period:** at least 0.25 s since the previous step. This caps cadence at
   240/min and stops one noisy peak being counted twice.

**Orientation.** At rest the accelerometer measures only gravity, so its direction gives
the tilt: roll = atan2(ay, az), pitch = atan2(−ax, √(ay²+az²)). Yaw (heading) cannot be
obtained from gravity; you would need a magnetometer. For orientation *during* motion you
would fuse the gyroscope too (complementary or Kalman filter, as in the
`vehicle-state-estimation` project).

**Limitations to mention honestly:** BasicMotions has gravity removed, so pitch/roll don't
help there. On a wrist at 10 Hz, arm swings are counted rather than true steps.

**Self-check**
1. What is the frequency resolution for a 50-sample window at 10 Hz?
2. Why is a refractory period needed?
3. Why can't you get yaw from an accelerometer?

---

## 7. PostgreSQL (`sql/schema.sql`, `postgres_storage.cpp`)

**Schema.** One row per window. The **primary key**
`(device_id, session_id, window_start_us)` is the *natural key*: a window is uniquely
identified by these three values. That makes writes idempotent.

**Why COPY?** One `INSERT` per row means one network round trip and one parse per row.
`COPY` streams many rows in one command, and is typically 10–50× faster for bulk loads.

**Why a staging table?** `COPY` cannot do `ON CONFLICT`. So each batch is:

```sql
BEGIN;
COPY staging_features (...) FROM STDIN;        -- fast
INSERT INTO motion_features SELECT * FROM staging_features
    ON CONFLICT (device_id, session_id, window_start_us) DO NOTHING;   -- idempotent
COMMIT;                                         -- staging is emptied (ON COMMIT DELETE ROWS)
```

The staging table is `TEMP`, so it exists per connection and other connections can't
see it.

**Idempotency, the scenario.** The writer sends a batch, PostgreSQL commits, and the
connection breaks *before* the acknowledgement arrives. The writer can't know whether the
commit happened, so it retries. Without `ON CONFLICT` the retry fails with a duplicate
key; with it, the retry is harmless. The test `RetriedBatchIsIdempotent` checks this.

**Index.** `motion_features_time_idx` on `window_start_us` speeds up "the last 10 minutes
for all devices". The primary key already covers queries by device.

**Schema as code.** `sql/schema.sql` is compiled into the binary (`configure_file` in
CMake) and also mounted into the postgres container. There is one source of truth and two
uses.

**Self-check**
1. Why exactly is a retried batch safe?
2. When would you add a separate index on `label`?
3. What would change if you used `INSERT` per row?

---

## 8. Evaluating the classifier (`train.py`)

Windows of one recording overlap by 50 % and look almost identical. With a random
train/test split, near-copies of test windows are in the training set, so the model is
tested on data it has practically seen. That is **data leakage**, and it inflates the
accuracy.

`StratifiedGroupKFold` keeps all windows of a recording in the same fold (*grouped*) and
balances the classes across folds (*stratified*). The result is the honest number:
99.6 % window accuracy, 100 % after a majority vote per recording.

**Self-check**
1. What is data leakage, and how would it appear here?
2. Why does the accuracy say little about *new people* on this dataset?

---

## 9. Build, tests and tooling

- **CMake targets:** `msp_proto` (generated code), `msp_core` (everything except `main`),
  `msp_processor`, `msp_bench`, `msp_tests`. Tests and benchmark link the *same* library
  as the real program.
- `msp_warnings` is an **INTERFACE** library that carries compiler flags; targets link it
  to get `-Wall -Wextra -Wconversion …`. Generated Protobuf code is not built with these
  flags, so it can't break `-Werror`.
- `MSP_SANITIZER=address|thread` adds the sanitizer flags to everything.
- **CI matrix:** {GCC, Clang} × {release, ASan+UBSan, TSan}, PostgreSQL as a service
  container for the integration tests, then an end-to-end job, shellcheck, `nft -c` and
  Doxygen.
- **Doxygen:** `///` comments in the headers → `doxygen Doxyfile` → `docs/api/html`.

```bash
cmake -S . -B build-tsan -G Ninja -DMSP_SANITIZER=thread -DCMAKE_BUILD_TYPE=Debug
cmake --build build-tsan && ctest --test-dir build-tsan
```

---

## 10. Deployment and security

**Containerfile (multi-stage).** The build stage has compilers and `-dev` packages and
runs the tests. The runtime stage copies only the binary and the shared libraries: a
smaller image and a smaller attack surface. It runs as a non-root user (`USER msp`).

**Compose.** `depends_on: condition: service_healthy` starts the processor only after
`pg_isready` succeeds. Ports are bound to `127.0.0.1`. Podman and Docker read the same file.

**nftables (`deploy/msp.nft`)**
- A **table** (`inet msp_guard`) holds **chains**. `inet` covers IPv4 and IPv6.
- The `input` chain hooks into packets addressed *to this host*.
- A **set** (`sensor_nets_v4`) lists the sensor networks; `flags interval` allows CIDR ranges.
- MQTT (1883) is accepted from the sensor network and localhost; PostgreSQL (5432) only
  from localhost. Named **counters** show how many packets were rejected:
  `nft list counters`.
- `table …; delete table …; table … {…}` in one file is applied as one transaction: the
  rules are replaced atomically, with no moment without a firewall.
- `nft -c -f` only checks the syntax (used in CI).

**Self-check**
1. Why are the tests run inside the build stage?
2. Why is the database port blocked even for the sensor network?
3. What does "atomic replace" protect against?

---

## 11. Experiments to run yourself

Do these. Seeing them happen is what makes the answers stick in an interview.

```bash
# A. Broker drops messages when its queue is too small
mosquitto -p 1883 &                       # default config: max_queued_messages 1000
./build/msp_processor --storage null --step-threshold 1.0 &
python -m msp_tools.publisher --devices 64 --repeat 100 --speed 0
kill -TERM %2                             # look for gaps= and lost= in the final line

# B. Malformed and invalid messages
mosquitto_pub -t imu/dev1 -m "hello"      # -> decode_err=1
# (a valid batch on the wrong topic gives invalid[device_topic_mismatch])

# C. Database outage
#    start a replay with --speed 1, then: sudo systemctl stop postgresql; sleep 2; start it again
#    -> WARN storage write failed ... retrying, then rows_failed=0

# D. Metrics without stopping
kill -HUP <processor pid>

# E. Scaling
./build/msp_bench 64 600 50 10            # compare workers 1, 2, 4 with your core count
```

---

## 12. Exercises (to make it your own)

1. **Add a feature:** zero-crossing rate of the detrended |a|. Add it to `Features`, the
   CSV/SQL columns, `train.py`, and a unit test with a known answer.
2. **Replace the DFT with an FFT** for windows of 128+ samples and measure with `msp_bench`.
3. **Per-device rate limiting** in the validator (reject devices that send faster than
   their declared `sample_rate_hz`).
4. **MQTT authentication:** add a `password_file` and an `acl_file` so that a device may
   only publish to `imu/<its own id>`.
5. **Run UCI HAR** (`scripts/download_ucihar.sh`) and compare the accuracy with
   BasicMotions. Why is it lower?
6. **Prometheus metrics:** expose the counters over HTTP.

---

## 13. Interview questions with short answers

1. **Why C++ for the processor?** Predictable latency and memory use, no GC pauses, direct
   use of the C libraries (libmosquitto, libpq). Typical for IoT gateways and embedded Linux.
2. **How do you keep per-device order with multiple threads?** Hash the device to a fixed
   worker (sharding).
3. **What is backpressure and where is it here?** Slowing producers when consumers can't
   keep up. Here: bounded queues all the way back to the broker.
4. **How do you avoid deadlocks?** One lock per queue, never two at once, never held during
   I/O or computation, and every wait can be ended by `close()`.
5. **How do you detect lost data?** Per-device sequence numbers; gaps are counted, and the
   window is reset.
6. **At-least-once vs exactly-once?** QoS 1 + idempotent processing (seq dedupe,
   `ON CONFLICT`) gives effectively-once results more cheaply than QoS 2.
7. **How does graceful shutdown work?** Blocked signals + `sigtimedwait`; stop input;
   close the queues in pipeline order; flush; exit code.
8. **Why COPY?** One streamed command instead of a round trip per row.
9. **How would you scale beyond one machine?** MQTT shared subscriptions
   (`$share/group/imu/+`) to spread devices over several processor instances; partition
   the table by time.
10. **What did TSan find / what does it check?** Data races: unsynchronised access from two
    threads with at least one write. Run the concurrency tests under it.
11. **Why `memory_order_relaxed` for counters?** Only the counter's own atomicity matters;
    no other data is published through it.
12. **What is false sharing?** Two threads writing different variables on the same cache
    line make that line bounce between cores. Fix: `alignas(64)`.
13. **How is the classifier evaluated, and why?** Grouped CV by recording, to avoid leakage
    from overlapping windows.
14. **What would you improve next?** TLS and ACLs on MQTT, an FFT, metrics export,
    partitioned tables, a dead-letter table for invalid messages.

---

## 14. How this maps to the Incoretex job ad

| Job ad | Where in this project |
|---|---|
| C++ (17+) | the whole processor; `-std=c++17`, RAII, templates, `std::optional` |
| Python 3 | publisher, dataset loaders, classifier |
| (Postgre)SQL | schema, COPY, staging, `ON CONFLICT`, view, index |
| Bash/Zsh | `scripts/` with `trap`, `wait`, `set -euo pipefail` |
| OOP | `Storage` interface with 4 implementations, RAII wrappers |
| Process handling | signal masks, `sigtimedwait`, exit codes, multiprocessing, container PID 1 |
| Parallel programming | sharded worker pool, bounded queues, atomics, TSan |
| Data structures | bounded queue, per-device hash map, sliding window buffer |
| Code reviews | small focused commits; CI gates every pull request |
| Motion-analysis algorithms | step detection, DFT, SMA, orientation |
| Large data volumes | batched COPY, backpressure, 800k-sample load test |
| CMake, Doxygen | `CMakeLists.txt`, `Doxyfile` |
| Docker/Podman | `deploy/Containerfile`, `compose.yaml` |
| nftables | `deploy/msp.nft` |
| MQTT, Protobuf | `proto/imu.proto`, `mqtt_subscriber.cpp`, `publisher.py` |
