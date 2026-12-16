#!/usr/bin/env bash
#
# mayhem/build.sh — build this repo's fuzz harness(es). EDIT per repo.
#
# Runs inside the commit image (mayhem/Dockerfile) as `mayhem` in /mayhem. The base image
# (ghcr.io/savantenvs/base) already exports the build contract — use these, don't redefine:
#   CC, CXX             stock clang / clang++
#   LIB_FUZZING_ENGINE  -fsanitize=fuzzer   (link into each harness that has a LLVMFuzzer entry)
#   SANITIZER_FLAGS     -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
#                       (ASan + UBSan, both set to HALT — so Mayhem catches memory AND UB defects)
#   DEBUG_FLAGS         -g -gdwarf-3   (DWARF debug info — always on for fuzz/standalone builds,
#                       independent of the sanitizer off-switch; DWARF version must be < 4)
#   RUST_DEBUG_FLAGS    -C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3
#                       (thread through RUSTFLAGS on every cargo-fuzz build)
#   GO_DEBUG_FLAGS      -gcflags=all=-N -l
#                       (thread through go build / go-fuzz-build so the linked ELF keeps symbols)
#   SRC                 /mayhem (the repo source)
#
# Contract: build EVERYTHING here — one runnable binary per fuzz harness, AND the project's test
# suite (so mayhem/test.sh only has to RUN it, never compile). Keep it ADDITIVE (build upstream as
# upstream documents; don't edit upstream files). IMPORTANT: build the PROJECT ITSELF with
# $SANITIZER_FLAGS and $DEBUG_FLAGS (not just the harness) so the fuzzed code is instrumented
# AND carries DWARF < 4 symbols — otherwise ASan/UBSan only see the harness, not the library
# you're trying to find bugs in, and backtraces won't resolve project source lines. Build the TEST
# suite with the project's NORMAL flags (a clean, independent build) so test.sh stays an honest
# functional oracle and won't false-fail on benign UB. Leave the test binary/runner where test.sh
# expects it.
set -euo pipefail

# clang rejects SOURCE_DATE_EPOCH='' (empty) — it must be unset or a valid integer.
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

# Build knobs come from the ENVIRONMENT (overridable), with sane defaults — no if-statements,
# just parameter-expansion fallbacks. Default sanitizers are the base's ASan+UBSan (halting); override
# per build via the Dockerfile's `--build-arg SANITIZER_FLAGS="..."`.
# NB: SANITIZER_FLAGS uses `=` (no colon) on purpose — `=` only fills when the var is UNSET, so an
# explicit EMPTY value (`--build-arg SANITIZER_FLAGS=`) is honored and builds with NO sanitizers
# (useful when you want the program's natural crash / full backtrace, not an ASan report). The other
# knobs use `:=` (default on empty too). MAYHEM_JOBS sets build parallelism (falls back to nproc).
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
# DEBUG_FLAGS carries DWARF debug info INDEPENDENTLY of the sanitizer off-switch (so an empty
# SANITIZER_FLAGS still yields DWARF symbols). DWARF MUST be < 4 (Mayhem triage can't read >=4); clang-19's
# plain `-g` emits DWARF-5, so `-gdwarf-3` is explicit. Apply $DEBUG_FLAGS to the fuzz/harness/standalone
# builds (NOT the test/oracle build). Rust/Go carry the same intent via their language flags below.
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${RUST_DEBUG_FLAGS:=-C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3}"
: "${GO_DEBUG_FLAGS:=-gcflags=all=-N -l}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
# COVERAGE_FLAGS: empty by default → no effect on the normal oracle build. Set it via the Dockerfile's
# `--build-arg COVERAGE_FLAGS="-fprofile-instr-generate -fcoverage-mapping"` to instrument the TEST
# build for source-coverage measurement (how much of the project the test suite actually exercises —
# a quality signal for the oracle; complements the anti-reward-hack sabotage check). APPEND it to the
# test build's compile+link flags in step 3 (NOT the fuzz build); after `test.sh` runs, merge with
# `llvm-profdata` and report with `llvm-cov`. Empty value is honored (`=`, not `:=`).
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS RUST_DEBUG_FLAGS GO_DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"

