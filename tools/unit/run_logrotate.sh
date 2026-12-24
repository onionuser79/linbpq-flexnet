#!/bin/bash
# Debug-trace rotation: extract + build (-Werror, ASan/UBSan) + run here.
# With WIN_HOST=<ssh alias> it also cross-compiles the Windows branch with
# mingw-w64 and runs it there in a scratch directory that is removed after.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
U=tools/unit

bash $U/extract.sh FlexNetCode.c \
    define:FLEXNET_VERSION_STR struct:FLEX_LOGFILE flex_replace_file \
    flex_logfile_vline flex_logfile_line flex_logfile_shift \
    flex_logfile_open flex_logfile_rotate flex_logfile_account \
    > $U/extracted_logrotate.inc

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
gcc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wpedantic -Wshadow -Wconversion \
    -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I $U -o "$work/test_logrotate" $U/test_logrotate.c
(cd "$work" && ./test_logrotate)

if [ -n "${WIN_HOST:-}" ]; then
    i686-w64-mingw32-gcc -std=c11 -DWIN32 -Wall -Wextra -Wpedantic -Wshadow \
        -Wconversion -Werror -I $U -o "$work/test_logrotate.exe" $U/test_logrotate.c
    winps() { ssh "$WIN_HOST" "powershell -NoProfile -EncodedCommand \
        $(printf '%s' "\$ProgressPreference='SilentlyContinue'; $1" | iconv -t UTF-16LE | base64 | tr -d '\n')"; }
    winps "New-Item -ItemType Directory -Force C:\\Temp\\flexnet-unit-lr | Out-Null" >/dev/null
    scp -q "$work/test_logrotate.exe" "$WIN_HOST:C:/Temp/flexnet-unit-lr/"
    winps 'Set-Location C:\Temp\flexnet-unit-lr; .\test_logrotate.exe; $rc = $LASTEXITCODE;
           Set-Location C:\; Remove-Item -Recurse -Force C:\Temp\flexnet-unit-lr; exit $rc'
fi
