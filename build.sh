#!/usr/bin/env bash
# YK-Spatial build script — release, sanitizer, and Python-extension modes.
#
#   ./build.sh                # release test binary + test run
#   ./build.sh --sanitize     # ASan+UBSan binary (CI / pre-PR verification)
#   ./build.sh --python       # build the yk_spatial pybind11 extension
#
# Security-hardened flag set used in all modes:
#   -fstack-protector-strong -D_FORTIFY_SOURCE=2
#   -Wl,-z,relro,-z,now (full RELRO) for executables
set -euo pipefail

MODE="release"
for arg in "$@"; do
  case "$arg" in
    --sanitize) MODE="sanitize" ;;
    --python)   MODE="python" ;;
    *) echo "usage: $0 [--sanitize|--python]"; exit 2 ;;
  esac
done

HARDEN="-Wall -Wextra -Wpedantic -fstack-protector-strong -D_FORTIFY_SOURCE=2"
CXX="${CXX:-g++}"
EXT_SUFFIX="$(python3 -c 'import sysconfig; print(sysconfig.get_config_var("EXT_SUFFIX"))' \
              2>/dev/null || true)"

case "$MODE" in
  release)
    $CXX -O2 -std=c++20 $HARDEN -Wl,-z,relro,-z,now -pthread \
      test_engine.cpp -o test_engine
    echo "built test_engine (release, hardened)"
    ;;
  sanitize)
    # -D_FORTIFY_SOURCE=2 requires -O1+ for meaningful fortification
    $CXX -O1 -std=c++20 $HARDEN -fsanitize=address,undefined \
      -fno-omit-frame-pointer -pthread \
      test_engine.cpp -o test_engine_asan
    echo "built test_engine_asan (ASan+UBSan, hardened)"
    ;;
  python)
    $CXX -O3 -std=c++20 $HARDEN -fPIC -shared -Wl,-z,relro \
      $(python3 -m pybind11 --includes) bindings.cpp \
      -o "yk_spatial${EXT_SUFFIX}"
    echo "built yk_spatial${EXT_SUFFIX} (pybind11 extension)"
    ;;
esac
