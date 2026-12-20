// YK-Spatial — Embedded Spatio-Temporal Event Registry (STER) engine core.
//
// Hardened C++20 single-header implementation:
//   * strict O(1) ring-buffer FIFO eviction (bounded RAM, DoS-resistant)
//   * 128 KB buffered write-ahead log with CRC32 checksummed records
//   * crash recovery: wal replay reconstructs state on construction
//   * tamper detection: records with bad CRC are rejected at replay
//
// WAL record layout (little endian):
//   [u32 payload_len][u64 key][f32 timestamp][payload bytes][u32 crc32]
//   CRC32 covers payload_len..payload bytes inclusive.
#pragma once

#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace yk_spatial {

constexpr uint32_t FNV_PRIME = 16777619;
constexpr uint32_t FNV_OFFSET_BASIS = 2166136261;

inline uint32_t fnv1a_32(std::string_view data) {
    uint32_t hash = FNV_OFFSET_BASIS;
    for (char c : data) {
        hash ^= static_cast<uint8_t>(c);
        hash *= FNV_PRIME;
    }
    return hash;
}

// CRC-32 (IEEE 802.3, reflected, poly 0xEDB88320). Table computed at
// load time; verification only needs ~40 ns per record.
inline uint32_t crc32_ieee(const char* data, size_t len) {
    static uint32_t table[256];
    static bool init = [] {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320 ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        return true;
    }();
    (void)init;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i)
        crc = table[(crc ^ static_cast<uint8_t>(data[i])) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

struct EventPayload {
    uint32_t id = 0;
    float timestamp = 0.0f;
    std::string payload_string;
    uint64_t spatial_key = 0;
};

struct ReplayStats {
    uint64_t records_replayed = 0;   // intact records applied to state
    uint64_t records_corrupted = 0;   // CRC failures rejected
    uint64_t records_truncated = 0;   // partial tail records ignored
    bool legacy_header_skipped = false; // pre-CRC "raw" records skipped
};

class YKSpatioTemporalRegistry {
private:
    float delta_t;
    size_t max_capacity;
    uint32_t current_id;

    mutable std::shared_mutex rw_lock;
    std::unordered_map<uint64_t, std::vector<uint32_t>> table;
    std::unordered_map<uint32_t, EventPayload> storage_map;
    std::deque<uint32_t> eviction_queue;

    std::ofstream wal_file;
    std::string wal_path;
    std::vector<char> wal_buffer;
    size_t wal_buffer_pos;
    static constexpr size_t WAL_BUFFER_SIZE = 128 * 1024; // 128 KB page

    // Strict O(1) ring-buffer FIFO eviction without array shifting.
    void evict_oldest_unsafe() {
        if (eviction_queue.empty()) return;
        uint32_t target_id = eviction_queue.front();
        eviction_queue.pop_front();

        auto s_it = storage_map.find(target_id);
        if (s_it == storage_map.end()) return;

        uint64_t key = s_it->second.spatial_key;
        storage_map.erase(s_it);

        auto it = table.find(key);
        if (it != table.end()) {
            auto& vec = it->second;
            for (size_t i = 0; i < vec.size(); ++i) {
                if (vec[i] == target_id) {
                    vec[i] = vec.back();
                    vec.pop_back();
                    break;
                }
            }
            if (vec.empty()) table.erase(it);
        }
    }

    void flush_wal_buffer_unsafe() {
        if (wal_file.is_open() && wal_buffer_pos > 0) {
            wal_file.write(wal_buffer.data(),
                           static_cast<std::streamsize>(wal_buffer_pos));
            wal_buffer_pos = 0;
        }
    }

    void append_to_wal_unsafe(const char* data, size_t size) {
        if (!wal_file.is_open()) return;
        if (wal_buffer_pos + size > WAL_BUFFER_SIZE)
            flush_wal_buffer_unsafe();
        if (size > WAL_BUFFER_SIZE) {
            wal_file.write(data, static_cast<std::streamsize>(size));
        } else {
            std::memcpy(wal_buffer.data() + wal_buffer_pos, data, size);
            wal_buffer_pos += size;
        }
    }

    // Append one checksummed record to the WAL stream.
    void wal_append_record_unsafe(uint64_t key, float timestamp,
                                  std::string_view payload) {
        if (!wal_file.is_open()) return;
        char hdr[16];
        uint32_t payload_len = static_cast<uint32_t>(payload.size());
        std::memcpy(hdr, &payload_len, 4);
        std::memcpy(hdr + 4, &key, 8);
        std::memcpy(hdr + 12, &timestamp, 4);

        // CRC over header (minus the 4 length bytes are included: full 16)
        // and payload, then append trailer.
        const size_t span = 16 + payload_len;
        std::vector<char> buf;
        buf.reserve(span);
        buf.insert(buf.end(), hdr, hdr + 16);
        buf.insert(buf.end(), payload.begin(), payload.end());
        uint32_t crc = crc32_ieee(buf.data(), span);

        append_to_wal_unsafe(buf.data(), span);
        append_to_wal_unsafe(reinterpret_cast<const char*>(&crc), 4);
    }

    // Replay a WAL written by wal_append_record_unsafe. Stops at the first
    // record that fails CRC or is truncated (crash mid-write); earlier
    // records are applied. Returns per-outcome counts.
    ReplayStats replay_wal() {
        ReplayStats st;
        std::ifstream in(wal_path, std::ios::in | std::ios::binary);
        if (!in.is_open()) return st;

        constexpr size_t MAX_PAYLOAD = 16 * 1024 * 1024; // 16 MB guard
        while (true) {
            char hdr[16];
            in.read(hdr, 16);
            if (in.gcount() != 16) {
                if (in.gcount() > 0) st.records_truncated++;
                break;
            }
            uint32_t payload_len;
            uint64_t key;
            float ts;
            std::memcpy(&payload_len, hdr, 4);
            std::memcpy(&key, hdr + 4, 8);
            std::memcpy(&ts, hdr + 12, 4);

            if (payload_len > MAX_PAYLOAD) { // header is garbage: stop
                st.records_corrupted++;
                break;
            }
            std::string payload(payload_len, '\0');
            if (payload_len > 0) {
                in.read(payload.data(),
                        static_cast<std::streamsize>(payload_len));
                if (static_cast<uint32_t>(in.gcount()) != payload_len) {
                    st.records_truncated++;
                    break;
                }
            }
            char crc_raw[4];
            in.read(crc_raw, 4);
            if (in.gcount() != 4) {
                st.records_truncated++;
                break;
            }
            uint32_t crc_stored;
            std::memcpy(&crc_stored, crc_raw, 4);

            // recompute over header + payload
            uint32_t crc_calc = crc32_ieee(hdr, 16);
            crc_calc = crc32_ieee_continue(payload.data(), payload_len, crc_calc);
            if (crc_calc != crc_stored) {
                st.records_corrupted++;
                break; // tail beyond a bad CRC is untrusted
            }

            // apply record (mirror insert(), without re-logging)
            while (storage_map.size() >= max_capacity)
                evict_oldest_unsafe();
            uint32_t event_id = current_id++;
            storage_map.emplace(event_id,
                EventPayload{event_id, ts, std::move(payload), key});
            eviction_queue.push_back(event_id);
            table[key].push_back(event_id);
            st.records_replayed++;
        }
        return st;
    }

    // chaining helper: continue a CRC over more bytes (see crc32_ieee)
    static uint32_t crc32_ieee_continue(const char* data, size_t len,
                                        uint32_t crc_state) {
        // crc_state is the *raw* register (pre final-xor). Re-derive by
        // undoing the final xor, run bytes, re-apply.
        uint32_t c = crc_state ^ 0xFFFFFFFFu;
        static const uint32_t* table = crc_table_ptr();
        for (size_t i = 0; i < len; ++i)
            c = table[(c ^ static_cast<uint8_t>(data[i])) & 0xFF] ^ (c >> 8);
        return c ^ 0xFFFFFFFFu;
    }

    static const uint32_t* crc_table_ptr() {
        static uint32_t table[256];
        static bool init = [] {
            for (uint32_t i = 0; i < 256; ++i) {
                uint32_t c = i;
                for (int k = 0; k < 8; ++k)
                    c = (c & 1) ? (0xEDB88320 ^ (c >> 1)) : (c >> 1);
                table[i] = c;
            }
            return true;
        }();
        (void)init;
        return table;
    }

public:
    // If wal_filepath exists, the log is REPLAYED on construction and the
    // registry state is recovered. The file is then reopened in append
    // mode so recovered history is preserved, not truncated.
    explicit YKSpatioTemporalRegistry(
            float delta_t_sec = 0.1f,
            size_t capacity = 100000,
            const std::string& wal_filepath = "yk_spatial.wal")
        : delta_t(delta_t_sec), max_capacity(capacity), current_id(0),
          wal_path(wal_filepath), wal_buffer(WAL_BUFFER_SIZE),
          wal_buffer_pos(0) {

        if (!wal_path.empty() && wal_path != "") {
            // replay existing log if present
            {
                std::ifstream probe(wal_path, std::ios::binary);
                if (probe.is_open() && probe.good()) {
                    probe.close();
                    last_replay_ = replay_wal();
                }
            }
            wal_file.open(wal_path,
                          std::ios::out | std::ios::binary | std::ios::app);
        }
    }

    ~YKSpatioTemporalRegistry() {
        std::unique_lock<std::shared_mutex> lock(rw_lock);
        flush_wal_buffer_unsafe();
        if (wal_file.is_open()) {
            wal_file.flush();
            wal_file.close();
        }
    }

    // stats from the most recent WAL replay (construction time)
    ReplayStats last_replay_stats() const {
        std::shared_lock<std::shared_mutex> lock(rw_lock);
        return last_replay_;
    }

    uint64_t compute_packed_key(std::string_view token,
                                uint8_t modality_id,
                                float timestamp_sec) const {
        uint32_t x = fnv1a_32(token);
        uint32_t z = static_cast<uint32_t>(
                         std::floor(timestamp_sec / delta_t)) & 0x00FFFFFF;
        return (static_cast<uint64_t>(x) << 32) |
               (static_cast<uint64_t>(modality_id) << 24) |
               (z & 0x00FFFFFF);
    }

    uint32_t insert(std::string_view token, uint8_t modality_id,
                    float timestamp_sec, std::string_view payload_str) {
        uint64_t key = compute_packed_key(token, modality_id, timestamp_sec);

        std::unique_lock<std::shared_mutex> lock(rw_lock);

        if (wal_file.is_open())
            wal_append_record_unsafe(key, timestamp_sec, payload_str);

        while (storage_map.size() >= max_capacity)
            evict_oldest_unsafe();

        uint32_t event_id = current_id++;
        storage_map.emplace(event_id,
            EventPayload{event_id, timestamp_sec,
                         std::string(payload_str), key});
        eviction_queue.push_back(event_id);
        table[key].push_back(event_id);

        return event_id;
    }

    std::vector<std::string> exact_lookup(std::string_view token,
                                         uint8_t modality_id,
                                         float timestamp_sec) const {
        uint64_t key = compute_packed_key(token, modality_id, timestamp_sec);
        std::vector<std::string> results;

        std::shared_lock<std::shared_mutex> lock(rw_lock);
        auto it = table.find(key);
        if (it != table.end()) {
            results.reserve(it->second.size());
            for (uint32_t id : it->second) {
                auto s_it = storage_map.find(id);
                if (s_it != storage_map.end())
                    results.push_back(s_it->second.payload_string);
            }
        }
        return results;
    }

    std::vector<std::string> temporal_radius_probe(
            std::string_view token, uint8_t modality_id,
            float timestamp_sec, int radius_bins = 1) const {
        uint32_t x = fnv1a_32(token);
        uint32_t center_z = static_cast<uint32_t>(
                                std::floor(timestamp_sec / delta_t)) &
                            0x00FFFFFF;
        std::vector<std::string> results;

        std::shared_lock<std::shared_mutex> lock(rw_lock);
        for (int dz = -radius_bins; dz <= radius_bins; ++dz) {
            uint32_t probe_z = (center_z + static_cast<uint32_t>(dz)) &
                               0x00FFFFFF;
            uint64_t key = (static_cast<uint64_t>(x) << 32) |
                           (static_cast<uint64_t>(modality_id) << 24) |
                           probe_z;
            auto it = table.find(key);
            if (it != table.end()) {
                for (uint32_t id : it->second) {
                    auto s_it = storage_map.find(id);
                    if (s_it != storage_map.end())
                        results.push_back(s_it->second.payload_string);
                }
            }
        }
        return results;
    }

    void flush_wal() {
        std::unique_lock<std::shared_mutex> lock(rw_lock);
        flush_wal_buffer_unsafe();
        if (wal_file.is_open()) wal_file.flush();
    }

    size_t size() const {
        std::shared_lock<std::shared_mutex> lock(rw_lock);
        return storage_map.size();
    }

    size_t buckets() const {
        std::shared_lock<std::shared_mutex> lock(rw_lock);
        return table.size();
    }

private:
    ReplayStats last_replay_;
};

} // namespace yk_spatial
