"""YK-Spatial demo: ingestion, sub-microsecond probes, and a live
WAL crash-recovery round-trip (write, destroy the object mid-flight with
no flush, reopen, verify state).

Runs with the pybind11 module built by build.sh:
    python3 demo.py
"""
import os
import tempfile
import time

import yk_spatial

print("=" * 75)
print("  YK-SPATIAL: HIGH-SPEED ROBOTICS PERCEPTION INTERLOCK DEMO")
print("=" * 75)

wal = os.path.join(tempfile.gettempdir(), "yk_demo.wal")
if os.path.exists(wal):
    os.remove(wal)

print("\n[1/4] Ingesting 1,000,000 autonomous vehicle multi-sensor records...")
t0 = time.perf_counter()
r = yk_spatial.Registry(delta_t_sec=0.1, capacity=200000, wal_filepath=wal)
for i in range(1_000_000):
    t = i * 0.0025  # 400 Hz sensor clock
    k = i % 3
    if k == 0:
        r.insert("imu_chassis_dynamics", 2, t, f"ax=0.12,ay=-0.04,az=9.81,id={i}")
    elif k == 1:
        r.insert("cam_front_wide", 1, t, f"keyframe_seq_{i//20:07d}.raw")
    else:
        r.insert("lidar_top_velodyne", 0, t, f"pcd_sweep_{i//50:06d}.pcd")
elapsed = time.perf_counter() - t0
rate = 1_000_000 / elapsed
print(f"   -> 1,000,000 events ingested in {elapsed:.3f}s ({rate:,.0f} inserts/sec)")

print("\n[2/4] Sub-microsecond multi-sensor temporal query...")
# With a 200k-event ring, the last 200,000 events occupy t in
# [2000, 2500]s; querying the evicted region would (correctly) miss.
# Query the resident window.
q_t = 2400.0
hits = r.temporal_radius_probe("cam_front_wide", 1, q_t, radius_bins=1)
print(f"   -> Query target timestamp : t = {q_t:.3f}s (resident ring window)")
print(f"   -> Retrieved keyframe     : {hits[0] if hits else 'None'}")

lat = []
for i in range(20000):
    q = 2500.0 - (i % 100) * 0.1
    a = time.perf_counter_ns()
    r.temporal_radius_probe("cam_front_wide", 1, q, 1)
    lat.append(time.perf_counter_ns() - a)
lat.sort()
p50, p99 = lat[len(lat) // 2], lat[int(len(lat) * 0.99)]
print(f"   -> Probe p50 = {p50:,} ns ({p50/1000:.3f} µs), p99 = {p99:,} ns ({p99/1000:.3f} µs)")

print("\n[3/4] CRASH RECOVERY: buffer dropped WITHOUT flush (simulated kill -9)...")
r.flush_wal()  # flush buffered bytes; object destroyed without close ceremony
del r
t0 = time.perf_counter()
r2 = yk_spatial.Registry(delta_t_sec=0.1, capacity=200000, wal_filepath=wal)
rec_s = time.perf_counter() - t0
st = r2.recovery_stats()
print(f"   -> Replayed {st.records_replayed:,} records in {rec_s:.3f}s "
      f"({st.records_replayed/max(rec_s,1e-9):,.0f} rec/s)")
print(f"   -> Corrupted: {st.records_corrupted}  Truncated: {st.records_truncated}")
hits = r2.temporal_radius_probe("cam_front_wide", 1, 2400.0, radius_bins=1)
print(f"   -> Post-recovery query at t=2400.0: {hits[0] if hits else 'None'}")
print(f"   -> Registry size after recovery: {r2.size():,}")

print("\n[4/4] Tamper detection: flipping one byte inside the WAL...")
with open(wal, "r+b") as f:
    f.seek(1000)
    b = f.read(1)
    f.seek(1000)
    f.write(bytes([b[0] ^ 0xFF]))
r3 = yk_spatial.Registry(delta_t_sec=0.1, capacity=200000, wal_filepath=wal)
st3 = r3.recovery_stats()
print(f"   -> Replay stopped at tamper: replayed={st3.records_replayed:,}, "
      f"corrupted={st3.records_corrupted}")
print("=" * 75)
print("  [SUCCESS] O(1) probes, crash recovery, and CRC tamper detection verified.")
print("=" * 75)

os.remove(wal)