# Fuzzed code gets the sanitizers, DWARF-3 and SanCov edge coverage (fuzzer-no-link); upstream's
# -Werror is relaxed because clang reports warnings its CI compilers don't.
FUZZ_FLAGS="$SANITIZER_FLAGS $DEBUG_FLAGS -fsanitize=fuzzer-no-link -Wno-error"
# The CH_* values are PUBLIC compile definitions of clickhouse-cpp-lib (2.x defaults); the
# harnesses, compiled outside CMake, must use the same ones.
CH_DEFS="-DCH_MAP_BOOL_TO_UINT8=1 -DCH_USE_ABSEIL_FOR_BIGNUM=1 -DCH_NON_OPTIONAL_CURRENT_ENDPOINT=0"

# 1) The library with the fuzz flags. The project is all C++ (clickhouse/, incl. its cityhash); the
#    only C sources are the vendored third-party lz4 and zstd under contrib/, which stay
#    uninstrumented like any dependency (SPEC 6.2 item 19) and only get debug info: lz4's compressor
#    does `NULL + 0` on every compressed write (a benign UBSan pointer-overflow report that would
#    abort every input of the compressed target). build/ is gitignored upstream, so
#    `git clean -ffdX` removes both build trees.
cmake -S . -B build/fuzz -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS_DEBUG=-O1 -DCMAKE_CXX_FLAGS_DEBUG=-O1 -DBUILD_TESTS=OFF \
      -DCMAKE_C_FLAGS="$DEBUG_FLAGS" -DCMAKE_CXX_FLAGS="$FUZZ_FLAGS"
cmake --build build/fuzz -j"$MAYHEM_JOBS"

LIBS="build/fuzz/clickhouse/libclickhouse-cpp-lib.a build/fuzz/clickhouse/cityhash/libcityhash.a
      build/fuzz/contrib/lz4/lz4/liblz4.a build/fuzz/contrib/zstd/zstd/libzstdstatic.a
      build/fuzz/contrib/absl/absl/libabsl_int128.a"
INCS="-I$SRC -I$SRC/contrib/absl -I$SRC/clickhouse/cityhash"

# 2) Each harness twice: libFuzzer binary + standalone run-once reproducer.
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c mayhem/lsan_off.cc -o build/fuzz/lsan_off.o
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o build/fuzz/standalone_main.o
for t in client_select client_select_compressed client_insert column_load create_column_by_type column_array_access; do
  src="mayhem/harnesses/fuzz_${t}.cpp"
  $CXX -std=c++17 $SANITIZER_FLAGS $DEBUG_FLAGS $CH_DEFS $INCS -c "$src" -o "build/fuzz/fuzz_${t}.o"
  # shellcheck disable=SC2086
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "build/fuzz/fuzz_${t}.o" build/fuzz/lsan_off.o \
      $LIBS -pthread -o "/mayhem/fuzz_${t}"
  # shellcheck disable=SC2086
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS "build/fuzz/fuzz_${t}.o" build/fuzz/standalone_main.o build/fuzz/lsan_off.o \
      $LIBS -pthread -o "/mayhem/fuzz_${t}-standalone"
done

# 3) Upstream's gtest unit suite (ut/, vendored gtest) with the project's normal flags.
cmake -S . -B build/test -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=ON \
      -DCMAKE_C_FLAGS="$COVERAGE_FLAGS -Wno-error" -DCMAKE_CXX_FLAGS="$COVERAGE_FLAGS -Wno-error"
cmake --build build/test -j"$MAYHEM_JOBS" --target clickhouse-cpp-ut
