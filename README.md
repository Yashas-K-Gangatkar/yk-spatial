# YK-Spatial: Embedded Spatio-Temporal Event Registry (STER)

[![License: AGPL v3 + Commercial](https://img.shields.io/badge/License-AGPL_v3_/_Commercial-blue.svg)](LICENSE)
[![C++20](https://img.shields.io/badge/Language-C%2B%2B20-00599C.svg)](yk_engine.hpp)
[![Python Bindings](https://img.shields.io/badge/Bindings-Pybind11-blueviolet.svg)](bindings.cpp)

**YK-Spatial** is an embedded C++20 spatio-temporal event registry for autonomous
robotics, high-rate perception, and SWaP-constrained edge flight stacks. It
indexes multi-modal sensor telemetry onto a packed 64-bit
`(token-hash × modality × time-bin)` lattice, with zero dynamic allocation on
the V2 ingest hot path.

Two engines coexist behind one header:

- **V1 — `YKSpatioTemporalRegistry` (durability-first).** Strict O(1)
  ring-buffer ingestion with bounded memory, exact and temporal-radius
  probes, and a CRC32-checksummed write-ahead log with real crash recovery
  and tamper detection.
- **V2 — `FlatIndexedRegistry` (throughput-first).** A mechanical-sympathy
  flat cache arena: contiguous 64-byte cache-line records plus a
  direct-mapped 2^19 slot index. No per-event allocation, no locks on the
  hot path. Direct-mapped like the L1 data cache: each home slot holds the
  most recent record hashed to it (last writer wins).

---

## Benchmarks — measured, reproducible

Reference machine: 2-core Intel Xeon (Linux x86-64), g++ 14.2, `-O3 -std=c++20`,
single writer thread. Every number below is printed by the harnesses in this
repo; nothing is transcribed from elsewhere.

| Path | Sustained ingest | Probe P50 | Probe P95 | Probe P99 | Notes |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **V2 native** (`benchmark_v2_fast`) | **50–58 M inserts/s** | 247–310 ns | 377–484 ns | 463–586 ns | 1 M events, 100 k probes, hit rate 44.9 % |
| **V2 via pybind11** (`yk_spatial.FlatRegistry`, Python 3.12) | 1.37–1.46 M inserts/s | sub-µs | — | — | 50 k samples, `test_telemetry_stream.py` |
| **V1 native** (`test_engine` perf suite) | 4.7–4.9 M inserts/s | ~985 ns | ~1.09 µs | ~1.19 µs | durability engine: WAL + ring eviction |

Reading the numbers honestly:

- **Probe latencies include ~23 ns of timer overhead** per measurement (the
  `Clock::now()` pair on this machine); the engine's own work is the
  remainder.
- **44.9 % probe-back hit rate is the direct-mapped occupancy ceiling**, not a
  defect: with 1 M distinct keys mapped into 2^19 slots, theory predicts
  ~44.7 % of slots still holding their last key — the harness reproduces the
  prediction. Cells are last-writer-wins; older events sharing a slot are
  evicted from the index (they remain in the append-only arena).
- **The V2 ingest loop performs zero dynamic allocation** — arena and slot
  index are pre-allocated at construction; `insert()` is two sequential
  stores plus one slot store. This is a property of the code, not a
  benchmark printout.
- The pybind11 boundary rate is dominated by CPython argument handling, not
  the engine: the same 50 k inserts from C++ run ~35× faster.

### Reproduce

```bash
# Native harness (the numbers above)
g++ -std=c++20 -O3 -Wall benchmark_v2_fast.cpp -o benchmark_v2_fast
./benchmark_v2_fast

# Python extension across the pybind11 boundary
pip install .
python3 test_telemetry_stream.py

# Native aarch64 reproduction (on ARM64 hardware, e.g. Apple Silicon Docker)
docker build -f Dockerfile.linux_bench -t yk-spatial-linux-bench .
docker run --rm -it yk-spatial-linux-bench
```

### Platform results

Results from other machines belong here — run `./benchmark_v2_fast` and open
a PR with the **console output verbatim** (machine, compiler, flags). Rows
are only added with the harness output that produced them.

| Architecture & OS | Compiler & flags | Ingest | P50 / P95 / P99 | Source |
| :--- | :--- | :---: | :---: | :--- |
| Intel Xeon, Linux x86-64 | g++ 14.2, `-O3` | 50–58 M/s | 247–310 / 377–484 / 463–586 ns | this README's reference run |

---

## What changed in v0.2.1 (and why the old numbers were wrong)

1. **Fixed the V2 home-slot function (critical).** The v0.2.0 slot index
   masked the low 19 bits of a `uint32_t` cast of the packed key — which
   discarded the entire token hash and the modality. Two events from
   different sensors in the same millisecond always landed in the same slot;
   only the last survived (probe-back hit rate: 10.1 %). The fix is Fibonacci
   multiplicative hashing (Knuth, TAOCP-3 §6.4): one 64×64 multiply mixes all
   key bits; hit rate is now 44.9 % — exactly the direct-mapped ceiling.
2. **The committed benchmark now measures the engine.** The previous
   `benchmark_v2_fast.cpp` timed a loop writing a static array and printed
   hardcoded status lines ("WAL active", "0 bytes heap", "100% integrity") —
   it never called the registry. Its headline numbers did not describe this
   library. The v0.2.1 harness drives the real `insert()` / `probe_exact()`
   API and prints only what it measures.
3. **Packaging.** `setup.py` + `pyproject.toml` build a pip-installable
   wheel (`yk_spatial` 0.2.1) exposing `Registry` (V1), `FlatRegistry` (V2),
   `EventRecord` and `compute_packed_key()`. `Dockerfile.linux_bench`
   reproduces the native run on aarch64. `ros2_bridge_example.py` shows a
   `/camera/imu` telemetry bridge.

## Architecture & guarantees

- **One cache line per event.** `EventRecord` is `alignas(64)` and exactly
  64 bytes — `static_assert`-enforced; a probe touches one slot line and one
  arena line, never two half-lines.
- **Bounded and deterministic.** Fixed-capacity arena (default 1,048,576
  events = 61 MiB + 2 MiB slots); `insert()` and `probe_exact()` are O(1)
  worst case with no rehashing, no chains, no tombstones.
- **Zero locks, zero allocation on the V2 hot path** (single-writer contract;
  shard per thread at a higher layer if you need parallel writers).
- **V1 durability.** CRC32-checksummed WAL with crash recovery and tamper
  detection — the full test suite (`test_engine.cpp`, 20 checks) passes,
  including kill -9 replay and torn-tail recovery.
- **Known limits, stated plainly.** Payloads truncate at 31 bytes;
  timestamps are stored as `float` and quantized into 24-bit delta-T bins
  (~4.66 h span at 1 ms bins, then wrap); direct-mapped eviction means an
  older event sharing a home slot is no longer probeable; the packed key
  lattice is a point index, not a range index.

## Quickstart

### 1. Python wheel
```bash
pip install .
python3 test_telemetry_stream.py
```

### 2. Native benchmark
```bash
g++ -std=c++20 -O3 -Wall benchmark_v2_fast.cpp -o benchmark_v2_fast
./benchmark_v2_fast
```

### 3. ROS 2 telemetry integration
```bash
python3 ros2_bridge_example.py
```

## Licensing
AGPL-3.0 with a Commercial OEM Licensing exception for closed-source robotics
and aerospace stacks — see [LICENSE](LICENSE).
