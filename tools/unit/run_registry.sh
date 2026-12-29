#!/bin/bash
# Node registry report (v2.14): extract + build + run.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

bash $U/extract.sh FlexNetCode.c define:FLEX_REG_INFO_MAX \
    struct:FlexRegReport flex_parse_text_line flex_registry_host_ok \
    flex_registry_locator flex_json_str flex_json_raw flex_registry_json \
    flex_registry_parse_reply flex_version_cmp > $U/extracted_registry.inc

out="${TMPDIR:-/tmp}/test_registry"
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$out" $U/test_registry.c
"$out"
