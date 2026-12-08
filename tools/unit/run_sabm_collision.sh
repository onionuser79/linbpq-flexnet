#!/bin/bash
# SABM collision on a FlexNet keeper link (v2.12): extract + build + run.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

bash $U/extract.sh FlexNetCode.c FlexNet_AcceptSabmCollision \
    > $U/extracted_sabm_collision.inc

out="${TMPDIR:-/tmp}/test_sabm_collision"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$out" $U/test_sabm_collision.c
"$out"
