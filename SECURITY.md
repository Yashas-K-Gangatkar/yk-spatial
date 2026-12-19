# Security Policy — YK-Spatial

YK-Spatial runs inside perception and interlock paths of autonomous
systems. Security and integrity defects here are safety-relevant, so we
treat them with a strict responsible-disclosure process and a documented
threat model.

## Supported Versions

| Version | Supported          | Notes |
| ------- | ------------------ | ----- |
| 0.1.x   | Yes (active dev)   | Security patches land on `main` and are tagged `0.1.x-patchN` |
| < 0.1   | No                 | Pre-release snapshots |

We maintain a single active line of development (`main`). Security fixes
are cherry-picked into the latest tagged release within the SLA below;
no separate long-term branch is maintained while the project is at 0.x.

## Reporting a Vulnerability

**Do not open a public GitHub issue for security defects.**

1. Use GitHub's private vulnerability reporting: **Security → Report a
   vulnerability** on this repository
   (<https://github.com/Yashas-K-Gangatkar/yk-spatial/security/advisories/new>).
2. Include: affected component (`yk_engine.hpp`, `server.py`,
   `Dockerfile.secure`), reproduction steps or PoC, and impact analysis.
3. You will receive an acknowledgment within **48 hours** (see SLAs).
4. Coordinated disclosure: we ask for **90 days** before public
   publication of the finding; extensions are granted on request for
   complex integrations.

Reporters of accepted vulnerabilities are credited in the release
notes unless anonymity is requested.

## Remediation SLAs

| Severity (CVSS 3.1) | Initial response | Fix target | Advisory |
| --- | --- | --- | --- |
| Critical (≥ 9.0)    | 48 h | 14 days | GitHub Security Advisory + tag |
| High (7.0–8.9)      | 48 h | 30 days | Release notes |
| Medium (4.0–6.9)    | 72 h | 90 days | Release notes |
| Low (< 4.0)         | 1 week | Next minor | Release notes |

## Threat Model for Edge Robotics

YK-Spatial is an *embedded library + optional microservice*, deployed
on-vehicle or on-drone, consuming high-rate sensor telemetry. The
threats we explicitly engineer against, and where the mitigation lives
in code (each is exercised by a test in `test_engine.cpp`):

| Threat | Vector | Mitigation (implemented + tested) |
| --- | --- | --- |
| Memory corruption in sensor loops | Overflow/overrun in the ingestion hot path | No raw pointer arithmetic on external data; bounded `std::string`/vector payloads; ASan+UBSan clean under the full test suite in CI (`build.sh --sanitize`, workflow `security.yml`) |
| DoS via telemetry saturation | Unbounded queue growth under sensor floods | **Strict O(1) ring-buffer eviction**: RAM is bounded by `capacity` regardless of input rate — `test_insert_lookup_eviction` proves `size() == capacity` after 2.5× overflow |
| WAL tampering / silent data corruption | Bit rot or malicious edit of the on-disk log | Every WAL record carries a CRC32 trailer; replay stops at the first record whose CRC fails and reports it — `test_tamper_detection` |
| Crash mid-write (torn record) | Power loss during a burst | Replay stops at the truncated tail, all complete records survive — `test_recovery_truncated` |
| Deadlock / lock-ordering under concurrency | Writers and probes interleaving at sensor rates | Single `std::shared_mutex` with RAII scoped locks, no nested locking; 4 writers + 4 readers verified without deadlock in `test_concurrency` |
| Malformed WAL headers crafted to allocate huge buffers | Hostile log file placed on disk | 16 MB payload-length guard rejects absurd lengths instead of attempting a giant allocation (`MAX_PAYLOAD` in `replay_wal`) |

**Explicit non-goals** (out of scope for this threat model):
authentication/authorization of API clients (`server.py` is intended to
sit behind an authenticated gateway on a private vehicle network), and
encryption of WAL at rest — both are integration responsibilities of the
deploying stack. If you need guidance for either, open a private
vulnerability report (see above).

## Verification you can reproduce

```bash
./build.sh --sanitize      # ASan + UBSan build of the full test suite
./test_engine_asan         # 18 checks incl. tamper/crash-recovery paths
```

The CI pipeline (`.github/workflows/security.yml`) runs the same suite
plus CodeQL, cppcheck/clang-tidy, gitleaks, pip-audit, and Trivy on
every push and pull request to `main`.
