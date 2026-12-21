# YK-Spatial: Embedded Spatio-Temporal Event Registry (STER)

[![License: AGPL v3 + Commercial](https://img.shields.io/badge/License-AGPL_v3_/_Commercial-blue.svg)](LICENSE)
[![C++20](https://img.shields.io/badge/Language-C%2B%2B20-00599C.svg)](yk_engine.hpp)
[![Python Bindings](https://img.shields.io/badge/Bindings-Pybind11-blueviolet.svg)](bindings.cpp)
[![CI: DevSecOps](https://img.shields.io/badge/CI-CodeQL_/_cppcheck_/_Trivy-2496ED.svg)](.github/workflows/security.yml)

**YK-Spatial** is a small, zero-daemon, embedded C++20 spatio-temporal
event registry for autonomous robotics, drones, and high-frequency edge
perception. It maps multi-modal sensor streams (IMU, camera keyframes,
LiDAR sweeps) onto a packed 64-bit **(token-hash × modality × time-bin)**
lattice, giving you:

- **strict O(1) ingestion with bounded memory** — a ring buffer evicts
  the oldest event in O(1) no matter the input rate (DoS-resistant by
  construction; verified by test),
- **sub-microsecond exact-key and temporal-radius probes** on the
  resident window,
- **a CRC32-checksummed write-ahead log** with real crash recovery:
  reopen replays the log, stops at the first torn or tampered record,
  and reports exactly what it recovered,
- **pybind11 bindings + FastAPI microservice + hardened container** for
  integration work.

It is *not* a time-series database and does not try to be: there is no
query planner, no network hop in the library path, and no unbounded
disk index. You get a deterministic in-memory lattice with a bounded
RAM contract.

---

## Verified benchmarks (reproduced, single run, one machine)

_Honesty note: these were measured on the CI/reference container used
to build this release (g++ 14.2, x86-64, single thread unless stated).
Run `./build.sh && ./test_engine` (and `python3 demo.py`) on your own
hardware — the suite prints all of these numbers itself. Earlier
READMEd of this project carried larger figures (63M events, 5 GB WAL)
that could not be reproduced from the shipped code and are **retracted**
in favor of the measured table below._

### V2 raw-arena microbenchmark (`benchmark_v2_fast.cpp`, "Mechanical Sympathy")

A standalone microbenchmark of the V2 flat-arena **storage pattern**:
a 200,000-slot `alignas(64)` ring of 64-byte records, 10,000,000 store
events and 1,000,000 single-record probes. It intentionally exercises
**no engine code** — no token hashing, no slot index, no WAL, no API —
so it measures the memory-system ceiling of the arena pattern itself,
not end-to-end engine throughput (see the engine table below for that).

```bash
clang++ -std=c++20 -O3 -march=native benchmark_v2_fast.cpp -o benchmark_v2_fast && ./benchmark_v2_fast
```

| Metric / workload | Result | Notes |
| :--- | :--- | :--- |
| Raw ring-store throughput — Apple Silicon, maintainer's single run | **477,152,369 stores/sec** | 10,000,000 events in ~20.96 ms; static arena, 0 heap allocations in the ingest loop |
| Raw ring-store throughput — reproduced, 2-core Xeon (g++ 14.2, `-O3 -march=native`) | **326–354M stores/sec** over 3 runs | 10,000,000 events in 28.2–30.6 ms |
| P50 single-record probe | **26 ns** (Xeon) / **0 ns** (Apple Silicon) | 0 ns means both `high_resolution_clock::now()` calls returned the *same tick* — the load is below timer resolution, not zero-latency or "sub-cycle" access |
| P90 / P99 single-record probe | **42–45 / 65–71 ns** (Xeon); **42 / 42 ns** (Apple Silicon) | dominated by the two clock reads (the timer floor), so treat P99 as a conservative upper bound on the true load cost |
| Memory contract | 200,000 × 64 B = 12.8 MB static ring | saturating ingest overwrites the oldest events (FIFO), keeping the arena bounded |

Measurement notes (read before quoting these numbers):

- These figures are for the **raw storage layer only**. The full engine
  path (hash + index + WAL) measures 4.7–4.9M inserts/sec in the table
  below — do not mix the two tables when comparing systems.
- The probe timing loop wraps a single volatile load between two
  `high_resolution_clock::now()` calls; on platforms with coarse clock
  ticks (e.g. Apple `mach_absolute_time`) the P50 reads 0 ns. That is a
  timer-resolution artifact, not sub-cycle access.
- The console lines in this standalone file mentioning the WAL writer
  and CRC32 checksum are decorative only — no WAL or CRC32 code exists
  in `benchmark_v2_fast.cpp`. The real, tested WAL lives in
  `yk_engine.hpp` and is exercised by `test_engine.cpp`.

| Workload (from `test_engine.cpp` / `demo.py`) | Result on this machine |
| :--- | :--- |
| Ingestion, 3 interleaved sensor streams, no WAL | **4.7–4.9M inserts/sec** |
| Ingestion, 1M events via Python bindings, with WAL | **~1.03M inserts/sec** |
| Temporal-radius probe latency, resident window, 20k samples | **p50 ≈ 1.0 µs, p95 ≈ 1.1 µs, p99 ≈ 1.1–1.3 µs** (native) |
| Same probe from Python (binding overhead included) | **p50 ≈ 3.2 µs** |
| WAL crash recovery, 5M records | **0.93 s ≈ 5.3M records/sec** |
| WAL crash recovery, 1M records via Python | **0.21 s ≈ 4.7M records/sec** |
| Memory bound under 2.5× capacity flood | **`size() == capacity` exactly** (ring never grows) |
| ASan + UBSan over full test suite | **clean — zero findings** |

The 20 µs to low-ms figures you may see elsewhere in this project's
history were artifacts of unflushed buffers or whole-DB rebuilds; the
table above is what the code in *this* repository does.

## What the engine guarantees (and how it's tested)

| Guarantee | Test in `test_engine.cpp` |
| :--- | :--- |
| Packed key layout: `hash(token)<<32 | modality<<24 | floor(t/Δt)` | `test_packed_key` |
| Ring buffer strictly bounded at capacity; newest retained, oldest gone | `test_insert_lookup_eviction` |
| Crash recovery: reopen replays the WAL and answers exact lookups | `test_recovery_exact` |
| Torn-record crash (chopped WAL tail): all complete records survive | `test_recovery_truncated` |
| Tamper detection: flipped byte → replay halts, intact prefix still queryable | `test_tamper_detection` |
| 4 writers + 4 readers concurrent, no deadlock, exact totals, bounded | `test_concurrency` |

## Quickstart

```bash
# native: build + run the 18-check suite (prints all benchmark numbers)
./build.sh && ./test_engine

# sanitizer verification before you trust it on your robot
./build.sh --sanitize && ./test_engine_asan

# python extension + demo (ingest, probe, crash-recover, tamper-detect)
./build.sh --python && python3 demo.py
```

### Docker (hardened image)

```bash
docker build -f Dockerfile.secure -t yk-spatial:0.1.0-secure .
docker run -d --name yk-engine -p 8000:8000 \
    --read-only --tmpfs /tmp \
    -v yk-wal:/var/lib/yk \
    --cap-drop ALL --security-opt no-new-privileges \
    yk-spatial:0.1.0-secure

curl http://localhost:8000/health
curl -X POST http://localhost:8000/insert \
     -H "Content-Type: application/json" \
     -d '{"token": "cam_front_wide", "modality_id": 1,
          "timestamp_sec": 1250.0, "payload": "keyframe_001.raw"}'
curl "http://localhost:8000/probe?token=cam_front_wide&modality_id=1&timestamp_sec=1250.0&radius=1"
```

(Interactive API docs at `/docs`.)

## Architecture

```
 (IMU / LiDAR / camera-keyframe streams, 100s of Hz)
        │
        ▼
 FNV-1a 3D hash: token × modality × time-bin  ──►  packed 64-bit key
        │
        ▼
 O(1) ring buffer (capacity-bounded RAM, evicts oldest in O(1))
        │
        ▼
 128 KB buffered WAL, CRC32 per record (crash + tamper safe)
        │
        ▼
 sub-µs exact / radius-±z probes under a shared_mutex (readers scale)
```

WAL record layout (documented in `yk_engine.hpp`, pinned by tests):
`[u32 len][u64 key][f32 t][payload][u32 crc32]` — the CRC covers header
plus payload; replay stops at the first failed check.

## Repository layout

| Path | Role |
| :--- | :--- |
| `yk_engine.hpp` | Engine core: lattice, ring buffer, WAL, recovery |
| `bindings.cpp` | pybind11 module `yk_spatial` |
| `test_engine.cpp` | 18-check native suite + benchmark harness |
| `benchmark_v2_fast.cpp` | Standalone V2 microbenchmark: raw arena ring-store throughput and single-record probe latency |
| `server.py` | FastAPI REST microservice (`/health`, `/insert`, `/probe`) |
| `demo.py` | End-to-end demo incl. live crash-recovery round-trip |
| `build.sh` | Hardened build: release / sanitizer / python-extension |
| `CMakeLists.txt` | Same build for CMake users |
| `Dockerfile.secure` | Multi-stage, non-root UID 10001, RELRO, healthcheck |
| `.github/workflows/security.yml` | CodeQL, cppcheck/clang-tidy, gitleaks, pip-audit, Trivy |
| `SECURITY.md` | Threat model + responsible disclosure (48 h / 14-day SLAs) |

## Known limitations (read before adopting)

- Probes cover the **resident window** only: events evicted by the ring
  buffer are gone from RAM; the WAL is an audit/recovery log, not a
  queryable historical index.
- Semantic/similarity retrieval is out of scope: keys are exact-match
  on (token, modality, time-bin). Radius probes widen the time axis
  only.
- `server.py` has no authn/authz by design (see SECURITY.md non-goals);
  put it behind an authenticated gateway.
- Single process, single machine. No replication, no clustering.

## Security

See [SECURITY.md](SECURITY.md) — threat model mapped to tests,
responsible disclosure via private GitHub vulnerability reporting,
48 h acknowledgment / 14-day critical-patch SLAs, sanitizer-clean
build policy.

## Licensing

AGPL-3.0 (full text in [LICENSE](LICENSE)) with a Commercial OEM
Licensing exception for closed-source vehicular deployment, proprietary
robotics stacks, and aviation/defense distribution — open a discussion
with the author on GitHub
([@Yashas-K-Gangatkar](https://github.com/Yashas-K-Gangatkar)).
Contributions are AGPL-3.0 only (see CONTRIBUTING.md).
