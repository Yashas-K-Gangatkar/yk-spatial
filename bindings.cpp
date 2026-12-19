// YK-Spatial pybind11 bindings — exposes the hardened engine to Python.
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include "yk_engine.hpp"

namespace py = pybind11;

PYBIND11_MODULE(yk_spatial, m) {
    m.doc() = "YK-Spatial: Embedded Spatio-Temporal Event Registry (STER)";

    py::class_<yk_spatial::ReplayStats>(m, "ReplayStats")
        .def_readonly("records_replayed", &yk_spatial::ReplayStats::records_replayed)
        .def_readonly("records_corrupted", &yk_spatial::ReplayStats::records_corrupted)
        .def_readonly("records_truncated", &yk_spatial::ReplayStats::records_truncated)
        .def("__repr__", [](const yk_spatial::ReplayStats& s) {
            return "<ReplayStats replayed=" + std::to_string(s.records_replayed) +
                   " corrupted=" + std::to_string(s.records_corrupted) +
                   " truncated=" + std::to_string(s.records_truncated) + ">";
        });

    py::class_<yk_spatial::YKSpatioTemporalRegistry>(m, "Registry")
        .def(py::init<float, size_t, std::string>(),
             py::arg("delta_t_sec") = 0.1f,
             py::arg("capacity") = 100000,
             py::arg("wal_filepath") = "yk_spatial.wal")
        .def("insert", &yk_spatial::YKSpatioTemporalRegistry::insert,
             py::arg("token"), py::arg("modality_id"),
             py::arg("timestamp_sec"), py::arg("payload_str"))
        .def("exact_lookup", &yk_spatial::YKSpatioTemporalRegistry::exact_lookup,
             py::arg("token"), py::arg("modality_id"), py::arg("timestamp_sec"))
        .def("temporal_radius_probe",
             &yk_spatial::YKSpatioTemporalRegistry::temporal_radius_probe,
             py::arg("token"), py::arg("modality_id"), py::arg("timestamp_sec"),
             py::arg("radius_bins") = 1)
        .def("recovery_stats",
             &yk_spatial::YKSpatioTemporalRegistry::last_replay_stats,
             "WAL replay stats from construction-time recovery")
        .def("flush_wal", &yk_spatial::YKSpatioTemporalRegistry::flush_wal)
        .def("size", &yk_spatial::YKSpatioTemporalRegistry::size)
        .def("buckets", &yk_spatial::YKSpatioTemporalRegistry::buckets);
}
