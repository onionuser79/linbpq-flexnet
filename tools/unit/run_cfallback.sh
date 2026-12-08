#!/bin/bash
# FLEXNETCFALLBACK decision (v2.12): extract + build + run.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

bash $U/extract.sh FlexNetCode.c FlexNet_CFallbackWanted \
    > $U/extracted_cfallback.inc

out="${TMPDIR:-/tmp}/test_cfallback"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$out" $U/test_cfallback.c
"$out"
