import time
from fastapi import FastAPI, Query
from pydantic import BaseModel
import yk_spatial

app = FastAPI(title="YK-Spatial STER Engine", version="0.1.0")
registry = yk_spatial.Registry(delta_t_sec=0.1, capacity=500000, wal_filepath="docker_engine.wal")

class EventIn(BaseModel):
    token: str
    modality_id: int
    timestamp_sec: float
    payload: str

@app.get("/health")
def health():
    return {"status": "healthy", "size": registry.size(), "buckets": registry.buckets()}

@app.post("/insert")
def insert(event: EventIn):
    t0 = time.perf_counter_ns()
    event_id = registry.insert(event.token, event.modality_id, event.timestamp_sec, event.payload)
    latency_ns = time.perf_counter_ns() - t0
    return {"event_id": event_id, "latency_ns": latency_ns}

@app.get("/probe")
def probe(token: str, modality_id: int, timestamp_sec: float, radius: int = Query(1, ge=0, le=10)):
    t0 = time.perf_counter_ns()
    results = registry.temporal_radius_probe(token, modality_id, timestamp_sec, radius)
    latency_ns = time.perf_counter_ns() - t0
    return {"hits": results, "count": len(results), "latency_ns": latency_ns}
