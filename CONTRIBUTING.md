# Contributing to YK-Spatial

Thanks for your interest. YK-Spatial sits in perception and interlock
paths of autonomous systems, so the contribution bar is deliberately
strict about correctness and provenance, not about perfection.

## Workflow

1. **Issue first.** Open an issue describing the bug or feature before
   a PR, so design disagreements do not land as surprise diffs.
2. **Branch off `main`** (`fix/...` or `feat/...`), keep commits small
   and self-contained.
3. **One PR = one concern.** A memory-safety fix does not ride along
   with a README edit.

## Mandatory verification before every PR

Run the full suite locally — CI runs exactly the same commands:

```bash
./build.sh                 && ./test_engine
./build.sh --sanitize      && ./test_engine_asan
./build.sh --python        && python3 demo.py
```

Your PR must show all three passing in its description. If you cannot
run a sanitizer build locally (unsupported platform), say so explicitly
in the PR and CI will cover it — never claim a run you did not do.

Rules for engine changes (`yk_engine.hpp`):

- Any change to the WAL record layout **bumps the record-format
  version** in a comment at the top of the header and updates
  `test_recovery_exact` / `test_tamper_detection`.
- Any change to locking requires a concurrency rationale in the PR
  body: which paths hold the write lock, which take the read lock, and
  why no nesting can occur.
- New public API needs a test in `test_engine.cpp` before it merges.

## Signed commits (DCO)

Use `git commit -s` (sign-off) on every commit; by doing so you accept
the Developer Certificate of Origin (developercertificate.org). GPG or
SSH signing of commits is preferred for anything touching `yk_engine.hpp`,
`server.py`, or `.github/`:

```bash
git config user.signingkey <YOUR-KEY-ID>
git config commit.gpgsign true        # or use -S per commit
```

## Licensing

- Code contributions are accepted under **AGPL-3.0** only (see LICENSE,
  §3 of the Additional Terms). The copyright holder may relicense
  contributions for Commercial Licensees; do not contribute code you
  cannot license that way.
- Do not add a new dependency (C++ or Python) without discussing it in
  an issue first: license compatibility and supply-chain surface are
  part of the review.

## Reporting security issues

Never via public PRs or issues — follow SECURITY.md
(private GitHub vulnerability reporting, 48 h response SLA).

## Conduct

Be precise, be kind, assume competence. Reviews critique code, never
people.
