#!/bin/bash
# Split-horizon exception (v2.12.1): extract + build (-Werror, ASan/UBSan) + run.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

bash $U/extract.sh FlexNetCode.c \
    struct:FLEXNET_LEARNED_ROUTE struct:FLEXNET_LEARNED_STATE \
    > $U/extracted_split_horizon_types.inc
bash $U/extract.sh FlexNetCode.c \
    flex_learned_rtt flex_split_horizon_lets_through \
    > $U/extracted_split_horizon.inc

out="${TMPDIR:-/tmp}/test_split_horizon"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$out" $U/test_split_horizon.c
"$out"
