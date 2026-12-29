#!/bin/bash
# FLEXNETCBYCOST decision (v2.14): extract + build + run.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

bash $U/extract.sh FlexNetCode.c define:FLEXNET_RTT_INFINITY \
    define:FLEXNET_NR_REF_QUALITY define:FLEXNET_NR_MAX_HOPS \
    FlexNet_NetromQualityCost FlexNet_Inp3Cost FlexNet_CPrefersFlexNet \
    > $U/extracted_cbycost.inc

out="${TMPDIR:-/tmp}/test_cbycost"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$out" $U/test_cbycost.c
"$out"
