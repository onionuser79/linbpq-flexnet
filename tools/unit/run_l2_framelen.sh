#!/bin/bash
# FLEXNETL2FRAMELEN (v2.15.1): info cap per digi path + I-frame split.
# Extract + build + run.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

{
    bash $U/extract.sh FlexNetCode.c define:FLEXNET_L2_FRAMELEN_DEFAULT \
        define:FLEXNET_L2_INFO_FLOOR FlexNet_L2InfoCap
    bash $U/extract.sh L2Code.c L2CapFrameLen
} > $U/extracted_l2_framelen.inc

out="${TMPDIR:-/tmp}/test_l2_framelen"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$out" $U/test_l2_framelen.c
"$out"
