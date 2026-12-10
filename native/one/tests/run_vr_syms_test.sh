#!/bin/bash
# Host test of the PS VR2 exports answer the loader writes for the module (native/vr_syms.h). Needs gcc or clang.
#   bash native/one/tests/run_vr_syms_test.sh
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CC=${CC:-cc}
B=$(mktemp -d); trap 'rm -rf "$B"' EXIT
"$CC" -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -o "$B/vr_syms_test" "$HERE/vr_syms_test.c"
"$B/vr_syms_test"
