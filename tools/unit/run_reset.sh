#!/bin/bash
# FLRESET (v2.12): argument parser, link-call match, answer wait.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

bash $U/extract.sh FlexNetCode.c \
    define:FLEXNET_RESET_WAIT define:FLEX_RESET_NONE \
    define:FLEX_RESET_WAITING define:FLEX_RESET_EXPIRED \
    flex_reset_state flex_parse_reset_args flex_reset_call_match \
    > $U/extracted_reset.inc

out="${TMPDIR:-/tmp}/test_reset"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$out" $U/test_reset.c
"$out"
