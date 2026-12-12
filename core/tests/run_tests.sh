#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
CORE_DIR="${ROOT_DIR}/core"
TEST_DIR="${CORE_DIR}/tests"
BUILD_DIR="${ROOT_DIR}/build/core_tests"
CC="${CC:-cc}"
CFLAGS="-std=c99 -O2 -Wall -Wextra -Werror"

mkdir -p "${BUILD_DIR}"

echo "[core/tests] Compiling portable C99 core..."
CORE_SRCS=(filt.c qrs.c pulse.c sqi.c rules.c)
CORE_OBJS=()
for src in "${CORE_SRCS[@]}"; do
    obj="${BUILD_DIR}/${src%.c}.o"
    ${CC} ${CFLAGS} -c "${CORE_DIR}/${src}" -o "${obj}"
    CORE_OBJS+=("${obj}")
done

echo "[core/tests] Verifying zero heap allocation in sl_verify object files..."
ALLOC_SYMS=$(nm -u "${CORE_OBJS[@]}" | grep -E '(^|[[:space:]_])(malloc|calloc|realloc|free)($|[[:space:]])' || true)
if [[ -n "${ALLOC_SYMS}" ]]; then
    echo "ERROR: Forbidden allocator symbols found in core verdict objects:" >&2
    echo "${ALLOC_SYMS}" >&2
    exit 1
fi
echo "PASS zero-malloc check (nm -u)"

${CC} ${CFLAGS} "${TEST_DIR}/test_filters.c" "${CORE_OBJS[@]}" -lm -o "${BUILD_DIR}/test_filters"
${CC} ${CFLAGS} "${TEST_DIR}/test_synthetic.c" "${CORE_OBJS[@]}" -lm -o "${BUILD_DIR}/test_synthetic"

echo "[core/tests] Running test_filters..."
"${BUILD_DIR}/test_filters"
echo "[core/tests] Running test_synthetic..."
"${BUILD_DIR}/test_synthetic"
echo "[core/tests] All unit tests passed."
