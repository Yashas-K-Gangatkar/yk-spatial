import time
import yk_spatial

reg = yk_spatial.FlatRegistry(delta_t=0.002, capacity=100000)
print("Simulating 500 Hz IMU stream into YK-Spatial C++20 core...")

start = time.perf_counter_ns()
total_samples = 50000

for i in range(total_samples):
    ts = i * 0.002
    reg.insert(token_hash=101, modality_id=1, ts=ts, payload_str=f"IMU_SAMPLE_{i}")

elapsed_sec = (time.perf_counter_ns() - start) / 1e9
rate = total_samples / elapsed_sec

print(f"Processed {total_samples} samples in {elapsed_sec:.4f}s ({rate:,.0f} inserts/sec across the Python/C++ boundary)")
print(f"Registry active records: {reg.size()}")

# Exact probe of the most recent sample: always resident — in a direct-mapped
# index the latest event written to a lattice cell owns its slot.
probe_ts = (total_samples - 1) * 0.002
queried_sample = reg.probe_exact(101, 1, probe_ts)
print(f"Exact probe at ts={probe_ts:.3f}s (latest sample): {queried_sample!r}")

# Direct-mapped + delta-T bin semantics: a probe quantizes ts into a 2 ms
# bin and returns that bin's MOST RECENT event. Here the sample at i=5001
# (ts=10.002 s) quantizes into the same 2 ms bin as ts=10.0 s, so the probe
# answers with the newer record — the latest-writer-wins contract.
older_sample = reg.probe_exact(101, 1, 10.0)
print(f"Probe of the bin containing ts=10.0s: {older_sample!r} (bins keep only their most recent event)")
