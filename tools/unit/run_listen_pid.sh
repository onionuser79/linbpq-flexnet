#!/bin/bash
# LISTEN -P frame PID (Moncode.c, v2.14): extract + build + run.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

bash $U/extract.sh Moncode.c MonFramePIDBytes \
    > $U/extracted_listen_pid.inc

out="${TMPDIR:-/tmp}/test_listen_pid"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$out" $U/test_listen_pid.c
"$out"
