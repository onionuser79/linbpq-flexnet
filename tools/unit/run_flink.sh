#!/bin/bash
# v2.13: FLINK argument parser + table-size directives: extract + build
# (-Werror, ASan/UBSan) + run.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

bash $U/extract.sh FlexNetCode.c \
    define:FLEX_LOPT_NO_NBR define:FLEX_LOPT_NO_BEHIND \
    define:FLEX_LOPT_OWN_ONLY define:FLEX_LOPT_PENALTY define:FLEX_LOPT_HIDDEN \
    define:FLEX_FLINK_LIST define:FLEX_FLINK_ADD define:FLEX_FLINK_DEL \
    define:FLEXNET_DEF_SESSIONS define:FLEXNET_DEF_DESTS \
    define:FLEXNET_DEF_ROUTES define:FLEXNET_DEF_CIRCUITS \
    define:FLEXNET_CAP_SESSIONS define:FLEXNET_CAP_DESTS \
    define:FLEXNET_CAP_CIRCUITS define:FLEXNET_MIN_SESSIONS \
    define:FLEXNET_MIN_DESTS define:FLEXNET_MIN_ROUTES \
    define:FLEXNET_MIN_CIRCUITS struct:FLEX_FLINK_ARGS \
    > $U/extracted_flink_types.inc
bash $U/extract.sh FlexNetCode.c \
    FlexNet_ParseLinkOpts flex_flink_call flex_flink_opts_word \
    flex_flink_parse flex_size_value flex_tables_sizes \
    > $U/extracted_flink.inc

out="${TMPDIR:-/tmp}/test_flink"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$out" $U/test_flink.c
"$out"
